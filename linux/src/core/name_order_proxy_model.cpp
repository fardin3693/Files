// Copyright (c) Files Community. Licensed under the MIT License.
#include "name_order_proxy_model.h"

#include "deterministic_order.h"

namespace files::core {
namespace {
// Only the Details view's Name column has reference-derived ordering. Keeping
// the check in one place makes it explicit that nothing else is migrated.
constexpr int nameColumn = 0;
}

NameOrderProxyModel::NameOrderProxyModel(QObject *parent) : QSortFilterProxyModel(parent)
{
    // Qt's own dynamic sorting compares names directly, which is precisely what
    // this class exists to avoid. The cache below is maintained instead.
    setDynamicSortFilter(false);
}

void NameOrderProxyModel::setNameProviders(NameProvider nameProvider,
                                          DirectoryProvider directoryProvider)
{
    m_nameProvider = std::move(nameProvider);
    m_directoryProvider = std::move(directoryProvider);
    invalidateAllLevels();
    resync();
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
    QVector<bool> directories;
    names.reserve(count);
    directories.reserve(count);
    for (int row = 0; row < count; ++row) {
        const QModelIndex index = sourceModel()->index(row, nameColumn, sourceParent);
        names.append(nameAt(index));
        directories.append(isDirectoryAt(index));
    }

    // Directories first in both directions: the core applies the grouping and
    // only reverses names, so descending cannot flip the groups.
    const bool descending = m_requestedOrder == Qt::DescendingOrder;
    const std::vector<std::size_t> order = deterministicNameOrder(
        names.size(),
        [&](auto a, auto b) { return QString::compare(names[a], names[b], Qt::CaseSensitive); },
        [&](auto a, auto b) { return m_comparison.compare(names[a], names[b]); },
        [&](auto a) { return static_cast<bool>(directories[a]); },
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
    if (!sourceModel() || m_activeColumn < 0)
        return;

    if (m_activeColumn == nameColumn) {
        // Ranks were dropped; this re-ranks and re-sorts the proxy in a batch.
        QSortFilterProxyModel::sort(nameColumn, Qt::AscendingOrder);
        return;
    }

    // Non-name columns keep the source model's own order and sorting.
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

    // A rename arrives as dataChanged on the name column. QFileSystemModel also
    // emits dataChanged for size and timestamp updates, which cannot affect the
    // name ranking and are ignored here.
    connect(sourceModel(), &QAbstractItemModel::dataChanged, this,
            [this](const QModelIndex &topLeft, const QModelIndex &bottomRight, const QList<int> &) {
                if (topLeft.column() > nameColumn || bottomRight.column() < nameColumn)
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
}

void NameOrderProxyModel::sort(int column, Qt::SortOrder order)
{
    // The Details header never asks for "no sort"; it starts on the name column
    // and only ever switches between the four columns.
    if (column < 0)
        return;

    m_activeColumn = column;

    if (column == nameColumn) {
        m_requestedOrder = order;
        invalidateAllLevels();
        // Qt is always asked to sort the name column ascending; the requested
        // direction is already encoded in the ranks.
        QSortFilterProxyModel::sort(nameColumn, Qt::AscendingOrder);
        return;
    }

    invalidateAllLevels();
    // Other columns are not migrated: the source model sorts itself exactly as
    // it did when it was assigned to the view directly, and this proxy keeps
    // mirroring the source order.
    if (auto *source = sourceModel()) {
        if (source->columnCount() > column)
            source->sort(column, order);
    }
    QSortFilterProxyModel::sort(-1, Qt::AscendingOrder);
}

bool NameOrderProxyModel::lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const
{
    if (m_activeColumn != nameColumn)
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
