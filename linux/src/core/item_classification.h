// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

namespace files::core {
// Item classification for the Details view's directory grouping — the
// reference concept, not Qt's.
//
// Reference: src/Files.App/Utils/Storage/Collection/SortingHelper.cs
// (OrderFileList) applies, for every sort option, the grouping key
//
//   PrioritizeFilesOrFolders(item) =>
//       (item.PrimaryItemAttribute == File || item.IsShortcut || item.IsArchive)
//       ^ sortFilesFirst
//
// first, unless directories are sorted alongside files. LINQ's OrderBy()
// places the key's `false` values first, so with the default
// sortFilesFirst = false folders lead in both sort directions; descending
// never reverses this key (it is OrderBy, never OrderByDescending).
//
// Linux mapping of (File || IsShortcut || IsArchive) — decision D2 in
// docs/OMARCHY-SORT-PARITY-SLICE.md:
//
//  - Plain files and directories map directly: `isDirectoryEntry` is what
//    QFileSystemModel reports for the entry.
//  - POSIX symlinks are deliberately NOT mapped onto IsShortcut. The
//    reference's shortcut concept is Windows .lnk/.url files, and
//    Win32StorageEnumerator additionally wraps NTFS symlinks in ShortcutItem
//    (so the reference groups every Windows symlink with files). On Linux a
//    symlink to a directory is classified as an ordinary directory entry and
//    groups with directories; a symlink to a file groups with files. That is
//    a stated Linux difference from Windows, not an oversight — it is tested
//    and recorded in the parity slice document rather than assumed.
//  - .lnk/.url-equivalent shortcuts and archive containers (the reference's
//    ZipItem is presented as a folder — PrimaryItemAttribute = Folder — but
//    grouped with files via IsArchive) are deferred to the archives/
//    integrations module. A plain .zip file is an ordinary file on Linux and
//    therefore already groups with files, which matches the reference's
//    result for every entry the prototype can currently show.
//
// Defaults verified in
// src/Files.App/Services/Settings/LayoutSettingsService.cs:
//   DefaultSortDirectoriesAlongsideFiles => Get(false)
//   DefaultSortFilesFirst                => Get(false)
// The prototype exposes neither setting (this slice adds no settings UI), so
// the defaults are hard-coded behind the constants below — a later settings
// module passes the stored values through the parameters instead.

inline constexpr bool kSortDirectoriesAlongsideFiles = false;
inline constexpr bool kSortFilesFirst = false;

// The reference's grouping key. Returns true for the group OrderBy() sorts
// second under the given settings; callers that need a "sorts first" flag
// (such as the batch ordering core) invert it. With
// sortDirectoriesAlongsideFiles the reference does not evaluate the key at
// all; a constant keeps files and folders in a single group.
inline bool prioritizeFilesOrFolders(bool isDirectoryEntry,
                                     bool sortFilesFirst = kSortFilesFirst,
                                     bool sortDirectoriesAlongsideFiles = kSortDirectoriesAlongsideFiles)
{
    if (sortDirectoriesAlongsideFiles)
        return true; // grouping disabled: one group for everything
    const bool fileLike = !isDirectoryEntry;
    return fileLike != sortFilesFirst; // the reference's `^ sortFilesFirst`
}
}
