// Copyright (c) Files Community. Licensed under the MIT License.
//
// Focused headless tests for Module 4, slice 3a — Linux directory watching:
// create/modify/delete/attrib events, cookie-paired renames, move-in/move-out,
// burst coalescing and batching, watched-directory invalidation, overflow ->
// rescanRequired, watch-add errors, and clean teardown.
// (docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md, acceptance B1/B2/B4.)
//
// Every fixture lives in a disposable QTemporaryDir (under /tmp or /dev/shm).
// No test watches a real home directory, and no test depends on wall-clock
// sleeps: the watcher exposes `flush()` and raw-event injection so the event
// path is deterministic.

#include "../src/fs/directory_watcher.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QStringList>
#include <QTemporaryDir>
#include <QTextStream>
#include <QThread>

#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>

namespace {

int g_failures = 0;
int g_skips = 0;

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

void checkEqual(int actual, int expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void checkEqual(const QString &actual, const QString &expected, const QString &what)
{
    if (actual != expected) {
        ++g_failures;
        out() << "FAIL: " << what << "\n  expected: " << expected
              << "\n  actual:   " << actual << '\n';
    }
}

void skip(const QString &what)
{
    ++g_skips;
    out() << "SKIP: " << what << '\n';
}

QString writeFile(const QString &path, const QByteArray &contents = QByteArrayLiteral("x"))
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        ++g_failures;
        out() << "FAIL: could not create " << path << '\n';
        return path;
    }
    file.write(contents);
    file.close();
    return path;
}

// Collector: records every batch the watcher emits.
struct Collector {
    QVector<files::fs::WatchBatch> batches;

    void attach(files::fs::DirectoryWatcher &watcher)
    {
        QObject::connect(&watcher, &files::fs::DirectoryWatcher::batchReady,
                         [this](const files::fs::WatchBatch &batch) { batches.append(batch); });
    }

    QVector<files::fs::WatchEvent> allEvents() const
    {
        QVector<files::fs::WatchEvent> events;
        for (const files::fs::WatchBatch &batch : batches)
            events += batch.events;
        return events;
    }

    int count(files::fs::WatchEventKind kind) const
    {
        int total = 0;
        for (const files::fs::WatchEvent &event : allEvents()) {
            if (event.kind == kind)
                ++total;
        }
        return total;
    }

    int countNamed(files::fs::WatchEventKind kind, const QString &name) const
    {
        int total = 0;
        for (const files::fs::WatchEvent &event : allEvents()) {
            if (event.kind == kind && event.name == name)
                ++total;
        }
        return total;
    }

    bool sawRescanRequired() const
    {
        for (const files::fs::WatchBatch &batch : batches) {
            if (batch.rescanRequired)
                return true;
        }
        return false;
    }

    bool sawKind(files::fs::WatchEventKind kind) const
    {
        for (const files::fs::WatchEvent &event : allEvents()) {
            if (event.kind == kind)
                return true;
        }
        return false;
    }

    void clear() { batches.clear(); }
};

// Waits for the watcher to deliver at least one batch, pumping the event loop,
// then flushes once more for anything already folded. Bounded by a generous
// timeout: the coalescing window in these tests is short and the events are
// local to a tmpfs/ext4 fixture.
bool pumpUntil(files::fs::DirectoryWatcher &watcher, Collector &collector, int minimumBatches,
               int timeoutMs = 5000)
{
    QElapsedTimer timer;
    timer.start();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    while (collector.batches.size() < minimumBatches && timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    watcher.flush();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    return collector.batches.size() >= minimumBatches;
}

// A watcher + collector on one fixture directory, started and watched. The
// coalescing window is short so the tests stay fast but non-zero so a single
// operation's multiple inotify events still coalesce.
struct Fixture {
    QTemporaryDir dir;
    files::fs::DirectoryWatcher watcher;
    Collector collector;
    int watchId = -1;

    explicit Fixture(int windowMs = 40) : watcher(), collector()
    {
        files::fs::DirectoryWatcher::Options options;
        options.coalesceWindowMs = windowMs;
        watcher.setOptions(options);
        collector.attach(watcher);
    }

    bool begin()
    {
        if (!dir.isValid()) {
            ++g_failures;
            out() << "FAIL: QTemporaryDir invalid\n";
            return false;
        }
        if (!watcher.start()) {
            ++g_failures;
            out() << "FAIL: watcher.start(): " << watcher.lastError().message << '\n';
            return false;
        }
        watchId = watcher.addWatch(dir.path());
        if (watchId < 0) {
            ++g_failures;
            out() << "FAIL: addWatch: " << watcher.lastError().message << '\n';
            return false;
        }
        return true;
    }

    QString path(const QString &name) const { return QDir(dir.path()).filePath(name); }
    void flush() { watcher.flush(); QCoreApplication::processEvents(QEventLoop::AllEvents, 20); }
};

// ---------------------------------------------------------------------------
// B1 — single-entry events
// ---------------------------------------------------------------------------

void testCreateModifyDelete()
{
    Fixture fixture;
    if (!fixture.begin())
        return;

    const QString created = writeFile(fixture.path(QStringLiteral("created.txt")),
                                      QByteArrayLiteral("hello"));
    check(QFileInfo::exists(created), "B1 fixture file created");

    // Modify: append so mtime/size change, then flush.
    QFile file(created);
    if (file.open(QIODevice::Append))
        file.write("more");
    file.close();

    pumpUntil(fixture.watcher, fixture.collector, 1);
    // inotify may deliver create+modify in one batch and the append after the
    // first flush; flush again to collect the tail.
    QThread::msleep(30);
    fixture.flush();

    check(fixture.collector.countNamed(files::fs::WatchEventKind::Created,
                                       QStringLiteral("created.txt")) >= 1,
          "B1 create is reported for the created file");
    check(fixture.collector.countNamed(files::fs::WatchEventKind::Modified,
                                       QStringLiteral("created.txt")) >= 1,
          "B1 content modify is reported for the created file");

    // A path in the event must be absolute and join correctly.
    bool pathSeen = false;
    for (const files::fs::WatchEvent &event : fixture.collector.allEvents()) {
        if (event.kind == files::fs::WatchEventKind::Created && event.name == QStringLiteral("created.txt")) {
            checkEqual(event.path, QFileInfo(created).absoluteFilePath(),
                       "B1 Created event carries the absolute entry path");
            pathSeen = true;
        }
    }
    check(pathSeen, "B1 create event observed");

    // A new directory and a symlink (created inside the watched directory).
    check(QDir(fixture.dir.path()).mkdir(QStringLiteral("newdir")), "B1 fixture directory created");
    const QString target = writeFile(fixture.path(QStringLiteral("target.txt")),
                                     QByteArrayLiteral("t"));
    const QString link = fixture.path(QStringLiteral("link"));
    check(::symlink("target.txt", QFile::encodeName(link).constData()) == 0,
          "B1 fixture symlink created");
    Q_UNUSED(target);

    fixture.collector.clear();
    QThread::msleep(60);
    fixture.flush();

    int createdDirectories = 0;
    int createdLinks = 0;
    for (const files::fs::WatchEvent &event : fixture.collector.allEvents()) {
        if (event.kind != files::fs::WatchEventKind::Created)
            continue;
        if (event.name == QStringLiteral("newdir") && event.isDirectory)
            ++createdDirectories;
        if (event.name == QStringLiteral("link"))
            ++createdLinks;
    }
    check(createdDirectories >= 1, "B1 directory creation is reported with IN_ISDIR");
    check(createdLinks >= 1, "B1 symlink creation is reported as an entry (link, not target)");

    // Delete: file and directory.
    fixture.collector.clear();
    check(QFile::remove(fixture.path(QStringLiteral("created.txt"))), "B1 fixture file removed");
    check(QDir(fixture.dir.path()).rmdir(QStringLiteral("newdir")), "B1 fixture directory removed");
    QThread::msleep(60);
    fixture.flush();
    check(fixture.collector.countNamed(files::fs::WatchEventKind::Deleted,
                                       QStringLiteral("created.txt")) >= 1,
          "B1 file deletion is reported");
    check(fixture.collector.countNamed(files::fs::WatchEventKind::Deleted,
                                       QStringLiteral("newdir")) >= 1,
          "B1 directory deletion is reported");

    fixture.watcher.stop();
}

void testAttributesChanged()
{
    Fixture fixture;
    if (!fixture.begin())
        return;

    const QString file = writeFile(fixture.path(QStringLiteral("chmod-me.txt")));
    QThread::msleep(40);
    fixture.flush();
    fixture.collector.clear();

    check(::chmod(QFile::encodeName(file).constData(), 0600) == 0, "B1 fixture chmod succeeded");
    QThread::msleep(60);
    fixture.flush();

    check(fixture.collector.countNamed(files::fs::WatchEventKind::AttributesChanged,
                                       QStringLiteral("chmod-me.txt")) >= 1,
          "B1 chmod is reported as AttributesChanged (IN_ATTRIB)");
    // The same path must not also arrive as a content modification for this
    // operation (a refresh that re-stats is fine; a spurious Modified is not).
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Modified,
                                            QStringLiteral("chmod-me.txt")),
               0, "B1 chmod does not masquerade as a content modify");

    fixture.watcher.stop();
}

void testRenameWithinDirectory()
{
    Fixture fixture;
    if (!fixture.begin())
        return;

    const QString before = writeFile(fixture.path(QStringLiteral("before.txt")));
    QThread::msleep(40);
    fixture.flush();
    fixture.collector.clear();

    const QString after = fixture.path(QStringLiteral("after.txt"));
    check(::rename(QFile::encodeName(before).constData(),
                   QFile::encodeName(after).constData()) == 0,
          "B1 fixture rename succeeded");
    QThread::msleep(60);
    fixture.flush();

    int renames = 0;
    files::fs::WatchEvent renameEvent;
    for (const files::fs::WatchEvent &event : fixture.collector.allEvents()) {
        if (event.kind == files::fs::WatchEventKind::Renamed)
            ++renames;
        if (event.kind == files::fs::WatchEventKind::Renamed
            && event.oldName == QStringLiteral("before.txt")) {
            renameEvent = event;
        }
    }
    checkEqual(renames, 1, "B1 an intra-directory rename is one paired Renamed event");
    checkEqual(renameEvent.name, QStringLiteral("after.txt"), "B1 rename event carries the new name");
    checkEqual(renameEvent.oldName, QStringLiteral("before.txt"),
               "B1 rename event carries the old name");
    checkEqual(renameEvent.path, QFileInfo(after).absoluteFilePath(),
               "B1 rename event path is the new absolute path");
    checkEqual(renameEvent.oldPath, QFileInfo(before).absoluteFilePath(),
               "B1 rename event oldPath is the old absolute path");
    checkEqual(fixture.collector.count(files::fs::WatchEventKind::Deleted), 0,
               "B1 a paired rename is not also reported as a deletion");
    checkEqual(fixture.collector.count(files::fs::WatchEventKind::Created), 0,
               "B1 a paired rename is not also reported as a creation");

    // Renaming a directory is a rename too.
    fixture.collector.clear();
    check(QDir(fixture.dir.path()).mkdir(QStringLiteral("dir-before")), "B1 dir created");
    QThread::msleep(40);
    fixture.flush();
    fixture.collector.clear();
    check(::rename(QFile::encodeName(fixture.path(QStringLiteral("dir-before"))).constData(),
                   QFile::encodeName(fixture.path(QStringLiteral("dir-after"))).constData()) == 0,
          "B1 dir rename succeeded");
    QThread::msleep(60);
    fixture.flush();
    int dirRenames = 0;
    for (const files::fs::WatchEvent &event : fixture.collector.allEvents()) {
        if (event.kind == files::fs::WatchEventKind::Renamed
            && event.oldName == QStringLiteral("dir-before"))
            ++dirRenames;
    }
    checkEqual(dirRenames, 1, "B1 a directory rename is one paired Renamed event");

    fixture.watcher.stop();
}

void testMoveInAndOut()
{
    QTemporaryDir outside;
    Fixture fixture;
    if (!outside.isValid() || !fixture.begin())
        return;

    // Move in from an unwatched directory.
    const QString incoming = writeFile(QDir(outside.path()).filePath(QStringLiteral("incoming.txt")),
                                       QByteArrayLiteral("payload"));
    check(::rename(QFile::encodeName(incoming).constData(),
                   QFile::encodeName(fixture.path(QStringLiteral("incoming.txt"))).constData()) == 0,
          "B1 move-in fixture rename succeeded");
    QThread::msleep(60);
    fixture.flush();

    check(fixture.collector.countNamed(files::fs::WatchEventKind::MovedIn,
                                       QStringLiteral("incoming.txt")) >= 1,
          "B1 an entry moved in from an unwatched directory is MovedIn");
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Renamed,
                                            QStringLiteral("incoming.txt")),
               0, "B1 a move-in is not reported as a same-directory rename");

    // Move out to an unwatched directory: the FROM side is held for the
    // coalescing window and released as MovedOut.
    fixture.collector.clear();
    check(::rename(QFile::encodeName(fixture.path(QStringLiteral("incoming.txt"))).constData(),
                   QFile::encodeName(QDir(outside.path()).filePath(QStringLiteral("out.txt"))).constData()) == 0,
          "B1 move-out fixture rename succeeded");
    QThread::msleep(60);
    fixture.flush();
    check(fixture.collector.countNamed(files::fs::WatchEventKind::MovedOut,
                                       QStringLiteral("incoming.txt")) >= 1,
          "B1 an entry moved out to an unwatched directory is MovedOut after the flush window");

    fixture.watcher.stop();
}

void testMoveBetweenTwoWatchedDirectories()
{
    QTemporaryDir parent;
    QTemporaryDir other;
    if (!parent.isValid() || !other.isValid())
        return;

    files::fs::DirectoryWatcher watcher;
    files::fs::DirectoryWatcher::Options options;
    options.coalesceWindowMs = 40;
    watcher.setOptions(options);
    Collector collector;
    collector.attach(watcher);
    if (!watcher.start()) {
        ++g_failures;
        out() << "FAIL: watcher.start() for two-dir test\n";
        return;
    }
    const int first = watcher.addWatch(parent.path());
    const int second = watcher.addWatch(other.path());
    check(first >= 0 && second >= 0, "B1 two watches installed");

    const QString moving = writeFile(QDir(parent.path()).filePath(QStringLiteral("moving.txt")));
    QThread::msleep(40);
    watcher.flush();
    collector.clear();

    check(::rename(QFile::encodeName(moving).constData(),
                   QFile::encodeName(QDir(other.path()).filePath(QStringLiteral("moving.txt"))).constData()) == 0,
          "B1 cross-watch move succeeded");
    QThread::msleep(60);
    watcher.flush();

    check(collector.countNamed(files::fs::WatchEventKind::MovedOut, QStringLiteral("moving.txt")) >= 1,
          "B1 cross-watch move reports MovedOut on the source watch");
    check(collector.countNamed(files::fs::WatchEventKind::MovedIn, QStringLiteral("moving.txt")) >= 1,
          "B1 cross-watch move reports MovedIn on the destination watch");

    watcher.stop();
}

// ---------------------------------------------------------------------------
// B2 — bursts, invalidation, overflow, errors, teardown
// ---------------------------------------------------------------------------

void testBurstCoalescing()
{
    Fixture fixture(60);
    if (!fixture.begin())
        return;

    // Several hundred files created then modified in a tight loop: the
    // reference coalesces an extract/build burst into one enumeration; here
    // the batch must stay bounded and must not lose a *path* that still has a
    // pending net change.
    const int fileCount = 400;
    for (int i = 0; i < fileCount; ++i) {
        writeFile(fixture.path(QStringLiteral("burst-%1.txt").arg(i, 4, 10, QLatin1Char('0'))),
                  QByteArrayLiteral("a"));
    }
    for (int i = 0; i < fileCount; ++i) {
        QFile file(fixture.path(QStringLiteral("burst-%1.txt").arg(i, 4, 10, QLatin1Char('0'))));
        if (file.open(QIODevice::Append))
            file.write("bb");
        file.close();
    }

    QThread::msleep(120);
    // Drain until the queue is quiet: the cap defers the tail, so one flush is
    // not enough by design. (That is the batching contract, not a lost event.)
    for (int i = 0; i < 20; ++i) {
        fixture.flush();
        QThread::msleep(10);
    }

    // Every batch is bounded by maxEventsPerBatch (default 512), and the total
    // number of events is far below one-per-syscall (create + append = 2
    // events * 400 files = 800+, each write producing an IN_MODIFY of its own).
    int total = 0;
    int largest = 0;
    QSet<QString> names;
    for (const files::fs::WatchBatch &batch : fixture.collector.batches) {
        total += batch.events.size();
        largest = std::max(largest, static_cast<int>(batch.events.size()));
        for (const files::fs::WatchEvent &event : batch.events)
            names.insert(event.name);
    }
    check(total > 0, "B2 burst produced events");
    check(largest <= 512, "B2 a single batch never exceeds maxEventsPerBatch");
    // 400 creates + 400 appends would be 800 IN_CREATE/IN_MODIFY events at one
    // per syscall, and a write(2) can split into more than one IN_MODIFY. The
    // *net effect* per file is Created + Modified, so the coalesced count is at
    // most 2 per file no matter how many syscalls produced it.
    check(total <= fileCount * 2,
          QStringLiteral("B2 burst is coalesced to the net effect (%1 events for %2 files)")
              .arg(total)
              .arg(fileCount));
    out() << "  burst: " << total << " coalesced events for " << fileCount << " files\n";
    check(names.size() <= fileCount, "B2 coalesced burst names at most one entry per file");

    // Per-path coalescing: no path appears twice with the same kind in one
    // batch, and every created file's name appears at least once overall.
    for (const files::fs::WatchBatch &batch : fixture.collector.batches) {
        QSet<QString> seen;
        for (const files::fs::WatchEvent &event : batch.events) {
            const QString key = event.name + QLatin1Char('|') + QString::number(int(event.kind));
            check(!seen.contains(key), "B2 no duplicate (path, kind) inside one batch");
            seen.insert(key);
        }
    }
    bool allFilesNamed = true;
    for (int i = 0; i < fileCount; ++i) {
        const QString name = QStringLiteral("burst-%1.txt").arg(i, 4, 10, QLatin1Char('0'));
        if (!names.contains(name)) {
            allFilesNamed = false;
            break;
        }
    }
    check(allFilesNamed, "B2 every file in the burst is named in the delivered batches");

    // A larger bound with a tiny cap proves the batching, not just coalescing.
    files::fs::DirectoryWatcher capped;
    files::fs::DirectoryWatcher::Options options;
    options.coalesceWindowMs = 60;
    options.maxEventsPerBatch = 5;
    capped.setOptions(options);
    Collector cappedCollector;
    cappedCollector.attach(capped);
    if (capped.start()) {
        const int id = capped.addWatch(fixture.dir.path());
        check(id >= 0, "B2 second watcher installed on the same directory");
        for (int i = 0; i < 12; ++i)
            writeFile(fixture.path(QStringLiteral("cap-%1.txt").arg(i)));
        QThread::msleep(150);
        capped.flush();
        QThread::msleep(30);
        capped.flush();
        check(cappedCollector.batches.size() >= 2,
              "B2 maxEventsPerBatch splits a burst into more than one batch");
        int cappedMax = 0;
        for (const files::fs::WatchBatch &batch : cappedCollector.batches)
            cappedMax = std::max(cappedMax, static_cast<int>(batch.events.size()));
        check(cappedMax <= 5, "B2 every split batch obeys maxEventsPerBatch");
        capped.stop();
    }

    fixture.watcher.stop();
}

void testWatchedDirectoryDeleted()
{
    QTemporaryDir root;
    if (!root.isValid())
        return;

    const QString target = QDir(root.path()).filePath(QStringLiteral("watched"));
    check(QDir().mkpath(target), "B2 watched fixture directory created");

    files::fs::DirectoryWatcher watcher;
    files::fs::DirectoryWatcher::Options options;
    options.coalesceWindowMs = 30;
    watcher.setOptions(options);
    Collector collector;
    collector.attach(watcher);
    if (!watcher.start()) {
        ++g_failures;
        out() << "FAIL: watcher.start() for delete-self test\n";
        return;
    }
    const int id = watcher.addWatch(target);
    check(id >= 0, "B2 watch installed on fixture directory");

    check(QDir(target).removeRecursively(), "B2 fixture directory removed");
    QThread::msleep(80);
    watcher.flush();
    QThread::msleep(40);
    watcher.flush();

    check(collector.sawKind(files::fs::WatchEventKind::WatchInvalidated),
          "B2 deleting the watched directory reports WatchInvalidated");
    check(collector.sawRescanRequired(),
          "B2 deleting the watched directory sets rescanRequired");
    checkEqual(watcher.watchCount(), 0,
               "B2 the invalidated watch is removed from the watcher");
    check(!watcher.removeWatch(id), "B2 an invalidated watch cannot be removed twice");

    watcher.stop();
}

void testWatchedDirectoryMoved()
{
    QTemporaryDir root;
    if (!root.isValid())
        return;

    const QString target = QDir(root.path()).filePath(QStringLiteral("moved-away"));
    check(QDir().mkpath(target), "B2 move-self fixture directory created");

    files::fs::DirectoryWatcher watcher;
    files::fs::DirectoryWatcher::Options options;
    options.coalesceWindowMs = 30;
    watcher.setOptions(options);
    Collector collector;
    collector.attach(watcher);
    if (!watcher.start()) {
        ++g_failures;
        out() << "FAIL: watcher.start() for move-self test\n";
        return;
    }
    check(watcher.addWatch(target) >= 0, "B2 watch installed for move-self test");

    const QString destination = QDir(root.path()).filePath(QStringLiteral("somewhere-else"));
    check(::rename(QFile::encodeName(target).constData(),
                   QFile::encodeName(destination).constData()) == 0,
          "B2 watched directory moved");

    QThread::msleep(80);
    watcher.flush();
    QThread::msleep(40);
    watcher.flush();

    check(collector.sawKind(files::fs::WatchEventKind::WatchInvalidated),
          "B2 moving the watched directory reports WatchInvalidated");
    check(collector.sawRescanRequired(),
          "B2 moving the watched directory sets rescanRequired");
    checkEqual(watcher.watchCount(), 0, "B2 the moved watch is dropped");

    // Events that arrive after invalidation must not resurrect the watch or be
    // attributed to an unknown descriptor.
    collector.clear();
    writeFile(QDir(destination).filePath(QStringLiteral("late.txt")));
    QThread::msleep(80);
    watcher.flush();
    checkEqual(collector.allEvents().size(), 0,
               "B2 no events are reported for a directory after its watch was invalidated");

    watcher.stop();
}

void testWatchAddErrors()
{
    files::fs::DirectoryWatcher watcher;
    files::fs::DirectoryWatcher::Options options;
    options.coalesceWindowMs = 20;
    watcher.setOptions(options);
    Collector collector;
    collector.attach(watcher);

    if (!watcher.start()) {
        ++g_failures;
        out() << "FAIL: watcher.start() for error test\n";
        return;
    }

    // Missing path -> NotFound.
    const int missing = watcher.addWatch(QStringLiteral("/tmp/files-watch-test-missing-dir-xyz"));
    checkEqual(missing, -1, "B2 addWatch on a missing directory fails");
    check(watcher.lastError().kind == files::fs::WatchErrorKind::NotFound,
          "B2 missing watch target maps to WatchErrorKind::NotFound");

    // A file, not a directory -> NotADirectory (IN_ONLYDIR enforces it).
    QTemporaryDir fixture;
    const QString file = writeFile(QDir(fixture.path()).filePath(QStringLiteral("not-a-dir")));
    const int fileWatch = watcher.addWatch(file);
    checkEqual(fileWatch, -1, "B2 addWatch on a regular file fails");
    check(watcher.lastError().kind == files::fs::WatchErrorKind::NotADirectory,
          "B2 file watch target maps to WatchErrorKind::NotADirectory");

    // Empty path -> NotFound (a QFileInfo(empty) would resolve to the cwd and
    // silently watch it, which is the trap this check exists for).
    checkEqual(watcher.addWatch(QString()), -1, "B2 addWatch with an empty path fails");
    check(watcher.lastError().kind == files::fs::WatchErrorKind::NotFound,
          "B2 empty watch path maps to NotFound, never to the cwd");

    // No permission: skip when running as root (root bypasses the mode bits).
    if (::geteuid() == 0) {
        skip("B2 unreadable-directory watch error needs a non-root user");
    } else {
        QTemporaryDir locked;
        check(::chmod(QFile::encodeName(locked.path()).constData(), 0000) == 0,
              "B2 fixture mode changed to 0000");
        const int denied = watcher.addWatch(locked.path());
        checkEqual(denied, -1, "B2 addWatch on an unreadable directory fails");
        check(watcher.lastError().kind == files::fs::WatchErrorKind::PermissionDenied,
              "B2 unreadable watch target maps to PermissionDenied");
        ::chmod(QFile::encodeName(locked.path()).constData(), 0700);
    }

    // The taxonomy bridge from slice 1 is total and documented.
    check(files::fs::watchErrorKindFromEntryError(files::fs::EntryError::Kind::NotFound)
              == files::fs::WatchErrorKind::NotFound,
          "B2 EntryError::NotFound maps to WatchErrorKind::NotFound");
    check(files::fs::watchErrorKindFromEntryError(files::fs::EntryError::Kind::PermissionDenied)
              == files::fs::WatchErrorKind::PermissionDenied,
          "B2 EntryError::PermissionDenied maps to WatchErrorKind::PermissionDenied");
    check(files::fs::watchErrorKindFromEntryError(files::fs::EntryError::Kind::Loop)
              == files::fs::WatchErrorKind::Io,
          "B2 EntryError::Loop maps to Io (no fourth watch kind is invented)");

    watcher.stop();
}

void testOverflowRescanRequired()
{
    Fixture fixture(20);
    if (!fixture.begin())
        return;

    // A real overflow needs 16k+ queued events; injecting the kernel's own
    // overflow record is the deterministic equivalent and exercises the same
    // handler.
    fixture.watcher.injectOverflow();
    fixture.watcher.injectOverflow(); // twice in one window: one batch flag
    fixture.flush();

    checkEqual(fixture.collector.batches.size(), 1, "B2 overflow produces a batch");
    if (!fixture.collector.batches.isEmpty()) {
        const files::fs::WatchBatch &batch = fixture.collector.batches.first();
        check(batch.rescanRequired, "B2 IN_Q_OVERFLOW sets rescanRequired");
        checkEqual(batch.events.size(), 1,
                   "B2 repeated overflow inside one window is reported once");
        if (!batch.events.isEmpty())
            check(batch.events.first().kind == files::fs::WatchEventKind::QueueOverflow,
                  "B2 the overflow batch names QueueOverflow explicitly");
    }

    // Overflow does not kill the watches, and the next real event still
    // arrives (with rescanRequired false: the caller rescanned).
    fixture.collector.clear();
    writeFile(fixture.path(QStringLiteral("after-overflow.txt")));
    QThread::msleep(60);
    fixture.flush();
    check(fixture.collector.countNamed(files::fs::WatchEventKind::Created,
                                       QStringLiteral("after-overflow.txt")) >= 1,
          "B2 watching continues after an overflow");
    check(!fixture.collector.sawRescanRequired(),
          "B2 the overflow flag is not sticky across batches");

    fixture.watcher.stop();
}

void testInjectedRawEventsDeterministic()
{
    Fixture fixture(20);
    if (!fixture.begin())
        return;

    const int wd = fixture.watcher.kernelWatchDescriptor(fixture.watchId);
    check(wd >= 0, "B2 installed watch exposes its kernel descriptor");

    // FROM then TO with one cookie -> one Renamed.
    fixture.watcher.injectRawEvent(wd, IN_MOVED_FROM, 99, QByteArrayLiteral("old-name"));
    fixture.watcher.injectRawEvent(wd, IN_MOVED_TO, 99, QByteArrayLiteral("new-name"));
    fixture.flush();
    checkEqual(fixture.collector.count(files::fs::WatchEventKind::Renamed), 1,
               "B2 injected FROM+TO pair becomes one Renamed");
    bool paired = false;
    for (const files::fs::WatchEvent &event : fixture.collector.allEvents()) {
        if (event.kind == files::fs::WatchEventKind::Renamed)
            paired = event.oldName == QStringLiteral("old-name")
                     && event.name == QStringLiteral("new-name");
    }
    check(paired, "B2 the injected pair keeps both names");

    // A lone FROM inside the window becomes MovedOut at flush.
    fixture.collector.clear();
    fixture.watcher.injectRawEvent(wd, IN_MOVED_FROM, 7, QByteArrayLiteral("leaving"));
    fixture.flush();
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::MovedOut,
                                            QStringLiteral("leaving")),
               1, "B2 a lone injected FROM becomes MovedOut");

    // Coalescing rank: create then delete in one window nets to Deleted.
    fixture.collector.clear();
    fixture.watcher.injectRawEvent(wd, IN_CREATE, 0, QByteArrayLiteral("flash"));
    fixture.watcher.injectRawEvent(wd, IN_DELETE, 0, QByteArrayLiteral("flash"));
    fixture.flush();
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Created,
                                            QStringLiteral("flash")),
               0, "B2 create-then-delete collapses the Created event");
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Deleted,
                                            QStringLiteral("flash")),
               1, "B2 create-then-delete nets to one Deleted event");

    // An event for an unknown descriptor is ignored, not attributed.
    fixture.collector.clear();
    fixture.watcher.injectRawEvent(987654, IN_CREATE, 0, QByteArrayLiteral("ghost"));
    fixture.flush();
    checkEqual(fixture.collector.allEvents().size(), 0,
               "B2 an event for an unknown descriptor is ignored");

    // Step-0 regression: create-then-rename inside one window (staging temp ->
    // final name) nets to Created(final), never Renamed(missing-temp -> final).
    fixture.collector.clear();
    fixture.watcher.injectRawEvent(wd, IN_CREATE, 0, QByteArrayLiteral(".staged"));
    fixture.watcher.injectRawEvent(wd, IN_MODIFY, 0, QByteArrayLiteral(".staged"));
    fixture.watcher.injectRawEvent(wd, IN_MOVED_FROM, 42, QByteArrayLiteral(".staged"));
    fixture.watcher.injectRawEvent(wd, IN_MOVED_TO, 42, QByteArrayLiteral("final.txt"));
    fixture.flush();
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Created,
                                            QStringLiteral("final.txt")),
               1, "B2 create-then-rename in one window nets to Created(final.txt)");
    checkEqual(fixture.collector.count(files::fs::WatchEventKind::Renamed), 0,
               "B2 create-then-rename in one window does not emit Renamed for unseen temp");
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Created,
                                            QStringLiteral(".staged")),
               0, "B2 create-then-rename leaves no ghost .staged creation");

    // Step-0 regression: delete-then-create (or atomic temp-staging overwrite:
    // IN_CREATE .tmp -> IN_MODIFY .tmp -> IN_MOVED_FROM .tmp -> IN_MOVED_TO existing)
    // inside one window must NOT net to Deleted!
    fixture.collector.clear();
    fixture.watcher.injectRawEvent(wd, IN_DELETE, 0, QByteArrayLiteral("reborn.txt"));
    fixture.watcher.injectRawEvent(wd, IN_CREATE, 0, QByteArrayLiteral("reborn.txt"));
    fixture.flush();
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Deleted,
                                            QStringLiteral("reborn.txt")),
               0, "B2 delete-then-create in one window does not net to Deleted");
    checkEqual(fixture.collector.countNamed(files::fs::WatchEventKind::Modified,
                                            QStringLiteral("reborn.txt")),
               1, "B2 delete-then-create in one window nets to Modified");

    // Step-0 regression: chained rename A -> B -> C inside one window chains
    // into a single Renamed(A -> C).
    fixture.collector.clear();
    fixture.watcher.injectRawEvent(wd, IN_MOVED_FROM, 51, QByteArrayLiteral("a.txt"));
    fixture.watcher.injectRawEvent(wd, IN_MOVED_TO, 51, QByteArrayLiteral("b.txt"));
    fixture.watcher.injectRawEvent(wd, IN_MOVED_FROM, 52, QByteArrayLiteral("b.txt"));
    fixture.watcher.injectRawEvent(wd, IN_MOVED_TO, 52, QByteArrayLiteral("c.txt"));
    fixture.flush();
    checkEqual(fixture.collector.count(files::fs::WatchEventKind::Renamed), 1,
               "B2 chained A -> B -> C in one window emits exactly one Renamed");
    bool chainedOk = false;
    for (const files::fs::WatchEvent &event : fixture.collector.allEvents()) {
        if (event.kind == files::fs::WatchEventKind::Renamed)
            chainedOk = event.oldName == QStringLiteral("a.txt")
                        && event.name == QStringLiteral("c.txt");
    }
    check(chainedOk, "B2 chained rename carries a.txt -> c.txt");

    // Step-0 regression: event-loop coalescing window (no manual flush()) holds
    // events across multiple syscalls inside coalesceWindowMs and drains a
    // maxEventsPerBatch tail automatically on subsequent timer ticks.
    {
        files::fs::DirectoryWatcher timed;
        files::fs::DirectoryWatcher::Options timedOpts;
        timedOpts.coalesceWindowMs = 60;
        timedOpts.maxEventsPerBatch = 3;
        timed.setOptions(timedOpts);
        Collector timedCollector;
        timedCollector.attach(timed);
        if (timed.start() && timed.addWatch(fixture.dir.path()) >= 0) {
            for (int i = 0; i < 7; ++i)
                writeFile(fixture.path(QStringLiteral("auto-%1.txt").arg(i)));
            // Pump immediately for 15 ms (< 60 ms window): QSocketNotifier
            // drains the kernel fd, but the coalescing window must NOT emit yet!
            QElapsedTimer immediate;
            immediate.start();
            while (immediate.elapsed() < 15)
                QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
            checkEqual(timedCollector.batches.size(), 0,
                       "B2 QSocketNotifier drains without emitting before coalesceWindowMs");

            // Now let the event loop run without calling timed.flush(): both
            // the first batch and the deferred maxEventsPerBatch tail must
            // arrive via QTimer alone.
            QElapsedTimer drainWait;
            drainWait.start();
            while (timedCollector.count(files::fs::WatchEventKind::Created) < 7
                   && drainWait.elapsed() < 2000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
                QThread::msleep(5);
            }
            check(timedCollector.batches.size() >= 3,
                  "B2 maxEventsPerBatch=3 delivers 7 creations across >=3 timer-driven batches");
            checkEqual(timedCollector.count(files::fs::WatchEventKind::Created), 7,
                       "B2 all 7 deferred events arrive via QTimer without manual flush()");
            timed.stop();
        }
    }

    fixture.watcher.stop();
}

void testStopAndRestartLifecycle()
{
    QTemporaryDir dir;
    if (!dir.isValid())
        return;

    files::fs::DirectoryWatcher watcher;
    files::fs::DirectoryWatcher::Options options;
    options.coalesceWindowMs = 20;
    watcher.setOptions(options);
    Collector collector;
    collector.attach(watcher);

    // Watch recorded before start(): added at start, not lost.
    const int beforeStart = watcher.addWatch(dir.path());
    check(beforeStart >= 0, "B2 a watch recorded before start() is accepted");
    checkEqual(watcher.watchCount(), 1, "B2 a recorded watch is counted while stopped");
    check(!watcher.hasInotifyDescriptor(), "B2 no descriptor exists before start()");

    check(watcher.start(), "B2 start() succeeds");
    check(watcher.hasInotifyDescriptor(), "B2 start() opens an inotify descriptor");
    check(watcher.kernelWatchDescriptor(beforeStart) >= 0,
          "B2 the pre-start watch is applied by start()");

    writeFile(QDir(dir.path()).filePath(QStringLiteral("while-running.txt")));
    QThread::msleep(60);
    watcher.flush();
    check(collector.countNamed(files::fs::WatchEventKind::Created,
                               QStringLiteral("while-running.txt")) >= 1,
          "B2 the pre-start watch receives events");

    // stop() is final for the session: no signal may arrive afterwards.
    watcher.stop();
    check(!watcher.isRunning(), "B2 stop() marks the watcher stopped");
    check(!watcher.hasInotifyDescriptor(), "B2 stop() closes the inotify descriptor");
    collector.clear();
    writeFile(QDir(dir.path()).filePath(QStringLiteral("after-stop.txt")));
    QThread::msleep(60);
    watcher.flush();
    QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
    checkEqual(collector.allEvents().size(), 0, "B2 no events are delivered after stop()");
    checkEqual(watcher.watchCount(), 1,
               "B2 watched paths survive stop() so a restart can re-apply them");

    // Restart re-applies the recorded watch under the same id.
    check(watcher.start(), "B2 restart() succeeds");
    checkEqual(watcher.kernelWatchDescriptor(beforeStart) >= 0 ? 1 : 0, 1,
               "B2 restart() re-applies the same watch id");
    collector.clear();
    writeFile(QDir(dir.path()).filePath(QStringLiteral("after-restart.txt")));
    QThread::msleep(60);
    watcher.flush();
    check(collector.countNamed(files::fs::WatchEventKind::Created,
                               QStringLiteral("after-restart.txt")) >= 1,
          "B2 events resume after a restart");

    // removeWatch by path and by id.
    check(watcher.removeWatch(dir.path()), "B2 removeWatch(path) removes the watch");
    checkEqual(watcher.watchCount(), 0, "B2 removeWatch(path) decrements the watch count");
    check(!watcher.removeWatch(beforeStart), "B2 removeWatch(id) on a removed watch returns false");
    collector.clear();
    writeFile(QDir(dir.path()).filePath(QStringLiteral("after-remove.txt")));
    QThread::msleep(60);
    watcher.flush();
    checkEqual(collector.allEvents().size(), 0, "B2 no events after the watch is removed");

    watcher.stop();
}

void testDuplicateWatchIsIdempotent()
{
    QTemporaryDir dir;
    if (!dir.isValid())
        return;

    files::fs::DirectoryWatcher watcher;
    if (!watcher.start()) {
        ++g_failures;
        out() << "FAIL: watcher.start()\n";
        return;
    }

    const int first = watcher.addWatch(dir.path());
    const int second = watcher.addWatch(dir.path());
    check(first >= 0, "B2 first addWatch succeeds");
    checkEqual(second, first, "B2 adding the same directory twice returns the same id");
    checkEqual(watcher.watchCount(), 1, "B2 a duplicate addWatch does not stack watches");

    // The path is normalized: a trailing slash is the same directory.
    checkEqual(watcher.addWatch(dir.path() + QLatin1Char('/')), first,
               "B2 a trailing slash still resolves to the same watch");

    watcher.stop();
}

void testManyWatches()
{
    QTemporaryDir root;
    if (!root.isValid())
        return;

    files::fs::DirectoryWatcher watcher;
    files::fs::DirectoryWatcher::Options options;
    options.coalesceWindowMs = 30;
    watcher.setOptions(options);
    Collector collector;
    collector.attach(watcher);
    if (!watcher.start()) {
        ++g_failures;
        out() << "FAIL: watcher.start() for many-watch test\n";
        return;
    }

    const int watchCount = 16;
    QVector<int> ids;
    for (int i = 0; i < watchCount; ++i) {
        const QString directory = QDir(root.path()).filePath(QStringLiteral("dir-%1").arg(i));
        check(QDir().mkpath(directory), "B2 many-watch fixture directory created");
        ids.append(watcher.addWatch(directory));
    }
    int installed = 0;
    for (int id : ids) {
        if (id >= 0)
            ++installed;
    }
    checkEqual(installed, watchCount, "B2 every watch in the batch was installed");
    checkEqual(watcher.watchCount(), watchCount, "B2 watch count matches the installed watches");

    writeFile(QDir(root.path()).filePath(QStringLiteral("dir-7/created.txt")));
    QThread::msleep(60);
    watcher.flush();
    checkEqual(collector.countNamed(files::fs::WatchEventKind::Created,
                                    QStringLiteral("created.txt")),
               1, "B2 the right watch reports the event, once");

    // Remove half and prove no stale callbacks.
    for (int i = 0; i < watchCount; i += 2)
        check(watcher.removeWatch(ids[i]), "B2 even-numbered watch removed");
    collector.clear();
    for (int i = 0; i < watchCount; i += 2)
        writeFile(QDir(root.path()).filePath(QStringLiteral("dir-%1/after-remove.txt").arg(i)));
    QThread::msleep(60);
    watcher.flush();
    for (const files::fs::WatchEvent &event : collector.allEvents()) {
        check(event.name != QStringLiteral("after-remove.txt"),
              "B2 a removed watch delivers no events");
    }

    watcher.stop();
}

void testDrainErrorIsStructured()
{
    Fixture fixture(20);
    if (!fixture.begin())
        return;

    // A read(2) failure on the inotify descriptor (ENOMEM is one the kernel can
    // genuinely return when the queue cannot be allocated) must surface as a
    // structured WatchError on the batch plus rescanRequired, not as a silently
    // dropped batch.
    fixture.watcher.injectReadFailureForTest(ENOMEM);
    fixture.flush();

    checkEqual(fixture.collector.batches.size(), 1, "B2 a drain error produces a batch");
    if (!fixture.collector.batches.isEmpty()) {
        const files::fs::WatchBatch &batch = fixture.collector.batches.first();
        checkEqual(batch.errors.size(), 1, "B2 the drain error is reported once");
        if (!batch.errors.isEmpty()) {
            check(batch.errors.first().kind == files::fs::WatchErrorKind::OutOfMemory,
                  "B2 ENOMEM maps to WatchErrorKind::OutOfMemory");
            checkEqual(batch.errors.first().errnoValue, int(ENOMEM),
                       "B2 the drain error keeps the raw errno");
        }
        check(batch.rescanRequired, "B2 a drain error sets rescanRequired");
    }

    // One shot: the next flush is healthy again.
    fixture.collector.clear();
    writeFile(fixture.path(QStringLiteral("after-drain-error.txt")));
    QThread::msleep(60);
    fixture.flush();
    check(fixture.collector.countNamed(files::fs::WatchEventKind::Created,
                                       QStringLiteral("after-drain-error.txt")) >= 1,
          "B2 watching continues after a drain error");
    check(!fixture.collector.sawRescanRequired(),
          "B2 the drain-error rescan flag is not sticky");

    fixture.watcher.stop();
}

void testDestructionWithoutStopIsSafe()
{
    QTemporaryDir dir;
    if (!dir.isValid())
        return;

    {
        files::fs::DirectoryWatcher watcher;
        if (!watcher.start()) {
            ++g_failures;
            out() << "FAIL: watcher.start() for destruction test\n";
            return;
        }
        check(watcher.addWatch(dir.path()) >= 0, "B2 destruction-test watch installed");
        writeFile(QDir(dir.path()).filePath(QStringLiteral("before-destruction.txt")));
        QThread::msleep(40);
        // No stop(): the destructor must release everything.
    }
    // Getting here without a crash/leak-detector report is the assertion; the
    // fixture directory is also removable afterwards, which proves the
    // descriptor is not holding anything open on platforms that would care.
    check(QDir(dir.path()).removeRecursively(), "B2 fixture removed after watcher destruction");
}

} // namespace

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);

    testCreateModifyDelete();
    testAttributesChanged();
    testRenameWithinDirectory();
    testMoveInAndOut();
    testMoveBetweenTwoWatchedDirectories();

    testBurstCoalescing();
    testWatchedDirectoryDeleted();
    testWatchedDirectoryMoved();
    testWatchAddErrors();
    testOverflowRescanRequired();
    testInjectedRawEventsDeterministic();
    testStopAndRestartLifecycle();
    testDuplicateWatchIsIdempotent();
    testManyWatches();
    testDrainErrorIsStructured();
    testDestructionWithoutStopIsSafe();

    if (g_failures == 0) {
        out() << "PASS: directory watching (inotify, coalescing, recovery, teardown)"
              << (g_skips > 0 ? QStringLiteral(" with %1 skip(s)").arg(g_skips) : QString())
              << '\n';
        out().flush();
        return 0;
    }
    out() << g_failures << " failure(s)\n";
    out().flush();
    return 1;
}
