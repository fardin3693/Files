// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

#include "name_comparison.h"

#include <QHash>
#include <QModelIndex>
#include <QPersistentModelIndex>
#include <QSortFilterProxyModel>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace files::core {
// Batch-resolved Name ordering for the Details view.
//
// Why a proxy rather than lessThan(): the reference-derived NameComparison is
// not a strict weak ordering (see OMARCHY-NAME-SORT-SLICE.md), so it is never
// handed to std::sort or to a Qt sorting API. Each directory level is ranked
// once, in a batch, by deterministicNameOrder(); lessThan() then only compares
// precomputed ranks and never orders two names itself.
//
// Ordering contract:
// - Directories precede files in both directions; only the names inside each
//   group are reversed for descending.
// - Qt's proxy always calls lessThan() as an ascending comparison and encodes
//   descending by swapping its arguments. The reversed order is therefore
//   stored in the ranks and Qt is always asked to sort the name column
//   ascending. lessThan() stays a strict weak ordering in both directions.
// - Only the name column uses ranks. For every other column the proxy mirrors
//   the source model's own order and forwards sort() to that model, which is
//   exactly what the Details view did before this proxy existed.
//
// Levels are ranked lazily and cached per directory, so a level costs nothing
// until the view shows it. The cache is dropped whenever the source reports an
// insert, removal, rename, or layout change, and the affected level is re-ranked
// before the view next asks for it. Asynchronous filesystem updates therefore
// never leave a stale rank in use.
class NameOrderProxyModel : public QSortFilterProxyModel {
    Q_OBJECT
public:
    // Supplies the raw name and directory flag for a source index. The tests
    // provide them from an in-memory model; the view wires them to
    // QFileSystemModel::fileName()/isDir(). When unset, the display text is
    // used and every entry is treated as a file.
    using NameProvider = std::function<QString(const QModelIndex &)>;
    using DirectoryProvider = std::function<bool(const QModelIndex &)>;

    explicit NameOrderProxyModel(QObject *parent = nullptr);

    void setNameProviders(NameProvider nameProvider, DirectoryProvider directoryProvider);

    void setSourceModel(QAbstractItemModel *sourceModel) override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;
    bool lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const override;

    // The order the user asked for. QSortFilterProxyModel::sortOrder() reports
    // the internal comparison direction, which stays ascending for the name
    // column because the reversed order is encoded in the ranks.
    Qt::SortOrder requestedSortOrder() const { return m_requestedOrder; }

    // The column the user last sorted by. -1 means no sort was requested yet.
    int activeSortColumn() const { return m_activeColumn; }

    // Number of directory levels currently ranked, for tests and diagnostics.
    int rankedLevelCount() const { return m_levels.size() + (m_rootLevelValid ? 1 : 0); }

public slots:
    // Re-ranks and re-sorts after a name changed in a way the model does not
    // report as dataChanged. QFileSystemModel's rename path keeps the node in
    // place and only emits fileRenamed, and its own sort() returns early when
    // the column and order are unchanged, so the Details view connects that
    // signal here. Calling it when nothing changed is harmless.
    void handleNamesChanged();


    // Names of one level in proxy order, for tests.
    QStringList orderedNames(const QModelIndex &sourceParent) const;

private:
    struct Level {
        QVector<int> rowOfRank;  // rank -> source row
        QVector<int> rankOfRow;  // source row -> rank
    };

    const Level *levelFor(const QModelIndex &sourceParent) const;
    const Level *rootLevel() const;
    Level buildLevel(const QModelIndex &sourceParent) const;
    void invalidateAllLevels();
    void connectSource();
    void resync();

    QString nameAt(const QModelIndex &index) const;
    bool isDirectoryAt(const QModelIndex &index) const;

    NameComparison m_comparison;
    NameProvider m_nameProvider;
    DirectoryProvider m_directoryProvider;
    Qt::SortOrder m_requestedOrder = Qt::AscendingOrder;
    int m_activeColumn = -1;

    // Mutable because lessThan() is const but ranking is a lazy cache fill.
    //
    // The root level is kept separate on purpose. A cached QPersistentModelIndex
    // for a directory that gets deleted becomes invalid, and an invalid
    // QPersistentModelIndex compares equal to the root index, which would let a
    // deleted directory's ranks be returned for the root. Structural changes
    // clear both caches; the separation removes the collision entirely.
    mutable QHash<QPersistentModelIndex, Level> m_levels;
    mutable Level m_rootLevel;
    mutable bool m_rootLevelValid = false;
};
}
