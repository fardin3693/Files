// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused tests for sort parity on the non-name columns and for the
// reference's item classification (docs/OMARCHY-SORT-PARITY-SLICE.md).
// Everything runs against in-memory models or a disposable QTemporaryDir; no
// user files are read or written.

#include "../src/core/deterministic_order.h"
#include "../src/core/item_classification.h"
#include "../src/core/name_order_proxy_model.h"
#include "fake_entry_model.h"
#include "sort_fixture.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileSystemModel>
#include <QItemSelectionModel>
#include <QPersistentModelIndex>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>
#include <QVector>

#include <functional>

namespace {

int g_failures = 0;
QTextStream &out()
{
    static QTextStream stream(stdout);
    return stream;
}

void check(bool condition, const QString &what)
{
    if (!condition) {
        ++g_failures;
        out() << "FAIL: " << what << '\n';
    }
}

void checkNames(const QStringList &actual, const QStringList &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected.join(QStringLiteral(", "))
              << "\n  actual:   " << actual.join(QStringLiteral(", ")) << '\n';
    }
}

// Reads the proxy level's visible order as the view would see it.
QStringList proxyNames(const files::core::NameOrderProxyModel &proxy, const QModelIndex &proxyParent)
{
    QStringList names;
    for (int row = 0; row < proxy.rowCount(proxyParent); ++row)
        names.append(proxy.index(row, 0, proxyParent).data(Qt::DisplayRole).toString());
    return names;
}

// Wires an in-memory model to the proxy the way main.cpp wires
// QFileSystemModel: names, classification, and raw sort keys.
void wireProxy(files::core::NameOrderProxyModel &proxy, FakeEntryModel &model)
{
    proxy.setNameProviders([&model](const QModelIndex &index) { return model.nameAt(index); },
                           [&model](const QModelIndex &index) { return model.directoryAt(index); });
    proxy.setSortKeyProviders([&model](const QModelIndex &index) { return model.sizeAt(index); },
                              [&model](const QModelIndex &index) { return model.modifiedAt(index); });
}

QModelIndex sourceIndexByName(FakeEntryModel &model, const QString &name)
{
    for (int row = 0; row < model.rowCount(QModelIndex()); ++row) {
        const QModelIndex index = model.index(row, 0);
        if (model.nameAt(index) == name)
            return index;
    }
    return QModelIndex();
}

// Spins the event loop until a condition holds or a deadline passes; used for
// QFileSystemModel's asynchronous population.
bool waitFor(const std::function<bool()> &condition, int timeoutMs = 10000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    return condition();
}

bool waitForRows(QFileSystemModel &model, const QModelIndex &parent, int expected, int timeoutMs = 10000)
{
    return waitFor([&]() {
        model.fetchMore(parent);
        return model.rowCount(parent) >= expected;
    }, timeoutMs) && model.rowCount(parent) == expected;
}

QModelIndex indexByFileName(QFileSystemModel &model, const QModelIndex &parent, const QString &name)
{
    for (int row = 0; row < model.rowCount(parent); ++row) {
        const QModelIndex index = model.index(row, 0, parent);
        if (model.fileName(index) == name)
            return index;
    }
    return QModelIndex();
}

// ---------------------------------------------------------------------------
// B5: the classification predicate itself.
// ---------------------------------------------------------------------------
void testGroupingPredicateMatchesTheReferenceConcept()
{
    using files::core::kSortDirectoriesAlongsideFiles;
    using files::core::kSortFilesFirst;
    using files::core::prioritizeFilesOrFolders;

    check(kSortFilesFirst == false,
          "default sortFilesFirst matches LayoutSettingsService (Get(false))");
    check(kSortDirectoriesAlongsideFiles == false,
          "default sortDirectoriesAlongsideFiles matches LayoutSettingsService (Get(false))");

    // Defaults: the key is false for folders, and OrderBy() puts false first,
    // so folders lead in both directions — the complement of the key is what
    // the batch core consumes as "sorts first".
    check(!prioritizeFilesOrFolders(true) == true,
          "a directory leads under the defaults (key false, complement true)");
    check(!prioritizeFilesOrFolders(false) == false,
          "a file follows under the defaults (key true, complement false)");

    // The reference XORs the key with sortFilesFirst; a future settings module
    // passes the stored value through the parameter.
    check(!prioritizeFilesOrFolders(true, true) == false,
          "sortFilesFirst=true sends folders behind files");
    check(!prioritizeFilesOrFolders(false, true) == true,
          "sortFilesFirst=true lets files lead");

    // sortDirectoriesAlongsideFiles disables grouping entirely: one group, so
    // the key must be constant for files and folders alike.
    check(prioritizeFilesOrFolders(true, false, true)
              == prioritizeFilesOrFolders(false, false, true),
          "alongside-files keeps files and folders in one group");
}

// ---------------------------------------------------------------------------
// B1: Size ascending and descending, directories first in both directions.
// ---------------------------------------------------------------------------
void testSizeAscendingAndDescending()
{
    using files::core::NameOrderProxyModel;
    // Folder A deliberately reports a huge size: the reference pins folders
    // to FileSizeBytes = 0, so the folder group must order by name, not by
    // that size. Unpinned, Folder Z (0) would lead Folder A (999999).
    FakeEntryModel model;
    model.setEntries({
        {QStringLiteral("Folder Z"), true, 0, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("Folder A"), true, 999999, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("b.bin"), false, 50, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("a.bin"), false, 20, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("c.bin"), false, 50, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("d.bin"), false, 5, QDateTime::fromMSecsSinceEpoch(1000)},
    });

    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    proxy.sort(1, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder A"), QStringLiteral("Folder Z"), QStringLiteral("d.bin"),
                QStringLiteral("a.bin"), QStringLiteral("b.bin"), QStringLiteral("c.bin")},
               "size ascending: folders first (pinned to 0), then bytes, ties by name");

    proxy.sort(1, Qt::DescendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder Z"), QStringLiteral("Folder A"), QStringLiteral("c.bin"),
                QStringLiteral("b.bin"), QStringLiteral("a.bin"), QStringLiteral("d.bin")},
               "size descending: values and names reverse, the folder group does not");

    check(proxy.requestedSortOrder() == Qt::DescendingOrder, "requested order is remembered");
    // Qt is always given an ascending comparison; descending lives in the
    // ranks, exactly as for the Name column.
    check(proxy.sortOrder() == Qt::AscendingOrder, "internal Qt comparison stays ascending");
}

// ---------------------------------------------------------------------------
// B2: Date modified ascending and descending, directories first both ways.
// ---------------------------------------------------------------------------
void testDateModifiedAscendingAndDescending()
{
    using files::core::NameOrderProxyModel;
    auto at = [](int ms) { return QDateTime::fromMSecsSinceEpoch(ms); };
    // The folder group orders by timestamp (not by name): Folder B is older,
    // so it leads ascending and trails descending.
    FakeEntryModel model;
    model.setEntries({
        {QStringLiteral("Folder B"), true, 0, at(3000)},
        {QStringLiteral("Folder A"), true, 0, at(5000)},
        {QStringLiteral("x.txt"), false, 1, at(1000)},
        {QStringLiteral("w.txt"), false, 1, at(2000)},
        {QStringLiteral("v.txt"), false, 1, at(2000)},
    });

    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    proxy.sort(3, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder B"), QStringLiteral("Folder A"), QStringLiteral("x.txt"),
                QStringLiteral("v.txt"), QStringLiteral("w.txt")},
               "date ascending: folders by timestamp, files by timestamp, ties by name");

    proxy.sort(3, Qt::DescendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder A"), QStringLiteral("Folder B"), QStringLiteral("w.txt"),
                QStringLiteral("v.txt"), QStringLiteral("x.txt")},
               "date descending: timestamps and names reverse, folders stay first");
}

// ---------------------------------------------------------------------------
// B1 hazard: directories sort as size 0 like the reference, never by the
// directory inode's own size.
// ---------------------------------------------------------------------------
void testDirectorySizeKeyIsZeroLikeTheReference()
{
    using files::core::NameOrderProxyModel;
    FakeEntryModel model;
    model.setEntries({
        {QStringLiteral("Big"), true, 4096, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("Small"), true, 0, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("f.txt"), false, 1, QDateTime::fromMSecsSinceEpoch(1000)},
    });

    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    proxy.sort(1, Qt::AscendingOrder);
    // Unpinned, Small (0) would sort before Big (4096). Pinned, both folder
    // keys are 0 and the name tie-break decides, like FileSizeBytes = 0.
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Big"), QStringLiteral("Small"), QStringLiteral("f.txt")},
               "folder sizes pin to 0 so the folder group orders by name");

    // A folder's inode size must never outrank a real file's key either:
    // grouping, not the key, decides folder vs file.
    proxy.sort(1, Qt::DescendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Small"), QStringLiteral("Big"), QStringLiteral("f.txt")},
               "descending keeps the folder group ahead of files");
}

// ---------------------------------------------------------------------------
// B3: ties on a migrated column are ordered by the ported natural name
// comparison and are independent of enumeration order.
// ---------------------------------------------------------------------------
void testColumnTiesUseNaturalNameOrder()
{
    using files::core::NameOrderProxyModel;
    const QStringList names = {QStringLiteral("Folder"),     QStringLiteral("File10.txt"),
                               QStringLiteral("File2.txt"),  QStringLiteral("File033.txt"),
                               QStringLiteral("File33.txt"), QStringLiteral("a-b"),
                               QStringLiteral("a_b"),        QStringLiteral("Alpha"),
                               QStringLiteral("alpha")};
    const QDateTime tieTime = QDateTime::fromMSecsSinceEpoch(7000);

    QVector<bool> directories(names.size(), false);
    directories[0] = true;

    // Every file shares one size and one timestamp, so the whole file group
    // is decided by the name tie-break and the exact-name fallback.
    QVector<FakeEntryModel::Entry> entries;
    for (int i = 0; i < names.size(); ++i)
        entries.append({names.at(i), directories.at(i), 7, tieTime});

    FakeEntryModel model;
    model.setEntries(entries);
    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    proxy.sort(1, Qt::AscendingOrder);
    const QStringList viaSize = proxyNames(proxy, QModelIndex());
    checkNames(viaSize, proxy.orderedNames(QModelIndex()),
               "view order equals the core's batch order for tied sizes");
    check(viaSize.constFirst() == QStringLiteral("Folder"), "the folder leads the size order");

    // The natural name rules the name slice documented, reused as the tie-break:
    check(viaSize.indexOf(QStringLiteral("File2.txt")) < viaSize.indexOf(QStringLiteral("File10.txt")),
          "numeric runs compare naturally inside the tie-break");
    check(viaSize.indexOf(QStringLiteral("File033.txt"))
              < viaSize.indexOf(QStringLiteral("File33.txt")),
          "leading zeroes keep their place inside the tie-break");
    check(viaSize.indexOf(QStringLiteral("a-b")) < viaSize.indexOf(QStringLiteral("a_b")),
          "the exact name decides when the natural comparison pairs separators");
    const int alpha = viaSize.indexOf(QStringLiteral("Alpha"));
    const int lower = viaSize.indexOf(QStringLiteral("alpha"));
    check(alpha >= 0 && lower >= 0 && alpha < lower,
          "case-only duplicates resolve to the exact name, not to input order");

    // Enumeration order must not leak into the result: rotate the input and
    // require the same visible order (the folder stays attached to its name).
    const QStringList expected = viaSize;
    for (int rotation = 1; rotation < names.size(); ++rotation) {
        QVector<FakeEntryModel::Entry> rotated;
        for (int i = 0; i < names.size(); ++i)
            rotated.append(entries.at((i + rotation) % names.size()));
        FakeEntryModel rotatedModel;
        rotatedModel.setEntries(rotated);
        NameOrderProxyModel rotatedProxy;
        rotatedProxy.setSourceModel(&rotatedModel);
        wireProxy(rotatedProxy, rotatedModel);
        rotatedProxy.sort(1, Qt::AscendingOrder);
        checkNames(proxyNames(rotatedProxy, QModelIndex()), expected,
                   QStringLiteral("tied sizes are permutation-independent (rotation %1)").arg(rotation));
    }
}

// ---------------------------------------------------------------------------
// B6: Name, Size, and Date modified share one ordering core; with equal keys
// every migrated column collapses to exactly the Name column's order.
// ---------------------------------------------------------------------------
void testMigratedColumnsShareTheNameOrderingCore()
{
    using files::core::NameOrderProxyModel;
    const QDateTime tieTime = QDateTime::fromMSecsSinceEpoch(9000);
    FakeEntryModel model;
    model.setEntries({
        {QStringLiteral("File10.txt"), false, 7, tieTime},
        {QStringLiteral("File2.txt"), false, 7, tieTime},
        {QStringLiteral("File033.txt"), false, 7, tieTime},
        {QStringLiteral("File33.txt"), false, 7, tieTime},
        {QStringLiteral("Alpha"), false, 7, tieTime},
        {QStringLiteral("alpha"), false, 7, tieTime},
        {QStringLiteral("Folder"), true, 7, tieTime},
    });

    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    proxy.sort(0, Qt::AscendingOrder);
    const QStringList nameOrder = proxyNames(proxy, QModelIndex());
    checkNames(nameOrder, proxy.orderedNames(QModelIndex()),
               "name column still equals the core's batch order");

    proxy.sort(1, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()), nameOrder,
               "size sort with equal sizes collapses to the shared name order");

    proxy.sort(3, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()), nameOrder,
               "date sort with equal timestamps collapses to the shared name order");

    // The existing Name behavior itself is untouched: descending still keeps
    // folders first and reverses only the names inside each group.
    proxy.sort(0, Qt::DescendingOrder);
    const QStringList nameDescending = proxyNames(proxy, QModelIndex());
    check(nameDescending.constFirst() == QStringLiteral("Folder"),
          "name descending still leads with the folder");
    check(nameDescending.indexOf(QStringLiteral("File2.txt"))
              > nameDescending.indexOf(QStringLiteral("File10.txt")),
          "name descending reverses the natural name order");
}

// ---------------------------------------------------------------------------
// B7 (in-memory half): the Type column keeps the source model's own order;
// no ranks are applied there.
// ---------------------------------------------------------------------------
void testTypeColumnKeepsSourceOrder()
{
    using files::core::NameOrderProxyModel;
    // Insertion order is chosen so that neither the name order nor the size
    // order matches it: falling back to either would be visible.
    FakeEntryModel model;
    model.setEntries({
        {QStringLiteral("c.txt"), false, 10, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("a.txt"), false, 10, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("b.txt"), false, 5, QDateTime::fromMSecsSinceEpoch(1000)},
    });
    const QStringList sourceOrder = {QStringLiteral("c.txt"), QStringLiteral("a.txt"),
                                     QStringLiteral("b.txt")};

    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    // The fake model's sort() is a no-op, exactly like a source model that
    // does not implement sorting: the proxy must mirror the source order.
    proxy.sort(2, Qt::DescendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()), sourceOrder,
               "Type column mirrors the source order (no reference ranks)");
    check(proxy.activeSortColumn() == 2, "the Type column is the active sort column");

    // Migrated columns still work afterwards, and returning to Type restores
    // the mirrored source order rather than a stale rank order.
    proxy.sort(1, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("b.txt"), QStringLiteral("a.txt"), QStringLiteral("c.txt")},
               "size sort works after a Type sort");
    proxy.sort(2, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()), sourceOrder,
               "returning to Type mirrors the source order again");
}

// ---------------------------------------------------------------------------
// B8: index mapping, selection, and the rename/trash target stay correct
// after a migrated-column sort, including with duplicate values.
// ---------------------------------------------------------------------------
void testIndexMappingSelectionAndRenameAfterMigratedSort()
{
    using files::core::NameOrderProxyModel;
    FakeEntryModel model;
    model.setEntries({
        {QStringLiteral("Folder"), true, 0, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("a.txt"), false, 10, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("b.txt"), false, 10, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("c.txt"), false, 5, QDateTime::fromMSecsSinceEpoch(1000)},
        {QStringLiteral("d.txt"), false, 10, QDateTime::fromMSecsSinceEpoch(1000)},
    });

    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    proxy.sort(1, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder"), QStringLiteral("c.txt"), QStringLiteral("a.txt"),
                QStringLiteral("b.txt"), QStringLiteral("d.txt")},
               "size ascending with duplicate sizes");

    for (int row = 0; row < proxy.rowCount(); ++row) {
        const QModelIndex proxyIndex = proxy.index(row, 0);
        const QModelIndex sourceIndex = proxy.mapToSource(proxyIndex);
        check(sourceIndex.isValid(), QStringLiteral("proxy row %1 maps to source").arg(row));
        check(sourceIndex.data().toString() == proxyIndex.data().toString(),
              QStringLiteral("proxy row %1 maps to the item it displays").arg(row));
        check(proxy.mapFromSource(sourceIndex) == proxyIndex,
              QStringLiteral("source row %1 round-trips").arg(row));
        check(sourceIndex.flags().testFlag(Qt::ItemIsEnabled),
              QStringLiteral("mapped source index keeps its flags for row %1").arg(row));
    }

    // Selection must survive a re-sort onto the same item, even though the
    // duplicate-size group moves as a block.
    QItemSelectionModel selection(&proxy);
    const int selectedRow = proxyNames(proxy, QModelIndex()).indexOf(QStringLiteral("b.txt"));
    check(selectedRow >= 0, "b.txt is visible before the re-sort");
    const QModelIndex selected = proxy.index(selectedRow, 0);
    selection.select(selected, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);

    proxy.sort(1, Qt::DescendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder"), QStringLiteral("d.txt"), QStringLiteral("b.txt"),
                QStringLiteral("a.txt"), QStringLiteral("c.txt")},
               "size descending reverses values and ties but not grouping");
    const QModelIndexList selectedRows = selection.selectedRows(0);
    check(selectedRows.size() == 1, "selection survives a re-sort");
    if (selectedRows.size() == 1) {
        check(selectedRows.constFirst().data().toString() == QStringLiteral("b.txt"),
              "selection still points at b.txt after re-sorting");
        // The trash/delete path resolves its target through mapToSource.
        check(proxy.mapToSource(selectedRows.constFirst()).data().toString()
                  == QStringLiteral("b.txt"),
              "the mapped trash target is the selected item");
    }

    // A rename changes the tie-break: d.txt becomes 0.txt and jumps ahead of
    // the other 10-byte files in the descending order.
    const QModelIndex dSource = sourceIndexByName(model, QStringLiteral("d.txt"));
    check(dSource.isValid(), "rename target exists");
    model.rename(dSource, QStringLiteral("0.txt"));
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder"), QStringLiteral("b.txt"), QStringLiteral("a.txt"),
                QStringLiteral("0.txt"), QStringLiteral("c.txt")},
               "a rename re-ranks the tie-break group of the active column");
}

// ---------------------------------------------------------------------------
// B9 / D4: changes to the active column's key (and to the name tie-break)
// re-rank without a manual refresh; changes to irrelevant keys do not disturb
// the order.
// ---------------------------------------------------------------------------
void testKeyChangesReRankMigratedColumns()
{
    using files::core::NameOrderProxyModel;
    auto at = [](int ms) { return QDateTime::fromMSecsSinceEpoch(ms); };
    FakeEntryModel model;
    model.setEntries({
        {QStringLiteral("a.txt"), false, 1, at(3000)},
        {QStringLiteral("b.txt"), false, 2, at(2000)},
        {QStringLiteral("c.txt"), false, 3, at(1000)},
    });

    NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireProxy(proxy, model);

    proxy.sort(1, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("a.txt"), QStringLiteral("b.txt"), QStringLiteral("c.txt")},
               "initial size order");

    // A size update (as QFileSystemModel's asynchronous population produces)
    // must re-rank while Size is the active column.
    model.setSize(sourceIndexByName(model, QStringLiteral("a.txt")), 99);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("b.txt"), QStringLiteral("c.txt"), QStringLiteral("a.txt")},
               "a size dataChanged re-ranks the size order");

    proxy.sort(3, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("c.txt"), QStringLiteral("b.txt"), QStringLiteral("a.txt")},
               "initial date order");

    model.setModified(sourceIndexByName(model, QStringLiteral("b.txt")), at(5000));
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("c.txt"), QStringLiteral("a.txt"), QStringLiteral("b.txt")},
               "a timestamp dataChanged re-ranks the date order");

    // A size change cannot affect the date order (Size is not the active key
    // and not the tie-break), so the visible order must stand.
    model.setSize(sourceIndexByName(model, QStringLiteral("a.txt")), 7);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("c.txt"), QStringLiteral("a.txt"), QStringLiteral("b.txt")},
               "an irrelevant key change leaves the date order alone");

    // The name tie-break participates in every migrated column: renaming one
    // of two equal-size files re-ranks them.
    FakeEntryModel tied;
    tied.setEntries({
        {QStringLiteral("x.txt"), false, 10, at(1000)},
        {QStringLiteral("y.txt"), false, 10, at(1000)},
    });
    NameOrderProxyModel tiedProxy;
    tiedProxy.setSourceModel(&tied);
    wireProxy(tiedProxy, tied);
    tiedProxy.sort(1, Qt::AscendingOrder);
    checkNames(proxyNames(tiedProxy, QModelIndex()),
               {QStringLiteral("x.txt"), QStringLiteral("y.txt")}, "tied sizes start by name");
    tied.rename(sourceIndexByName(tied, QStringLiteral("y.txt")), QStringLiteral("0.txt"));
    checkNames(proxyNames(tiedProxy, QModelIndex()),
               {QStringLiteral("0.txt"), QStringLiteral("x.txt")},
               "a rename re-ranks the name tie-break of the active column");

    // A newly arrived row (external file creation) is ranked in place.
    FakeEntryModel arriving;
    arriving.setEntries({
        {QStringLiteral("p.txt"), false, 5, at(1000)},
        {QStringLiteral("q.txt"), false, 5, at(1000)},
    });
    NameOrderProxyModel arrivingProxy;
    arrivingProxy.setSourceModel(&arriving);
    wireProxy(arrivingProxy, arriving);
    arrivingProxy.sort(1, Qt::AscendingOrder);
    arriving.addChild(QModelIndex(), QStringLiteral("0-new.txt"), false);
    checkNames(proxyNames(arrivingProxy, QModelIndex()),
               {QStringLiteral("0-new.txt"), QStringLiteral("p.txt"), QStringLiteral("q.txt")},
               "an inserted row is ranked by its key, not appended");
}

// ---------------------------------------------------------------------------
// B5: a real QFileSystemModel classifies the disposable fixture the way the
// documented Linux mapping requires.
// ---------------------------------------------------------------------------
void testFileSystemModelClassifiesEntriesLikeTheDocumentedMapping()
{
    using files::core::prioritizeFilesOrFolders;
    QTemporaryDir temp;
    check(temp.isValid(), "classification fixture directory is created");
    QString error;
    check(createClassificationFixture(temp.path(), &error), error);

    QFileSystemModel model;
    const QModelIndex rootIndex = model.setRootPath(temp.path());
    // The broken symlink is deliberately not part of this count: QFileSystemModel
    // classifies it as QDir::System (exists() == false && isSymLink()) and the
    // model's default filter (AllEntries | NoDotAndDotDot | AllDirs) hides system
    // entries, so it is never listed and never reaches the grouping predicate.
    // The Windows reference still lists a broken .lnk as a shortcut item, so
    // this is a stated Linux/Qt difference — see the parity slice document.
    check(waitForRows(model, rootIndex, 4), "the classification fixture is populated");

    const QModelIndex plain = indexByFileName(model, rootIndex, QStringLiteral("plain.txt"));
    const QModelIndex dir = indexByFileName(model, rootIndex, QStringLiteral("real-dir"));
    const QModelIndex linkToDir = indexByFileName(model, rootIndex, QStringLiteral("link-to-dir"));
    const QModelIndex linkToPlain =
        indexByFileName(model, rootIndex, QStringLiteral("link-to-plain"));
    check(plain.isValid() && dir.isValid() && linkToDir.isValid() && linkToPlain.isValid(),
          "every listed classification fixture entry is found");
    if (!plain.isValid() || !dir.isValid() || !linkToDir.isValid() || !linkToPlain.isValid())
        return;

    check(!model.isDir(plain), "a plain file is not a directory");
    check(model.isDir(dir), "a directory is a directory");
    // The documented Linux mapping (D2): a symlink is classified by what it
    // points at for grouping purposes; POSIX symlinks are not IsShortcut.
    check(model.isDir(linkToDir),
          "Linux: a symlink to a directory is classified as a directory entry");
    check(!model.isDir(linkToPlain), "Linux: a symlink to a file is classified as a file");

    // The broken symlink is absent from the model (see the count above) and
    // QFileSystemModel::isDir() answers true for an invalid index, so it must
    // be judged from the file system, not from a missing row.
    const QModelIndex broken = indexByFileName(model, rootIndex, QStringLiteral("broken-link"));
    check(!broken.isValid(), "QFileSystemModel does not list the broken symlink");
    const QFileInfo brokenInfo(temp.filePath(QStringLiteral("broken-link")));
    check(brokenInfo.isSymLink() && !brokenInfo.isDir(),
          "a broken symlink is a link, not a directory, at the file-system level");
    check(prioritizeFilesOrFolders(brokenInfo.isDir()),
          "classified by its own type a broken symlink would group with files");

    // Through the reference concept: symlink-to-dir groups with directories,
    // everything else with files. Stated Linux difference (B5): the Windows
    // reference wraps NTFS symlinks and .lnk/.url links in ShortcutItem, so
    // IsShortcut groups *those* with files — POSIX symlinks are deliberately
    // not mapped onto IsShortcut; see item_classification.h and
    // docs/OMARCHY-SORT-PARITY-SLICE.md.
    check(!prioritizeFilesOrFolders(model.isDir(linkToDir)),
          "the symlink to a directory groups with directories (D2 mapping)");
    check(prioritizeFilesOrFolders(model.isDir(plain)),
          "the plain file groups with files");
    check(prioritizeFilesOrFolders(model.isDir(linkToPlain)),
          "the symlink to a file groups with files");
}

// ---------------------------------------------------------------------------
// B1/B2/B3/B9 end to end: the proxy ranks a real QFileSystemModel's raw
// properties on a disposable tree, and an external file plus a rename land in
// the right positions without a manual refresh.
// ---------------------------------------------------------------------------
void testFileSystemModelColumnOrderEndToEnd()
{
    using files::core::NameOrderProxyModel;
    QTemporaryDir temp;
    check(temp.isValid(), "ordering fixture directory is created");
    QString error;
    check(createSortFixture(temp.path(), &error), error);

    QFileSystemModel model;
    model.setReadOnly(false);
    NameOrderProxyModel proxy;
    proxy.setNameProviders(
        [&model](const QModelIndex &index) { return model.fileName(index); },
        [&model](const QModelIndex &index) { return model.isDir(index); });
    proxy.setSortKeyProviders(
        [&model](const QModelIndex &index) { return model.fileInfo(index).size(); },
        [&model](const QModelIndex &index) { return model.lastModified(index); });
    proxy.setSourceModel(&model);
    // Same wiring as main.cpp: QFileSystemModel's rename emits only
    // fileRenamed, and the rename changes the tie-break of every column.
    QObject::connect(&model, &QFileSystemModel::fileRenamed, &proxy,
                     &NameOrderProxyModel::handleNamesChanged);

    const QModelIndex rootIndex = model.setRootPath(temp.path());
    check(waitForRows(model, rootIndex, 6), "the ordering fixture is populated");

    // QFileSystemModel's invisible root holds the filesystem root ("/"), not
    // the fixture: the fixture's contents live one level down, so every order
    // read below uses the proxy index that maps the fixture root — the same
    // level the view shows after setRootIndex.
    //
    // It must be a QPersistentModelIndex: QFileSystemModel sorts itself
    // asynchronously (setRootPath queues a delayed sort), and that source
    // layoutChanged makes QSortFilterProxyModel drop every Mapping behind its
    // plain indexes. A captured plain proxy index would dangle — exactly what
    // QAbstractItemViewPrivate::root avoids by storing a persistent index.
    const QPersistentModelIndex proxyRoot = proxy.mapFromSource(rootIndex);
    check(proxyRoot.isValid(), "the proxy maps the fixture root");

    const auto visible = [&proxy, &proxyRoot]() {
        return proxyNames(proxy, QModelIndex(proxyRoot));
    };
    const auto expect = [&](int column, bool descending, const QString &what) {
        checkNames(visible(),
                   expectedFixtureOrder(readSortFixture(temp.path()), column, descending), what);
    };

    proxy.sort(0, Qt::AscendingOrder);
    expect(0, false, "name ascending matches the reference oracle on a real model");

    proxy.sort(1, Qt::AscendingOrder);
    expect(1, false, "size ascending matches the byte-based reference oracle");

    proxy.sort(1, Qt::DescendingOrder);
    expect(1, true, "size descending matches the byte-based reference oracle");

    proxy.sort(3, Qt::AscendingOrder);
    expect(3, false, "date ascending matches the timestamp reference oracle");

    proxy.sort(3, Qt::DescendingOrder);
    expect(3, true, "date descending matches the timestamp reference oracle");

    // Index mapping stays exact after every migrated-column sort, including
    // the duplicate-size/duplicate-timestamp pairs (B8).
    for (int column : {1, 3}) {
        proxy.sort(column, Qt::AscendingOrder);
        for (int row = 0; row < proxy.rowCount(proxyRoot); ++row) {
            const QModelIndex proxyIndex = proxy.index(row, 0, proxyRoot);
            const QModelIndex sourceIndex = proxy.mapToSource(proxyIndex);
            check(sourceIndex.data().toString() == proxyIndex.data().toString(),
                  QStringLiteral("column %1 row %2 maps to its own item").arg(column).arg(row));
            check(proxy.mapFromSource(sourceIndex) == proxyIndex,
                  QStringLiteral("column %1 row %2 round-trips").arg(column).arg(row));
        }
    }

    // Rename through the model re-ranks under the active Size sort (B9).
    // QFileSystemModel renames via setData(EditRole) and reports it through
    // fileRenamed, which is wired to handleNamesChanged above.
    proxy.sort(1, Qt::AscendingOrder);
    const QModelIndex big = indexByFileName(model, rootIndex, QStringLiteral("big.txt"));
    check(big.isValid(), "big.txt exists before the rename");
    check(model.setData(big, QStringLiteral("aaa.txt"), Qt::EditRole),
          "rename through the model succeeds");
    check(waitFor([&]() { return visible() == expectedFixtureOrder(readSortFixture(temp.path()), 1, false); }),
          "the renamed item lands in its new size-sort position");

    // An externally created file appears in the right position by itself (B9):
    // rowsInserted invalidates the ranks and the new key is ranked in place.
    QFile external(temp.filePath(QStringLiteral("medium.txt")));
    check(external.open(QIODevice::WriteOnly), "external file can be created");
    external.write(QByteArray(50, 'x'));
    external.close();
    check(waitFor([&]() { return model.rowCount(rootIndex) == 7; }),
          "the externally created file is picked up");
    check(waitFor([&]() { return visible() == expectedFixtureOrder(readSortFixture(temp.path()), 1, false); }),
          "the externally created file lands in its sorted position");
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testGroupingPredicateMatchesTheReferenceConcept();
    testSizeAscendingAndDescending();
    testDateModifiedAscendingAndDescending();
    testDirectorySizeKeyIsZeroLikeTheReference();
    testColumnTiesUseNaturalNameOrder();
    testMigratedColumnsShareTheNameOrderingCore();
    testTypeColumnKeepsSourceOrder();
    testIndexMappingSelectionAndRenameAfterMigratedSort();
    testKeyChangesReRankMigratedColumns();
    testFileSystemModelClassifiesEntriesLikeTheDocumentedMapping();
    testFileSystemModelColumnOrderEndToEnd();

    if (g_failures == 0) {
        out() << "PASS: sort parity for non-name columns and classification\n";
        out().flush();
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    out().flush();
    return 1;
}
