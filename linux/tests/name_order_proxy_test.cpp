// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused tests for the batch-ranked Name proxy used by the Details view.
// Everything here runs against an in-memory model; no user files are read or
// written.

#include "../src/core/name_order_proxy_model.h"
#include "fake_entry_model.h"

#include <QCoreApplication>
#include <QItemSelectionModel>

#include <QStringList>
#include <QTextStream>

#include <algorithm>
#include <vector>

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

void wireFiles(files::core::NameOrderProxyModel &proxy, FakeEntryModel &model)
{
    proxy.setNameProviders([&model](const QModelIndex &index) { return model.nameAt(index); },
                           [&model](const QModelIndex &index) { return model.directoryAt(index); });
}

void testDirectoriesFirstBothDirections()
{
    FakeEntryModel model;
    model.setTree({QStringLiteral("zeta.txt"), QStringLiteral("Folder B"), QStringLiteral("alpha.txt"),
                   QStringLiteral("Folder A")},
                  {false, true, false, true});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);

    proxy.sort(0, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder A"), QStringLiteral("Folder B"), QStringLiteral("alpha.txt"),
                QStringLiteral("zeta.txt")},
               "ascending keeps directories first and sorts names");

    proxy.sort(0, Qt::DescendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder B"), QStringLiteral("Folder A"), QStringLiteral("zeta.txt"),
                QStringLiteral("alpha.txt")},
               "descending reverses names but keeps directories first");

    check(proxy.requestedSortOrder() == Qt::DescendingOrder, "requested order is remembered");
    // Qt is always given an ascending comparison; descending lives in the ranks.
    check(proxy.sortOrder() == Qt::AscendingOrder, "internal Qt comparison stays ascending");
}

void testMatchesCoreOrdering()
{
    const QStringList names = {QStringLiteral("file10.txt"), QStringLiteral("file2.txt"),
                               QStringLiteral("File2.txt"), QStringLiteral("file033.txt"),
                               QStringLiteral("file33.txt"), QStringLiteral("a-b"), QStringLiteral("a_b"),
                               QStringLiteral("x.10"), QStringLiteral("x.2"), QStringLiteral(".hidden"),
                               QStringLiteral("Folder")};
    FakeEntryModel model;
    model.setTree(names, {false, false, false, false, false, false, false, false, false, false, true});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);

    const QStringList viaProxy = proxyNames(proxy, QModelIndex());
    const QStringList viaCore = proxy.orderedNames(QModelIndex());
    checkNames(viaProxy, viaCore, "view order equals the core's batch order");
    check(viaProxy.constFirst() == QStringLiteral("Folder"), "directory leads the ascending order");
    check(viaProxy.indexOf(QStringLiteral("file2.txt")) < viaProxy.indexOf(QStringLiteral("file10.txt")),
          "numeric runs compare naturally");

    // The order must not depend on the order the filesystem reported entries in.
    const QStringList expected = viaProxy;
    for (int rotation = 1; rotation < names.size(); ++rotation) {
        QStringList rotatedNames;
        QVector<bool> rotatedDirs;
        for (int i = 0; i < names.size(); ++i) {
            const int source = (i + rotation) % names.size();
            rotatedNames.append(names.at(source));
            rotatedDirs.append(source == names.size() - 1);
        }
        FakeEntryModel rotated;
        rotated.setTree(rotatedNames, rotatedDirs);
        files::core::NameOrderProxyModel rotatedProxy;
        rotatedProxy.setSourceModel(&rotated);
        wireFiles(rotatedProxy, rotated);
        rotatedProxy.sort(0, Qt::AscendingOrder);
        checkNames(proxyNames(rotatedProxy, QModelIndex()), expected,
                   QStringLiteral("deterministic for input rotation %1").arg(rotation));
    }
}

void testCaseOnlyDuplicatesAreDeterministic()
{
    // Linux allows both names in one directory. The exact-name tie-break must
    // decide, not the incoming order.
    FakeEntryModel first;
    first.setTree({QStringLiteral("alpha"), QStringLiteral("Alpha")}, {false, false});
    files::core::NameOrderProxyModel firstProxy;
    firstProxy.setSourceModel(&first);
    wireFiles(firstProxy, first);
    firstProxy.sort(0, Qt::AscendingOrder);

    FakeEntryModel second;
    second.setTree({QStringLiteral("Alpha"), QStringLiteral("alpha")}, {false, false});
    files::core::NameOrderProxyModel secondProxy;
    secondProxy.setSourceModel(&second);
    wireFiles(secondProxy, second);
    secondProxy.sort(0, Qt::AscendingOrder);

    checkNames(proxyNames(firstProxy, QModelIndex()), proxyNames(secondProxy, QModelIndex()),
               "case-only duplicates order identically regardless of input order");
}

void testSeparatorNamesAreDeterministic()
{
    // The reference comparison pairs '-' and '_' before comparing them, which
    // can make the relation non-transitive depending on how the active locale
    // orders punctuation. Whether a concrete cycle exists is locale-specific,
    // so this test asserts the property the design actually depends on: the
    // batch result is deterministic and independent of input order.
    const QStringList names = {QStringLiteral("_"), QStringLiteral("_a"), QStringLiteral("-b"),
                               QStringLiteral("a-b"), QStringLiteral("a_b")};

    QStringList expected;
    std::vector<int> permutation(names.size());
    for (int i = 0; i < names.size(); ++i)
        permutation[static_cast<std::size_t>(i)] = i;

    int checked = 0;
    do {
        QStringList permuted;
        for (int i : permutation)
            permuted.append(names.at(i));

        FakeEntryModel model;
        QVector<bool> directories(permuted.size(), false);
        model.setTree(permuted, directories);
        files::core::NameOrderProxyModel proxy;
        proxy.setSourceModel(&model);
        wireFiles(proxy, model);
        proxy.sort(0, Qt::AscendingOrder);

        const QStringList actual = proxyNames(proxy, QModelIndex());
        check(actual.size() == names.size(), "no separator name is lost");
        // The view order must be exactly the core's order.
        checkNames(actual, proxy.orderedNames(QModelIndex()),
                   "separator names follow the core order exactly");
        if (expected.isEmpty())
            expected = actual;
        else
            checkNames(actual, expected,
                       QStringLiteral("separator names are permutation-independent (%1)").arg(++checked));
    } while (std::next_permutation(permutation.begin(), permutation.end()));
}

void testIndexMappingAfterSort()
{
    FakeEntryModel model;
    model.setTree({QStringLiteral("c.txt"), QStringLiteral("Folder"), QStringLiteral("a.txt"),
                   QStringLiteral("b.txt")},
                  {false, true, false, false});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);

    // Every proxy row must map to the item that displays the same name, both
    // ways. Rename, trash, and navigation all rely on this.
    for (int row = 0; row < proxy.rowCount(); ++row) {
        const QModelIndex proxyIndex = proxy.index(row, 0);
        const QModelIndex sourceIndex = proxy.mapToSource(proxyIndex);
        check(sourceIndex.isValid(), QStringLiteral("proxy row %1 maps to source").arg(row));
        check(sourceIndex.data().toString() == proxyIndex.data().toString(),
              QStringLiteral("proxy row %1 maps to the same item").arg(row));
        check(proxy.mapFromSource(sourceIndex) == proxyIndex,
              QStringLiteral("source row %1 round-trips").arg(row));
        check(sourceIndex.flags().testFlag(Qt::ItemIsEnabled),
              QStringLiteral("mapped source index keeps its flags for row %1").arg(row));
    }

    // The directory must still be recognisable as a directory after mapping,
    // which is what keeps activation navigating into it.
    const QModelIndex folderProxy = proxy.index(0, 0);
    check(proxy.mapToSource(folderProxy).data().toString() == QStringLiteral("Folder"),
          "the leading row is the folder");
    check(model.directoryAt(proxy.mapToSource(folderProxy)), "mapped index is still a directory");

    // Selection must survive on the correct item after a re-sort.
    QItemSelectionModel selection(&proxy);
    const QModelIndex selected = proxy.index(2, 0);
    const QString selectedName = selected.data().toString();
    selection.select(selected, QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    proxy.sort(0, Qt::DescendingOrder);
    const QModelIndexList selectedRows = selection.selectedRows(0);
    check(selectedRows.size() == 1, "selection survives a re-sort");
    if (selectedRows.size() == 1) {
        check(selectedRows.constFirst().data().toString() == selectedName,
              "selection still points at the same item after re-sorting");
        check(model.directoryAt(proxy.mapToSource(selectedRows.constFirst()))
                  == false,
              "selection maps to a file, not to its neighbour");
    }
}

void testInsertRemoveAndRename()
{
    FakeEntryModel model;
    model.setTree({QStringLiteral("a.txt"), QStringLiteral("c.txt")}, {false, false});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()), {QStringLiteral("a.txt"), QStringLiteral("c.txt")},
               "initial order");

    model.addChild(QModelIndex(), QStringLiteral("b.txt"), false);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("a.txt"), QStringLiteral("b.txt"), QStringLiteral("c.txt")},
               "an inserted row is ranked in the right place");

    // Deleting through the proxy must remove the item the user selected.
    const int row = proxyNames(proxy, QModelIndex()).indexOf(QStringLiteral("b.txt"));
    const QModelIndex proxyIndex = proxy.index(row, 0);
    const QModelIndex sourceIndex = proxy.mapToSource(proxyIndex);
    check(sourceIndex.data().toString() == QStringLiteral("b.txt"),
          "trash target maps to the selected name");
    model.removeRow(sourceIndex);
    checkNames(proxyNames(proxy, QModelIndex()), {QStringLiteral("a.txt"), QStringLiteral("c.txt")},
               "a removed row disappears from the proxy");

    // A rename must re-rank, not keep the old position.
    const QModelIndex last = proxy.mapToSource(proxy.index(1, 0));
    check(last.data().toString() == QStringLiteral("c.txt"), "rename target is the expected item");
    model.rename(last, QStringLiteral("0.txt"));
    checkNames(proxyNames(proxy, QModelIndex()), {QStringLiteral("0.txt"), QStringLiteral("a.txt")},
               "a rename is re-ranked");
}

void testNestedLevelsKeepTheirOwnOrder()
{
    FakeEntryModel model;
    model.setTree({QStringLiteral("b"), QStringLiteral("Folder")}, {false, true});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);

    const QModelIndex folderProxy = proxy.index(0, 0);
    check(model.directoryAt(proxy.mapToSource(folderProxy)), "first row is the folder");
    model.addChild(proxy.mapToSource(folderProxy), QStringLiteral("z.txt"), false);
    model.addChild(proxy.mapToSource(folderProxy), QStringLiteral("a.txt"), false);

    // Child levels are ranked independently, lazily, when first shown.
    checkNames(proxyNames(proxy, folderProxy), {QStringLiteral("a.txt"), QStringLiteral("z.txt")},
               "child level is ordered by the same batch rule");
    check(proxy.parent(folderProxy) == QModelIndex(), "child level reports the root as parent");
    check(proxy.rowCount(folderProxy) == 2, "child level row count");
    check(proxy.mapToSource(proxy.index(0, 0, folderProxy)).data().toString() == QStringLiteral("a.txt"),
          "nested index mapping is correct");
    check(proxy.rankedLevelCount() >= 2, "both levels are ranked");
}

void testLayoutChangeAndResetInvalidateRanks()
{
    FakeEntryModel model;
    model.setTree({QStringLiteral("d"), QStringLiteral("b"), QStringLiteral("c")}, {false, false, false});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("d")}, "initial ranking");

    // Simulates QFileSystemModel's own delayed external-change re-sort.
    model.reverseChildren(QModelIndex());
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("b"), QStringLiteral("c"), QStringLiteral("d")},
               "a source layout change does not leave stale ranks behind");

    // A model reset behaves like a freshly populated directory.
    model.setTree({QStringLiteral("x"), QStringLiteral("Folder"), QStringLiteral("y")},
                  {false, true, false});
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("Folder"), QStringLiteral("x"), QStringLiteral("y")},
               "a model reset re-ranks with directories first");
}

void testNonNameColumnsAreNotMigrated()
{
    FakeEntryModel model;
    model.setTree({QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("b")},
                  {false, false, false});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);

    proxy.sort(2, Qt::DescendingOrder);
    // The proxy mirrors the source order for other columns; it must not apply
    // the name ranking there.
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("c"), QStringLiteral("a"), QStringLiteral("b")},
               "another column falls back to the source order");
    // Name sort is still available afterwards.
    proxy.sort(0, Qt::AscendingOrder);
    checkNames(proxyNames(proxy, QModelIndex()),
               {QStringLiteral("a"), QStringLiteral("b"), QStringLiteral("c")},
               "returning to the name column works after another column");
}

void testRemovedDirectoryDoesNotLeakIntoRootRanks()
{
    // A cached key for a deleted directory becomes an invalid persistent index,
    // and Qt compares invalid persistent indexes equal to the root. Without the
    // separate root cache that would let the deleted level's ranks answer for
    // the root. Structural changes clear both caches, and this pins that down.
    FakeEntryModel model;
    model.setTree({QStringLiteral("b"), QStringLiteral("Folder"), QStringLiteral("a")},
                  {false, true, false});

    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);

    const QStringList rootBefore = proxyNames(proxy, QModelIndex());
    checkNames(rootBefore, {QStringLiteral("Folder"), QStringLiteral("a"), QStringLiteral("b")},
               "root order before removal");

    // Rank the child level, then delete the directory it belongs to.
    const QModelIndex folderProxy = proxy.index(0, 0);
    model.addChild(proxy.mapToSource(folderProxy), QStringLiteral("inner"), false);
    check(proxy.rowCount(folderProxy) == 1, "child level is ranked before removal");
    model.removeRow(proxy.mapToSource(folderProxy));

    checkNames(proxyNames(proxy, QModelIndex()), {QStringLiteral("a"), QStringLiteral("b")},
               "root re-ranks after the directory is deleted");
    check(proxy.rowCount(QModelIndex()) == 2, "row count matches the remaining entries");
    for (int row = 0; row < proxy.rowCount(QModelIndex()); ++row) {
        check(proxy.mapToSource(proxy.index(row, 0)).data().toString()
                  == proxy.index(row, 0).data().toString(),
              QStringLiteral("root row %1 still maps to its own item").arg(row));
    }
}

void testEmptyAndSingleEntry()
{
    FakeEntryModel empty;
    empty.setTree({}, {});
    files::core::NameOrderProxyModel emptyProxy;
    emptyProxy.setSourceModel(&empty);
    wireFiles(emptyProxy, empty);
    emptyProxy.sort(0, Qt::AscendingOrder);
    check(emptyProxy.rowCount() == 0, "empty directory has no rows");
    check(emptyProxy.index(0, 0).isValid() == false, "no index in an empty directory");

    FakeEntryModel single;
    single.setTree({QStringLiteral("only")}, {false});
    files::core::NameOrderProxyModel singleProxy;
    singleProxy.setSourceModel(&single);
    wireFiles(singleProxy, single);
    singleProxy.sort(0, Qt::DescendingOrder);
    checkNames(proxyNames(singleProxy, QModelIndex()), {QStringLiteral("only")},
               "single entry is stable in both directions");
}

void testUnicodeAndPunctuation()
{
    FakeEntryModel model;
    model.setTree({QStringLiteral("éclair"), QStringLiteral("Zebra"), QStringLiteral("_underscore"),
                   QStringLiteral("-dash"), QStringLiteral("apple")},
                  {false, false, false, false, false});
    files::core::NameOrderProxyModel proxy;
    proxy.setSourceModel(&model);
    wireFiles(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);
    check(proxy.rowCount() == 5, "all Unicode/punctuation names are kept");
    // Ordering here is whatever the active locale collation produces; the test
    // only requires the core and the view to agree and every name to survive.
    checkNames(proxyNames(proxy, QModelIndex()), proxy.orderedNames(QModelIndex()),
               "Unicode and punctuation follow the core order exactly");
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testDirectoriesFirstBothDirections();
    testMatchesCoreOrdering();
    testCaseOnlyDuplicatesAreDeterministic();
    testSeparatorNamesAreDeterministic();
    testIndexMappingAfterSort();
    testInsertRemoveAndRename();
    testNestedLevelsKeepTheirOwnOrder();
    testLayoutChangeAndResetInvalidateRanks();
    testNonNameColumnsAreNotMigrated();
    testRemovedDirectoryDoesNotLeakIntoRootRanks();
    testEmptyAndSingleEntry();
    testUnicodeAndPunctuation();

    if (g_failures == 0) {
        out() << "PASS: name order proxy model\n";
        out().flush();
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    out().flush();
    return 1;
}
