# Module 4, slice 4 — Filesystem foundation wired into the prototype shell

Status: **implemented and verified headlessly (`QT_QPA_PLATFORM=offscreen`); desktop/Wayland/Omarchy execution remains deferred by user instruction.**
Branch: `arena/7907b834-files` (from `main` @ `576ad92`)
Date: 2026-12-08
Prerequisite reading: `AGENTS.md`, `docs/OMARCHY-MIGRATION.md`,
`docs/OMARCHY-ARCHITECTURE-DECISION.md` (§4 layering, §7 prototype scope),
`docs/OMARCHY-NAME-SORT-SLICE.md`, `docs/OMARCHY-SORT-PARITY-SLICE.md`,
`docs/OMARCHY-FS-FOUNDATION-SLICE.md`, `docs/OMARCHY-FS-OPERATIONS-SLICE.md`,
`docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`, `linux/README.md`.

---

## 0. Step 0 — review gate on Module 4 slice 3 (done first)

1. **Environment rebuilt from scratch** (`/tmp` does not persist across
   sessions):
   - Python toolchain virtualenv at `/tmp/toolsvenv` (`cmake`, `ninja`).
   - Pinned `qtbase` `v6.5.3` downloaded from `codeload.github.com`, configured
     and built **static, `-no-icu`** (`[1274/1274]` targets) into
     `/tmp/qtwidgets-install` per `docs/OMARCHY-NAME-SORT-SLICE.md`.
   - `PySide6-Essentials==6.5.3` wheel downloaded and extracted to
     `/tmp/pyside/extracted` for the ICU-enabled runtime re-check.
2. **Unmodified-tree baseline verified before writing feature code:**
   - Release build (`-Wall -Wextra -Wpedantic`): **0 warnings**.
   - Static `-no-icu` CTest: **8/9 passed**, with `name-comparison` failing only
     on the documented POSIX `-no-icu` case-insensitive collation assertion.
   - `python3 linux/tools/icu-recheck.py`: **9/9 green**.
3. **Code-vs-evidence audit of Module 4 slice 3** (`directory_watcher.{h,cpp}`,
   `mount_discovery.{h,cpp}`, `fs_watcher_test.cpp`, `fs_mounts_test.cpp`,
   `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`):
   - `src/` and `linux/src/main.cpp` were completely untouched on `main` @
     `576ad92`.
   - `fs-watcher` and `fs-mounts` were headless `QCoreApplication` tests
     registered in `linux/CMakeLists.txt` using disposable `QTemporaryDir`
     fixtures, synthetic `mountinfo` documents, and one read-only
     `/proc/self/mountinfo` check.
   - §7 of `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md` ("Not verified") accurately
     listed all open hardware/desktop/service items.
   - **Four real prior-slice defects were uncovered during the Step 0 audit of
     slice 3 (`directory_watcher.cpp` and `mount_discovery.cpp`), fixed first,
     and locked down with regression tests in `fs_watcher_test.cpp` and
     `fs_mounts_test.cpp` before starting slice 4:**
     1. **`QSocketNotifier` bypassed the coalescing window (`directory_watcher.cpp`):**
        `QSocketNotifier::activated` called `flush()` directly instead of
        `d->drainKernel()`. In slice 3's unit tests (which either slept before
        pumping `processEvents` or called `flush()` manually), events had
        already accumulated in the kernel queue, masking the bug. Under a live
        Qt GUI event loop (slice 4!), `QSocketNotifier` wakes immediately on
        the first syscall, draining 1 event and emitting a 1-event batch right
        away instead of waiting `coalesceWindowMs`, which also broke cookie
        pairing if `IN_MOVED_FROM` and `IN_MOVED_TO` arrived across two loop
        turns. **Fix:** `QSocketNotifier::activated` now calls `d->drainKernel()`
        (which reads non-blocking until `EAGAIN` and arms `coalesceTimer`), while
        `coalesceTimer::timeout` (and explicit `flush()`) emits the coalesced
        batch.
     2. **Deferred `maxEventsPerBatch` tail stalled under timer-only operation
        (`directory_watcher.cpp`):** When `pendingSlots.size()` exceeded
        `options.maxEventsPerBatch`, `buildBatch()` kept the unconsumed slots in
        `pendingSlots` for the next delivery, **but never re-armed single-shot
        `coalesceTimer`**, stalling the deferred tail indefinitely unless
        another kernel event arrived or `flush()` was called manually. **Fix:**
        `buildBatch()` calls `armCoalesceTimer()` whenever `consumedSlots <
        pendingSlots.size()`.
     3. **Same-window staging/chained/overwrite rename & delete-then-create
        coalescing hazards (`directory_watcher.cpp`):**
        - Creating `.staged`, writing it, and renaming `.staged -> final.txt`
          inside one coalescing window cleared `.staged` and emitted
          `Renamed(.staged -> final.txt)` even though no `.staged` row had ever
          been delivered to a delta consumer (`Created(final.txt)` is the true
          net effect).
        - Chaining `a.txt -> b.txt -> c.txt` inside one window left an obsolete
          `Renamed(a.txt -> b.txt)` slot alongside `Renamed(b.txt -> c.txt)`
          instead of folding into `Renamed(a.txt -> c.txt)` (or `Modified` when
          `a -> b -> a`).
        - Deleting `reborn.txt` and recreating `reborn.txt` (or overwriting an
          existing file after `IN_DELETE`) inside one window left `Deleted` set,
          causing `Slot::normalize()` to wipe `Created`/`Renamed` and report
          `Deleted` for a file that still exists on disk!
        **Fix:** Folded same-window `Created`/`MovedIn`-then-`Renamed` to
        `Created(newName)`, chained multi-hop renames via `effectiveOldName`,
        and converted same-window `Deleted`/`MovedOut` followed by
        `Created`/`MovedIn`/`Renamed` into `Modified`/`Renamed` rather than
        `Deleted`.
     4. **`unescapeMountInfoField()` octal range & UTF-8 byte decoding
        (`mount_discovery.cpp`):** The header and inline comment promised that
        octal sequences `> 255` (such as `\777`) are kept literally and escaped
        bytes decode cleanly, whereas the implementation lacked a `value <= 255`
        bound check (turning `\777` into `U+01FF`) and appended `QChar(value)`
        per escape (splitting multi-byte UTF-8 sequences like `\303\244` into two
        Latin-1 codepoints instead of `"ä"`). **Fix:** Accumulate raw UTF-8
        bytes in a `QByteArray` and decode `\ddd` only when `value <= 255`, then
        convert once via `QString::fromUtf8`.

---

## 1. Scope and non-goals

Replaces `QFileSystemModel` (`SafeFileSystemModel`) in `linux/src/main.cpp` with
the Module 4 `files-fs-foundation` layer while preserving the disposable
`QTemporaryDir` sandbox and every Module 3 sorting invariant:

1. **`linux/src/core/fs_entry_model.{h,cpp}` (`files-shell-model`)** — a
   `QAbstractTableModel` whose rows are `files::fs::EntryMetadata` populated by
   `files::fs::listDirectory()`, presenting the four Details columns (`Name`,
   `Size`, `Type`, `Date modified`), foreground dimming for hidden/broken-link
   rows, single-item F2 rename gating backed by `files::fs::renameItem()`, and
   in-place delta/reconciliation updates from `files::fs::DirectoryWatcher`.
2. **Unmodified `NameOrderProxyModel` reuse** — `ShellPane` wires
   `setNameProviders()` and `setSortKeyProviders()` to `FsEntryModel::fileName`,
   `isDir`, `sizeBytes`, and `lastModified`. Zero lines of Module 3 code or
   Module 3 tests were modified.
3. **Live `DirectoryWatcher` integration** — `FsEntryModel` owns one
   `DirectoryWatcher` instance, uses its coalescing window directly (no second
   debounce timer), applies `Created`, `Modified`, `AttributesChanged`,
   `Deleted`, `Renamed`, `MovedIn`, and `MovedOut` in place, reconciles via
   `listDirectory()` on `rescanRequired` / `QueueOverflow` / `WatchInvalidated`,
   re-targets the single active watch on navigation without descriptor leaks,
   and re-establishes the watch after `WatchInvalidated`.
4. **Read-only `Drives` sidebar section** — populated from
   `files::fs::discoverMounts()` using `files::core::formatDriveSummary()`,
   excluding pseudo filesystems and displaying `used / total` capacity if and
   only if `MountInfo::hasCapacity()` is true.
5. **Sandbox containment & disposable Trash** — navigation, F2 rename
   (`renameItem`), and Delete (`trashItems`) enforce `sandboxRoot` containment
   through `src/fs/`, and `main.cpp` redirects `XDG_DATA_HOME` into a sibling
   disposable `QTemporaryDir` before `QApplication` starts so testing Delete
   never touches real `~/.local/share/Trash`.
6. **Headless CTest coverage (`fs-wiring` / `fs_wiring_test.cpp`)** — exercises
   `FsEntryModel`, `NameOrderProxyModel`, `QTableView` header sorting, live
   `DirectoryWatcher` batches, `IN_Q_OVERFLOW` reconciliation, navigation watch
   re-targeting, `WatchInvalidated` recovery, dotfile/broken-symlink visibility
   and dimming, `discoverMounts()` sidebar formatting, and sandbox containment
   offscreen (`QT_QPA_PLATFORM=offscreen`).

**Explicitly out of scope:** any `src/` modification; new views/chrome (Grid,
Cards, Column, breadcrumbs, command palette, dual-pane); Module 5 settings;
Module 6 desktop services (udisks2 mount/unmount/eject/hotplug, portals, MIME
open-with, thumbnails, previews, archives); rewriting `NameOrderProxyModel` or
Type-column sorting; and live Omarchy/Hyprland/Wayland desktop execution.

---

## 2. Reference mapping (Windows C# → Linux Qt6)

| Reference file / type | Reference behavior | Linux slice-4 mapping |
|---|---|---|
| `ShellViewModel.cs` (`RefreshItems`, `AddFileOrFolderAsync`, `RemoveFileOrFolderAsync`, `DirectoryWatcher_Changed`) | Enumerates folder entries in bulk on navigation/rescan; applies watcher additions, updates, removals, and renames against the live item collection; re-sorts affected items through `SortingHelper` | `FsEntryModel::setRootPath()` loads `listDirectory()` inside one `beginResetModel`/`endResetModel` pair; `applyWatchBatch()` applies `Created`/`MovedIn`/`Modified`/`AttributesChanged`/`Deleted`/`MovedOut`/`Renamed` in place via `beginInsertRows`, `beginRemoveRows`, and `dataChanged`; `rescanRequired` calls `reconcileWithFilesystem()` |
| `BulkConcurrentObservableCollection.cs` / `GroupableBulkConcurrentObservableCollection.cs` | Suppresses per-item collection notifications during initial load (`BeginBulkOperation`/`EndBulkOperation` → single `Reset`), while incremental mutations fire targeted item notifications | Initial folder load emits a single `modelReset`; forced rescan (`reconcileWithFilesystem()`) diffs disk vs `m_entries` (remove vanished, `dataChanged` changed survivors, insert new) without a disruptive full reset |
| `Win32StorageEnumerator.cs` (`GetFolder`, `GetFile`) | Folders store `FileSizeBytes = 0` and an empty `FileSize` display string; files format `FileSize` for display while sorting uses `FileSizeBytes`; hidden items set `Opacity = Constants.UI.DimItemOpacity` (`0.5`); broken `.lnk` items still appear | `FsEntryModel::data(Qt::DisplayRole)` returns `""` on `SizeColumn` for directories and IEC-formatted bytes for files/symlinks; `NameOrderProxyModel` receives raw `sizeBytes()` and `lastModified()`; `Qt::ForegroundRole` dims hidden entries and broken/loop symlinks at 50% palette `WindowText` alpha |
| `SidebarViewModel.cs`, `DrivesViewModel.cs`, `DriveItem.cs` (`ShowDriveDetails => MaxSpace.Bytes > 0`) | Sidebar `Drives` section lists user-facing mounted volumes (excluding kernel plumbing) and shows space details only when total capacity `> 0` | `MainWindow::populateDrivesSidebar()` calls `discoverMounts()` (pseudo filesystems excluded by positive table) and renders read-only rows via `formatDriveSummary(mount)`: `<name> (<fs>) — <used> / <total>` when `mount.hasCapacity()`, else `<name> (<fs>)` |
| `SafeFileSystemModel` (prior `linux/src/main.cpp`) | Subclassed `QFileSystemModel` to gate F2 editing to one armed path inside the `QTemporaryDir` fixture and called `QFile::moveToTrash` directly | Replaced completely by `FsEntryModel` (`armRename`/`cancelRename` + `files::fs::renameItem` with `ConflictPolicy::Fail`) and `files::fs::trashItems` with `OperationOptions::sandboxRoot` |

---

## 3. Design decisions

- **D-1 — Flat `QAbstractTableModel` per `ShellPane` (`FsEntryModel`) instead of
  a lazy global filesystem tree.** `QFileSystemModel` maintains an asynchronous
  multi-root tree rooted at `"/"`, requiring `QTableView::setRootIndex(...)` and
  `QPersistentModelIndex` workarounds against spontaneous `layoutChanged`
  emissions (`sort_parity_test.cpp`). Each `ShellPane` displays one directory at
  a time (matching `ShellViewModel` per tab/pane in `src/`), so `FsEntryModel`
  models the active directory's flat table (`parent == QModelIndex()`).
  `NameOrderProxyModel` already supports root-level flat tables (every
  `FakeEntryModel` test in Module 3 operates at `QModelIndex()`), so proxy index
  mapping simplifies cleanly with zero proxy code changes.
- **D-2 — `files-shell-model` CMake target keeps `files-name-sort-core` and
  `files-fs-foundation` decoupled.** `files-name-sort-core` remains pure Qt Core
  sorting logic and `files-fs-foundation` remains pure Qt Core POSIX filesystem
  logic. Adding `files-shell-model` (`src/core/fs_entry_model.cpp`, linking
  `Qt6::Widgets`, `files-name-sort-core`, and `files-fs-foundation`) keeps all
  existing Module 3 and Module 4 slice 1–3 binaries minimal and lets
  `linux/tools/icu-recheck.py` resolve and `moc` `FsEntryModel` automatically
  without modifying `icu-recheck.py`.
- **D-3 — Source model owns zero ordering (`FsEntryModel::sort()` is a no-op).**
  `m_entries` stays in enumeration/append order, and a `QHash<QString, int>`
  name index (`m_rowByName`) gives $O(1)$ lookup for watcher delta application.
  Every `dataChanged` emission spans columns `0..3` so `NameOrderProxyModel`
  re-ranks whenever either the name tie-break or the active `Size`/`Date
  modified` key changes, while the unmigrated `Type` column mirrors source order
  unchanged (`OMARCHY-SORT-PARITY-SLICE.md` D1).
- **D-4 — Idempotent synchronous user rename + asynchronous watcher delta.**
  When the user completes an armed F2 rename (`FsEntryModel::setData`),
  `files::fs::renameItem` performs `RENAME_NOREPLACE` synchronously and
  `handleRenamedEvent(oldName, newName)` updates the row immediately so Qt's
  inline editor closes onto the updated row without flicker. When the kernel's
  inotify `Renamed(oldName -> newName)` batch arrives 250 ms later,
  `handleRenamedEvent` sees `oldName` already absent and `newName` already
  matching disk metadata (`metadataEquals`), making the echo a zero-signal
  no-op. Overwrite renames from external `mv` (`oldRow >= 0 && existingNewRow >=
  0`) remove the displaced destination row first and update the surviving row in
  place.
- **D-5 — In-place diff reconciliation on `rescanRequired`.** Rather than
  calling `beginResetModel()` on `IN_Q_OVERFLOW` or `WatchInvalidated` (which
  drops view scroll position and selection), `reconcileWithFilesystem()` calls
  `listDirectory(m_rootPath)`, removes vanished rows in reverse row order,
  updates changed survivors via `dataChanged`, inserts newly discovered entries,
  and re-installs the watch if `WatchInvalidated` dropped `m_watchId`.
- **D-6 — Isolated disposable Trash for prototype runs and tests.** `main.cpp`
  and `fs_wiring_test.cpp` create a sibling `QTemporaryDir` under
  `QDir::tempPath()` and set `XDG_DATA_HOME` to it *before* constructing
  `QApplication`. That satisfies `canEstablishFreedesktopTrash` on the same
  filesystem as the fixture without creating extra subdirectories inside the
  listed fixture root and guarantees Delete never writes to a developer's or
  user's real `~/.local/share/Trash`.

---

## 4. Acceptance criteria (C1–C5)

| Criterion | Requirement | Result | Evidence |
|---|---|---|---|
| **C1** | Details view lists fixture via `listDirectory()` → `FsEntryModel` → `NameOrderProxyModel`; every existing Module 3 sort test passes unmodified | **PASS** | `ShellPane` in `linux/src/main.cpp` uses `FsEntryModel` + `NameOrderProxyModel`; `testC1DetailsViewAndSortParity()` in `fs_wiring_test.cpp` verifies Name/Size/Date asc+desc, Type pass-through, folder blank Size cell, and selection persistence across `QTableView::sortByColumn`; `git diff 576ad92 -- linux/src/core/deterministic_order.h linux/src/core/item_classification.h linux/src/core/name_comparison.* linux/src/core/name_order_proxy_model.* linux/tests/deterministic_order_test.cpp linux/tests/name_comparison_test.cpp linux/tests/name_order_proxy_test.cpp linux/tests/sort_parity_test.cpp linux/tests/sort_parity_view_test.cpp` is empty |
| **C2** | Creating, modifying, renaming, moving in/out, and deleting entries updates the view from `DirectoryWatcher` batches without manual refresh; injected `IN_Q_OVERFLOW` (`rescanRequired`) reconciles; navigating away and back re-targets the watch without leaking descriptors; `WatchInvalidated` re-adds watch | **PASS** | `testC2LiveUpdatesOverflowAndNavigationRetarget()` in `fs_wiring_test.cpp` drives real filesystem mutations through the event loop (`QTimer` coalescing, no manual refresh), verifies `rowsInserted`/`dataChanged`/`rowsRemoved` with `resets == 0`, injects `IN_Q_OVERFLOW` after signal-blocked mutations and verifies reconciliation + Size re-ranking, navigates `root -> sub -> root` checking `watchCount() == 1` and `watchedPaths()`, and injects `IN_MOVE_SELF` (`WatchInvalidated`) verifying watch re-establishment |
| **C3** | Broken symlinks and dotfiles appear (unlike `QFileSystemModel`), with hidden/broken entries dimmed rather than hidden | **PASS** | `createTemporaryFixture()` in `main.cpp` seeds `.fixture-hidden` and `broken-fixture-link`; `testC3DotfilesAndBrokenSymlinksDimmed()` verifies all 7 classification+dotfile entries appear (including `broken-link`, `.hidden-note`, `.hidden-dir`), directories (`.hidden-dir`, `link-to-dir`, `real-dir`) group before files (`broken-link`, `.hidden-note`, `plain.txt`), and `Qt::ForegroundRole` returns a ~50%-alpha `QBrush` on hidden and broken-link rows while normal rows keep default foreground |
| **C4** | Drives list reflects `discoverMounts()` with pseudo filesystems absent, and shows capacity only when `hasCapacity()` | **PASS** | `MainWindow::populateDrivesSidebar()` populates a read-only `Drives (read-only)` `QListWidget` via `discoverMounts()` + `formatDriveSummary()`; `testC4DrivesFormattingAndFiltering()` verifies `proc`/`sysfs`/`cgroup2`/`/run` tmpfs exclusion, `used / total` formatting when `hasCapacity() == true`, omission of byte counts when `totalBytes == 0` or `NotQueried`, and live `discoverMounts()` smoke parity |
| **C5** | Zero warnings (`-Wall -Wextra -Wpedantic`), CTest green apart from documented `-no-icu` `name-comparison` abort, `icu-recheck.py` green, ASan+UBSan+leak clean, `src/` untouched, prototype builds | **PASS** | Release + Debug ASan/UBSan builds compile with **0 warnings**; CTest **9/10** green on `-no-icu` static Qt; `icu-recheck.py` **10/10 green**; ASan+UBSan+LSan **9/9 green** (`0` leaks/errors); `git diff 576ad92 -- src/` empty; `files-linux-prototype` built cleanly |

---

## 5. Verification matrix

Environment: Linux `6.1.158` x86_64 (2 cores), GCC `12.2.0` (`c++`), CMake +
Ninja in `/tmp/toolsvenv`, static `-no-icu` Qt `6.5.3` in
`/tmp/qtwidgets-install`, ICU-enabled Qt `6.5.3` shared runtime from
`PySide6-Essentials==6.5.3` in `/tmp/pyside/extracted/PySide6/Qt/lib`.

### 5.1 Release build (`-Wall -Wextra -Wpedantic`)

```bash
export PATH=/tmp/toolsvenv/bin:$PATH
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
```

Result: **0 warnings, 0 errors** across `files-name-sort-core`,
`files-fs-foundation`, `files-shell-model`, `files-linux-prototype`, and all 10
test executables.

### 5.2 CTest on static `-no-icu` Qt 6.5.3

```bash
ctest --test-dir /tmp/proto-build --output-on-failure
```

Result: **9/10 passed** (`deterministic-order`, `fs-foundation`, `fs-operations`,
`fs-watcher`, `fs-mounts`, `name-order-proxy`, `sort-parity`,
`sort-parity-view`, `fs-wiring`); only `name-comparison` aborts on the expected
`-no-icu` POSIX case-insensitive collation assertion.

### 5.3 ICU-enabled Qt 6.5.3 re-check

```bash
python3 linux/tools/icu-recheck.py
```

Result: **10/10 green**:
- `deterministic-order-test` — exit 0
- `fs-foundation-test` — exit 0 (1 documented sandbox `chown` skip)
- `fs-operations-test` — exit 0
- `fs-watcher-test` — exit 0 (includes Step 0 regressions)
- `fs-mounts-test` — exit 0 (includes Step 0 octal/UTF-8 regressions)
- `name-comparison-test` — exit 0
- `name-order-proxy-test` — exit 0
- `sort-parity-test` — exit 0
- `sort-parity-view-test` — exit 0
- `fs-wiring-test` — exit 0

### 5.4 AddressSanitizer + UndefinedBehaviorSanitizer + LeakSanitizer

```bash
cmake -S linux -B /tmp/proto-asan -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
      -DCMAKE_CXX_FLAGS="-fsanitize=address,undefined -fno-omit-frame-pointer" \
      -DCMAKE_EXE_LINKER_FLAGS="-fsanitize=address,undefined"
cmake --build /tmp/proto-asan -j2
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  ctest --test-dir /tmp/proto-asan -E '^name-comparison$' --output-on-failure
```

Result: **9/9 passed, 0 sanitizer or leak reports**.

### 5.5 Reference & Module 3 integrity checks

- `git diff 576ad92aa673e46bc21f5db74a9553500e464519 -- src/` → **empty**.
- `git diff 576ad92aa673e46bc21f5db74a9553500e464519 -- linux/src/core/deterministic_order.h linux/src/core/item_classification.h linux/src/core/name_comparison.h linux/src/core/name_comparison.cpp linux/src/core/name_order_proxy_model.h linux/src/core/name_order_proxy_model.cpp linux/tests/deterministic_order_test.cpp linux/tests/name_comparison_test.cpp linux/tests/name_order_proxy_test.cpp linux/tests/sort_parity_test.cpp linux/tests/sort_parity_view_test.cpp` → **empty**.

---

## 6. Not verified (stated plainly, not claimed)

- **No desktop, Hyprland, Wayland, or Omarchy execution** — deferred by user
  instruction until after the full migration. `MainWindow` and `ShellPane`
  interactive rendering, Wayland surface behavior, keyboard focus rings,
  `QMessageBox` dialogs, and AT-SPI screen-reader exposure remain unverified on
  a real compositor.
- **Prototype remains strictly sandboxed to a disposable `QTemporaryDir`.** Real
  user home directories, real `~/.local/share/Trash`, and real mounted drives
  are not browsed or mutated; clicking a row in `Drives (read-only)` shows a
  status-bar preview note rather than leaving the temporary fixture sandbox.
- **No drive hotplug, mount/unmount/eject, or udev/udisks2 hardware probing.**
  `MainWindow::populateDrivesSidebar()` runs `discoverMounts()` once at startup;
  live `/proc/self/mountinfo` / udisks2 signals and volume-label probing belong
  to Module 6.
- **Asynchronous off-UI-thread directory enumeration is not yet implemented.**
  `FsEntryModel::setRootPath()` calls `listDirectory()` synchronously on the UI
  thread, which is fast for the 1,002-item local tmpfs/ext4 fixture (~milliseconds)
  but would block on slow network/FUSE mounts or 100k-entry directories
  (tracked for Module 6/8 hardening).
- **Module 3 documented gaps remain unchanged by design:** `Type` column sorting
  still mirrors source enumeration order (pending Module 6 MIME/archive type
  labels), and `SortOptions` / hidden-dotfile visibility toggles (`ShowDotFiles`)
  await Module 5 settings.

---

## 7. Files changed in this slice

- **Step 0 fixes + regressions:**
  - `linux/src/fs/directory_watcher.cpp`
  - `linux/src/fs/mount_discovery.cpp`
  - `linux/tests/fs_watcher_test.cpp`
  - `linux/tests/fs_mounts_test.cpp`
- **Slice 4 implementation + tests:**
  - `linux/src/core/fs_entry_model.h` (new)
  - `linux/src/core/fs_entry_model.cpp` (new)
  - `linux/src/main.cpp` (migrated off `QFileSystemModel` onto `FsEntryModel` +
    `DirectoryWatcher` + `discoverMounts()` + `renameItem`/`trashItems`)
  - `linux/tests/fs_wiring_test.cpp` (new CTest target `fs-wiring`)
  - `linux/CMakeLists.txt` (`files-shell-model` static library + `fs-wiring`
    offscreen CTest target)
- **Documentation & handoff:**
  - `docs/OMARCHY-FS-WIRING-SLICE.md` (new)
  - `docs/OMARCHY-MIGRATION.md`
  - `linux/README.md`
  - `AGENTS.md`
  - `docs/OMARCHY-NEXT-AGENT-PROMPT.md`

---

## 8. Next task

**Module 4 (`files-fs-foundation` + shell wiring) is now complete.** The next
bounded slice is **Module 5, slice 1 — Settings & persistence inventory and
schema contract** (`docs/OMARCHY-SETTINGS-INVENTORY.md`): catalog every setting
key, type, default, serialization rule, per-folder layout override
(`LayoutPreferencesItem` / `LayoutPreferencesDatabase`), action keybinding
override (`ActionsSettingsService`), and file-tag definition across the 11
settings services in `src/Files.App/Services/Settings/` and
`src/Files.App/Data/Contracts/I*SettingsService.cs`, classify Windows-only vs
Linux-applicable keys, and specify the atomic JSON storage + migration/backup
design on Omarchy (`XDG_CONFIG_HOME` / `XDG_DATA_HOME`) before writing the C++
settings store in Module 5 slice 2. Full prompt in
`docs/OMARCHY-NEXT-AGENT-PROMPT.md`.
