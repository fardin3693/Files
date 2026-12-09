// Copyright (c) Files Community. Licensed under the MIT License.
#include "name_order_proxy_model.h"

#include "deterministic_order.h"
#include "entry_model_roles.h"
#include "item_classification.h"

namespace files::core {
namespace {
// The Details view's four columns. Name, Size, and Date modified are ranked
// by this proxy; Type keeps the source model's own sorting (D1).
constexpr int nameColumn = 0;
constexpr int sizeColumn = 1;
constexpr int dateColumn = 3;
}

NameOrderProxyModel::NameOrderProxyModel(QObject *parent) : QSortFilterProxyModel(parent)
{
    // Qt's own dynamic sorting compares cell values directly, which is
    // precisely what this class exists to avoid. The cache below is
    // maintained instead.
    setDynamicSortFilter(false);
}

bool NameOrderProxyModel::isMigratedColumn(int column)
{
    return column == nameColumn || column == sizeColumn || column == dateColumn;
}

void NameOrderProxyModel::setNameProviders(NameProvider nameProvider,
                                          DirectoryProvider directoryProvider)
{
    m_nameProvider = std::move(nameProvider);
    m_directoryProvider = std::move(directoryProvider);
    invalidateAllLevels();
    resync();
}

void NameOrderProxyModel::setSortKeyProviders(SizeProvider sizeProvider,
                                              ModifiedProvider modifiedProvider)
{
    m_sizeProvider = std::move(sizeProvider);
    m_modifiedProvider = std::move(modifiedProvider);
    invalidateAllLevels();
    resync();
}

void NameOrderProxyModel::setSortOptionsSnapshot(
    const files::settings::SortOptionsSnapshot &snapshot)
{
    m_sortOptions = snapshot;
    m_hasSortOptions = true;
    m_requestedOrder = snapshot.direction == files::settings::SortDirection::Descending
                           ? Qt::DescendingOrder
                           : Qt::AscendingOrder;

    // Only the sort keys already supported by Module 3 are connected here.
    // Unknown, grouping, property, and Type requests stay represented in the
    // snapshot but are not silently mapped to a different column.
    m_activeColumn = -1;
    switch (snapshot.sortOption) {
    case files::settings::SortOption::Name:
        m_activeColumn = nameColumn;
        break;
    case files::settings::SortOption::Size:
        m_activeColumn = sizeColumn;
        break;
    case files::settings::SortOption::DateModified:
        m_activeColumn = dateColumn;
        break;
    default:
        break;
    }

    invalidateAllLevels();
    invalidateFilter();
    resync();
}

bool NameOrderProxyModel::filterAcceptsRow(int sourceRow,
                                           const QModelIndex &sourceParent) const
{
    if (!m_hasSortOptions || !sourceModel())
        return true;
    const QModelIndex sourceIndex = sourceModel()->index(sourceRow, 0, sourceParent);
    if (!sourceIndex.isValid())
        return false;
    const bool dotFile = sourceIndex.data(IsDotFileDataRole).toBool();
    const bool explicitlyHidden = sourceIndex.data(IsExplicitHiddenDataRole).toBool();
    return m_sortOptions.hiddenItems.isVisible(dotFile, explicitlyHidden);
}

QString NameOrderProxyModel::nameAt(const QModelIndex &index) const
{
    if (!index.isValid())
        return QString();
    if (m_nameProvider)
        return m_nameProvider(index);
    return index.data(Qt::DisplayRole).toString();
}

bool NameOrderProxyModel::isDirectoryAt(const QModelIndex &index) const
{
    if (!index.isValid())
        return false;
    return m_directoryProvider ? m_directoryProvider(index) : false;
}

NameOrderProxyModel::Level NameOrderProxyModel::buildLevel(const QModelIndex &sourceParent) const
{
    Level level;
    const int count = sourceModel() ? sourceModel()->rowCount(sourceParent) : 0;
    if (count <= 0)
        return level;

    QVector<QString> names;
    QVector<bool> directoryEntries; // raw classification from the provider
    QVector<bool> grouping;         // reference grouping key, as the core wants it
    names.reserve(count);
    directoryEntries.reserve(count);
    grouping.reserve(count);
    for (int row = 0; row < count; ++row) {
        const QModelIndex index = sourceModel()->index(row, nameColumn, sourceParent);
        names.append(nameAt(index));
        const bool isDirectory = isDirectoryAt(index);
        directoryEntries.append(isDirectory);
        // The core's flag means "sorts first"; the reference's OrderBy()
        // places its key's false first, so the two are complementary. The
        // defaults (no settings UI in this slice) keep folders first in both
        // sort directions — see item_classification.h for the Linux mapping.
        const bool sortFilesFirst = m_hasSortOptions
            ? m_sortOptions.sortFilesFirst
            : kSortFilesFirst;
        const bool sortDirectoriesAlongsideFiles = m_hasSortOptions
            ? m_sortOptions.sortDirectoriesAlongsideFiles
            : kSortDirectoriesAlongsideFiles;
        grouping.append(!prioritizeFilesOrFolders(isDirectory, sortFilesFirst,
                                                  sortDirectoriesAlongsideFiles));
    }

    // Column keys for the migrated columns: raw properties only, never the
    // localized display cells. Filled lazily for the active column so the
    // Name path allocates nothing new.
    QVector<qint64> sizes;
    QVector<QDateTime> modifiedTimes;
    if (m_activeColumn == sizeColumn) {
        sizes.reserve(count);
        for (int row = 0; row < count; ++row) {
            // Reference: folders report FileSizeBytes = 0 (the folder branch
            // of Win32StorageEnumerator.cs); a folder's real size is filled in
            // only on demand. Directories are therefore pinned to 0 here.
            // QFileSystemModel would otherwise report the directory inode's
            // own size (e.g. 4096), which would order the folder group by
            // inode size instead of by name. The provider is consulted for
            // files only, so an empty Size display string can never become a
            // key by accident.
            const bool pinToZero = directoryEntries[row] || !m_sizeProvider;
            sizes.append(pinToZero
                ? qint64(0)
                : m_sizeProvider(sourceModel()->index(row, nameColumn, sourceParent)));
        }
    } else if (m_activeColumn == dateColumn) {
        modifiedTimes.reserve(count);
        for (int row = 0; row < count; ++row) {
            // Reference: ItemDateModifiedReal, a DateTimeOffset — the folder's
            // real timestamp is used, unlike Size no special case applies.
            modifiedTimes.append(m_modifiedProvider
                ? m_modifiedProvider(sourceModel()->index(row, nameColumn, sourceParent))
                : QDateTime());
        }
    }

    // Directories first in both directions: the core applies the grouping and
    // only reverses the order inside each group, so descending cannot flip
    // the groups (B4).
    const bool descending = m_requestedOrder == Qt::DescendingOrder;
    const std::vector<std::size_t> order = deterministicNameOrder(
        names.size(),
        [&](auto a, auto b) { return QString::compare(names[a], names[b], Qt::CaseSensitive); },
        [&](auto a, auto b) -> int {
            // Inside each group the primary key is the active column's value
            // for the migrated columns, and the tie-break is always the
            // reference's natural name comparison (D3: one ordering
            // implementation). The core then falls back to the exact name for
            // determinism when both compare equal (D5). Qt applies the
            // requested direction to this result; the grouping flag above is
            // never reversed.
            if (m_activeColumn == sizeColumn) {
                if (sizes[a] != sizes[b])
                    return sizes[a] < sizes[b] ? -1 : 1;
            } else if (m_activeColumn == dateColumn) {
                if (modifiedTimes[a] < modifiedTimes[b])
                    return -1;
                if (modifiedTimes[b] < modifiedTimes[a])
                    return 1;
            }
            return m_comparison.compare(names[a], names[b]);
        },
        [&](auto a) { return grouping[a]; },
        descending);

    level.rowOfRank.resize(static_cast<int>(order.size()));
    level.rankOfRow.fill(-1, count);
    for (int rank = 0; rank < static_cast<int>(order.size()); ++rank) {
        const int row = static_cast<int>(order[static_cast<std::size_t>(rank)]);
        level.rowOfRank[rank] = row;
        level.rankOfRow[row] = rank;
    }
    return level;
}

const NameOrderProxyModel::Level *NameOrderProxyModel::rootLevel() const
{
    if (!sourceModel() || sourceModel()->rowCount(QModelIndex()) <= 0)
        return nullptr;
    if (!m_rootLevelValid) {
        m_rootLevel = buildLevel(QModelIndex());
        m_rootLevelValid = true;
    }
    return &m_rootLevel;
}

const NameOrderProxyModel::Level *NameOrderProxyModel::levelFor(const QModelIndex &sourceParent) const
{
    if (!sourceModel())
        return nullptr;

    if (!sourceParent.isValid())
        return rootLevel();

    const QPersistentModelIndex key(sourceParent);
    const auto existing = m_levels.constFind(key);
    if (existing != m_levels.constEnd())
        return &existing.value();

    if (sourceModel()->rowCount(sourceParent) <= 0)
        return nullptr;

    // Lazy ranking: a level costs nothing until the view asks for it.
    return &m_levels.insert(key, buildLevel(sourceParent)).value();
}

void NameOrderProxyModel::invalidateAllLevels()
{
    m_levels.clear();
    m_rootLevel = Level();
    m_rootLevelValid = false;
}

void NameOrderProxyModel::resync()
{
    if (!sourceModel())
        return;
    if (m_activeColumn < 0) {
        QSortFilterProxyModel::sort(-1, Qt::AscendingOrder);
        return;
    }

    if (isMigratedColumn(m_activeColumn)) {
        // Ranks were dropped; this re-ranks and re-sorts the proxy in a batch.
        QSortFilterProxyModel::sort(m_activeColumn, Qt::AscendingOrder);
        return;
    }

    // The Type column keeps the source model's own order and sorting.
    QSortFilterProxyModel::sort(-1, Qt::AscendingOrder);
}

void NameOrderProxyModel::connectSource()
{
    if (!sourceModel())
        return;

    // Any structural change can alter a level's membership or the source rows
    // cached for it, so the cache is dropped and rebuilt lazily for the levels
    // the view actually shows.
    connect(sourceModel(), &QAbstractItemModel::rowsInserted, this, [this]() { invalidateAllLevels(); resync(); });
    connect(sourceModel(), &QAbstractItemModel::rowsRemoved, this, [this]() { invalidateAllLevels(); resync(); });
    connect(sourceModel(), &QAbstractItemModel::rowsMoved, this, [this]() { invalidateAllLevels(); resync(); });
    connect(sourceModel(), &QAbstractItemModel::layoutChanged, this, [this]() { invalidateAllLevels(); resync(); });
    connect(sourceModel(), &QAbstractItemModel::modelReset, this, [this]() { invalidateAllLevels(); resync(); });

    // The name is a tie-break of every migrated column, so a change there
    // always re-ranks. For the active non-name column its own key participates
    // in the order (D4), which covers QFileSystemModel's asynchronous
    // size/timestamp population: a change to a column that participates in
    // neither the tie-break nor the active key — a Size update while sorting
    // by Name — cannot change the order and is ignored.
    connect(sourceModel(), &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex &topLeft, const QModelIndex &bottomRight,
                   const QList<int> &roles) {
                const bool touchesName =
                    topLeft.column() <= nameColumn && bottomRight.column() >= nameColumn;
                const bool touchesActiveKey =
                    m_activeColumn > nameColumn &&
                    topLeft.column() <= m_activeColumn && bottomRight.column() >= m_activeColumn;
                const bool touchesVisibility = roles.isEmpty()
                    || roles.contains(IsDotFileDataRole)
                    || roles.contains(IsExplicitHiddenDataRole);
                if (touchesVisibility)
                    invalidateFilter();
                if (!touchesName && !touchesActiveKey)
                    return;
                invalidateAllLevels();
                resync();
            });
}

void NameOrderProxyModel::handleNamesChanged()
{
    invalidateAllLevels();
    resync();
}

void NameOrderProxyModel::setSourceModel(QAbstractItemModel *sourceModel)
{
    if (auto *previous = this->sourceModel())
        disconnect(previous, nullptr, this, nullptr);

    invalidateAllLevels();
    QSortFilterProxyModel::setSourceModel(sourceModel);
    connectSource();
    invalidateFilter();
    resync();
}

void NameOrderProxyModel::sort(int column, Qt::SortOrder order)
{
    // The Details header never asks for "no sort"; it starts on the name
    // column and only ever switches between the four columns.
    if (column < 0)
        return;

    m_activeColumn = column;
    m_requestedOrder = order;
    invalidateAllLevels();

    if (isMigratedColumn(column)) {
        // Qt is always asked to sort the migrated column ascending; the
        // requested direction is already encoded in the ranks.
        QSortFilterProxyModel::sort(column, Qt::AscendingOrder);
        return;
    }

    // The Type column is not migrated: the source model sorts itself exactly
    // as it did when it was assigned to the view directly, and this proxy
    // keeps mirroring the source order.
    if (auto *source = sourceModel()) {
        if (source->columnCount() > column)
            source->sort(column, order);
    }
    QSortFilterProxyModel::sort(-1, Qt::AscendingOrder);
}

bool NameOrderProxyModel::lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const
{
    if (!isMigratedColumn(m_activeColumn))
        return QSortFilterProxyModel::lessThan(sourceLeft, sourceRight);

    const Level *level = levelFor(sourceLeft.parent());
    if (!level)
        return QSortFilterProxyModel::lessThan(sourceLeft, sourceRight);

    const int leftRank = level->rankOfRow.value(sourceLeft.row(), -1);
    const int rightRank = level->rankOfRow.value(sourceRight.row(), -1);
    if (leftRank < 0 || rightRank < 0)
        return QSortFilterProxyModel::lessThan(sourceLeft, sourceRight);

    return leftRank < rightRank;
}

QStringList NameOrderProxyModel::orderedNames(const QModelIndex &sourceParent) const
{
    QStringList names;
    const Level *level = levelFor(sourceParent);
    if (!level)
        return names;
    for (int row : level->rowOfRank)
        names.append(nameAt(sourceModel()->index(row, nameColumn, sourceParent)));
    return names;
}
}
