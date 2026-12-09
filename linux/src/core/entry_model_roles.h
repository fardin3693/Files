// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

#include <Qt>

namespace files::core {

// Shared role numbers let presentation proxies consume FsEntryModel metadata
// without asking the source filesystem layer to implement sorting/filtering.
enum EntryDataRole : int {
    FilePathDataRole = Qt::UserRole + 1,
    FileNameDataRole,
    IsDirectoryDataRole,
    IsDotFileDataRole,
    IsBrokenLinkDataRole,
    SizeBytesDataRole,
    LastModifiedDataRole,
    IsExplicitHiddenDataRole
};

} // namespace files::core
