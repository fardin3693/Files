// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 6, slice 2 — headless freedesktop Trash capability detection.
//
// What this module is: a detection and reporting boundary for the
// freedesktop Trash specification (trashspec-1.0). It answers, without
// writing anything:
//
//   1. Is a usable Trash configured for a caller-supplied data root
//      ($XDG_DATA_HOME equivalent)? detectTrashCapabilities() checks the
//      Trash directory layout (files/ + info/), permissions, and the
//      .trashinfo companion-file contract, following the spec's own
//      ordering: $XDG_DATA_HOME/Trash first, then per-mount
//      .Trash-$uid / .Trash/$uid roots.
//   2. Would a given .trashinfo file parse? parseTrashInfoContent() and
//      readTrashInfoFile() validate the [Trash Info] / Path= /
//      DeletionDate= contract. Tests write fixtures; this module only
//      reads them back.
//
// What this module is not: there is no moving, deleting, purging, or
// restoring, no UI, no portal calls, no shell wiring, and no writes of any
// kind. It never creates directories or files, never calls trashItems(),
// and never touches a real Trash. `encodeTrashInfoPath()` exists only so
// tests (and future callers that must format a Path= value for display)
// can produce spec-conformant fixtures; the module itself never writes a
// .trashinfo file.
//
// Relationship to the existing trashItems() pre-validation (described,
// not duplicated or altered): files::fs::trashItems() in
// linux/src/fs/file_operations.cpp pre-validates a writable-or-creatable
// freedesktop Trash location (including the $topdir/.Trash sticky-bit /
// ownership rule and an st_dev cross-device check) before calling
// QFile::moveToTrash, guarding against Qt's empty-QDir("") current-
// working-directory pitfall. That check answers "could a move be
// attempted now, creating directories if needed?" This module answers
// the narrower detection question "is a usable Trash already configured,
// without creating anything?" A directory that trashItems() would treat
// as creatable is therefore reported here as Missing (with a diagnostic
// noting the parent is writable), never as Available. Nothing here
// changes trashItems() behavior.
//
// Trust boundary (all inputs are untrusted):
//
//   - Every path is caller-injected and must be absolute and lexically
//     normalized; relative, empty, or NUL-containing paths are
//     InvalidInput. No $HOME, XDG_* variable, QStandardPaths location,
//     or host Trash is ever consulted.
//   - Trash directories are checked with lstat(2) and never followed: a
//     symlink at Trash, Trash/files, Trash/info, $topdir/.Trash, or a
//     .trashinfo file is rejected (Symlink / NotRegular), never
//     traversed. Ownership is checked against the caller-supplied uid;
//     writability is checked with access(W_OK|X_OK) for this process.
//   - .trashinfo files are size-capped, opened O_RDONLY|O_NOFOLLOW|
//     O_CLOEXEC|O_NONBLOCK, and re-checked with fstat after open, so a
//     FIFO or swapped file cannot hang or escape the check. Path= is
//     URL-decoded and must be an absolute, non-root path; DeletionDate=
//     must be a valid YYYY-MM-DDTHH:MM:SS local calendar time. Content
//     is never executed.
//   - Mount points are untrusted strings: they must be absolute
//     directories; a missing, non-directory, or symlinked mount point
//     yields a per-mount InvalidInput/Missing diagnostic, never a crash.
//
// No ambient state is consulted: no environment variables, no home
// directory, no PATH, no host desktop configuration. Callers inject the
// data root, the mount points, and the uid explicitly. That is the same
// boundary style used by SettingsRoots and by mime_open_with.

#pragma once

#include <QDateTime>
#include <QString>
#include <QStringList>
#include <QVector>

#include <QtGlobal>

namespace files::integrations {

inline constexpr qint64 kMaxTrashInfoBytes = 64 * 1024;        // one .trashinfo file
inline constexpr int kMaxTrashInfoLines = 64;                  // lines per .trashinfo file
inline constexpr int kMaxTrashInfoPathBytes = 4096;            // decoded Path= length
inline constexpr int kMaxTrashInfoEncodedBytes = 3 * 4096;     // encoded Path= length (%XX worst case)

// ---------------------------------------------------------------------------
// Trash directory layout checks (read-only, no creation)
// ---------------------------------------------------------------------------

enum class TrashAvailability {
    Available,          // Trash + files/ + info/ exist, are directories, owned, writable
    Missing,            // Trash root or files/ or info/ absent (never created here)
    NotDirectory,       // exists but is not a directory
    Symlink,            // exists as a symlink (rejected, never followed)
    OwnershipMismatch,  // directory owned by a different uid than supplied
    Unwritable,         // exists but access(W_OK|X_OK) fails for this process
    ReadOnlyFilesystem, // statvfs reports ST_RDONLY
    VolumeFull,         // statvfs reports zero available bytes
    InvalidInput,       // injected path empty, relative, or otherwise malformed
    IoError             // lstat/statvfs failed with an errno other than ENOENT
};

struct TrashLayoutCheck {
    QString path;  // absolute path that was checked
    TrashAvailability availability = TrashAvailability::IoError;
    bool exists = false;
    bool isDirectory = false;
    bool isSymlink = false;
    quint32 ownerUid = 0;
    bool hasOwner = false;
    bool writable = false;  // access(W_OK|X_OK) for this process
    int errnoValue = 0;
    QString diagnostic;

    bool available() const { return availability == TrashAvailability::Available; }
};

struct TrashDirectoryReport {
    QString trashDir;  // e.g. <dataRoot>/Trash or <topdir>/.Trash-<uid>
    QString filesDir;  // <trashDir>/files
    QString infoDir;   // <trashDir>/info
    TrashAvailability availability = TrashAvailability::IoError;
    TrashLayoutCheck trashRootCheck;
    TrashLayoutCheck filesCheck;
    TrashLayoutCheck infoCheck;
    quint64 deviceId = 0;  // st_dev of the Trash (or nearest existing ancestor)
    bool hasDeviceId = false;
    quint64 availableBytes = 0;
    quint64 totalBytes = 0;
    bool hasCapacity = false;
    bool readOnly = false;
    QStringList diagnostics;

    bool isAvailable() const { return availability == TrashAvailability::Available; }
};

// Checks one Trash directory layout without creating anything. `trashDir`
// must be absolute and normalized; `uid` is the owner that Trash, files/,
// and info/ must be owned by (tests pass ::getuid(); a deliberately wrong
// uid simulates another user's Trash without needing chown). Writability
// is always answered by access(2) for this process.
TrashDirectoryReport checkTrashDirectory(const QString &trashDir, quint32 uid);

// ---------------------------------------------------------------------------
// Per-mount candidates (spec ordering: home first, then per-mount)
// ---------------------------------------------------------------------------

struct TrashMountCandidate {
    enum class Kind {
        PerUserTopdir,  // <topdir>/.Trash-<uid>
        PerUserSubdir   // <topdir>/.Trash/<uid> (only when .Trash is sticky + owned)
    };

    QString mountPoint;  // injected topdir, normalized
    QString trashDir;    // resolved per spec; empty when the mount point is invalid
    Kind kind = Kind::PerUserTopdir;
    TrashDirectoryReport report;

    // The $topdir/.Trash parent directory itself.
    QString dotTrashPath;
    bool dotTrashExists = false;
    bool dotTrashIsDirectory = false;
    bool dotTrashIsSymlink = false;
    bool dotTrashSticky = false;
    bool dotTrashOwnedByUser = false;
    bool dotTrashUsable = false;  // exists + directory + sticky + owned by uid

    quint64 mountDeviceId = 0;
    bool hasMountDeviceId = false;
    bool sameDeviceAsHomeTrash = false;
    // True when files on this mount would use this Trash rather than the
    // home Trash (different device, or the home Trash is unavailable).
    bool isFallbackCandidate = false;
    QStringList diagnostics;
};

struct TrashDetectionInputs {
    QString dataRoot;       // injected $XDG_DATA_HOME equivalent (absolute)
    QStringList mountPoints; // injected topdirs (absolute), in caller order
    quint32 uid = 0;        // owner that Trash directories must belong to
    bool hasUid = false;    // must be true; without it every check fails closed
};

struct TrashCapabilityReport {
    TrashDirectoryReport homeTrash;
    QVector<TrashMountCandidate> mounts;
    QStringList diagnostics;

    bool anyAvailable() const;

    // Spec-order selection for a file on `sourceDevice` (st_dev of the
    // file's parent directory): the home Trash wins when it is available
    // and on the same device; otherwise the first available per-mount
    // candidate on the same device wins. Returns -1 for the home Trash,
    // >= 0 for mounts[i], or -2 when no Trash is usable for that device
    // (including cross-device cases, which would be EXDEV). Never
    // performs a move; this is candidacy reporting only.
    int selectTrashForDevice(quint64 sourceDevice, bool hasSourceDevice) const;
};

// Detects Trash capabilities for the injected roots. Never creates,
// moves, deletes, or restores anything; never consults the environment.
TrashCapabilityReport detectTrashCapabilities(const TrashDetectionInputs &inputs);

// ---------------------------------------------------------------------------
// .trashinfo companion-file contract (read-only validation)
// ---------------------------------------------------------------------------

enum class TrashInfoKind {
    Valid,       // [Trash Info] + absolute Path= + valid DeletionDate=
    Malformed,   // parsed but violates the contract (see diagnostic)
    MissingFile, // readTrashInfoFile: ENOENT
    NotRegular,  // readTrashInfoFile: not a regular file (dir, symlink, FIFO, ...)
    TooLarge,    // readTrashInfoFile / parse: exceeds kMaxTrashInfoBytes
    IoError,     // readTrashInfoFile: open/read failed
    InvalidPath  // readTrashInfoFile: injected path empty or relative
};

struct TrashInfoRecord {
    QString originalPath;  // decoded absolute Path= (never "/" alone)
    QString encodedPath;   // raw Path= value as stored
    QDateTime deletionDate; // local time from DeletionDate=
    QString infoFilePath;  // file the record was read from (readTrashInfoFile only)
};

struct TrashInfoParseResult {
    TrashInfoKind kind = TrashInfoKind::Malformed;
    TrashInfoRecord record;  // valid only when kind == Valid
    QString diagnostic;
    QStringList diagnostics;  // per-line notes (duplicates, unknown keys)

    bool isValid() const { return kind == TrashInfoKind::Valid; }
};

// Parses one .trashinfo document. Bounded subset of trashspec-1.0:
// UTF-8, one [Trash Info] header, Path= (URL-encoded absolute path) and
// DeletionDate= (YYYY-MM-DDTHH:MM:SS local time), first-wins duplicates,
// unknown keys ignored with diagnostics. Any other violation is Malformed.
TrashInfoParseResult parseTrashInfoContent(const QByteArray &content);

// Reads and parses one .trashinfo file. The path must be absolute; the
// file is opened without following symlinks and size-capped. The caller
// must only pass paths inside an injected info/ directory. Never writes.
TrashInfoParseResult readTrashInfoFile(const QString &infoFilePath);

// URL-encodes an absolute path for a Path= value (test/fixture helper;
// the module never writes files). Returns empty for non-absolute input.
QString encodeTrashInfoPath(const QString &absolutePath);

// URL-decodes a Path= value. Returns the decoded absolute path, or empty
// with `diagnostic` set when the value is malformed or not absolute.
QString decodeTrashInfoPath(const QString &encoded, QString *diagnostic = nullptr);

} // namespace files::integrations
