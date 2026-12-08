// Copyright (c) Files Community. Licensed under the MIT License.
//
// Widget-level end-to-end for sort parity: a real QFileSystemModel behind the
// batch-ranked proxy and a QTableView, driven through the header exactly as a
// user click drives it, against a disposable QTemporaryDir. This mirrors the
// wiring in linux/src/main.cpp. Runs headlessly on the offscreen platform
// (QT_QPA_PLATFORM=offscreen, defaulted here for manual runs).

#include "../src/core/name_order_proxy_model.h"
#include "sort_fixture.h"

#include <QApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFileSystemModel>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QStringList>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextStream>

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

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 10000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs)
        QCoreApplication::processEvents(QEventLoop::AllEvents, 25);
    return condition();
}

// The order the user currently sees, read through the view's model.
QStringList displayedNames(QTableView &view)
{
    QStringList names;
    const QAbstractItemModel *model = view.model();
    for (int row = 0; row < model->rowCount(view.rootIndex()); ++row)
        names.append(model->index(row, 0, view.rootIndex()).data(Qt::DisplayRole).toString());
    return names;
}

} // namespace

int main(int argc, char *argv[])
{
    // A manual run without the CTest environment must still be headless.
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    QTemporaryDir temp;
    if (!temp.isValid()) {
        out() << "FAIL: could not create a temporary fixture\n";
        out().flush();
        return 1;
    }
    QString error;
    if (!createSortFixture(temp.path(), &error)) {
        out() << "FAIL: " << error << '\n';
        out().flush();
        return 1;
    }

    // The same wiring as ShellPane in main.cpp.
    QFileSystemModel model;
    model.setReadOnly(false);
    files::core::NameOrderProxyModel proxy;
    proxy.setNameProviders(
        [&model](const QModelIndex &index) { return model.fileName(index); },
        [&model](const QModelIndex &index) { return model.isDir(index); });
    proxy.setSortKeyProviders(
        [&model](const QModelIndex &index) { return model.fileInfo(index).size(); },
        [&model](const QModelIndex &index) { return model.lastModified(index); });
    proxy.setSourceModel(&model);
    QObject::connect(&model, &QFileSystemModel::fileRenamed, &proxy,
                     &files::core::NameOrderProxyModel::handleNamesChanged);

    QTableView view;
    view.setSortingEnabled(true);
    view.setSelectionBehavior(QAbstractItemView::SelectRows);
    view.setSelectionMode(QAbstractItemView::ExtendedSelection);
    view.setModel(&proxy);

    const QModelIndex sourceRoot = model.setRootPath(temp.path());
    view.setRootIndex(proxy.mapFromSource(sourceRoot));
    check(waitFor([&]() { return proxy.rowCount(view.rootIndex()) == 6; }),
          "the fixture is populated behind the view");

    const auto expect = [&](int column, bool descending, const QString &what) {
        checkNames(displayedNames(view),
                   expectedFixtureOrder(readSortFixture(temp.path()), column, descending), what);
    };

    // Drive every column through the header, the way QTableView responds to a
    // user click (sortByColumn -> sortIndicator -> model->sort).
    view.sortByColumn(0, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    expect(0, false, "Name ascending through the view header");

    view.sortByColumn(1, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    expect(1, false, "Size ascending through the view header");
    check(proxy.sortOrder() == Qt::AscendingOrder,
          "internal Qt comparison stays ascending while Size is sorted");
    check(proxy.requestedSortOrder() == Qt::AscendingOrder,
          "requestedSortOrder reports what the header asked for");

    view.sortByColumn(1, Qt::DescendingOrder);
    QCoreApplication::processEvents();
    expect(1, true, "Size descending through the view header");
    check(proxy.sortOrder() == Qt::AscendingOrder,
          "descending is encoded in the ranks, not in Qt's comparison");

    view.sortByColumn(3, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    expect(3, false, "Date modified ascending through the view header");

    view.sortByColumn(3, Qt::DescendingOrder);
    QCoreApplication::processEvents();
    expect(3, true, "Date modified descending through the view header");

    // The Type column is not migrated: the view must show the source model's
    // own ordering, exactly as before this proxy existed (B7).
    view.sortByColumn(2, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    QStringList sourceOrder;
    for (int row = 0; row < model.rowCount(sourceRoot); ++row)
        sourceOrder.append(model.fileName(model.index(row, 0, sourceRoot)));
    checkNames(displayedNames(view), sourceOrder,
               "Type column mirrors the source model's own order");

    // Selection survives a migrated-column re-sort, and the mapping resolves
    // to the item the user selected (B8).
    view.sortByColumn(1, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    const QStringList before = displayedNames(view);
    const int selectedRow = before.indexOf(QStringLiteral("mid.txt"));
    check(selectedRow >= 0, "mid.txt is visible under the Size sort");
    const QModelIndex selected = view.model()->index(selectedRow, 0, view.rootIndex());
    view.selectionModel()->select(selected,
                                  QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
    view.sortByColumn(1, Qt::DescendingOrder);
    QCoreApplication::processEvents();
    const QModelIndexList selectedRows = view.selectionModel()->selectedRows(0);
    check(selectedRows.size() == 1, "selection survives the Size re-sort");
    if (selectedRows.size() == 1) {
        check(selectedRows.constFirst().data().toString() == QStringLiteral("mid.txt"),
              "selection still points at mid.txt");
        check(proxy.mapToSource(selectedRows.constFirst()).data().toString()
                  == QStringLiteral("mid.txt"),
              "the mapped index is still the selected item");
    }

    // A rename through the model re-ranks the view (fileRenamed -> re-rank),
    // so the visible Size order matches the on-disk state again (B9). Sort
    // ascending first so the expectation below matches the active direction.
    view.sortByColumn(1, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    expect(1, false, "Size ascending is restored before the rename");
    const QModelIndex big = [&]() {
        for (int row = 0; row < model.rowCount(sourceRoot); ++row) {
            const QModelIndex index = model.index(row, 0, sourceRoot);
            if (model.fileName(index) == QStringLiteral("big.txt"))
                return index;
        }
        return QModelIndex();
    }();
    check(big.isValid(), "big.txt exists before the rename");
    check(model.setData(big, QStringLiteral("aaa.txt"), Qt::EditRole),
          "rename through the model succeeds");
    const bool renamedOrderOk = waitFor([&]() {
        return displayedNames(view)
               == expectedFixtureOrder(readSortFixture(temp.path()), 1, false);
    });
    if (!renamedOrderOk) {
        ++g_failures;
        out() << "FAIL: the view shows the renamed item in its new Size-sort position"
              << "\n  view root valid=" << view.rootIndex().isValid()
              << "\n  expected: "
              << expectedFixtureOrder(readSortFixture(temp.path()), 1, false).join(QStringLiteral(", "))
              << "\n  actual:   " << displayedNames(view).join(QStringLiteral(", ")) << '\n';
    }

    if (g_failures == 0) {
        out() << "PASS: sort parity view end-to-end (offscreen)\n";
        out().flush();
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    out().flush();
    return 1;
}
