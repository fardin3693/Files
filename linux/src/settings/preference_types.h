// Copyright (c) Files Community. Licensed under the MIT License.
//
// Typed, presentation-facing values resolved from the settings adapters.
// Values for numeric enums intentionally retain the reference's integer
// domains; static_cast from an unknown stored integer remains representable.

#pragma once

#include <QString>
#include <QStringList>
#include <QtGlobal>

namespace files::settings {

enum class FolderLayoutMode : qint64 {
    DetailsView = 0,
    ListView = 1,
    CardsView = 2,
    ColumnView = 3,
    GridView = 4,
    Adaptive = 5
};

enum class SortOption : qint64 {
    Name = 0,
    DateModified = 1,
    DateCreated = 2,
    Size = 3,
    FileType = 4,
    SyncStatus = 5,
    FileTag = 6,
    OriginalFolder = 7,
    DateDeleted = 8,
    Path = 9,
    Property = 10
};
enum class SortDirection : qint64 { Ascending = 0, Descending = 1 };
enum class GroupOption : qint64 {
    None = 0,
    Name = 1,
    DateModified = 2,
    DateCreated = 3,
    Size = 4,
    FileType = 5,
    SyncStatus = 6,
    FileTag = 7,
    OriginalFolder = 8,
    DateDeleted = 9,
    FolderPath = 10,
    Property = 11
};
enum class GroupByDateUnit : qint64 { Year = 0, Month = 1, Day = 2 };

// `ShowDotFiles` and `ShowHiddenItems` describe independent Linux concepts.
// An entry which is both dot-prefixed and explicitly marked hidden must pass
// both switches. This is a presentation policy; `linux/src/fs/` always lists
// the entry and never applies this filter.
struct HiddenItemPolicy {
    bool showDotFiles = true;
    bool showHiddenItems = false;

    bool isVisible(bool dotFile, bool explicitlyHidden) const
    {
        return (showDotFiles || !dotFile) && (showHiddenItems || !explicitlyHidden);
    }
};

// Value snapshot of the global + per-folder ordering and visibility
// preferences. Enum-typed fields may contain an unknown underlying integer;
// callers should use the known cases and leave unknown values intact in the
// settings store rather than rewriting them as zero.
struct SortOptionsSnapshot {
    SortOption sortOption = SortOption::Name;
    SortDirection direction = SortDirection::Ascending;
    bool sortDirectoriesAlongsideFiles = false;
    bool sortFilesFirst = false;
    GroupOption groupOption = GroupOption::None;
    QString sortPropertyId;
    QString groupPropertyId;
    SortDirection groupDirection = SortDirection::Ascending;
    GroupByDateUnit groupByDateUnit = GroupByDateUnit::Year;
    HiddenItemPolicy hiddenItems;
};

} // namespace files::settings
