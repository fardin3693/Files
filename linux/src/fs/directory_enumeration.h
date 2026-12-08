// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 1 — directory enumeration with structured errors.
//
// Reference basis: Win32StorageEnumerator.ListEntries() walks a
// WIN32_FIND_DATA handle, skips "." and "..", skips hidden/system entries
// according to the three visibility settings, and appends a ListedItem per
// entry. Notable reference behavior this layer deliberately mirrors or
// deliberately does not, all recorded in
// docs/OMARCHY-FS-FOUNDATION-SLICE.md:
//
//   - "." and ".." are never listed (both the reference and POSIX provide
//     them; the view must not show them).
//   - A failure to open the directory at all is an error with a cause. In the
//     reference a failed FindFirstFile simply propagates; here the failure is
//     classified (NotFound / PermissionDenied / NotADirectory / Io) and the
//     result is distinguishable from an empty directory. `cause` carries that.
//   - A per-entry failure (stat races, a vanished file, an unreadable entry) is
//     reported on that entry and never aborts the listing. The reference
//     returns null from GetFile() for an invalid record and continues.
//   - Hidden *reporting* only: `isHidden` is set on each entry and no entry is
//     filtered out. The reference filters at enumeration time from
//     FoldersSettingsService (ShowHiddenItems / ShowProtectedSystemFiles /
//     ShowDotFiles); putting that policy in the layer would bake a settings
//     decision into the foundation, so filtering stays in presentation and this
//     layer exposes the flags. Note that the reference's ShowDotFiles defaults
//     to **true**, i.e. dotfiles are shown by default there too, so listing
//     them and letting the view decide is the closer mapping.
//   - Broken symlinks are listed (see entry_metadata.h), where
//     QFileSystemModel hides them (QDir::System + default filter).
//   - No drive roots, no alternate data streams, no `.lnk`/`ShowProtectedSystem-
//     Files` (System attribute) concept: all Windows-only.
//   - Ordering is not decided here. The reference sorts in
//     SortingHelper.OrderFileList via the Module 3 core; the layer returns
//     entries in the order the filesystem enumerated them (unordered) so no
//     second ordering implementation appears.

#pragma once

#include "entry_metadata.h"

#include <QString>
#include <QVector>

namespace files::fs {

// What went wrong with the *directory* itself (as opposed to one entry).
enum class DirectoryErrorKind {
    None,
    NotFound,          // the path does not exist
    NotADirectory,     // the path exists but is not a directory (a file, a socket)
    PermissionDenied,  // the directory exists but cannot be read or searched
    Io,                // any other failure
    InvalidArgument    // empty or malformed path
};

struct DirectoryError {
    DirectoryErrorKind kind = DirectoryErrorKind::None;
    int errnoValue = 0;
    QString message; // human-readable, no user-visible localization yet

    bool isError() const { return kind != DirectoryErrorKind::None; }
};

// The result of enumerating one directory.
//
// Contract: `cause.isError() == false` means `entries` is the complete
// listing (possibly empty). A non-empty `cause` means the directory could not
// be read, and `entries` is empty — an unreadable directory is never reported
// as an empty one. Per-entry problems never set `cause`; they land in
// `EntryMetadata::error` and the entry is still present.
struct DirectoryListing {
    QString path;             // absolute, normalized directory path
    QVector<EntryMetadata> entries;
    DirectoryError cause;
    // Entries that were enumerated but whose metadata could not be read are
    // still in `entries` with `error` set; this counts them for diagnostics
    // and lets a caller report "12 entries, 1 unreadable".
    int unreadableEntryCount = 0;

    bool isEmpty() const { return entries.isEmpty(); }
    bool failed() const { return cause.isError(); }
};

// Enumerates `path` non-recursively. Never throws and never aborts on a single
// bad entry. `path` is normalized in the result. Symlinks are reported, not
// followed for enumeration (no recursion, no loops), and a symlink to a
// directory is an entry in *this* listing unless it is passed as `path`.
DirectoryListing listDirectory(const QString &path);

} // namespace files::fs
