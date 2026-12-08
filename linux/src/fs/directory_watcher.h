// Copyright (c) Files Community. Licensed under the MIT License.
//
// Module 4, slice 3 — Linux directory watching (inotify) with coalesced,
// structured batches and explicit recovery signals.
//
// Reference basis (Windows):
//   - src/Files.App/ViewModels/ShellViewModel.cs — `WatchForWin32FolderChanges`
//     creates a `FileSystemWatcher` with
//     `NotifyFilter = LastWrite | FileName | DirectoryName` and handles
//     `Created`, `Deleted`, and `Renamed` by calling `RefreshItems(null)`
//     (i.e. it refreshes the whole view rather than applying deltas), while
//     `WatchForLocationRestoration` watches the *parent* of a missing location
//     for the watched folder reappearing (Created + Renamed) and then
//     refreshes once.
//   - src/Files.App/Data/Items/ExpandableSidebarItemBase.cs — a
//     `subfolderWatcher` on `DirectoryName` only, whose events are debounced
//     (`ResyncDebounce = 3s`, "coalesces bursts (extract / clone / build) into a
//     single enumeration") and whose teardown bumps a generation counter so an
//     in-flight resync can never touch a collapsed/pruned tree.
//   - src/Files.App.Server/Caching/DirectoryChangeMonitor.cs — the server-side
//     monitor: `FileName | DirectoryName | LastWrite`, filter matching, an
//     `Error` handler that turns an `InternalBufferOverflowException` into one
//     "everything changed" (`WatcherChangeTypes.All`) notification, and a
//     reconfiguration walk that watches the nearest existing ancestor plus the
//     target's parent when the target is missing.
//   - src/Files.Storage/Contracts/IWatcher.cs — start/stop contract. The two
//     calls are countable in the reference watcher (nested starts must be
//     matched by the same number of stops); this layer instead makes start()
//     idempotent and stop() final, because a reference-counted
//     start/stop pair is where descriptor leaks come from when a caller throws
//     between the calls. Recorded as D-3 in the slice doc.
//
// What this layer does *not* do (deliberately, so no caller can be surprised):
//   - It never watches recursively. The reference's `recursive: true` for the
//     drive watcher is replaced by explicit watches on the directories whose
//     contents matter (a columns/sidebar tree starts one watcher per expanded
//     level — the same shape `ExpandableSidebarItemBase` already uses with a
//     non-recursive `FileSystemWatcher`). Unbounded recursive watch trees cost
//     one inotify descriptor per directory and blow past
//     `fs.inotify.max_user_watches` on large trees (ENOSPC), which this layer
//     reports instead of hiding.
//   - It never applies filesystem deltas to a model. It reports what the kernel
//     said, coalesced, and sets `rescanRequired` when the deltas are provably
//     incomplete (`IN_Q_OVERFLOW`, a watched directory that vanished, a
//     watch whose descriptor became invalid). The caller re-enumerates with
//     `directory_enumeration.h` and reconciles; that is exactly what the
//     reference does (`RefreshItems(null)`), and it is the only contract that
//     stays correct under event loss.
//   - It does not resolve symlinks, glob names, or apply settings filters. The
//     entries it names are raw directory entry names (byte-exact, like slice
//     1's `EntryMetadata::name`), so a caller can join them with
//     `path_semantics::joinPath` and stat them through slice 1.
//
// Event model (inotify -> this layer):
//
//   inotify mask                     | WatchEventKind | notes
//   -------------------------------- | -------------- | ---------------------
//   IN_CREATE                        | Created        | IN_ISDIR flag kept
//   IN_MODIFY (IN_CLOSE_WRITE opt-in)| Modified       |
//   IN_ATTRIB                        | AttributesChanged | chmod, chown, link
//                                    |                | count, extended attrs
//   IN_DELETE                        | Deleted        |
//   IN_MOVED_FROM + IN_MOVED_TO      | Renamed        | cookie-paired within
//                                    |                | one watched directory
//   IN_MOVED_TO (unpaired)           | MovedIn        |
//   IN_MOVED_FROM (unpaired)         | MovedOut       |
//   IN_MOVE_SELF / IN_DELETE_SELF /  | WatchInvalidated | watch is gone; the
//   IN_UNMOUNT / IN_IGNORED          |                | whole watch is dropped
//   IN_Q_OVERFLOW                    | Overflow       | rescanRequired
//
// Pairing rule (D-4): a `IN_MOVED_FROM` is held for the coalescing window and
// paired with a later `IN_MOVED_TO` carrying the same cookie. If the window
// closes without a partner the event is delivered as `MovedOut`; an unpaired
// `IN_MOVED_TO` is delivered as `MovedIn` (it can be paired with a
// `IN_MOVED_FROM` that arrives later inside the same window only if the pair
// is in order — inotify always emits FROM before TO for one rename, so a TO
// without a preceding FROM is a move from *outside* the watch).
//
// Coalescing (D-5): each pending (watch, path) slot tracks which kinds are
// still meaningful for that path and folds the window down to its *net effect*
// rather than keeping a chronology:
//
//   - `Deleted` subsumes every other kind for the path (a path that no longer
//     exists makes "created", "modified", "attrib", "renamed", "moved" moot).
//     So create-then-delete inside one window is one `Deleted`.
//   - `Renamed` subsumes `Created` (a row created and then renamed in one
//     window is a single rename).
//   - `Created` subsumes `MovedIn` (an entry that arrived from outside and
//     stayed is created as far as the view is concerned).
//   - `MovedOut` subsumes `Modified` (nothing left to paint).
//   - Everything else accumulates: a file created, written 500 times, and
//     chmodded 20 times inside one window is one `Created`, one `Modified`,
//     and one `AttributesChanged` — three events, all of them true, and all of
//     them needed to reconcile the row (create it, show the right size/date,
//     show the right permissions). Collapsing those to a single kind is the
//     mistake the first draft made: it silently *hid* a creation.
//
// The batch is capped (`maxEventsPerBatch`, counted in events, never splitting
// one path's set of kinds); the remainder stays queued and the next flush
// delivers it, so a 10,000-file burst arrives as bounded batches instead of one
// unbounded vector. Nothing is ever dropped silently: a truncated *kernel*
// queue sets `rescanRequired`.

#pragma once

#include "entry_metadata.h"
#include "path_semantics.h"

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVector>

#include <memory>

class QTimer;

namespace files::fs {

// ---------------------------------------------------------------------------
// Error taxonomy
// ---------------------------------------------------------------------------

// Why a watch could not be added (or why an existing one stopped being
// usable). Values map from the raw `inotify_add_watch(2)` / construction errno
// onto slice 1's `EntryError` vocabulary so a caller never has to translate
// twice:
//
//   errno     | kind            | meaning on Linux
//   --------- | --------------- | ------------------------------------------
//   ENOENT    | NotFound        | target does not exist (or a component does
//             |                 | not, or it is a broken symlink)
//   EACCES    | PermissionDenied| the target (or an ancestor) is not searchable
//   ENOTDIR   | NotADirectory   | a path component is a file
//   ENOSPC    | WatchLimit      | `fs.inotify.max_user_watches` exhausted
//   EMFILE    | DescriptorLimit | per-process file descriptor limit
//   ENOMEM    | OutOfMemory     | kernel memory for the watch
//   EBADF     | InvalidHandle   | the inotify instance is not usable (closed)
//   other     | Io              | anything else, with the raw errno kept
enum class WatchErrorKind {
    None,
    NotFound,
    PermissionDenied,
    NotADirectory,
    WatchLimit,
    DescriptorLimit,
    OutOfMemory,
    InvalidHandle,
    Io
};

struct WatchError {
    WatchErrorKind kind = WatchErrorKind::None;
    int errnoValue = 0;
    QString message;
    QString path; // the path the failing call was given

    bool isError() const { return kind != WatchErrorKind::None; }
};

// ---------------------------------------------------------------------------
// Events
// ---------------------------------------------------------------------------

enum class WatchEventKind {
    Created,           // IN_CREATE (a directory entry appeared)
    Modified,          // IN_MODIFY / IN_CLOSE_WRITE (contents changed)
    AttributesChanged, // IN_ATTRIB (chmod, chown, link count, xattrs)
    Deleted,           // IN_DELETE
    Renamed,           // IN_MOVED_FROM + IN_MOVED_TO, same cookie, same watch
    MovedIn,           // unpaired IN_MOVED_TO (from outside the watch)
    MovedOut,          // unpaired IN_MOVED_FROM (to outside the watch)
    // The *watch target itself* went away or became unusable. The watch is
    // removed before this event is delivered; `rescanRequired` is true.
    WatchInvalidated,
    // The kernel queue overflowed; events were lost. Every live watch is
    // marked and `rescanRequired` is true; re-enumerate everything.
    QueueOverflow
};

// One coalesced change. `path` is always an absolute, lexically normalized
// path built from the watched directory and the raw entry name;
// `oldPath` is only set for `Renamed` (and for a move-out, as the
// convenience alias of `path`). `name`/`oldName` are the raw entry names.
struct WatchEvent {
    WatchEventKind kind = WatchEventKind::Modified;
    QString path;
    QString oldPath;
    QString name;
    QString oldName;
    bool isDirectory = false; // IN_ISDIR was set (only reliable for create/delete)
    bool fromWatchedDirectory = true; // false for a coalesced cross-watch move

    // Which watch produced it (the watch id returned by addWatch()).
    int watchId = -1;
};

// A batch of coalesced events plus the batch-level recovery flag.
struct WatchBatch {
    QVector<WatchEvent> events;

    // True when the deltas in `events` are *not* a complete description of what
    // changed since the last batch: the kernel queue overflowed, a watched
    // directory vanished, or a watch was removed by the kernel. Callers must
    // re-enumerate (directory_enumeration.h) instead of trusting the deltas.
    bool rescanRequired = false;

    // Watch errors that happened since the last batch (a watch that could not
    // be added when `addWatch` was called asynchronously, or an existing watch
    // whose descriptor stopped working). Per-watch add failures are also
    // returned synchronously from `addWatch`.
    QVector<WatchError> errors;

    bool isEmpty() const { return events.isEmpty() && !rescanRequired && errors.isEmpty(); }
};

// ---------------------------------------------------------------------------
// DirectoryWatcher
// ---------------------------------------------------------------------------

// Watches a set of directories non-recursively through a single inotify
// instance and emits coalesced `WatchBatch`es.
//
// Lifecycle:
//   - All work happens on the thread that creates the object; the object needs
//     a running event loop (QCoreApplication) because it is driven by a
//     QSocketNotifier + QTimer. Tests use a headless QCoreApplication.
//   - `start()` opens the inotify instance; `stop()` closes it, removes every
//     watch, and guarantees no signal is emitted afterwards (a pending batch is
//     discarded, not delivered — the caller is stopping anyway). Both are
//     idempotent.
//   - Destruction stops implicitly. No descriptor or watch survives.
//   - addWatch()/removeWatch() are safe before start() (they are recorded and
//     applied on start()), between batches, and from inside a
//     `batchReady` handler.
//   - A watch whose target is deleted, moved away, or unmounted is dropped by
//     the kernel and by this layer; the batch reports `WatchInvalidated` with
//     the old path and sets `rescanRequired`, and the watch id stops existing
//     (removeWatch() on it returns false). The caller re-adds after its rescan,
//     exactly as the reference's `DirectoryChangeMonitor` reconfigures from the
//     nearest surviving ancestor.
//
// Threading: not thread-safe; one watcher per thread, signals delivered on the
// owning thread.
class DirectoryWatcher : public QObject
{
    Q_OBJECT

public:
    explicit DirectoryWatcher(QObject *parent = nullptr);
    ~DirectoryWatcher() override;

    // Options are copied; changing them after start() affects the next flush
    // (coalescing window) or is rejected for the masks below.
    struct Options {
        // How long after the first pending event the batch is delivered.
        // A value of 0 delivers on the next event-loop iteration. The default
        // matches the reference sidebar's generous debounce intent (3 s) scaled
        // down for a Details view: long enough to collapse an extract/build
        // burst, short enough that a single copy appears immediately.
        int coalesceWindowMs = 250;

        // Hard cap on events per emitted batch. The remainder stays queued.
        int maxEventsPerBatch = 512;

        // `IN_CLOSE_WRITE` in addition to `IN_MODIFY`. The reference's
        // `FileSystemWatcher` reports one `Changed` per write *and* one on
        // close; inotify reports one IN_MODIFY per write(2), which can be
        // thousands of events for one copy. IN_CLOSE_WRITE is the event that
        // means "the file is done"; enabling it is the closer mapping for a
        // file manager. Both are coalesced to one `Modified` per path either
        // way, so the default (false) stays quiet; true adds the close event
        // for callers that want a "finished writing" signal.
        bool reportCloseWrite = false;

        // `IN_DONT_FOLLOW` for the watched directory path itself. Off by
        // default because the reference watches the resolved folder; callers
        // that must not follow a symlinked location can turn it on.
        bool doNotFollowWatchTarget = false;

        // `IN_EXCL_UNLINK`: stop reporting events for an unlinked file whose
        // descriptor is still open (a deleted-but-held temp file). On by
        // default; the reference watcher's name-based model never saw such
        // events either.
        bool excludeUnlinked = true;
    };

    void setOptions(const Options &options);
    Options options() const;

    // Opens the inotify instance and starts delivering batches. Applies every
    // watch recorded by addWatch() while stopped. Returns false and fills
    // `error()` when the instance cannot be created (EMFILE/ENOMEM/ENOSYS).
    bool start();
    void stop();
    bool isRunning() const;

    // Adds a watch on one directory. Returns the watch id (>= 0) on success or
    // -1 with `lastError()` filled. Re-adding an already watched path returns
    // the existing id (the reference's `DirectoryChangeMonitor` reconfigures
    // instead of stacking watchers; this layer keeps one watch per path).
    // The path is normalized and must exist and be a directory; the watch is
    // not recursive.
    int addWatch(const QString &directoryPath);

    // Removes one watch, silently if it does not exist. Returns true when a
    // watch was removed.
    bool removeWatch(int watchId);
    bool removeWatch(const QString &directoryPath);

    // Watches currently installed (including ones recorded before start()).
    int watchCount() const;
    QStringList watchedPaths() const;

    // The last addWatch()/removeWatch() failure (cleared by a successful call).
    WatchError lastError() const;

    // Synchronously drains the kernel queue, coalesces, and emits `batchReady`
    // if anything is pending. Normally driven by the event loop; exposed for
    // tests and for callers that want to flush before a screenshot/refresh.
    void flush();

    // --- Test hooks (deterministic, no sleeps required) ---------------------

    // Inject a synthetic raw inotify event for the *kernel* descriptor `wd`
    // (as returned by kernelWatchDescriptor()) and `name`, as if the kernel
    // had produced it. `mask` uses the inotify bits from <sys/inotify.h>
    // (IN_CREATE, IN_MODIFY, ...). Used by tests to exercise overflow, cookie
    // pairing, ordering, and invalidation deterministically; never called by
    // production code.
    void injectRawEvent(int kernelWatchDescriptor, quint32 mask, quint32 cookie,
                        const QByteArray &name);

    // Deliver a synthetic `IN_Q_OVERFLOW` exactly as the kernel would (mask
    // IN_Q_OVERFLOW, wd = -1). Equivalent to `injectRawEvent(-1,
    // IN_Q_OVERFLOW, 0, {})` and kept as its own entry point so a test reads
    // like the kernel contract it exercises.
    void injectOverflow();

    // True when an inotify instance is open. Exposed so a test can prove
    // teardown released the descriptor.
    bool hasInotifyDescriptor() const;

    // Make the next kernel drain behave as if read(2) failed with `errnoValue`
    // (one shot). Exercises the structured drain-error path — a `WatchError` on
    // the next batch plus `rescanRequired` — without needing to provoke a real
    // kernel failure. Test hook only; never called by production code.
    void injectReadFailureForTest(int errnoValue);

    // The kernel watch descriptor currently installed for `watchId`, or -1.
    // Exposed for the tests' raw-event injection (an injected event must carry
    // the descriptor the kernel would have used).
    int kernelWatchDescriptor(int watchId) const;

signals:
    void batchReady(const files::fs::WatchBatch &batch);

private:
    struct Private;
    std::unique_ptr<Private> d;
};

// Maps slice 1's per-entry error taxonomy (entry_metadata.h) onto the watch
// taxonomy above, so a caller that already classifies `listDirectory` failures
// does not grow a second mapping. ELOOP / ENAMETOOLONG / Io map to Io: the
// kernel could not give a watch for a reason that is neither existence nor
// permission. Implemented in directory_watcher.cpp and exercised by the tests.
WatchErrorKind watchErrorKindFromEntryError(EntryError::Kind kind);

} // namespace files::fs
