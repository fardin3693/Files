// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 3 — mount / volume discovery from /proc/self/mountinfo plus
// statvfs(3) capacity, with an explicit user-facing-storage filter.
//
// Reference basis (Windows):
//   - src/Files.App.Server/Contracts/DriveType.cs — `Fixed`, `Removable`,
//     `Network`, `Ram`, `CDRom`, `FloppyDisk`, `Unknown`, `NoRootDirectory`,
//     `VirtualDrive`, `CloudDrive`.
//   - src/Files.App.Server/Catalogs/DriveCatalog.cs — enumerates
//     `System.IO.DriveInfo.GetDrives()`, maps `DriveType` onto the enum above,
//     drops drives whose `IsReady` is false *unless* it is an unauthorized
//     (BitLocker-locked) drive, reads the volume label, and caches the result.
//   - src/Files.App/Data/Items/DriveItem.cs — `MaxSpace`/`FreeSpace`/
//     `SpaceUsed`/`PercentageUsed`, `IsRemovable`, `IsNetwork`, `Filesystem`,
//     `ShowDriveDetails` (`MaxSpace.Bytes > 0`); a `CloudDrive` suppresses the
//     space tooltip.
//   - src/Files.App/Data/Models/DrivesViewModel.cs — merge-by-id refresh: new
//     drives are inserted sorted, survivors updated in place, missing drives
//     removed; properties refresh asynchronously per drive.
//   - src/Files.Storage/Windows/Managers/WindowsDriveManager.cs — hotplug
//     events (`DeviceAdded`/`DeviceRemoved`/`DeviceInserted`/`DeviceEjected`)
//     from shell notifications; `ServerDriveWatcher.cs` is only a thin
//     "something may have changed, re-enumerate" wrapper over the server's
//     `Drives` change event.
//
// Mapping onto Linux, and what replaces what:
//
//   Windows concept            | Linux source here
//   -------------------------- | ---------------------------------------------
//   `DriveInfo.GetDrives()`    | entries of /proc/self/mountinfo
//   `DriveType.Fixed`          | real block-backed filesystems (ext4, btrfs,
//                              | xfs, vfat, exfat, ntfs3, zfs, ...)
//   `DriveType.Removable`      | block-backed mounts under /run/media,
//                              | /media, /run/mount (automount roots). /mnt is
//                              | deliberately NOT removable: it is Arch's
//                              | conventional manual mount point for internal
//                              | disks, so volumes there are Fixed
//   `DriveType.Network`        | nfs, nfs4, cifs, smb3, fuse.sshfs, ...
//   `DriveType.Ram`            | tmpfs/ramfs; only /dev/shm is user-facing
//                              | storage, so only it survives by default
//   `DriveType.CDRom`          | iso9660/udf optical media (not hotplugged
//                              | here; there is no udisks2 in this module)
//   `DriveType.VirtualDrive`   | pseudo filesystems (proc, sysfs, cgroup2, ...)
//   `DriveType.CloudDrive`,    | no Linux equivalent in this layer (GVfs/FUSE
//   `DriveType.FloppyDisk`     | cloud mounts are ordinary network/FUSE mounts;
//                              | out of scope until Module 6)
//   BitLocker-locked, IsReady  | a mount entry exists only when mounted; a
//     false handling            | locked LUKS volume simply has no mount entry
//   volume label (Win32)       | the `/dev/disk/by-label/<label>` source string
//                              | when present, else the mount point's basename;
//                              | the device is never opened, so a spun-down or
//                              | locked disk cannot block discovery
//   `ShowDriveDetails`         | `MountInfo::hasCapacity()` /
//                              | `capacity.totalBytes > 0`
//   `IsRemovable`              | `isRemovable()` (classification, not a udev
//                              | probe — see the not-verified list in the
//                              | slice doc)
//   SHCNE drive hotplug        | not in this slice: `discoverMounts()` is a
//                              | re-enumeration call. Inotify on
//                              | /proc/self/mountinfo and udisks2 events are
//                              | Module 6 desktop integrations.
//
// The parser accepts both a live read of /proc/self/mountinfo and an injectable
// string, so every rule below is unit-testable without mounting anything.

#pragma once

#include "entry_metadata.h"
#include "path_semantics.h"

#include <QDateTime>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>

namespace files::fs {

// ---------------------------------------------------------------------------
// Classification
// ---------------------------------------------------------------------------

// Mirrors the reference `DriveType` where a Linux analogue exists. Kept as a
// separate enum from `MountCategory` so the reference's vocabulary survives
// into presentation without pretending the two are identical.
enum class DriveKind {
    Fixed,        // real block-device filesystem (ext4, btrfs, xfs, vfat, ...)
    Removable,    // real filesystem mounted under a removable-media location
    Network,      // nfs/nfs4/cifs/smb3/fuse.sshfs and similar remote filesystems
    RamDisk,      // tmpfs/ramfs/... that a caller may choose to show
    CdRom,        // iso9660/udf optical media
    Virtual,      // proc/sysfs/devtmpfs/cgroup/... system and pseudo mounts
    Unknown       // anything the tables below do not recognise
};

// Coarse grouping used for filtering and sorting. `Virtual` is the only value
// that is hidden by default; everything else can be user-facing storage.
enum class MountCategory {
    BlockStorage, // a real disk / volume (Fixed, Removable, CdRom)
    Network,      // Network
    Memory,       // RamDisk
    Virtual       // Virtual/Unknown pseudo filesystems
};

// The result of statvfs(3) for one mount, or the error that prevented it.
struct MountCapacity {
    enum class ErrorKind {
        None,
        NotFound,         // ENOENT: the mount point is gone (unmounted mid-scan)
        PermissionDenied, // EACCES
        Stale,            // ESTALE (network filesystem went away)
        Io,               // any other errno
        OverUnavailable,  // statvfs returned more free bytes than total
        NotQueried        // no capacity was requested (option disabled)
    };

    quint64 totalBytes = 0;     // f_blocks * f_frsize
    quint64 freeBytes = 0;      // f_bfree  * f_frsize (includes root-reserved)
    quint64 availableBytes = 0; // f_bavail * f_frsize (what a user may write)
    quint64 blockSize = 0;      // f_frsize
    quint64 totalFiles = 0;     // f_files (inode capacity; 0 when unknown)
    quint64 freeFiles = 0;      // f_ffree
    bool readOnly = false;      // ST_RDONLY in f_flag
    bool noSuid = false;
    bool noExec = false;
    bool noDev = false;

    ErrorKind error = ErrorKind::None;
    int errnoValue = 0;
    QString message;

    bool ok() const { return error == ErrorKind::None; }
    // The reference's `ShowDriveDetails`: no total means nothing to draw.
    bool hasCapacity() const { return ok() && totalBytes > 0; }
    // Used / percentage mirror DriveItem's MaxSpace/FreeSpace/SpaceUsed and
    // PercentageUsed, which are computed from the same three numbers.
    quint64 usedBytes() const { return totalBytes > freeBytes ? totalBytes - freeBytes : 0; }
    double usedFraction() const
    {
        return totalBytes == 0 ? 0.0
                               : static_cast<double>(usedBytes()) / static_cast<double>(totalBytes);
    }
};

struct MountError {
    enum class Kind {
        None,
        NotFound,  // /proc/self/mountinfo is unreadable or absent
        PermissionDenied,
        Io
    };
    Kind kind = Kind::None;
    int errnoValue = 0;
    QString message;
    bool isError() const { return kind != Kind::None; }
};

// One line of /proc/self/mountinfo, decoded and classified.
struct MountInfo {
    // --- raw fields (post-unescape) ---
    int mountId = 0;             // field 1
    int parentId = 0;            // field 2
    QString majorMinor;          // field 3 ("8:1" as text, kept verbatim)
    QString root;                // field 4 — path within the filesystem
    QString mountPoint;          // field 5 — where it appears
    QStringList mountOptions;    // field 6 — per-mount options (VFS flags)
    // field 7 is the optional-fields list; zero or more "tag[:value]" entries.
    QHash<QString, QString> optionalFields;
    QString filesystemType;      // field after " - " ("ext4", "fuse.sshfs", ...)
    QString mountSource;         // device or pseudo-source ("/dev/nvme0n1p2")
    QStringList superOptions;    // after fs type + source (rw, subvol=@, ...)

    // --- derived ---
    DriveKind driveKind = DriveKind::Unknown;
    MountCategory category = MountCategory::Virtual;
    bool readOnly = false;       // "ro" in mountOptions or superOptions
    bool isBindMount = false;     // root != "/" for a non-overlay/non-btrfs fs
    bool isSubvolume = false;    // btrfs "subvol=" super option
    QString volumeLabel;          // /dev/disk/by-label name, else basename fallback
    QString deviceIdentity;       // canonical "majorMinor:root" used for dedup
    MountCapacity capacity;       // filled by discoverMounts()/queryMountCapacity()

    // Parsed but not classified (a classification filter was not applied).
    int lineNumber = 0;

    bool isReadOnly() const { return readOnly; }
    bool hasCapacity() const { return capacity.hasCapacity(); }
    bool isRemovable() const { return driveKind == DriveKind::Removable; }
    bool isNetwork() const { return driveKind == DriveKind::Network; }
    bool isRamDisk() const { return driveKind == DriveKind::RamDisk; }
    bool isVirtual() const { return category == MountCategory::Virtual; }

    // The identity used by DrivesViewModel-style merges (the reference merges
    // by drive id; on Linux the device plus subvolume root is the stable id).
    QString volumeId() const { return deviceIdentity; }

    // Display name, mapping DriveItem's `Name`/`Text`: a real volume uses its
    // label; a pseudo/network mount falls back to the mount point's basename
    // (or "/" for the root).
    QString displayName() const;
};

// The outcome of one discovery scan.
struct MountListing {
    QVector<MountInfo> mounts;   // surviving entries after filtering
    MountError cause;            // set when /proc/self/mountinfo itself failed
    int parsedLineCount = 0;     // every non-empty line, including rejected ones
    int malformedLineCount = 0;  // lines that could not be parsed at all

    bool failed() const { return cause.isError(); }
    bool isEmpty() const { return mounts.isEmpty(); }
    int size() const { return static_cast<int>(mounts.size()); }
};

// ---------------------------------------------------------------------------
// Options
// ---------------------------------------------------------------------------

struct MountDiscoveryOptions {
    // Include system/pseudo mounts (`proc`, `sysfs`, `cgroup2`, ...). Off by
    // default: sidebar drives must not list the kernel's plumbing. The filter
    // is a *table*, not a guess — see `isPseudoFilesystemType()` /
    // `isPseudoMountPoint()` for the table and §3 D-10 of the slice doc for the
    // reasoning.
    bool includePseudoFilesystems = false;

    // Include user-facing RAM storage. Only `/dev/shm` qualifies by default:
    // `/run` and its children are `tmpfs` but are system plumbing. Set
    // `includePseudoFilesystems` to see every tmpfs mount as well.
    bool includeRamDisks = true;

    // Include network mounts (nfs, cifs, fuse.sshfs, ...). On by default: the
    // reference lists mapped network drives in the sidebar.
    bool includeNetwork = true;

    // Query statvfs(3) per surviving mount. Off leaves `capacity.error` at
    // NotQueried; tests use that to prove parses without touching real mounts.
    bool queryCapacity = true;

    // Hide mounts whose capacity could not be read. Off by default: the
    // reference lists an unauthorized/locked drive even though it cannot read
    // its space (`IsUnauthorizedDrive`), because it is still navigable.
    bool hideUnreadableCapacity = false;

    // Collapse duplicate identities (same device + same root) — bind mounts and
    // repeated btrfs subvolume views. On by default; the first (lowest mount
    // id) survives and the rest are recorded in `MountListing`'s duplicates.
    bool deduplicateBindMounts = true;
};

// ---------------------------------------------------------------------------
// Entry points
// ---------------------------------------------------------------------------

// Parses one line of /proc/self/mountinfo. Returns false when the line is
// malformed (too few fields, no " - ", non-numeric ids); `out` then holds
// whatever was decoded. `lineNumber` is copied into the result for diagnostics.
bool parseMountInfoLine(const QString &line, MountInfo *out, int lineNumber = 0);

// Parses a whole /proc/self/mountinfo document. Malformed lines are counted
// and skipped (a damaged line never discards the rest of the table); the
// result is unfiltered and unclassified beyond the per-line classification
// (`classifyMount`).
MountListing parseMountInfo(const QString &document);

// Classifies a parsed entry (sets driveKind/category/readOnly/isBindMount/
// isSubvolume/volumeLabel/deviceIdentity). Exposed for tests; parseMountInfo
// calls it for every line.
void classifyMount(MountInfo *mount);

// Applies MountDiscoveryOptions to an already parsed list (filtering,
// deduplication, optional statvfs). Exposed so a caller can post-process a
// cached parse.
MountListing filterMounts(const QVector<MountInfo> &parsed,
                          const MountDiscoveryOptions &options);

// Live discovery: reads /proc/self/mountinfo, parses, classifies, filters, and
// (when `options.queryCapacity`) calls statvfs(3) per surviving mount. A
// statvfs failure is recorded on that mount and never aborts the scan.
MountListing discoverMounts(const MountDiscoveryOptions &options = {});

// Live discovery from an explicit document (tests, or a container's
// /proc/1/mountinfo), with the same classification/filter/statvfs steps.
MountListing discoverMountsFromDocument(const QString &document,
                                        const MountDiscoveryOptions &options = {});

// statvfs(3) for one mount point, without following into a different mount.
// Never throws; a missing/unreadable mount point becomes a structured error.
MountCapacity queryMountCapacity(const QString &mountPoint);

// True when `filesystemType` names a Linux pseudo/system filesystem that must
// not appear as a drive (proc, sysfs, devtmpfs, devpts, cgroup, cgroup2,
// pstore, bpf, tracefs, debugfs, securityfs, configfs, fusectl, mqueue,
// hugetlbfs, autofs, nsfs, rpc_pipefs, selinuxfs, ...). Exposed so the filter
// table is testable and documented in one place.
bool isPseudoFilesystemType(const QString &filesystemType);

// True when `mountPoint` is a system path that is never a user-facing drive
// (/proc, /sys, /dev, /run, /etc/..., container plumbing, snap loops).
bool isPseudoMountPoint(const QString &mountPoint);

// Parses a /proc/mounts-style escaped field ("\040", "\011", "\012", "\134",
// octal in general). Public because the rules are subtle (a literal backslash
// must be written "\134"; a trailing lone backslash is kept) and are tested
// directly.
QString unescapeMountInfoField(const QString &field);

} // namespace files::fs
