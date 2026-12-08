// Copyright (c) Files Community. Licensed under the MIT License.
//
// Linux directory watching; see directory_watcher.h for the reference mapping,
// the event model, and the decisions (D-3..D-6) recorded in
// docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md.

#include "directory_watcher.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QPair>
#include <QSocketNotifier>
#include <QTimer>

#include <sys/inotify.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstring>

namespace files::fs {

namespace {

// The kernel mask this layer asks for. Deliberately not IN_ALL_EVENTS: opens,
// accesses, and close-without-write are noise no caller needs (the reference
// watchers never ask for LastAccess either), and every extra bit is queue
// pressure that makes IN_Q_OVERFLOW more likely on a busy tree.
uint32_t watchMask(const DirectoryWatcher::Options &options)
{
    // IN_ONLYDIR: this layer watches directories only; a file target is
    // reported as ENOTDIR at add time instead of silently watching a file.
    uint32_t mask = IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_ATTRIB
                    | IN_MODIFY | IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT
                    | IN_ONLYDIR;
    if (options.reportCloseWrite)
        mask |= IN_CLOSE_WRITE;
    if (options.doNotFollowWatchTarget)
        mask |= IN_DONT_FOLLOW;
    if (options.excludeUnlinked)
        mask |= IN_EXCL_UNLINK;
    return mask;
}

WatchErrorKind classifyErrno(int error)
{
    switch (error) {
    case 0: return WatchErrorKind::None;
    case ENOENT: return WatchErrorKind::NotFound;
    case EACCES:
    case EPERM: return WatchErrorKind::PermissionDenied;
    case ENOTDIR: return WatchErrorKind::NotADirectory;
    case ENOSPC:
        // `fs.inotify.max_user_watches` exhausted (the kernel's answer to
        // "cannot allocate a watch"), or, for read(2), a full queue.
        return WatchErrorKind::WatchLimit;
    case EMFILE:
    case ENFILE: return WatchErrorKind::DescriptorLimit;
    case ENOMEM: return WatchErrorKind::OutOfMemory;
    case EBADF: return WatchErrorKind::InvalidHandle;
    default: return WatchErrorKind::Io;
    }
}

QString errnoMessage(int error)
{
    return QString::fromLocal8Bit(std::strerror(error));
}

WatchError makeError(WatchErrorKind kind, int errnoValue, const QString &path,
                     const QString &message)
{
    WatchError error;
    error.kind = kind;
    error.errnoValue = errnoValue;
    error.path = path;
    error.message = message;
    return error;
}

} // namespace

// Maps slice 1's EntryError taxonomy onto the watch taxonomy so callers that
// already handle `listDirectory` failures do not need a second mapping. Public
// (rather than an anonymous-namespace helper) so the tests exercise the
// equivalence instead of trusting a prose claim.
WatchErrorKind watchErrorKindFromEntryError(EntryError::Kind kind)
{
    switch (kind) {
    case EntryError::Kind::None: return WatchErrorKind::None;
    case EntryError::Kind::NotFound: return WatchErrorKind::NotFound;
    case EntryError::Kind::PermissionDenied: return WatchErrorKind::PermissionDenied;
    case EntryError::Kind::Loop:
    case EntryError::Kind::NameTooLong:
    case EntryError::Kind::Io:
    case EntryError::Kind::Unknown:
        break;
    }
    // ELOOP/ENAMETOOLONG/Io all mean "the kernel could not give us a watch on
    // this path for a reason that is not a permission or existence question".
    return WatchErrorKind::Io;
}

struct DirectoryWatcher::Private {
    static constexpr int kWatchKindCount = 7;

    struct PendingWatch {
        QString path;
        int watchId = -1;
    };

    struct HeldMove {
        int watchId = -1;
        QString name;
        bool isDirectory = false;
    };

    // One pending change for one (watch, name) pair, expressed as the *net*
    // effect of the window rather than as a chronology. A burst that creates a
    // file and then writes it is "it exists and its metadata changed", which a
    // reconcile needs as Created (to insert the row) plus Modified (to paint
    // the right size/date) — not as one event that hides the creation. A file
    // that is created and then deleted inside the window nets to Deleted, and
    // one that is renamed and then deleted nets to Deleted too.
    struct Slot {
        int watchId = -1;
        QString name;
        QString absolutePath; // when non-empty, overrides join(watch dir, name)
        int kindCount = kWatchKindCount;
        WatchEventKind kinds[kWatchKindCount] = {
            WatchEventKind::Created, WatchEventKind::Modified,
            WatchEventKind::AttributesChanged, WatchEventKind::Renamed,
            WatchEventKind::MovedIn, WatchEventKind::MovedOut,
            WatchEventKind::Deleted};
        bool present[kWatchKindCount] = {false, false, false, false,
                                         false, false, false};
        bool isDirectory = false;
        QString oldName;
        QString oldPath;
        bool watchInvalidated = false;

        bool has(WatchEventKind kind) const
        {
            for (int i = 0; i < kindCount; ++i) {
                if (kinds[i] == kind)
                    return present[i];
            }
            return false;
        }

        void set(WatchEventKind kind)
        {
            for (int i = 0; i < kindCount; ++i) {
                if (kinds[i] == kind) {
                    present[i] = true;
                    return;
                }
            }
        }

        void clear(WatchEventKind kind)
        {
            for (int i = 0; i < kindCount; ++i) {
                if (kinds[i] == kind)
                    present[i] = false;
            }
        }

        // Net-effect normalization, run after every merge:
        //   - Deleted subsumes every other pending kind for the path (it is
        //     gone; nothing else can be reconciled).
        //   - Renamed subsumes Created (a row that was created and renamed in
        //     one window is one rename) and Created subsumes MovedIn (an entry
        //     that moved in and stayed has no distinct creation).
        void normalize()
        {
            if (has(WatchEventKind::Deleted)) {
                for (int i = 0; i < kindCount; ++i) {
                    if (kinds[i] != WatchEventKind::Deleted)
                        present[i] = false;
                }
                return;
            }
            if (has(WatchEventKind::Renamed))
                clear(WatchEventKind::Created);
            if (has(WatchEventKind::Created))
                clear(WatchEventKind::MovedIn);
            if (has(WatchEventKind::MovedOut))
                clear(WatchEventKind::Modified);
        }
    };

    DirectoryWatcher *q = nullptr;
    Options options;

    int fd = -1;
    bool running = false;
    QSocketNotifier *notifier = nullptr;
    QTimer *coalesceTimer = nullptr;

    // Watch ids are assigned here, not taken from the kernel: after a kernel
    // watch is dropped its descriptor number can be reused for an unrelated
    // object, so a caller must never see one id for two paths.
    int nextId = 1;
    QHash<int, int> wdByWatchId;  // watch id -> kernel wd (installed only)
    QHash<int, int> watchIdByWd;  // kernel wd -> watch id (installed only)
    QHash<int, QString> pathByWatchId; // installed + recorded while stopped
    QHash<QString, int> watchIdByPath;
    QVector<PendingWatch> pending; // recorded while stopped

    QVector<Slot> pendingSlots;                    // insertion order = batch order
    QHash<QPair<int, QString>, int> slotIndex;
    QHash<quint32, HeldMove> heldFrom;
    bool overflowSeen = false;
    bool rescanRequired = false;
    QVector<WatchError> pendingErrors;
    int drainFailureForTest = 0;

    WatchError lastError;

    // --- state ------------------------------------------------------------

    // Arms the single-shot coalescing timer when the first event of a window
    // arrives. Later events within the window do *not* restart it: the window
    // starts at the first pending change, so a continuous stream of writes
    // still delivers on schedule instead of being starved by its own tail.
    void armCoalesceTimer()
    {
        if (coalesceTimer && !coalesceTimer->isActive())
            coalesceTimer->start();
    }

    void clearBatchState()
    {
        pendingSlots.clear();
        slotIndex.clear();
        heldFrom.clear();
        overflowSeen = false;
        rescanRequired = false;
        pendingErrors.clear();
    }

    void closeInstance()
    {
        // Deleted immediately, not deleteLater()'d: stop() may be called from a
        // destructor with no running event loop (a test that stops a watcher
        // and returns), and a deferred delete would leave the child QObjects
        // parented to a dying watcher. The signal connections are dropped
        // first, so no callback can fire between the delete and the close.
        if (notifier) {
            notifier->setEnabled(false);
            notifier->disconnect(q);
            delete notifier;
            notifier = nullptr;
        }
        if (coalesceTimer) {
            coalesceTimer->stop();
            coalesceTimer->disconnect(q);
            delete coalesceTimer;
            coalesceTimer = nullptr;
        }
        if (fd >= 0) {
            ::close(fd); // releases every kernel watch
            fd = -1;
        }
        running = false;
        wdByWatchId.clear();
        watchIdByWd.clear();
        // pathByWatchId/watchIdByPath survive a stop() so a restart restores
        // the same watches under the same ids (and so removal still works).
        pending.clear();
        const QList<int> ids = pathByWatchId.keys();
        for (int watchId : ids) {
            PendingWatch watch;
            watch.path = pathByWatchId.value(watchId);
            watch.watchId = watchId;
            pending.append(watch);
        }
        clearBatchState();
    }

    // Takes a watch out of the maps without touching the kernel. Returns the
    // path it had, or an empty string when the id was unknown.
    QString forgetWatch(int watchId)
    {
        const QString path = pathByWatchId.take(watchId);
        if (!path.isNull())
            watchIdByPath.remove(path);
        const auto wdIt = wdByWatchId.find(watchId);
        if (wdIt != wdByWatchId.end()) {
            watchIdByWd.remove(wdIt.value());
            wdByWatchId.erase(wdIt);
        }
        return path;
    }

    Slot &slotFor(int watchId, const QString &name)
    {
        const QPair<int, QString> key(watchId, name);
        const auto found = slotIndex.constFind(key);
        if (found != slotIndex.constEnd())
            return pendingSlots[found.value()];
        slotIndex.insert(key, pendingSlots.size());
        pendingSlots.append(Slot());
        Slot &slot = pendingSlots.last();
        slot.watchId = watchId;
        slot.name = name;
        return slot;
    }

    void appendPathSlot(int watchId, const QString &absolutePath, WatchEventKind kind)
    {
        armCoalesceTimer();
        Slot &slot = slotFor(watchId, QString());
        slot.absolutePath = absolutePath;
        slot.watchInvalidated = true;
        Q_UNUSED(kind);
    }

    void appendEntrySlot(int watchId, const QString &name, WatchEventKind kind,
                         bool isDirectory, const QString &oldName = QString())
    {
        armCoalesceTimer();
        Slot &slot = slotFor(watchId, name);
        if (kind == WatchEventKind::Created || kind == WatchEventKind::MovedIn) {
            if (slot.has(WatchEventKind::Deleted) || slot.has(WatchEventKind::MovedOut)) {
                // Re-created inside the same window after being deleted or
                // moved out: the entry had already existed before the window
                // and exists again now, so net effect is Modified (plus any
                // new metadata), not Deleted.
                slot.clear(WatchEventKind::Deleted);
                slot.clear(WatchEventKind::MovedOut);
                slot.set(WatchEventKind::Modified);
                slot.isDirectory = slot.isDirectory || isDirectory;
                slot.normalize();
                return;
            }
        }
        slot.set(kind);
        slot.isDirectory = slot.isDirectory || isDirectory;
        if (kind == WatchEventKind::Renamed && !oldName.isEmpty())
            slot.oldName = oldName;
        slot.normalize();
    }

    // Held FROM events that never met their TO are moves out of the watch.
    void releaseHeldMoves()
    {
        for (auto it = heldFrom.constBegin(); it != heldFrom.constEnd(); ++it) {
            const HeldMove &held = it.value();
            if (!pathByWatchId.contains(held.watchId))
                continue; // the watch was removed meanwhile; nothing to report
            appendEntrySlot(held.watchId, held.name, WatchEventKind::MovedOut,
                            held.isDirectory);
        }
        heldFrom.clear();
    }

    void handleRawEvent(int wd, quint32 mask, quint32 cookie, const QByteArray &nameBytes)
    {
        if (mask & IN_Q_OVERFLOW) {
            // The kernel dropped events: no delta set since the last batch is
            // known to be complete. Report it once per batch.
            overflowSeen = true;
            rescanRequired = true;
            armCoalesceTimer();
            return;
        }

        const auto watchFound = watchIdByWd.constFind(wd);
        if (watchFound == watchIdByWd.constEnd()) {
            // An event for a watch that is gone (removed here, or invalidated
            // earlier). The kernel can still deliver already-queued events for
            // a removed descriptor; they are stale and must not reach a caller.
            return;
        }
        const int watchId = watchFound.value();
        const QString directory = pathByWatchId.value(watchId);

        if (mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_UNMOUNT | IN_IGNORED)) {
            // The watched directory itself was deleted, renamed away, or its
            // filesystem went away. The kernel keeps a watch across
            // IN_MOVE_SELF (it follows the inode), so this layer drops it
            // explicitly rather than leaving a watch whose recorded path is a
            // lie. The caller gets the old path back and re-adds after its
            // rescan (the reference's DirectoryChangeMonitor reconfigures from
            // the nearest surviving ancestor in the same situation).
            forgetWatch(watchId);
            if (fd >= 0 && !(mask & (IN_IGNORED | IN_UNMOUNT)) && wd >= 0)
                ::inotify_rm_watch(fd, wd); // the kernel answers with IN_IGNORED
            rescanRequired = true;
            appendPathSlot(watchId, directory, WatchEventKind::WatchInvalidated);
            return;
        }

        const QString name = QFile::decodeName(nameBytes);
        if (name.isEmpty())
            return; // only watch-level events carry an empty name

        const bool isDirectory = (mask & IN_ISDIR) != 0;

        if (mask & IN_MOVED_FROM) {
            // Hold for the coalescing window so a following IN_MOVED_TO with
            // the same cookie becomes one rename instead of a remove + add.
            HeldMove held;
            held.watchId = watchId;
            held.name = name;
            held.isDirectory = isDirectory;
            heldFrom.insert(cookie, held);
            armCoalesceTimer();
            return;
        }

        if (mask & IN_MOVED_TO) {
            const auto held = heldFrom.find(cookie);
            if (held != heldFrom.end()) {
                const HeldMove from = held.value();
                heldFrom.erase(held);
                if (from.watchId == watchId) {
                    // Rename inside one watched directory: one event carrying
                    // both names, with the old name's slot folded away.
                    QString effectiveOldName = from.name;
                    const QPair<int, QString> oldKey(watchId, from.name);
                    const auto oldIndex = slotIndex.constFind(oldKey);
                    bool oldAppearedThisWindow = false;
                    if (oldIndex != slotIndex.constEnd()) {
                        Slot &oldSlot = pendingSlots[oldIndex.value()];
                        if (!oldSlot.has(WatchEventKind::Deleted)) {
                            oldAppearedThisWindow = oldSlot.has(WatchEventKind::Created)
                                                    || oldSlot.has(WatchEventKind::MovedIn);
                            if (oldSlot.has(WatchEventKind::Renamed) && !oldSlot.oldName.isEmpty()) {
                                // Chain A -> B -> C inside one window into a
                                // single Renamed(A -> C) rather than leaving an
                                // obsolete Renamed(A -> B) for the vanished B.
                                effectiveOldName = oldSlot.oldName;
                            }
                            oldSlot.clear(WatchEventKind::Created);
                            oldSlot.clear(WatchEventKind::MovedIn);
                            oldSlot.clear(WatchEventKind::Modified);
                            oldSlot.clear(WatchEventKind::AttributesChanged);
                            oldSlot.clear(WatchEventKind::Renamed);
                            oldSlot.oldName.clear();
                            oldSlot.watchInvalidated = false;
                            slotIndex.remove(oldKey);
                            oldSlot = Slot();
                        }
                    }

                    Slot &slot = slotFor(watchId, name);
                    if (oldAppearedThisWindow) {
                        // Created or moved-in as A then renamed to B inside one
                        // window: no row for A ever reached the caller, so the
                        // net effect is Created(B).
                        slot.set(WatchEventKind::Created);
                    } else if (effectiveOldName == name) {
                        // A -> B -> A inside one window: the entry stayed at A
                        // and may have changed metadata/contents.
                        slot.clear(WatchEventKind::Deleted);
                        slot.set(WatchEventKind::Modified);
                    } else {
                        // If `name` previously existed and was deleted/moved
                        // out in this window, `Renamed(effectiveOldName -> name)`
                        // replaces it cleanly; clear Deleted/MovedOut so
                        // normalize() does not collapse the surviving rename
                        // into Deleted(name).
                        slot.clear(WatchEventKind::Deleted);
                        slot.clear(WatchEventKind::MovedOut);
                        slot.set(WatchEventKind::Renamed);
                        slot.oldName = effectiveOldName;
                    }
                    slot.isDirectory = slot.isDirectory || isDirectory;
                    slot.normalize();
                } else {
                    // Rename between two watched directories: the pair cannot
                    // be represented by one event, so it becomes a move-out on
                    // the source watch and a move-in on the destination watch.
                    appendEntrySlot(from.watchId, from.name, WatchEventKind::MovedOut,
                                    from.isDirectory);
                    appendEntrySlot(watchId, name, WatchEventKind::MovedIn, isDirectory);
                }
                return;
            }
            // No preceding FROM in this window: the entry came from outside
            // any watch. inotify always emits FROM before TO for one rename, so
            // this is not a reordering.
            appendEntrySlot(watchId, name, WatchEventKind::MovedIn, isDirectory);
            return;
        }

        if (mask & IN_CREATE) {
            appendEntrySlot(watchId, name, WatchEventKind::Created, isDirectory);
            return;
        }
        if (mask & IN_DELETE) {
            appendEntrySlot(watchId, name, WatchEventKind::Deleted, isDirectory);
            return;
        }
        if (mask & IN_ATTRIB) {
            appendEntrySlot(watchId, name, WatchEventKind::AttributesChanged, isDirectory);
            return;
        }
        if (mask & IN_MODIFY) {
            appendEntrySlot(watchId, name, WatchEventKind::Modified, isDirectory);
            return;
        }
        if (mask & IN_CLOSE_WRITE) {
            // Only requested when Options::reportCloseWrite is on; reported as
            // a modification ("the file is done").
            appendEntrySlot(watchId, name, WatchEventKind::Modified, isDirectory);
            return;
        }
        // Anything else (IN_ACCESS, IN_OPEN, IN_CLOSE_NOWRITE, ...) was not
        // requested and is ignored rather than guessed at.
    }

    void drainKernel()
    {
        if (fd < 0)
            return;
        if (drainFailureForTest != 0) {
            // Test hook: pretend read(2) failed with this errno, so the error
            // path (structured WatchError + rescanRequired) is exercised
            // deterministically instead of requiring a real kernel failure.
            const int error = drainFailureForTest;
            drainFailureForTest = 0;
            pendingErrors.append(makeError(
                classifyErrno(error), error, QString(),
                QStringLiteral("read(inotify) failed: %1").arg(errnoMessage(error))));
            rescanRequired = true;
            armCoalesceTimer();
            return;
        }
        // 64 KiB is the documented minimum a read(2) must accept; one event is
        // at most sizeof(inotify_event) + NAME_MAX + 1 bytes with this mask, so
        // this buffer never splits an event.
        alignas(inotify_event) char buffer[64 * 1024];
        for (;;) {
            const ssize_t count = ::read(fd, buffer, sizeof(buffer));
            if (count < 0) {
                if (errno == EINTR)
                    continue;
                if (errno == EAGAIN)
                    return; // queue drained (IN_NONBLOCK)
                const int error = errno;
                pendingErrors.append(makeError(
                    classifyErrno(error), error, QString(),
                    QStringLiteral("read(inotify) failed: %1").arg(errnoMessage(error))));
                rescanRequired = true;
                return;
            }
            if (count == 0)
                return;

            ssize_t offset = 0;
            while (offset + static_cast<ssize_t>(sizeof(inotify_event)) <= count) {
                const inotify_event *event =
                    reinterpret_cast<const inotify_event *>(buffer + offset);
                const size_t nameCapacity =
                    std::min<size_t>(event->len, static_cast<size_t>(count - offset)
                                                     - sizeof(inotify_event));
                const QByteArray rawName(event->name,
                                         static_cast<int>(::strnlen(event->name, nameCapacity)));
                handleRawEvent(event->wd, event->mask, event->cookie, rawName);
                offset += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
            }
        }
    }

    // Folds held moves, then converts the pending slot list into events. Never
    // emits.
    WatchBatch buildBatch()
    {
        releaseHeldMoves();

        WatchBatch batch;
        batch.rescanRequired = rescanRequired;
        batch.errors = pendingErrors;

        if (overflowSeen) {
            WatchEvent overflow;
            overflow.kind = WatchEventKind::QueueOverflow;
            batch.events.append(overflow);
        }

        // Expand each slot into at most one event per pending kind, in the
        // documented kind order so a batch is deterministic.
        QVector<WatchEvent> expanded;
        expanded.reserve(pendingSlots.size());
        for (const Slot &slot : pendingSlots) {
            if (slot.watchInvalidated) {
                WatchEvent event;
                event.kind = WatchEventKind::WatchInvalidated;
                event.watchId = slot.watchId;
                event.path = slot.absolutePath;
                expanded.append(event);
                continue;
            }
            const QString directory = pathByWatchId.value(slot.watchId);
            const QString basePath = joinPath(directory, slot.name);
            for (int i = 0; i < slot.kindCount; ++i) {
                if (!slot.present[i])
                    continue;
                WatchEvent event;
                event.kind = slot.kinds[i];
                event.watchId = slot.watchId;
                event.name = slot.name;
                event.isDirectory = slot.isDirectory;
                event.path = basePath;
                if (event.kind == WatchEventKind::Renamed) {
                    event.oldName = slot.oldName;
                    event.oldPath = joinPath(directory, slot.oldName);
                } else if (event.kind == WatchEventKind::MovedOut) {
                    event.oldName = slot.name;
                    event.oldPath = basePath;
                }
                expanded.append(event);
            }
        }

        // Cap the batch; the undelivered tail is rebuilt into slots so nothing
        // is lost (a path keeps all of its pending kinds together, so splitting
        // never separates a Created from the Modified that followed it).
        const int cap = std::max(1, options.maxEventsPerBatch);
        int delivered = 0;
        int consumedSlots = 0;
        while (consumedSlots < pendingSlots.size()) {
            const Slot &slot = pendingSlots[consumedSlots];
            int count = 0;
            if (slot.watchInvalidated) {
                count = 1;
            } else {
                for (int i = 0; i < slot.kindCount; ++i)
                    count += slot.present[i] ? 1 : 0;
            }
            if (count == 0) {
                // A slot with nothing pending (fully subsumed by a sibling
                // kind) is dropped rather than counted.
                ++consumedSlots;
                continue;
            }
            if (delivered > 0 && delivered + count > cap)
                break; // always deliver at least one whole slot
            delivered += count;
            ++consumedSlots;
        }
        for (int i = 0; i < expanded.size() && i < delivered; ++i)
            batch.events.append(expanded[i]);

        if (consumedSlots < pendingSlots.size()) {
            QVector<Slot> remaining;
            remaining.reserve(pendingSlots.size() - consumedSlots);
            for (int i = consumedSlots; i < pendingSlots.size(); ++i)
                remaining.append(pendingSlots[i]);
            pendingSlots = remaining;
            slotIndex.clear();
            for (int i = 0; i < pendingSlots.size(); ++i)
                slotIndex.insert(QPair<int, QString>(pendingSlots[i].watchId,
                                                     pendingSlots[i].name), i);
            // Re-arm the coalescing timer so the deferred tail is delivered on
            // the next tick even if no further kernel events arrive.
            armCoalesceTimer();
        } else {
            pendingSlots.clear();
            slotIndex.clear();
        }

        // The batch-level flags describe *this* delivery; a deferred tail has
        // no new overflow or error of its own but its deltas are still
        // incomplete if the flag was set, so the caller has already been told
        // to rescan.
        overflowSeen = false;
        rescanRequired = false;
        pendingErrors.clear();
        return batch;
    }

    WatchError addWatchNow(const QString &path, int watchId)
    {
        const QByteArray encoded = QFile::encodeName(path);
        const int wd = ::inotify_add_watch(fd, encoded.constData(), watchMask(options));
        if (wd < 0) {
            const int error = errno;
            return makeError(classifyErrno(error), error, path,
                             QStringLiteral("inotify_add_watch(%1) failed: %2")
                                 .arg(path, errnoMessage(error)));
        }
        wdByWatchId.insert(watchId, wd);
        watchIdByWd.insert(wd, watchId);
        // inotify_add_watch() on an already-watched inode returns the existing
        // descriptor; the maps above then hold one entry per descriptor, which
        // is what the kernel will report against.
        return WatchError();
    }
};

DirectoryWatcher::DirectoryWatcher(QObject *parent)
    : QObject(parent), d(new Private)
{
    d->q = this;
}

DirectoryWatcher::~DirectoryWatcher()
{
    d->closeInstance();
}

void DirectoryWatcher::setOptions(const Options &options)
{
    d->options = options;
    if (d->coalesceTimer)
        d->coalesceTimer->setInterval(std::max(0, d->options.coalesceWindowMs));
}

DirectoryWatcher::Options DirectoryWatcher::options() const
{
    return d->options;
}

bool DirectoryWatcher::start()
{
    if (d->running)
        return true;

    // IN_NONBLOCK so the read loop drains and returns instead of blocking the
    // GUI thread; IN_CLOEXEC so a child process never inherits the descriptor.
    d->fd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (d->fd < 0) {
        const int error = errno;
        d->lastError = makeError(classifyErrno(error), error, QString(),
                                 QStringLiteral("inotify_init1 failed: %1")
                                     .arg(errnoMessage(error)));
        d->running = false;
        return false;
    }

    d->notifier = new QSocketNotifier(d->fd, QSocketNotifier::Read, this);
    QObject::connect(d->notifier, &QSocketNotifier::activated, this,
                     [this]() { d->drainKernel(); });

    d->coalesceTimer = new QTimer(this);
    d->coalesceTimer->setSingleShot(true);
    d->coalesceTimer->setInterval(std::max(0, d->options.coalesceWindowMs));
    QObject::connect(d->coalesceTimer, &QTimer::timeout, this, [this]() { flush(); });

    d->running = true;

    // Apply watches recorded while stopped. A failure is reported per watch and
    // never stops the others: one unreadable directory must not blind the rest,
    // exactly as a per-entry error never aborts a directory listing (slice 1).
    const QVector<Private::PendingWatch> pending = d->pending;
    d->pending.clear();
    for (const Private::PendingWatch &watch : pending) {
        const WatchError error = d->addWatchNow(watch.path, watch.watchId);
        if (error.isError()) {
            d->pathByWatchId.remove(watch.watchId);
            d->watchIdByPath.remove(watch.path);
            d->pendingErrors.append(error);
        }
    }
    return true;
}

void DirectoryWatcher::stop()
{
    if (!d->running && d->fd < 0)
        return;
    // Everything is dropped, including a pending batch: the caller is stopping
    // and no signal may arrive after this returns (D-3).
    d->closeInstance();
}

bool DirectoryWatcher::isRunning() const
{
    return d->running;
}

int DirectoryWatcher::addWatch(const QString &directoryPath)
{
    if (directoryPath.isEmpty()) {
        d->lastError = makeError(WatchErrorKind::NotFound, ENOENT, directoryPath,
                                 QStringLiteral("empty watch path"));
        return -1;
    }
    const QString normalized = normalizePath(QFileInfo(directoryPath).absoluteFilePath());
    if (normalized.isEmpty()) {
        d->lastError = makeError(WatchErrorKind::Io, 0, directoryPath,
                                 QStringLiteral("empty watch path"));
        return -1;
    }

    if (const auto existing = d->watchIdByPath.constFind(normalized);
        existing != d->watchIdByPath.constEnd()) {
        // Already watched (or recorded). One watch per path; the reference
        // reconfigures rather than stacking watchers.
        for (const Private::PendingWatch &watch : d->pending) {
            if (watch.path == normalized)
                return watch.watchId;
        }
        return existing.value();
    }

    const int watchId = d->nextId++;
    d->pathByWatchId.insert(watchId, normalized);
    d->watchIdByPath.insert(normalized, watchId);

    if (!d->running) {
        Private::PendingWatch pending;
        pending.path = normalized;
        pending.watchId = watchId;
        d->pending.append(pending);
        d->lastError = WatchError();
        return watchId;
    }

    const WatchError error = d->addWatchNow(normalized, watchId);
    if (error.isError()) {
        d->pathByWatchId.remove(watchId);
        d->watchIdByPath.remove(normalized);
        d->lastError = error;
        return -1;
    }
    d->lastError = WatchError();
    return watchId;
}

bool DirectoryWatcher::removeWatch(int watchId)
{
    const auto pathIt = d->pathByWatchId.constFind(watchId);
    if (pathIt == d->pathByWatchId.constEnd())
        return false;
    const QString path = pathIt.value();

    for (int i = 0; i < d->pending.size(); ++i) {
        if (d->pending[i].watchId == watchId) {
            d->pending.removeAt(i);
            d->pathByWatchId.remove(watchId);
            d->watchIdByPath.remove(path);
            return true;
        }
    }

    const auto wdIt = d->wdByWatchId.constFind(watchId);
    if (wdIt == d->wdByWatchId.constEnd()) {
        // Recorded but not installed (a start() failure left it dangling).
        d->pathByWatchId.remove(watchId);
        d->watchIdByPath.remove(path);
        return true;
    }

    const int wd = wdIt.value();
    d->forgetWatch(watchId);
    if (d->fd >= 0 && ::inotify_rm_watch(d->fd, wd) != 0) {
        const int error = errno;
        // EINVAL means the kernel had already dropped this watch (the target
        // vanished); the local bookkeeping is all that was left to do.
        if (error != EINVAL) {
            d->lastError = makeError(classifyErrno(error), error, path,
                                     QStringLiteral("inotify_rm_watch failed: %1")
                                         .arg(errnoMessage(error)));
            return false;
        }
    }

    // Purge anything already folded for this watch so a batch never names a
    // watch the caller has dropped.
    for (int i = d->pendingSlots.size() - 1; i >= 0; --i) {
        if (d->pendingSlots[i].watchId == watchId)
            d->pendingSlots.removeAt(i);
    }
    d->slotIndex.clear();
    for (int i = 0; i < d->pendingSlots.size(); ++i)
        d->slotIndex.insert(QPair<int, QString>(d->pendingSlots[i].watchId, d->pendingSlots[i].name), i);
    for (auto it = d->heldFrom.begin(); it != d->heldFrom.end();) {
        if (it.value().watchId == watchId)
            it = d->heldFrom.erase(it);
        else
            ++it;
    }
    d->lastError = WatchError();
    return true;
}

bool DirectoryWatcher::removeWatch(const QString &directoryPath)
{
    const QString normalized = normalizePath(QFileInfo(directoryPath).absoluteFilePath());
    const auto found = d->watchIdByPath.constFind(normalized);
    if (found == d->watchIdByPath.constEnd())
        return false;
    return removeWatch(found.value());
}

int DirectoryWatcher::watchCount() const
{
    return d->pathByWatchId.size();
}

QStringList DirectoryWatcher::watchedPaths() const
{
    QStringList paths = d->pathByWatchId.values();
    paths.sort();
    return paths;
}

WatchError DirectoryWatcher::lastError() const
{
    return d->lastError;
}

void DirectoryWatcher::flush()
{
    if (!d->running || d->fd < 0)
        return;

    d->drainKernel();

    if (d->pendingSlots.isEmpty() && d->heldFrom.isEmpty() && !d->rescanRequired
        && !d->overflowSeen && d->pendingErrors.isEmpty())
        return;

    const WatchBatch batch = d->buildBatch();
    if (!batch.isEmpty())
        emit batchReady(batch);
}

void DirectoryWatcher::injectRawEvent(int kernelWatchDescriptor, quint32 mask, quint32 cookie,
                                      const QByteArray &name)
{
    // The hook takes the kernel descriptor on purpose: the point of these tests
    // is to wake the real event path (raw mask in, structured batch out), not
    // to re-test the id translation.
    d->handleRawEvent(kernelWatchDescriptor, mask, cookie, name);
}

void DirectoryWatcher::injectOverflow()
{
    d->handleRawEvent(-1, IN_Q_OVERFLOW, 0, QByteArray());
}

bool DirectoryWatcher::hasInotifyDescriptor() const
{
    return d->fd >= 0;
}

int DirectoryWatcher::kernelWatchDescriptor(int watchId) const
{
    return d->wdByWatchId.value(watchId, -1);
}

void DirectoryWatcher::injectReadFailureForTest(int errnoValue)
{
    d->drainFailureForTest = errnoValue;
}

} // namespace files::fs
