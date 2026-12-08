// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 4 — end-to-end headless & offscreen widget tests for
// `FsEntryModel` + `NameOrderProxyModel` + `DirectoryWatcher` +
// `discoverMounts()` + `renameItem` / `trashItem`.
//
// Runs headlessly (`QT_QPA_PLATFORM=offscreen`) strictly against disposable
// `QTemporaryDir` trees (including an isolated `XDG_DATA_HOME` Trash directory)
// and synthetic `mountinfo` documents plus one read-only `discoverMounts()`
// smoke check. Never touches user home directories or real system Trash.

#include "../src/core/fs_entry_model.h"
#include "../src/core/name_order_proxy_model.h"
#include "../src/fs/directory_enumeration.h"
#include "../src/fs/directory_watcher.h"
#include "../src/fs/entry_metadata.h"
#include "../src/fs/file_operations.h"
#include "../src/fs/mount_discovery.h"
#include "../src/fs/path_semantics.h"
#include "sort_fixture.h"

#include <QApplication>
#include <QBrush>
#include <QColor>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QFileDevice>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QListWidget>
#include <QPalette>
#include <QStringList>
#include <QTableView>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>

#include <sys/inotify.h>
#include <unistd.h>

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

template <typename A, typename B>
void checkEqual(const A &actual, const B &expected, const QString &what)
{
    if (!(actual == expected)) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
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

bool waitFor(const std::function<bool()> &condition, int timeoutMs = 3000)
{
    QElapsedTimer timer;
    timer.start();
    while (!condition() && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        if (!condition())
            QThread::msleep(5);
    }
    return condition();
}

struct SignalCounters {
    int resets = 0;
    int inserts = 0;
    int removes = 0;
    int dataChanges = 0;
    int renameFailures = 0;

    void clear()
    {
        resets = 0;
        inserts = 0;
        removes = 0;
        dataChanges = 0;
        renameFailures = 0;
    }

    void attach(files::core::FsEntryModel &model)
    {
        QObject::connect(&model, &QAbstractItemModel::modelReset,
                         &model, [this]() { ++resets; });
        QObject::connect(&model, &QAbstractItemModel::rowsInserted,
                         &model, [this]() { ++inserts; });
        QObject::connect(&model, &QAbstractItemModel::rowsRemoved,
                         &model, [this]() { ++removes; });
        QObject::connect(&model, &QAbstractItemModel::dataChanged,
                         &model, [this]() { ++dataChanges; });
        QObject::connect(&model, &files::core::FsEntryModel::renameFailed,
                         &model, [this]() { ++renameFailures; });
    }
};

void wireProxy(files::core::NameOrderProxyModel &proxy, files::core::FsEntryModel &model)
{
    proxy.setNameProviders(
        [&model](const QModelIndex &index) { return model.fileName(index); },
        [&model](const QModelIndex &index) { return model.isDir(index); });
    proxy.setSortKeyProviders(
        [&model](const QModelIndex &index) { return model.sizeBytes(index); },
        [&model](const QModelIndex &index) { return model.lastModified(index); });
    proxy.setSourceModel(&model);
}

QStringList displayedNames(const QAbstractItemModel &model)
{
    QStringList names;
    names.reserve(model.rowCount());
    for (int row = 0; row < model.rowCount(); ++row)
        names.append(model.index(row, 0).data(Qt::DisplayRole).toString());
    return names;
}

bool writeBytes(const QString &path, const QByteArray &bytes,
                const QDateTime &mtime = QDateTime())
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    if (file.write(bytes) != bytes.size())
        return false;
    if (!file.flush())
        return false;
    if (mtime.isValid() && !file.setFileTime(mtime, QFileDevice::FileModificationTime))
        return false;
    return true;
}

// ---------------------------------------------------------------------------
// C1: Details view lists fixture via listDirectory() -> FsEntryModel ->
// NameOrderProxyModel -> QTableView; Name, Size, Date modified, Type columns
// and selection mapping match reference ordering rules.
// ---------------------------------------------------------------------------
void testC1DetailsViewAndSortParity()
{
    QTemporaryDir temp;
    check(temp.isValid(), "C1 temporary fixture created");
    if (!temp.isValid())
        return;

    QString fixtureError;
    check(createSortFixture(temp.path(), &fixtureError), fixtureError);

    files::core::FsEntryModel model(temp.path());
    SignalCounters counters;
    counters.attach(model);

    files::core::NameOrderProxyModel proxy;
    wireProxy(proxy, model);

    QTableView view;
    view.setSortingEnabled(true);
    view.setSelectionBehavior(QAbstractItemView::SelectRows);
    view.setSelectionMode(QAbstractItemView::ExtendedSelection);
    view.setModel(&proxy);

    check(model.setRootPath(temp.path()), "C1 setRootPath succeeds on sort fixture");
    checkEqual(counters.resets, 1, "C1 setRootPath emits exactly one modelReset");
    checkEqual(model.rowCount(), 6, "C1 FsEntryModel lists all 6 fixture entries");
    checkEqual(model.columnCount(), 4, "C1 FsEntryModel exposes 4 Details columns");

    // Verify header titles and display roles (folder Size cell blank, file Size
    // formatted, Type non-empty, Date modified non-empty).
    checkEqual(model.headerData(0, Qt::Horizontal).toString(), QStringLiteral("Name"),
               "C1 column 0 header is Name");
    checkEqual(model.headerData(1, Qt::Horizontal).toString(), QStringLiteral("Size"),
               "C1 column 1 header is Size");
    checkEqual(model.headerData(2, Qt::Horizontal).toString(), QStringLiteral("Type"),
               "C1 column 2 header is Type");
    checkEqual(model.headerData(3, Qt::Horizontal).toString(), QStringLiteral("Date modified"),
               "C1 column 3 header is Date modified");

    const int alphaFolderRow = model.rowForName(QStringLiteral("DirA"));
    const int midFileRow = model.rowForName(QStringLiteral("mid.txt"));
    check(alphaFolderRow >= 0 && midFileRow >= 0, "C1 folder and file rows located by name");
    if (alphaFolderRow >= 0 && midFileRow >= 0) {
        checkEqual(model.index(alphaFolderRow, 1).data(Qt::DisplayRole).toString(),
                   QString(), "C1 folder Size display cell is empty");
        check(!model.index(midFileRow, 1).data(Qt::DisplayRole).toString().isEmpty(),
              "C1 file Size display cell is non-empty");
        check(!model.index(midFileRow, 2).data(Qt::DisplayRole).toString().isEmpty(),
              "C1 file Type display cell is non-empty");
        check(!model.index(midFileRow, 3).data(Qt::DisplayRole).toString().isEmpty(),
              "C1 file Date modified display cell is non-empty");
    }

    const auto expectOrder = [&](int column, bool descending, const QString &what) {
        checkNames(displayedNames(proxy),
                   expectedFixtureOrder(readSortFixture(temp.path()), column, descending),
                   what);
    };

    view.sortByColumn(0, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    expectOrder(0, false, "C1 Name ascending matches reference oracle");

    view.sortByColumn(0, Qt::DescendingOrder);
    QCoreApplication::processEvents();
    expectOrder(0, true, "C1 Name descending keeps folders first and reverses names");

    view.sortByColumn(1, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    expectOrder(1, false, "C1 Size ascending matches byte-based reference oracle");

    view.sortByColumn(1, Qt::DescendingOrder);
    QCoreApplication::processEvents();
    expectOrder(1, true, "C1 Size descending matches byte-based reference oracle");

    view.sortByColumn(3, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    expectOrder(3, false, "C1 Date modified ascending matches timestamp reference oracle");

    view.sortByColumn(3, Qt::DescendingOrder);
    QCoreApplication::processEvents();
    expectOrder(3, true, "C1 Date modified descending matches timestamp reference oracle");

    // Type column is unmigrated: source model owns no ordering (`sort()` is a
    // no-op), so Type mirrors `FsEntryModel`'s enumeration order (D1).
    view.sortByColumn(2, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    checkNames(displayedNames(proxy), displayedNames(model),
               "C1 Type column mirrors FsEntryModel source order");

    // Selection survives re-sorting across columns.
    view.sortByColumn(1, Qt::AscendingOrder);
    QCoreApplication::processEvents();
    const int proxyMidRow = displayedNames(proxy).indexOf(QStringLiteral("mid.txt"));
    check(proxyMidRow >= 0, "C1 mid.txt present under Size sort");
    if (proxyMidRow >= 0) {
        view.selectionModel()->select(
            proxy.index(proxyMidRow, 0),
            QItemSelectionModel::ClearAndSelect | QItemSelectionModel::Rows);
        view.sortByColumn(1, Qt::DescendingOrder);
        QCoreApplication::processEvents();
        const QModelIndexList sel = view.selectionModel()->selectedRows(0);
        checkEqual(sel.size(), 1, "C1 selection preserved across Size sort reversal");
        if (sel.size() == 1) {
            checkEqual(sel.constFirst().data().toString(), QStringLiteral("mid.txt"),
                       "C1 selected item remains mid.txt");
        }
    }
}

// ---------------------------------------------------------------------------
// C2: Live DirectoryWatcher batches update FsEntryModel + NameOrderProxyModel
// in place (Created, Modified, Renamed, MovedIn, MovedOut, Deleted),
// IN_Q_OVERFLOW reconciles without manual refresh, and navigating away and back
// re-targets the watch without leaking descriptors, plus WatchInvalidated
// recovery re-adds the watch.
// ---------------------------------------------------------------------------
void testC2LiveUpdatesOverflowAndNavigationRetarget()
{
    QTemporaryDir temp;
    QTemporaryDir outsideStaging;
    check(temp.isValid() && outsideStaging.isValid(), "C2 temporary directories created");
    if (!temp.isValid() || !outsideStaging.isValid())
        return;

    const QString rootPath = files::fs::canonicalPath(temp.path());
    const QString subDirPath = files::fs::joinPath(rootPath, QStringLiteral("sub"));
    check(QDir(rootPath).mkpath(QStringLiteral("sub")), "C2 subdirectory created");
    check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("b.txt")),
                     QByteArray(20, 'b')),
          "C2 initial b.txt created");
    check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("d.txt")),
                     QByteArray(40, 'd')),
          "C2 initial d.txt created");

    files::core::FsEntryModel model(rootPath);
    files::fs::DirectoryWatcher::Options watchOpts;
    watchOpts.coalesceWindowMs = 25;
    model.setWatchOptions(watchOpts);

    SignalCounters counters;
    counters.attach(model);

    files::core::NameOrderProxyModel proxy;
    wireProxy(proxy, model);
    proxy.sort(1, Qt::AscendingOrder); // Sort by Size ascending!

    check(model.setRootPath(rootPath), "C2 initial setRootPath succeeds");
    check(model.watcher().isRunning() && model.watcher().hasInotifyDescriptor(),
          "C2 DirectoryWatcher started on setRootPath");
    checkEqual(model.watcher().watchCount(), 1, "C2 exactly one directory watch active");
    checkNames(displayedNames(proxy),
               {QStringLiteral("sub"), QStringLiteral("b.txt"), QStringLiteral("d.txt")},
               "C2 initial Size ascending order");

    // 1. External file creation (`a-big.txt`, 100 bytes) -> inserts in place &
    //    ranks at end of Size ascending via DirectoryWatcher timer alone!
    counters.clear();
    check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("a-big.txt")),
                     QByteArray(100, 'a')),
          "C2 create a-big.txt");
    check(waitFor([&]() { return model.rowForName(QStringLiteral("a-big.txt")) >= 0; }),
          "C2 Created event inserts a-big.txt automatically without manual refresh");
    checkEqual(counters.resets, 0, "C2 Created update does not reset model");
    check(counters.inserts >= 1, "C2 Created update emits rowsInserted");
    checkNames(displayedNames(proxy),
               {QStringLiteral("sub"), QStringLiteral("b.txt"),
                QStringLiteral("d.txt"), QStringLiteral("a-big.txt")},
               "C2 newly created 100-byte file sorted after 40-byte file");

    // 2. External modification (`d.txt` grows from 40 -> 200 bytes) -> updates
    //    metadata in place (`dataChanged`) and re-ranks past `a-big.txt`.
    counters.clear();
    check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("d.txt")),
                     QByteArray(200, 'd')),
          "C2 grow d.txt to 200 bytes");
    check(waitFor([&]() {
              const int r = model.rowForName(QStringLiteral("d.txt"));
              return r >= 0 && model.entryAt(r)->sizeBytes == 200;
          }),
          "C2 Modified event updates d.txt sizeBytes to 200");
    checkEqual(counters.resets, 0, "C2 Modified update does not reset model");
    check(counters.dataChanges >= 1, "C2 Modified update emits dataChanged");
    checkNames(displayedNames(proxy),
               {QStringLiteral("sub"), QStringLiteral("b.txt"),
                QStringLiteral("a-big.txt"), QStringLiteral("d.txt")},
               "C2 Modified size re-ranks d.txt after a-big.txt");

    // 3. External rename inside watched directory (`b.txt` -> `0-renamed.txt`
    //    while tied in size with a second 20-byte file `c.txt` to prove tie-break
    //    re-ranking on rename).
    check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("c.txt")),
                     QByteArray(20, 'c')),
          "C2 create 20-byte c.txt");
    check(waitFor([&]() { return model.rowForName(QStringLiteral("c.txt")) >= 0; }),
          "C2 c.txt arrived");
    checkNames(displayedNames(proxy),
               {QStringLiteral("sub"), QStringLiteral("b.txt"), QStringLiteral("c.txt"),
                QStringLiteral("a-big.txt"), QStringLiteral("d.txt")},
               "C2 tied 20-byte files ordered b.txt then c.txt");

    counters.clear();
    check(::rename(QFile::encodeName(files::fs::joinPath(rootPath, QStringLiteral("c.txt"))).constData(),
                   QFile::encodeName(files::fs::joinPath(rootPath, QStringLiteral("a-tied.txt"))).constData()) == 0,
          "C2 rename c.txt -> a-tied.txt");
    check(waitFor([&]() {
              return model.rowForName(QStringLiteral("a-tied.txt")) >= 0
                     && model.rowForName(QStringLiteral("c.txt")) < 0;
          }),
          "C2 Renamed event updates c.txt -> a-tied.txt");
    checkEqual(counters.resets, 0, "C2 Renamed update does not reset model");
    checkNames(displayedNames(proxy),
               {QStringLiteral("sub"), QStringLiteral("a-tied.txt"), QStringLiteral("b.txt"),
                QStringLiteral("a-big.txt"), QStringLiteral("d.txt")},
               "C2 Renamed entry re-ranks ahead of tied b.txt");

    // 4. MovedIn from unwatched directory and MovedOut to unwatched directory.
    const QString stagedOutside = files::fs::joinPath(outsideStaging.path(), QStringLiteral("moved-in.txt"));
    check(writeBytes(stagedOutside, QByteArray(5, 'm')), "C2 create staged outside file");
    check(::rename(QFile::encodeName(stagedOutside).constData(),
                   QFile::encodeName(files::fs::joinPath(rootPath, QStringLiteral("moved-in.txt"))).constData()) == 0,
          "C2 move file into watched directory");
    check(waitFor([&]() { return model.rowForName(QStringLiteral("moved-in.txt")) >= 0; }),
          "C2 MovedIn inserts moved-in.txt");

    check(::rename(QFile::encodeName(files::fs::joinPath(rootPath, QStringLiteral("moved-in.txt"))).constData(),
                   QFile::encodeName(stagedOutside).constData()) == 0,
          "C2 move file out of watched directory");
    check(waitFor([&]() { return model.rowForName(QStringLiteral("moved-in.txt")) < 0; }),
          "C2 MovedOut removes moved-in.txt");

    // 5. External deletion (`unlink` of `a-big.txt`).
    counters.clear();
    check(::unlink(QFile::encodeName(files::fs::joinPath(rootPath, QStringLiteral("a-big.txt"))).constData()) == 0,
          "C2 unlink a-big.txt");
    check(waitFor([&]() { return model.rowForName(QStringLiteral("a-big.txt")) < 0; }),
          "C2 Deleted event removes a-big.txt");
    checkEqual(counters.resets, 0, "C2 Deleted update does not reset model");
    check(counters.removes >= 1, "C2 Deleted update emits rowsRemoved");

    // 6. Forced `IN_Q_OVERFLOW` (`rescanRequired`) reconciles missed changes
    //    (simultaneous missed creation, modification, and deletion while
    //    watcher notifications are temporarily blocked to simulate kernel drop).
    {
        const QSignalBlocker blocker(model.watcher());
        check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("missed-add.txt")),
                         QByteArray(12, 'x')),
              "C2 create missed-add.txt while watcher signal blocked");
        check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("b.txt")),
                         QByteArray(500, 'B')),
              "C2 modify b.txt to 500 bytes while watcher signal blocked");
        check(::unlink(QFile::encodeName(files::fs::joinPath(rootPath, QStringLiteral("a-tied.txt"))).constData()) == 0,
              "C2 delete a-tied.txt while watcher signal blocked");
        QThread::msleep(40);
        model.watcher().flush(); // Drains and discards while signal-blocked!
    }
    // Model is now out of sync with disk (`missed-add.txt` missing, `a-tied.txt`
    // stale, `b.txt` still showing 20 bytes). Inject `IN_Q_OVERFLOW` and let
    // the timer-driven batch trigger `reconcileWithFilesystem()`.
    counters.clear();
    model.watcher().injectOverflow();
    check(waitFor([&]() {
              const int bRow = model.rowForName(QStringLiteral("b.txt"));
              return model.rowForName(QStringLiteral("missed-add.txt")) >= 0
                     && model.rowForName(QStringLiteral("a-tied.txt")) < 0
                     && bRow >= 0 && model.entryAt(bRow)->sizeBytes == 500;
          }),
          "C2 injected IN_Q_OVERFLOW reconciles added, removed, and modified entries");
    checkEqual(counters.resets, 0, "C2 overflow reconciliation diffs in place without modelReset");
    checkNames(displayedNames(proxy),
               {QStringLiteral("sub"), QStringLiteral("missed-add.txt"),
                QStringLiteral("d.txt"), QStringLiteral("b.txt")},
               "C2 reconciled entries are properly ranked by Size");

    // 7. Navigating away (`sub`) and back (`rootPath`) re-targets the watch
    //    without leaking watch descriptors or receiving stale events.
    check(writeBytes(files::fs::joinPath(subDirPath, QStringLiteral("inside-sub.txt")),
                     QByteArray(8, 's')),
          "C2 create inside-sub.txt");
    check(model.setRootPath(subDirPath), "C2 navigate to sub directory");
    checkEqual(model.watcher().watchCount(), 1,
               "C2 navigating to sub keeps watchCount() == 1 (no leaked watch)");
    checkNames(model.watcher().watchedPaths(), QStringList{subDirPath},
               "C2 watcher now watches only sub directory");
    checkNames(displayedNames(proxy), {QStringLiteral("inside-sub.txt")},
               "C2 sub directory contents listed");

    // Mutate `rootPath` while watching `sub`: must not pollute `sub` model, and
    // navigating back to `rootPath` picks up the new state and watches `rootPath`.
    check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("while-away.txt")),
                     QByteArray(3, 'w')),
          "C2 create while-away.txt in root while viewing sub");
    QThread::msleep(40);
    QCoreApplication::processEvents();
    check(model.rowForName(QStringLiteral("while-away.txt")) < 0,
          "C2 unwatched parent changes do not leak into sub model");

    check(model.setRootPath(rootPath), "C2 navigate back to rootPath");
    checkEqual(model.watcher().watchCount(), 1,
               "C2 navigating back keeps watchCount() == 1");
    checkNames(model.watcher().watchedPaths(), QStringList{rootPath},
               "C2 watcher re-targeted back to rootPath");
    check(model.rowForName(QStringLiteral("while-away.txt")) >= 0,
          "C2 navigating back lists while-away.txt");

    // Confirm live watching works after navigating back.
    check(writeBytes(files::fs::joinPath(rootPath, QStringLiteral("after-return.txt")),
                     QByteArray(2, 'r')),
          "C2 create after-return.txt");
    check(waitFor([&]() { return model.rowForName(QStringLiteral("after-return.txt")) >= 0; }),
          "C2 live watching works after navigating away and back");

    // 8. `WatchInvalidated` recovery: when the watched directory is replaced at
    //    the same path (or invalidated), `FsEntryModel` reconciles and re-adds
    //    the watch automatically.
    check(model.setRootPath(subDirPath), "C2 navigate to sub for WatchInvalidated test");
    const int subWd = model.watcher().kernelWatchDescriptor(model.activeWatchId());
    check(subWd >= 0, "C2 sub watch has valid kernel wd");
    model.watcher().injectRawEvent(subWd, IN_MOVE_SELF, 0, QByteArray());
    check(waitFor([&]() {
              return model.watcher().watchCount() == 1
                     && model.activeWatchId() >= 0
                     && model.watcher().kernelWatchDescriptor(model.activeWatchId()) >= 0;
          }),
          "C2 WatchInvalidated reconciles and re-establishes the watch on surviving path");
    check(writeBytes(files::fs::joinPath(subDirPath, QStringLiteral("post-invalidate.txt")),
                     QByteArray(4, 'p')),
          "C2 write post-invalidate.txt after watch re-add");
    check(waitFor([&]() { return model.rowForName(QStringLiteral("post-invalidate.txt")) >= 0; }),
          "C2 re-established watch delivers subsequent file creations");
}

// ---------------------------------------------------------------------------
// C3: Broken symlinks and dotfiles appear (unlike QFileSystemModel, which hid
// broken symlinks), and hidden/broken entries are dimmed rather than hidden.
// ---------------------------------------------------------------------------
void testC3DotfilesAndBrokenSymlinksDimmed()
{
    QTemporaryDir temp;
    check(temp.isValid(), "C3 temporary fixture created");
    if (!temp.isValid())
        return;

    QString classError;
    check(createClassificationFixture(temp.path(), &classError), classError);
    check(writeBytes(files::fs::joinPath(temp.path(), QStringLiteral(".hidden-note")),
                     QByteArrayLiteral("secret")),
          "C3 create .hidden-note dotfile");
    check(QDir(temp.path()).mkpath(QStringLiteral(".hidden-dir")),
          "C3 create .hidden-dir dot-directory");

    files::core::FsEntryModel model(temp.path());
    files::core::NameOrderProxyModel proxy;
    wireProxy(proxy, model);
    proxy.sort(0, Qt::AscendingOrder);

    check(model.setRootPath(temp.path()), "C3 setRootPath succeeds");
    // 5 entries from createClassificationFixture (plain.txt, real-dir,
    // link-to-dir, link-to-plain, broken-link) + 2 dot entries = 7 entries!
    checkEqual(model.rowCount(), 7,
               "C3 all 7 entries (including broken-link and dotfiles) are listed");

    const int brokenRow = model.rowForName(QStringLiteral("broken-link"));
    const int hiddenFileRow = model.rowForName(QStringLiteral(".hidden-note"));
    const int hiddenDirRow = model.rowForName(QStringLiteral(".hidden-dir"));
    const int plainRow = model.rowForName(QStringLiteral("plain.txt"));
    const int linkToDirRow = model.rowForName(QStringLiteral("link-to-dir"));

    check(brokenRow >= 0, "C3 broken-link is present in FsEntryModel");
    check(hiddenFileRow >= 0, "C3 .hidden-note is present in FsEntryModel");
    check(hiddenDirRow >= 0, "C3 .hidden-dir is present in FsEntryModel");
    check(plainRow >= 0 && linkToDirRow >= 0, "C3 plain.txt and link-to-dir present");

    if (brokenRow < 0 || hiddenFileRow < 0 || hiddenDirRow < 0 || plainRow < 0 || linkToDirRow < 0)
        return;

    // Classification parity: symlink-to-dir groups with folders; broken-link
    // groups with files; .hidden-dir groups with folders.
    check(model.isDir(model.index(linkToDirRow, 0)),
          "C3 link-to-dir groups with directories");
    check(model.isDir(model.index(hiddenDirRow, 0)),
          "C3 .hidden-dir groups with directories");
    check(!model.isDir(model.index(brokenRow, 0)),
          "C3 broken-link groups with files");
    check(model.isBrokenLink(model.index(brokenRow, 0)),
          "C3 broken-link reports isBrokenLink == true");
    check(model.isHiddenEntry(model.index(hiddenFileRow, 0)),
          "C3 .hidden-note reports isHiddenEntry == true");
    check(!model.isHiddenEntry(model.index(plainRow, 0)),
          "C3 plain.txt reports isHiddenEntry == false");

    // Foreground dimming check: hidden entries and broken symlinks return a
    // translucent ForegroundRole brush (~0.5 alpha), while normal entries return
    // an invalid QVariant (default full-opacity palette foreground).
    const QVariant plainFg = model.index(plainRow, 0).data(Qt::ForegroundRole);
    const QVariant hiddenFg = model.index(hiddenFileRow, 0).data(Qt::ForegroundRole);
    const QVariant brokenFg = model.index(brokenRow, 0).data(Qt::ForegroundRole);

    check(!plainFg.isValid(), "C3 normal entry uses default un-dimmed foreground");
    check(hiddenFg.canConvert<QBrush>(), "C3 dotfile provides a dimmed QBrush foreground");
    check(brokenFg.canConvert<QBrush>(), "C3 broken symlink provides a dimmed QBrush foreground");
    if (hiddenFg.canConvert<QBrush>() && brokenFg.canConvert<QBrush>()) {
        const QColor hiddenColor = hiddenFg.value<QBrush>().color();
        const QColor brokenColor = brokenFg.value<QBrush>().color();
        check(hiddenColor.alpha() > 0 && hiddenColor.alpha() < 200,
              "C3 dotfile foreground alpha is dimmed (< 200)");
        check(brokenColor.alpha() > 0 && brokenColor.alpha() < 200,
              "C3 broken symlink foreground alpha is dimmed (< 200)");
    }

    // Verify folders sort before files even when hidden/symlinked.
    const QStringList names = displayedNames(proxy);
    const int lastDirPos = std::max(names.indexOf(QStringLiteral("real-dir")),
                                    std::max(names.indexOf(QStringLiteral("link-to-dir")),
                                             names.indexOf(QStringLiteral(".hidden-dir"))));
    const int firstFilePos = std::min(names.indexOf(QStringLiteral("plain.txt")),
                                      std::min(names.indexOf(QStringLiteral("broken-link")),
                                               names.indexOf(QStringLiteral(".hidden-note"))));
    check(lastDirPos < firstFilePos,
          "C3 all directories (including .hidden-dir and link-to-dir) rank before all files");
}

// ---------------------------------------------------------------------------
// C4: Read-only Drives list reflects discoverMounts() with pseudo filesystems
// absent and capacity shown if and only if hasCapacity() is true.
// ---------------------------------------------------------------------------
void testC4DrivesFormattingAndFiltering()
{
    const QString syntheticMountInfo = QStringLiteral(
        "20 1 254:0 / / rw,relatime shared:1 - ext4 /dev/vda1 rw\n"
        "21 20 0:19 / /proc rw,nosuid,nodev,noexec - proc proc rw\n"
        "22 20 0:20 / /sys rw - sysfs sysfs rw\n"
        "23 20 0:25 / /sys/fs/cgroup rw - cgroup2 cgroup2 rw\n"
        "24 20 0:38 / /run rw - tmpfs tmpfs rw\n"
        "25 20 8:16 / /mnt/data rw - xfs /dev/sdb1 rw\n"
        "26 20 0:44 / /mnt/offline-nfs rw - nfs4 server:/share rw\n");

    files::fs::MountDiscoveryOptions opts;
    opts.queryCapacity = false; // Deterministic synthetic capacity assignment below
    files::fs::MountListing parsed =
        files::fs::discoverMountsFromDocument(syntheticMountInfo, opts);

    checkEqual(parsed.mounts.size(), 3,
               "C4 pseudo filesystems (proc, sysfs, cgroup2, /run tmpfs) excluded");
    for (const files::fs::MountInfo &m : parsed.mounts) {
        check(!files::fs::isPseudoFilesystemType(m.filesystemType),
              "C4 no surviving mount has a pseudo filesystem type");
        check(!m.isVirtual(), "C4 no surviving mount is classified Virtual");
    }

    if (parsed.mounts.size() == 3) {
        // Mount 0 (`/`): give valid capacity -> summary MUST include `/` and bytes.
        files::fs::MountInfo withCap = parsed.mounts[0];
        withCap.capacity.error = files::fs::MountCapacity::ErrorKind::None;
        withCap.capacity.totalBytes = 100ULL * 1024ULL * 1024ULL * 1024ULL; // 100 GiB
        withCap.capacity.freeBytes = 40ULL * 1024ULL * 1024ULL * 1024ULL;   // 60 GiB used
        withCap.capacity.availableBytes = 40ULL * 1024ULL * 1024ULL * 1024ULL;
        check(withCap.hasCapacity(), "C4 synthetic ext4 mount reports hasCapacity()");
        const QString capText = files::core::formatDriveSummary(withCap);
        check(capText.contains(QStringLiteral("ext4")),
              "C4 drive summary with capacity includes filesystem type");
        check(capText.contains(QStringLiteral("—")) && capText.contains(QStringLiteral("GiB")),
              "C4 drive summary with capacity includes used / total GiB");

        // Mount 1 (`/mnt/data` with zero totalBytes) & Mount 2 (unreadable/not queried):
        // `hasCapacity()` is false -> summary MUST NOT show `—` or `0 B / 0 B`.
        files::fs::MountInfo zeroCap = parsed.mounts[1];
        zeroCap.capacity.error = files::fs::MountCapacity::ErrorKind::None;
        zeroCap.capacity.totalBytes = 0;
        check(!zeroCap.hasCapacity(), "C4 zero-totalBytes mount has hasCapacity() == false");
        const QString zeroText = files::core::formatDriveSummary(zeroCap);
        checkEqual(zeroText, QStringLiteral("data (xfs)"),
                   "C4 zero-capacity mount omits used/total numbers");

        const files::fs::MountInfo &unqueried = parsed.mounts[2];
        check(!unqueried.hasCapacity(), "C4 NotQueried mount has hasCapacity() == false");
        const QString unqueriedText = files::core::formatDriveSummary(unqueried);
        checkEqual(unqueriedText, QStringLiteral("offline-nfs (nfs4)"),
                   "C4 mount with unreadable/unqueried capacity omits used/total");
    }

    // Live read-only smoke test of `discoverMounts()` rendered into a QListWidget
    // just as `MainWindow::populateDrivesSidebar()` does.
    const files::fs::MountListing live = files::fs::discoverMounts();
    check(!live.failed(), "C4 live discoverMounts() succeeds");
    QListWidget drivesWidget;
    for (const files::fs::MountInfo &mount : live.mounts) {
        check(!files::fs::isPseudoFilesystemType(mount.filesystemType),
              "C4 live discoverMounts() omits pseudo filesystems");
        const QString rowText = files::core::formatDriveSummary(mount);
        checkEqual(rowText.contains(QStringLiteral(" — ")), mount.hasCapacity(),
                   "C4 live drive row includes capacity iff mount.hasCapacity()");
        drivesWidget.addItem(rowText);
    }
    checkEqual(drivesWidget.count(), live.mounts.size(),
               "C4 sidebar QListWidget populated with one row per discovered mount");
}

// ---------------------------------------------------------------------------
// Sandbox safety: navigation, F2 rename (`renameItem`), and Delete (`trashItem`)
// stay strictly inside the disposable QTemporaryDir sandbox and never fall back
// to permanent deletion when Trash is unavailable.
// ---------------------------------------------------------------------------
void testSandboxContainmentRenameAndTrash()
{
    QTemporaryDir sandbox;
    QTemporaryDir outside;
    QTemporaryDir isolatedTrashHome;
    check(sandbox.isValid() && outside.isValid() && isolatedTrashHome.isValid(),
          "Sandbox test temporary directories created");
    if (!sandbox.isValid() || !outside.isValid() || !isolatedTrashHome.isValid())
        return;

    const QString sandboxRoot = files::fs::canonicalPath(sandbox.path());
    const QString outsideRoot = files::fs::canonicalPath(outside.path());
    check(writeBytes(files::fs::joinPath(sandboxRoot, QStringLiteral("editable.txt")),
                     QByteArrayLiteral("hello")),
          "Sandbox editable.txt created");
    check(writeBytes(files::fs::joinPath(sandboxRoot, QStringLiteral("existing.txt")),
                     QByteArrayLiteral("keep")),
          "Sandbox existing.txt created");
    check(writeBytes(files::fs::joinPath(outsideRoot, QStringLiteral("outside.txt")),
                     QByteArrayLiteral("outside")),
          "Outside file created");

    // Symlink inside sandbox pointing outside sandbox: must be rejected by
    // `isWithinSandbox`, navigation, rename, and trash.
    const QString escapeDirLink = files::fs::joinPath(sandboxRoot, QStringLiteral("escape-dir"));
    check(::symlink(QFile::encodeName(outsideRoot).constData(),
                    QFile::encodeName(escapeDirLink).constData()) == 0,
          "Escape symlink created inside sandbox");

    files::core::FsEntryModel model(sandboxRoot);
    SignalCounters counters;
    counters.attach(model);

    check(model.setRootPath(sandboxRoot), "Sandbox root opens");
    check(!model.isWithinSandbox(outsideRoot), "Outside directory rejected by isWithinSandbox");
    check(!model.isWithinSandbox(escapeDirLink),
          "Symlink escaping sandbox rejected by isWithinSandbox");

    // Attempting to navigate outside sandbox or through escaping symlink fails
    // and leaves `rootPath()` on `sandboxRoot`.
    files::fs::DirectoryError navErr;
    check(!model.setRootPath(outsideRoot, &navErr), "setRootPath refuses outside directory");
    check(navErr.kind == files::fs::DirectoryErrorKind::PermissionDenied,
          "setRootPath reports PermissionDenied for outside directory");
    checkEqual(model.rootPath(), sandboxRoot, "rootPath unchanged after rejected navigation");
    check(!model.setRootPath(escapeDirLink, &navErr),
          "setRootPath refuses symlink escaping sandbox");

    // Unarmed `setData` is refused even inside the sandbox.
    const int editRow = model.rowForName(QStringLiteral("editable.txt"));
    check(editRow >= 0, "editable.txt present");
    if (editRow < 0)
        return;
    const QModelIndex editIdx = model.index(editRow, 0);
    check(!(model.flags(editIdx) & Qt::ItemIsEditable),
          "Row is not editable before armRename()");
    check(!model.setData(editIdx, QStringLiteral("unarmed.txt"), Qt::EditRole),
          "setData refused when rename is not armed");

    // Armed rename to a colliding sibling fails with ConflictAborted and leaves
    // both files intact (`ConflictPolicy::Fail`).
    check(model.armRename(editIdx), "armRename succeeds for sandbox item");
    check(bool(model.flags(editIdx) & Qt::ItemIsEditable),
          "Row becomes editable when armed");
    check(!model.setData(editIdx, QStringLiteral("existing.txt"), Qt::EditRole),
          "Rename onto existing file is refused (never overwrites)");
    checkEqual(counters.renameFailures, 1, "renameFailed signal emitted on conflict");
    check(files::fs::existsNoFollow(files::fs::joinPath(sandboxRoot, QStringLiteral("existing.txt"))),
          "existing.txt untouched after rename conflict");

    // Armed rename with path traversal (`../escaped.txt`) is rejected.
    check(model.armRename(editIdx), "re-arm rename for slash traversal check");
    check(!model.setData(editIdx, QStringLiteral("../escaped.txt"), Qt::EditRole),
          "Rename containing '/' path separator is rejected");

    // Valid armed rename succeeds and updates the row immediately.
    check(model.armRename(editIdx), "re-arm rename for valid rename");
    check(model.setData(editIdx, QStringLiteral("renamed.txt"), Qt::EditRole),
          "Valid F2 rename succeeds via files::fs::renameItem");
    check(model.rowForName(QStringLiteral("renamed.txt")) >= 0
              && model.rowForName(QStringLiteral("editable.txt")) < 0,
          "Model reflects renamed.txt immediately");

    // Trash safety 1: trashing an item outside `sandboxRoot` fails with
    // `ContainmentViolation` and leaves the outside file intact.
    files::fs::OperationOptions opOpts;
    opOpts.sandboxRoot = sandboxRoot;
    const files::fs::ItemResult outsideTrash =
        files::fs::trashItem(files::fs::joinPath(outsideRoot, QStringLiteral("outside.txt")),
                             opOpts);
    check(outsideTrash.outcome == files::fs::ItemResult::Outcome::ContainmentViolation,
          "trashItem refuses path outside sandboxRoot");
    check(files::fs::existsNoFollow(files::fs::joinPath(outsideRoot, QStringLiteral("outside.txt"))),
          "Outside file remains untouched");

    // Trash safety 2: when freedesktop Trash is unavailable (e.g. XDG_DATA_HOME
    // points at a file rather than a writable directory), `trashItem` reports
    // `TrashUnavailable` and NEVER permanently deletes the file.
    const QByteArray previousXdgDataHome = qgetenv("XDG_DATA_HOME");
    const QString blockerFile = files::fs::joinPath(isolatedTrashHome.path(), QStringLiteral("not-a-dir"));
    check(writeBytes(blockerFile, QByteArrayLiteral("block")), "Create non-dir XDG_DATA_HOME blocker");
    qputenv("XDG_DATA_HOME", QFile::encodeName(blockerFile));

    const QString keepAlivePath = files::fs::joinPath(sandboxRoot, QStringLiteral("existing.txt"));
    const files::fs::ItemResult unavailableTrash = files::fs::trashItem(keepAlivePath, opOpts);
    check(unavailableTrash.outcome == files::fs::ItemResult::Outcome::TrashUnavailable,
          "trashItem reports TrashUnavailable when trash cannot be established");
    check(files::fs::existsNoFollow(keepAlivePath),
          "existing.txt is NEVER permanently deleted when trash is unavailable");

    // Trash safety 3: with `XDG_DATA_HOME` pointed at our disposable temp
    // directory, `trashItem` moves `renamed.txt` into the disposable Trash and
    // `DirectoryWatcher` removes it from `FsEntryModel` automatically.
    const QString validTrashDataHome = files::fs::joinPath(isolatedTrashHome.path(), QStringLiteral("xdg-data"));
    check(QDir().mkpath(validTrashDataHome), "Create isolated disposable XDG_DATA_HOME");
    qputenv("XDG_DATA_HOME", QFile::encodeName(validTrashDataHome));

    const QString renamedPath = files::fs::joinPath(sandboxRoot, QStringLiteral("renamed.txt"));
    const files::fs::ItemResult okTrash = files::fs::trashItem(renamedPath, opOpts);
    if (okTrash.outcome == files::fs::ItemResult::Outcome::TrashUnavailable
        && okTrash.error.errnoValue == EXDEV) {
        out() << "SKIP: QDir::tempPath() crosses filesystems for XDG_DATA_HOME Trash\n";
    } else {
        check(okTrash.succeeded(), "trashItem succeeds into isolated disposable XDG_DATA_HOME");
        check(!files::fs::existsNoFollow(renamedPath), "renamed.txt moved out of sandbox dir");
        check(files::fs::existsNoFollow(okTrash.destinationPath),
              "renamed.txt exists inside disposable Trash directory");
        check(waitFor([&]() { return model.rowForName(QStringLiteral("renamed.txt")) < 0; }),
              "DirectoryWatcher removes trashed item from FsEntryModel");
    }

    if (previousXdgDataHome.isEmpty())
        qunsetenv("XDG_DATA_HOME");
    else
        qputenv("XDG_DATA_HOME", previousXdgDataHome);
}

} // namespace

int main(int argc, char *argv[])
{
    if (qEnvironmentVariableIsEmpty("QT_QPA_PLATFORM"))
        qputenv("QT_QPA_PLATFORM", "offscreen");

    // Set isolated XDG_DATA_HOME before QApplication initializes QStandardPaths
    // so no test path can ever touch a real ~/.local/share/Trash.
    QTemporaryDir globalTrashSandbox;
    if (globalTrashSandbox.isValid())
        qputenv("XDG_DATA_HOME", QFile::encodeName(globalTrashSandbox.path()));

    QApplication app(argc, argv);

    testC1DetailsViewAndSortParity();
    testC2LiveUpdatesOverflowAndNavigationRetarget();
    testC3DotfilesAndBrokenSymlinksDimmed();
    testC4DrivesFormattingAndFiltering();
    testSandboxContainmentRenameAndTrash();

    if (g_failures > 0) {
        out() << g_failures << " failure(s)\n";
        out().flush();
        return 1;
    }

    out() << "PASS: filesystem wiring (FsEntryModel, proxy ordering, live watcher, drives, sandbox)\n";
    out().flush();
    return 0;
}
