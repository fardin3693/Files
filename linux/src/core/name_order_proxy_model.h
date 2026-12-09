// Copyright (c) Files Community. Licensed under the MIT License.
#pragma once

#include "name_comparison.h"
#include "settings/preference_types.h"

#include <QDateTime>
#include <QHash>
#include <QModelIndex>
#include <QPersistentModelIndex>
#include <QSortFilterProxyModel>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>

namespace files::core {
// Batch-resolved ordering for the Details view: the Name, Size, and
// Date modified columns. The Type column is not migrated and keeps Qt's own
// file-system-model sorting (decision D1 in OMARCHY-SORT-PARITY-SLICE.md).
//
// Why a proxy rather than lessThan(): the reference-derived NameComparison is
// not a strict weak ordering (see OMARCHY-NAME-SORT-SLICE.md), so it is never
// handed to std::sort or to a Qt sorting API. Each directory level is ranked
// once, in a batch, by deterministicNameOrder(); lessThan() then only compares
// precomputed ranks and never orders two names itself.
//
// Ordering contract (mirrors SortingHelper.OrderFileList for the migrated
// columns):
// - The reference's grouping key comes first (prioritizeFilesOrFolders in
//   item_classification.h): groups of folders and files never mix, and the
//   grouping is not reversed for descending.
// - For a migrated non-name column the column value comes next (raw bytes /
//   raw timestamp — never the localized display cell), then the reference's
//   natural name comparison as the tie-break (D3: the same batch core and the
//   same NameComparison, not a second comparator). Distinct entries whose
//   keys and collating names are equal fall back to the exact case-sensitive
//   name for determinism (D5).
// - Descending reverses the column value and the name tie-break but never the
//   grouping. Qt's proxy always calls lessThan() as an ascending comparison
//   and encodes descending by swapping its arguments, so the reversed order
//   is stored in the ranks and Qt is always asked to sort the migrated column
//   ascending. lessThan() stays a strict weak ordering in both directions.
// - Only the migrated columns use ranks. For the Type column the proxy
//   mirrors the source model's own order and forwards sort() to that model,
//   which is exactly what the Details view did before this proxy existed.
//
// Levels are ranked lazily and cached per directory, so a level costs nothing
// until the view shows it. The cache is dropped whenever the source reports an
// insert, removal, rename, layout change, or a data change on a column that
// participates in the active order (the name tie-break always, plus the active
// column's own key), and the affected level is re-ranked before the view next
// asks for it. Asynchronous size/timestamp population therefore never leaves a
// stale order in use.
class NameOrderProxyModel : public QSortFilterProxyModel {
    Q_OBJECT
public:
    // Supplies the raw name and directory classification for a source index.
    // The tests provide them from an in-memory model; the view wires them to
    // QFileSystemModel::fileName()/isDir(). When unset, the display text is
    // used and every entry is treated as a file.
    using NameProvider = std::function<QString(const QModelIndex &)>;
    using DirectoryProvider = std::function<bool(const QModelIndex &)>;

    // Raw sort keys for the migrated non-name columns. Each provider receives
    // the item's column-0 source index. The view wires them to
    // QFileSystemModel::fileInfo().size() (bytes) and lastModified() — never
    // to data(), whose Size and Date cells are localized display strings (the
    // reference likewise sorts by FileSizeBytes / ItemDateModifiedReal).
    // When a provider is unset its keys compare equal and the name tie-break
    // decides; an empty display string is never read, so it cannot silently
    // become a 0 key.
    using SizeProvider = std::function<qint64(const QModelIndex &)>;
    using ModifiedProvider = std::function<QDateTime(const QModelIndex &)>;

    explicit NameOrderProxyModel(QObject *parent = nullptr);

    void setNameProviders(NameProvider nameProvider, DirectoryProvider directoryProvider);
    void setSortKeyProviders(SizeProvider sizeProvider, ModifiedProvider modifiedProvider);

    // Adapter boundary for persisted settings. Grouping flags and the two
    // independent hidden-item switches are inputs only; this proxy applies
    // filtering at the presentation edge and never asks `files::fs` to hide
    // entries. Group-by mode remains a later presentation feature.
    void setSortOptionsSnapshot(const files::settings::SortOptionsSnapshot &snapshot);
    files::settings::SortOptionsSnapshot sortOptionsSnapshot() const { return m_sortOptions; }

    void setSourceModel(QAbstractItemModel *sourceModel) override;
    void sort(int column, Qt::SortOrder order = Qt::AscendingOrder) override;
    bool lessThan(const QModelIndex &sourceLeft, const QModelIndex &sourceRight) const override;

    // The order the user asked for. QSortFilterProxyModel::sortOrder() reports
    // the internal comparison direction, which stays ascending for the
    // migrated columns because the reversed order is encoded in the ranks; for
    // the Type column the source model fulfills the request directly.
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
    // signal here. A rename changes the tie-break of every migrated column,
    // not just Name. Calling it when nothing changed is harmless.
    void handleNamesChanged();


    // Names of one level in the current rank order (the active sort column's
    // order), for tests.
    QStringList orderedNames(const QModelIndex &sourceParent) const;

protected:
    bool filterAcceptsRow(int sourceRow, const QModelIndex &sourceParent) const override;

private:
    struct Level {
        QVector<int> rowOfRank;  // rank -> source row
        QVector<int> rankOfRow;  // source row -> rank
    };

    // The columns whose order this proxy derives from the batch core. The Type
    // column (2) and anything else stay on the source model's sorting.
    static bool isMigratedColumn(int column);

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
    SizeProvider m_sizeProvider;
    ModifiedProvider m_modifiedProvider;
    Qt::SortOrder m_requestedOrder = Qt::AscendingOrder;
    int m_activeColumn = -1;
    files::settings::SortOptionsSnapshot m_sortOptions;
    bool m_hasSortOptions = false;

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
