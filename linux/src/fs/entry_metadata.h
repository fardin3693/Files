// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 1 — entry metadata from lstat()/stat().
//
// Reference basis: src/Files.App/Utils/Storage/Enumerators/Win32StorageEnumerator.cs
// builds a ListedItem per WIN32_FIND_DATA record with these fields:
//
//   reference field          | Linux value here
//   ------------------------ | ------------------------------------------------
//   ItemNameRaw              | fileName() — the raw directory entry name
//   ItemPath                 | absolute, lexically normalized path
//   PrimaryItemAttribute     | File / Folder / Link (see EntryType)
//   FileSizeBytes            | fileSizeBytes(), the lstat() size in bytes; 0
//                            | for directories, as the reference sets
//                            | FileSizeBytes = 0 for folders. For a symlink this
//                            | is the link's own size (the length of its target
//                            | string), exactly what lstat() reports.
//   ItemDateModifiedReal     | lastModified() (mtime, UTC-preserving QDateTime)
//   IsHiddenItem             | isHidden() — dotfile
//   opacity/dimmed hidden    | isHidden() is reported; dimming is presentation
//
// Windows concepts with no Linux equivalent, recorded so they are not silently
// assumed: the Hidden attribute is a separate bit (Linux has the dotfile
// convention and no attribute), the System attribute does not exist, reparse
// points/IO_REPARSE_TAG_SYMLINK map to POSIX symlinks, alternate data streams
// do not exist, and .lnk/.url launchers are ordinary files. Consequently the
// three reference visibility settings are not reproduced here:
//
//   ShowHiddenItems (Windows Hidden bit) + ShowProtectedSystemFiles (System
//   bit) collapse into one Linux notion — the dotfile — and ShowDotFiles
//   (default true in src/Files.App/Services/Settings/FoldersSettingsService.cs)
//   is the only one that means anything on Linux. This layer has no settings
//   at all: it reports isHidden() per entry, and filtering is presentation.
//
// Design decision D-1 (this slice): metadata comes from Qt's QFileInfo/QDir
// rather than std::filesystem. Rationale: the prototype, QFileSystemModel, and
// every later layer already use Qt Core types (QString, QDateTime), so there
// is one path/string model and no UTF-8/locale conversion at the boundary;
// QFileInfo exposes the lstat() vs stat() distinction we need
// (isSymLink() + symLinkTarget(), and FileInfo::isDir() follows the link);
// and Qt is a hard dependency already. std::filesystem would add a second path
// type and, with libstdc++, still calls the same syscalls. Errors are taken
// from the syscall outcome (exists()/permissions), not from QFileInfo's
// convenience flags, which are documented in this file where they differ.
//
// Broken symlinks: this layer **exposes** them. Reference behavior is split —
// the Windows enumerator lists a broken .lnk as a ShortcutItem (it never
// stats the target), and Qt's QFileSystemModel hides a broken POSIX symlink
// because QDir reports it as QDir::System and the model's default filter
// excludes System entries (verified in the sort-parity slice). Hiding a file
// that exists in the directory is indistinguishable from data loss in a file
// manager, so the foundation lists the link with EntryType::Symlink and
// brokenLink() == true. UI impact: when the presentation layer is wired to this
// layer (a later slice), broken links appear (dimmed/iconed as the reference
// dims hidden items) instead of vanishing; that wiring is not done in this
// slice and is recorded as a known presentation difference in the slice doc.

#pragma once

#include "path_semantics.h"

#include <QDateTime>
#include <QString>

#include <optional>

namespace files::fs {

// The reference's StorageItemTypes plus a separate symlink flag. Values are
// stored as the enum below so a symlink keeps both its identity (Symlink) and
// its grouping type (linkType), which is what item_classification.h consumes.
enum class EntryType {
    File,     // S_ISREG, or a device/socket/FIFO (metadata only; never followed)
    Directory // S_ISDIR
};

enum class LinkState {
    NotALink,   // lstat() succeeded and the entry is not a symlink
    Resolved,   // a symlink whose target was stat()ed successfully
    Broken,     // a symlink whose target is missing or unreadable
    TargetLoop  // a symlink whose resolution failed with ELOOP / ENAMETOOLONG
};

// Which syscall produced this entry's metadata, so callers can tell a real
// "absent" from an "unreadable" without guessing.
enum class MetadataSource {
    Lstat, // lstat() succeeded: every field below is populated
    None   // lstat() failed: the entry carries an EntryError and nothing else
};

// Per-entry error state. Empty when the entry was read successfully.
struct EntryError {
    enum class Kind {
        None,
        NotFound,          // ENOENT: the entry vanished between listing and stat
        PermissionDenied,  // EACCES: the entry exists but cannot be reached
        Loop,              // ELOOP: symlink resolution loop
        NameTooLong,       // ENAMETOOLONG
        Io,                // any other errno value
        Unknown
    };

    Kind kind = Kind::None;
    int errnoValue = 0; // raw errno from the failing syscall, 0 when unknown
    QString message;    // human-readable, for diagnostics and error UI

    bool isError() const { return kind != Kind::None; }
};

// The read/execute permission flags the slice requires, plus write because a
// file manager's read-only state depends on it. Derived from the permission
// bits of the entry itself (lstat for symlinks, which have no own mode), never
// from access(2): access() answers for the calling process, while the UI must
// show the entry's own mode (the reference's ReadOnly FileAttribute is likewise
// a property of the item). ACLs and SELinux labels are not consulted.
struct PermissionFlags {
    bool ownerRead = false;
    bool ownerWrite = false;
    bool ownerExecute = false;
    bool groupRead = false;
    bool groupWrite = false;
    bool groupExecute = false;
    bool otherRead = false;
    bool otherWrite = false;
    bool otherExecute = false;

    // "Can this entry be read at all by anyone" — the state that decides
    // whether the Details view can show content, not whether *this user* can.
    bool anyRead() const { return ownerRead || groupRead || otherRead; }
    bool anyExecute() const { return ownerExecute || groupExecute || otherExecute; }
};

// One directory entry, mirroring the listed-item fields the Details view needs.
struct EntryMetadata {
    QString name;              // ItemNameRaw: raw entry name, never a display label
    QString path;              // ItemPath: absolute, lexically normalized
    EntryType type = EntryType::File; // what the entry groups as (symlinks followed)
    bool isSymlink = false;    // POSIX symlink (not the reference's IsShortcut)
    LinkState linkState = LinkState::NotALink;
    QString linkTarget;        // raw symLinkTarget() when isSymlink
    QString resolvedTarget;    // absolute, normalized target when Resolved

    qint64 sizeBytes = 0;      // FileSizeBytes from lstat(); 0 for directories
    QDateTime lastModified;    // ItemDateModifiedReal (mtime)
    QDateTime lastAccessed;    // atime
    QDateTime created;         // btime/statx birth time; invalid when the filesystem
                               // does not record one (never faked from the mtime)

    PermissionFlags permissions;
    bool isHidden = false;     // dotfile
    EntryError error;          // per-entry failure state (the entry itself)
    // Why the link target could not be read (LinkState::Broken/TargetLoop).
    // Separate from `error` on purpose: the entry exists and is listed; only
    // what it points at is unusable.
    EntryError linkTargetError;
    MetadataSource source = MetadataSource::None;

    bool isDirectoryEntry() const { return type == EntryType::Directory; }
    bool isBrokenLink() const { return linkState == LinkState::Broken; }

    // The grouping answer item_classification.h expects. Kept here so the
    // mapping stays in one place: a symlink groups by what it points at, and a
    // broken link groups with files (the documented Linux mapping, D2).
    bool groupsWithDirectories() const { return isDirectoryEntry(); }
};

// Reads one entry. `path` may be absolute or relative; the returned metadata
// always carries the absolute normalized path. Entries that cannot be read are
// still returned (never dropped, never a null): `error` is set, `source` is
// MetadataSource::None, and the name is still filled in from the path, so a
// caller can show "permission denied" for a name it knows exists. `name`, when
// non-empty, is used verbatim as the entry name (the enumerator passes the raw
// directory entry name so odd names survive a round trip).
EntryMetadata readEntryMetadata(const QString &path, const QString &name = QString());

// True when the path exists and is a directory, following symlinks. A broken
// link is not a directory.
bool isDirectoryPath(const QString &path);

// True when the path exists at all, following symlinks. `exists()` on the link
// itself is lstat semantics: see existsNoFollow(). Both never throw.
bool existsFollow(const QString &path);
bool existsNoFollow(const QString &path); // lstat(): a broken link exists

// The absolute, normalized path with symlinks resolved as far as the kernel
// allows (the realpath()). Returns an empty string when resolution fails, and
// never returns a partial result — callers must treat empty as "unknown".
// Used for containment checks (e.g. "is this file inside the sandbox?").
QString canonicalPath(const QString &path);

// True when `path` resolves inside `root` (canonical, component boundary).
// Both must exist. Returns false when either fails to resolve.
bool isCanonicalPathInside(const QString &path, const QString &root);

} // namespace files::fs
