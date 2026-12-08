// Copyright (c) Files Community. Licensed under the MIT License.
//
// Mount / volume discovery from /proc/self/mountinfo + statvfs(3); see
// mount_discovery.h for the reference mapping and the classification tables,
// and docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md for the decisions (D-7..D-11).

#include "mount_discovery.h"

#include <QFile>
#include <QSet>

#include <fcntl.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace files::fs {

namespace {

// --- filesystem type tables ------------------------------------------------
//
// Every table is a positive list, not a prefix guess: a filesystem that is not
// named here stays `DriveKind::Unknown` / `MountCategory::Virtual` and is
// hidden by default. A new pseudo filesystem therefore errs on the side of
// "not shown" instead of polluting the drive list, and a real filesystem that
// is missing errs on the side of "not shown" too — which the tests for ext4/
// btrfs/vfat/exfat/ntfs3/zfs/nfs/cifs are there to catch.

const QSet<QString> &pseudoFilesystemTypes()
{
    static const QSet<QString> types = {
        QStringLiteral("proc"),        QStringLiteral("sysfs"),
        QStringLiteral("devtmpfs"),    QStringLiteral("devpts"),
        QStringLiteral("cgroup"),      QStringLiteral("cgroup2"),
        QStringLiteral("pstore"),      QStringLiteral("bpf"),
        QStringLiteral("tracefs"),     QStringLiteral("debugfs"),
        QStringLiteral("securityfs"),  QStringLiteral("configfs"),
        QStringLiteral("fusectl"),     QStringLiteral("mqueue"),
        QStringLiteral("hugetlbfs"),   QStringLiteral("rpc_pipefs"),
        QStringLiteral("selinuxfs"),   QStringLiteral("smackfs"),
        QStringLiteral("apparmorfs"),  QStringLiteral("nfsd"),
        QStringLiteral("binfmt_misc"), QStringLiteral("efivarfs"),
        QStringLiteral("nsfs"),        QStringLiteral("autofs"),
        QStringLiteral("ramfs"),       QStringLiteral("fuse.gvfsd-fuse"),
        QStringLiteral("fuse.portal"), QStringLiteral("fuse.lxcfs"),
        QStringLiteral("fuse.dumpable"), QStringLiteral("squashfs"), // snap loops
    };
    return types;
}

const QSet<QString> &ramDiskFilesystemTypes()
{
    static const QSet<QString> types = {
        QStringLiteral("tmpfs"),
    };
    return types;
}

const QSet<QString> &networkFilesystemTypes()
{
    static const QSet<QString> types = {
        QStringLiteral("nfs"),        QStringLiteral("nfs4"),
        QStringLiteral("cifs"),       QStringLiteral("smb3"),
        QStringLiteral("smbfs"),      QStringLiteral("fuse.sshfs"),
        QStringLiteral("fuse.rclone"), QStringLiteral("fuse.davfs2"),
        QStringLiteral("fuse.smbnetfs"), QStringLiteral("afs"),
        QStringLiteral("ceph"),       QStringLiteral("glusterfs"),
        QStringLiteral("9p"),         QStringLiteral("virtiofs"),
        QStringLiteral("fuse.gvfs"),  QStringLiteral("fuse.gvfs-fuse-daemon"),
    };
    return types;
}

const QSet<QString> &opticalFilesystemTypes()
{
    static const QSet<QString> types = {
        QStringLiteral("iso9660"), QStringLiteral("udf"),
    };
    return types;
}

const QSet<QString> &realBlockFilesystemTypes()
{
    static const QSet<QString> types = {
        QStringLiteral("ext2"),   QStringLiteral("ext3"),
        QStringLiteral("ext4"),   QStringLiteral("btrfs"),
        QStringLiteral("xfs"),    QStringLiteral("f2fs"),
        QStringLiteral("vfat"),   QStringLiteral("msdos"),
        QStringLiteral("exfat"),  QStringLiteral("ntfs"),
        QStringLiteral("ntfs3"),  QStringLiteral("zfs"),
        QStringLiteral("jfs"),    QStringLiteral("reiserfs"),
        QStringLiteral("hfsplus"), QStringLiteral("bcachefs"),
        QStringLiteral("nilfs2"), QStringLiteral("ocfs2"),
        QStringLiteral("gfs2"),   QStringLiteral("erofs"),
    };
    return types;
}

// Where a distribution's removable media appears. The reference's
// `DriveType.Removable` comes from Win32; on Linux the mount layout is the
// only signal available without udisks2 (Module 6), so it is a *heuristic* and
// is recorded as such. `/mnt` is deliberately **not** in this list: it is the
// conventional manual mount point for extra fixed disks on Arch, so treating
// it as removable would label internal drives as ejectable. Volumes there
// classify as Fixed, their closest reference analogue.
const QStringList &removableMountPrefixes()
{
    static const QStringList prefixes = {
        // udisks2/GVfs automount root on Arch and most modern desktops.
        QStringLiteral("/run/media"),
        // Debian/Ubuntu-style automount root.
        QStringLiteral("/media"),
        // systemd-created removable mount root used by some automounters.
        QStringLiteral("/run/mount"),
    };
    return prefixes;
}

// System paths that are never a user-facing drive, even when the filesystem
// type looks real (a bind mount of a real filesystem into /run or /etc).
const QStringList &pseudoMountPrefixes()
{
    static const QStringList prefixes = {
        QStringLiteral("/proc"),
        QStringLiteral("/sys"),
        QStringLiteral("/dev"),
        QStringLiteral("/run"),     // also guards /run/media removal below
        QStringLiteral("/var/lib/docker"),
        QStringLiteral("/var/lib/containers"),
        QStringLiteral("/var/lib/snapd"),
        QStringLiteral("/var/snap"),
        QStringLiteral("/snap"),
        QStringLiteral("/boot/efi"),
        QStringLiteral("/etc/hosts"),
        QStringLiteral("/etc/hostname"),
        QStringLiteral("/etc/resolv.conf"),
        QStringLiteral("/etc/ssl"),
        QStringLiteral("/etc/localtime"),
        QStringLiteral("/etc/timezone"),
    };
    return prefixes;
}

// RAM storage that is genuinely user-facing. /dev/shm is POSIX shared memory
// mounted as a world-writable tmpfs and is the only /dev mount a file manager
// should offer; /run and its children are system plumbing.
bool isUserFacingRamDisk(const QString &mountPoint)
{
    return mountPoint == QStringLiteral("/dev/shm");
}

bool hasPrefixOnBoundary(const QString &path, const QString &prefix)
{
    if (path == prefix)
        return true;
    return path.startsWith(prefix + QLatin1Char('/'));
}

bool anyPrefix(const QString &path, const QStringList &prefixes)
{
    for (const QString &prefix : prefixes) {
        if (hasPrefixOnBoundary(path, prefix))
            return true;
    }
    return false;
}

bool isRemovableLocation(const QString &mountPoint)
{
    // /run/media and friends are removable *unless* the guarded system prefix
    // /run would otherwise hide them; the order in isPseudoMountPoint() below
    // checks this list first.
    for (const QString &prefix : removableMountPrefixes()) {
        if (hasPrefixOnBoundary(mountPoint, prefix))
            return true;
    }
    return false;
}

bool hasOption(const QStringList &options, const QString &name)
{
    for (const QString &option : options) {
        if (option == name)
            return true;
        // An option can carry a value ("rw,subvol=@" is split on ',' already,
        // but a bare "size=1g" style never matters here).
        if (option.startsWith(name + QLatin1Char('=')))
            return true;
    }
    return false;
}

QString optionValue(const QStringList &options, const QString &name)
{
    const QString prefix = name + QLatin1Char('=');
    for (const QString &option : options) {
        if (option.startsWith(prefix))
            return option.mid(prefix.size());
    }
    return QString();
}

// Finds the optional-fields separator: the first field that is exactly "-".
// Field values cannot be "-" on their own after unescaping? They can, in
// theory (a root of "-"), but mountinfo never writes a bare "-" as a root;
// the kernel escapes spaces, not hyphens, and a volume root of "-" is
// vanishingly rare. If it happens, the line is rejected by the field-count
// check that follows (the super-block section would be too short), which is
// safer than mis-splitting the line silently.
int separatorIndex(const QStringList &fields)
{
    for (int i = 6; i < fields.size(); ++i) {
        if (fields[i] == QStringLiteral("-"))
            return i;
    }
    return -1;
}

QString canonicalDeviceIdentity(const MountInfo &mount)
{
    // Two views of the same bytes share (major:minor, root-within-fs). A bind
    // mount of "/" keeps root "/" and is therefore collapsed with its source;
    // a btrfs subvolume has a different root ("/@" vs "/home") and stays a
    // separate row, which matches how the reference shows multiple drive
    // letters for one physical disk. A network mount's identity is its
    // source + root because its major:minor is synthetic (0:nn).
    if (mount.category == MountCategory::Network) {
        return mount.filesystemType + QLatin1Char('|') + mount.mountSource
               + QLatin1Char('|') + mount.root;
    }
    // (device, root-within-filesystem) is the identity of the *bytes* being
    // shown:
    //   - A duplicate bind mount (`mount --bind / /mnt/root-copy`) repeats both
    //     the device and the root, so the two rows collapse into one volume —
    //     the same disk shown twice, never two drives.
    //   - A btrfs subvolume has the same device and a different root, so it is
    //     kept as its own row (matching the reference, where one physical disk
    //     still appears once per mounted volume).
    //   - A subtree bind (`mount --bind /srv /mnt/x`) has a different root and
    //     is likewise kept: it is a different path, not a second disk.
    return mount.majorMinor + QLatin1Char('|') + mount.root;
}

MountError mountErrorFromErrno(int error)
{
    MountError result;
    result.errnoValue = error;
    result.message = QString::fromLocal8Bit(std::strerror(error));
    switch (error) {
    case 0: result.kind = MountError::Kind::None; break;
    case ENOENT: result.kind = MountError::Kind::NotFound; break;
    case EACCES: result.kind = MountError::Kind::PermissionDenied; break;
    default: result.kind = MountError::Kind::Io; break;
    }
    return result;
}

} // namespace

// ---------------------------------------------------------------------------
// Field decoding
// ---------------------------------------------------------------------------

QString unescapeMountInfoField(const QString &field)
{
    // mountinfo escapes space, tab, newline, and backslash as \040, \011,
    // \012, \134. Every other valid byte octal sequence (<= \377) is decoded as
    // a raw byte before UTF-8 decoding so multi-byte sequences such as
    // \303\244 ("ä") round-trip cleanly rather than splitting into two Latin-1
    // codepoints. A backslash followed by something that is not three octal
    // digits or a value above 255 (e.g. \777) is kept literally, including a
    // trailing lone backslash.
    const QByteArray utf8 = field.toUtf8();
    QByteArray decoded;
    decoded.reserve(utf8.size());
    int i = 0;
    while (i < utf8.size()) {
        const char ch = utf8.at(i);
        // A sequence is exactly "\" + three octal digits whose value <= 255.
        // A shorter tail, a non-octal digit, or a value above 255 is kept literally.
        if (ch == '\\' && i + 3 < utf8.size()
            && utf8.at(i + 1) >= '0' && utf8.at(i + 1) <= '7'
            && utf8.at(i + 2) >= '0' && utf8.at(i + 2) <= '7'
            && utf8.at(i + 3) >= '0' && utf8.at(i + 3) <= '7') {
            const int value = (utf8.at(i + 1) - '0') * 64
                              + (utf8.at(i + 2) - '0') * 8
                              + (utf8.at(i + 3) - '0');
            if (value <= 255) {
                decoded.append(static_cast<char>(static_cast<unsigned char>(value)));
                i += 4;
                continue;
            }
        }
        decoded.append(ch);
        ++i;
    }
    return QString::fromUtf8(decoded);
}

// ---------------------------------------------------------------------------
// Parsing
// ---------------------------------------------------------------------------

bool parseMountInfoLine(const QString &line, MountInfo *out, int lineNumber)
{
    if (!out)
        return false;
    *out = MountInfo();
    out->lineNumber = lineNumber;

    const QString trimmed = line.trimmed();
    if (trimmed.isEmpty())
        return false;

    // Fields are space-separated; spaces inside paths are escaped as \040, so a
    // plain split is correct *before* unescaping. Skipping empty pieces keeps
    // a line with a doubled separator (which the kernel never writes) from
    // shifting every later field.
    QStringList fields;
    for (const QString &piece : trimmed.split(QLatin1Char(' '))) {
        if (!piece.isEmpty())
            fields.append(piece);
    }
    if (fields.size() < 6)
        return false;

    bool mountIdOk = false;
    bool parentIdOk = false;
    out->mountId = fields[0].toInt(&mountIdOk);
    out->parentId = fields[1].toInt(&parentIdOk);
    if (!mountIdOk || !parentIdOk)
        return false;

    out->majorMinor = fields[2];
    out->root = unescapeMountInfoField(fields[3]);
    out->mountPoint = unescapeMountInfoField(fields[4]);
    out->mountOptions = unescapeMountInfoField(fields[5]).split(QLatin1Char(','),
                                                               Qt::SkipEmptyParts);
    if (out->mountPoint.isEmpty() || out->majorMinor.isEmpty())
        return false;
    // A mount point must be absolute. A relative one means the line is not from
    // mountinfo (or is damaged); refusing it here keeps every later path
    // operation sound. The path is also lexically normalized so the key used
    // for filtering, deduplication, and lookups is the same string a caller
    // passes back.
    if (!out->mountPoint.startsWith(QLatin1Char('/')))
        return false;
    out->mountPoint = normalizePath(out->mountPoint);

    const int separator = separatorIndex(fields);
    if (separator < 0)
        return false;

    // Optional fields sit between field 6 (index 6) and the separator.
    for (int i = 6; i < separator; ++i) {
        const QString field = unescapeMountInfoField(fields[i]);
        const int colon = field.indexOf(QLatin1Char(':'));
        if (colon > 0)
            out->optionalFields.insert(field.left(colon), field.mid(colon + 1));
        else if (!field.isEmpty())
            out->optionalFields.insert(field, QString());
    }

    // After " - ": filesystem type, mount source, super options.
    if (separator + 2 >= fields.size())
        return false;
    out->filesystemType = unescapeMountInfoField(fields[separator + 1]);
    out->mountSource = unescapeMountInfoField(fields[separator + 2]);
    if (out->filesystemType.isEmpty())
        return false;
    if (separator + 3 < fields.size()) {
        out->superOptions = unescapeMountInfoField(fields[separator + 3])
                                .split(QLatin1Char(','), Qt::SkipEmptyParts);
    }

    classifyMount(out);
    return true;
}

MountListing parseMountInfo(const QString &document)
{
    MountListing listing;
    const QStringList lines = document.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        const QString &line = lines[i];
        if (line.trimmed().isEmpty())
            continue;
        ++listing.parsedLineCount;
        MountInfo mount;
        if (!parseMountInfoLine(line, &mount, i + 1)) {
            ++listing.malformedLineCount;
            continue;
        }
        listing.mounts.append(mount);
    }
    return listing;
}

// ---------------------------------------------------------------------------
// Classification
// ---------------------------------------------------------------------------

void classifyMount(MountInfo *mount)
{
    if (!mount)
        return;

    const QString type = mount->filesystemType;
    mount->readOnly = hasOption(mount->mountOptions, QStringLiteral("ro"))
                      || hasOption(mount->superOptions, QStringLiteral("ro"));

    if (pseudoFilesystemTypes().contains(type)) {
        mount->driveKind = DriveKind::Virtual;
        mount->category = MountCategory::Virtual;
    } else if (networkFilesystemTypes().contains(type)) {
        mount->driveKind = DriveKind::Network;
        mount->category = MountCategory::Network;
    } else if (opticalFilesystemTypes().contains(type)) {
        mount->driveKind = DriveKind::CdRom;
        mount->category = MountCategory::BlockStorage;
    } else if (ramDiskFilesystemTypes().contains(type)) {
        mount->driveKind = DriveKind::RamDisk;
        mount->category = MountCategory::Memory;
    } else if (realBlockFilesystemTypes().contains(type)) {
        // A real filesystem mounted somewhere that is never a drive (/proc,
        // /sys, /run, /etc/hosts, ...) is system plumbing: a bind mount of a
        // real ext4 into /etc/ssl is not a volume, and it must not be listed
        // as one.
        if (isPseudoMountPoint(mount->mountPoint)) {
            mount->driveKind = DriveKind::Virtual;
            mount->category = MountCategory::Virtual;
        } else {
            mount->category = MountCategory::BlockStorage;
            mount->driveKind = isRemovableLocation(mount->mountPoint) ? DriveKind::Removable
                                                                      : DriveKind::Fixed;
        }
    } else if (type.startsWith(QStringLiteral("fuse."))) {
        // An unknown FUSE filesystem: a real mounted volume of some kind, and
        // neither network nor pseudo for sure. The reference shows every drive
        // it discovers; hiding an unknown FUSE mount would look like data loss.
        mount->driveKind = DriveKind::Removable;
        mount->category = MountCategory::BlockStorage;
    } else if (type == QStringLiteral("overlay")) {
        // Container root plumbing: virtual unless it is mounted at a real,
        // user-facing path (an overlayfs / for a container is its root disk).
        if (mount->mountPoint == QStringLiteral("/")) {
            mount->driveKind = DriveKind::Fixed;
            mount->category = MountCategory::BlockStorage;
        } else {
            mount->driveKind = DriveKind::Virtual;
            mount->category = MountCategory::Virtual;
        }
    } else {
        mount->driveKind = DriveKind::Unknown;
        mount->category = isRemovableLocation(mount->mountPoint) ? MountCategory::BlockStorage
                                                                 : MountCategory::Virtual;
        if (mount->category == MountCategory::BlockStorage)
            mount->driveKind = DriveKind::Removable;
    }

    mount->isSubvolume = !optionValue(mount->superOptions, QStringLiteral("subvol")).isEmpty()
                         || !optionValue(mount->superOptions, QStringLiteral("subvolid")).isEmpty();
    // A bind mount shares the source filesystem's device and reports the bind
    // source path as its root. btrfs subvolumes also report a non-"/" root, so
    // they are distinguished (and kept as separate rows) by isSubvolume.
    mount->isBindMount = mount->root != QStringLiteral("/") && !mount->isSubvolume
                         && mount->filesystemType != QStringLiteral("overlay");

    // Volume label: the reference reads the Win32 volume label. On Linux the
    // authoritative label lives in the superblock (needs to open the device,
    // which can block on a spun-down or network-backed disk) or in udev's
    // /dev/disk/by-label symlink. Only the *source string* is inspected here —
    // no device is opened, no symlink is resolved — so a stale by-label path
    // cannot make discovery block or fail. When there is no by-label source the
    // presentation falls back to the mount point's basename (displayName()).
    static const QString byLabelPrefix = QStringLiteral("/dev/disk/by-label/");
    if (mount->mountSource.startsWith(byLabelPrefix))
        mount->volumeLabel = unescapeMountInfoField(mount->mountSource.mid(byLabelPrefix.size()));

    mount->deviceIdentity = canonicalDeviceIdentity(*mount);
}

QString MountInfo::displayName() const
{
    if (!volumeLabel.isEmpty())
        return volumeLabel;
    if (mountPoint == QStringLiteral("/"))
        return QStringLiteral("/");
    const QString base = baseName(mountPoint);
    return base.isEmpty() ? mountPoint : base;
}

// ---------------------------------------------------------------------------
// Filter tables
// ---------------------------------------------------------------------------

bool isPseudoFilesystemType(const QString &filesystemType)
{
    return pseudoFilesystemTypes().contains(filesystemType);
}

bool isPseudoMountPoint(const QString &mountPoint)
{
    const QString path = normalizePath(mountPoint);

    // Removable-media locations win over the broad system prefixes: /run/media
    // lives under /run but is exactly the place a USB stick appears.
    if (isRemovableLocation(path))
        return false;

    if (path == QStringLiteral("/"))
        return false;
    if (anyPrefix(path, pseudoMountPrefixes()))
        return true;
    // A snap squashfs loop is mounted under /snap or /var/lib/snapd, both
    // covered above; a squashfs anywhere else is still not a drive.
    if (path.startsWith(QStringLiteral("/snap")))
        return true;
    return false;
}

// ---------------------------------------------------------------------------
// Filtering + statvfs
// ---------------------------------------------------------------------------

MountCapacity queryMountCapacity(const QString &mountPoint)
{
    MountCapacity capacity;
    if (mountPoint.isEmpty()) {
        capacity.error = MountCapacity::ErrorKind::NotFound;
        capacity.errnoValue = ENOENT;
        capacity.message = QStringLiteral("empty mount point");
        return capacity;
    }

    struct statvfs info;
    std::memset(&info, 0, sizeof(info));
    // statvfs() does not follow a path into a different mount for the *mount
    // boundary* check callers do; it reports the filesystem the path is on, so
    // a path that is not a mount point still answers for its mount. Callers
    // pass mount points, and a raced unmount answers ENOENT/ESTALE below.
    if (::statvfs(QFile::encodeName(mountPoint).constData(), &info) != 0) {
        const int error = errno;
        capacity.errnoValue = error;
        capacity.message = QString::fromLocal8Bit(std::strerror(error));
        switch (error) {
        case ENOENT: capacity.error = MountCapacity::ErrorKind::NotFound; break;
        case EACCES: capacity.error = MountCapacity::ErrorKind::PermissionDenied; break;
        case ESTALE: capacity.error = MountCapacity::ErrorKind::Stale; break;
        default: capacity.error = MountCapacity::ErrorKind::Io; break;
        }
        return capacity;
    }

    const quint64 fragment = info.f_frsize != 0 ? info.f_frsize : info.f_bsize;
    capacity.blockSize = fragment;
    capacity.totalBytes = static_cast<quint64>(info.f_blocks) * fragment;
    capacity.freeBytes = static_cast<quint64>(info.f_bfree) * fragment;
    capacity.availableBytes = static_cast<quint64>(info.f_bavail) * fragment;
    capacity.totalFiles = static_cast<quint64>(info.f_files);
    capacity.freeFiles = static_cast<quint64>(info.f_ffree);
    capacity.readOnly = (info.f_flag & ST_RDONLY) != 0;
#ifdef ST_NOSUID
    capacity.noSuid = (info.f_flag & ST_NOSUID) != 0;
#endif
#ifdef ST_NOEXEC
    capacity.noExec = (info.f_flag & ST_NOEXEC) != 0;
#endif
#ifdef ST_NODEV
    capacity.noDev = (info.f_flag & ST_NODEV) != 0;
#endif

    if (capacity.availableBytes > capacity.totalBytes)
        capacity.error = MountCapacity::ErrorKind::OverUnavailable;
    return capacity;
}

MountListing filterMounts(const QVector<MountInfo> &parsed,
                          const MountDiscoveryOptions &options)
{
    MountListing listing;
    QSet<QString> seenIdentities;
    QVector<MountInfo> candidates;
    candidates.reserve(parsed.size());

    for (const MountInfo &mount : parsed) {
        if (mount.mountPoint.isEmpty())
            continue;

        if (mount.category == MountCategory::Virtual && !options.includePseudoFilesystems)
            continue;
        if (mount.category == MountCategory::Memory
            && !options.includePseudoFilesystems) {
            if (!options.includeRamDisks)
                continue;
            if (!isUserFacingRamDisk(mount.mountPoint))
                continue;
        }
        if (mount.category == MountCategory::Network && !options.includeNetwork)
            continue;
        // The system-path filter applies to storage categories only. Memory
        // mounts have their own rule (only /dev/shm is user-facing), and a
        // pseudo filesystem is already handled above.
        if (!options.includePseudoFilesystems
            && mount.category != MountCategory::Memory
            && isPseudoMountPoint(mount.mountPoint)) {
            continue;
        }
        if (mount.filesystemType == QStringLiteral("squashfs")
            && !options.includePseudoFilesystems) {
            // Snap/loop packages: mounted, read-only, and never a drive the
            // sidebar should offer.
            continue;
        }

        if (options.deduplicateBindMounts) {
            if (seenIdentities.contains(mount.deviceIdentity))
                continue;
            seenIdentities.insert(mount.deviceIdentity);
        }

        candidates.append(mount);
    }

    listing.mounts.reserve(candidates.size());
    for (MountInfo &mount : candidates) {
        if (options.queryCapacity) {
            mount.capacity = queryMountCapacity(mount.mountPoint);
            if (options.hideUnreadableCapacity && !mount.capacity.ok())
                continue;
        } else {
            // Say so explicitly: no capacity was asked for, so zero bytes is
            // not a claim about the volume.
            mount.capacity = MountCapacity();
            mount.capacity.error = MountCapacity::ErrorKind::NotQueried;
        }
        listing.mounts.append(mount);
    }
    return listing;
}

MountListing discoverMountsFromDocument(const QString &document,
                                        const MountDiscoveryOptions &options)
{
    const MountListing listing = parseMountInfo(document);
    MountListing filtered = filterMounts(listing.mounts, options);
    filtered.parsedLineCount = listing.parsedLineCount;
    filtered.malformedLineCount = listing.malformedLineCount;
    return filtered;
}

MountListing discoverMounts(const MountDiscoveryOptions &options)
{
    MountListing listing;
    // Read with open(2)/read(2) rather than QFile so the failure carries a real
    // errno instead of QFile's abstract FileError. The file is small (a few
    // hundred lines) and read once per scan.
    const QByteArray path = QByteArrayLiteral("/proc/self/mountinfo");
    const int fd = ::open(path.constData(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) {
        listing.cause = mountErrorFromErrno(errno);
        listing.cause.message = QStringLiteral("cannot open /proc/self/mountinfo: %1")
                                    .arg(listing.cause.message);
        return listing;
    }
    QByteArray document;
    char buffer[16 * 1024];
    for (;;) {
        const ssize_t count = ::read(fd, buffer, sizeof(buffer));
        if (count < 0) {
            if (errno == EINTR)
                continue;
            listing.cause = mountErrorFromErrno(errno);
            listing.cause.message = QStringLiteral("cannot read /proc/self/mountinfo: %1")
                                        .arg(listing.cause.message);
            ::close(fd);
            return listing;
        }
        if (count == 0)
            break;
        document.append(buffer, static_cast<int>(count));
    }
    ::close(fd);
    return discoverMountsFromDocument(QString::fromLocal8Bit(document), options);
}

} // namespace files::fs
