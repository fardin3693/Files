# Handoff prompt — next migration agent

> Purpose: self-contained opening prompt for the next AI agent session
> continuing the Omarchy Linux migration. Pass the text below the horizontal
> rule to the next agent together with whatever branch note the session
> supplies. Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-08, after Module 4 slice 3 (watching + mounts/volumes),
> PR #10. **7 bounded slices done, roughly 28–41 remaining** (table:
> `docs/OMARCHY-MIGRATION.md` §"Remaining work").

---

You are the next agent on the **Files → Omarchy Linux migration**: a staged,
modular migration of the Files file manager (Windows/.NET WinUI 3 reference app
in `src/`) to **Omarchy Linux** using **C++17 + Qt6 Widgets** (decided in
Module 2; do not re-open that decision). Work one bounded slice at a time. Keep
`linux/` runnable and warning-free (`-Wall -Wextra -Wpedantic`) after every
change, and keep `src/` completely untouched.

## Read first (in this order)

1. `AGENTS.md` — repository-wide standing rules and invariants. Non-negotiable,
   and the only place that carries the current verification baselines.
2. `docs/OMARCHY-MIGRATION.md` — 8-module plan, parity gate, current stage, and
   the remaining-work table (the authoritative slice count).
3. `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md` — most recent slice (Module 4 slice
   3: inotify watching + `/proc/self/mountinfo`/`statvfs` volumes), including
   §0's step-0 review of slice 2 and §7's unverified list.
4. `docs/OMARCHY-FS-OPERATIONS-SLICE.md` — slice 2 (safe copy, move/rename,
   trash vs permanent delete, conflict policies, cancellation, containment).
5. `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — slice 1 (paths, metadata,
   enumeration, error taxonomy). Decisions D-1..D-14 across slices 1–3 are
   load-bearing for every later filesystem slice.
6. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4),
   desktop-integration fallbacks (§5).
7. `docs/OMARCHY-BASELINE-INVENTORY.md` — Module 1 inventory: screens, 174
   actions, 12 settings pages, 16 dialogs, Windows-only surface (§8), Windows
   assumptions that must not carry over (§9).
8. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment"
   — the exact `/tmp` Qt 6.5.3 recipe. Also read
   `docs/OMARCHY-SORT-PARITY-SLICE.md` for the non-name ordering.
9. `linux/README.md` — prototype scope, sandbox safety boundary, verification
   status.

Trust the branch note in your session message for the active branch name and
status; do all git work on that branch only (commit to it, push only it).

## Current status

- **Done (7 bounded slices):** Module 1 (baseline inventory), Module 2
  (architecture decision), Module 3 (name sort; sort parity), Module 4 slices
  1–3.
- **Module 3 is intentionally incomplete** (do not "fix" it here): Type column
  ordering is blocked on archives/MIME classification (Module 6) and
  `SortOptions`/grouping toggles on settings (Module 5).
- **Module 4 (`linux/src/fs/`, `files-fs-foundation`, Qt Core only) is
  complete except for wiring.**
  - Slice 1: `path_semantics`, `entry_metadata`, `directory_enumeration`
    (`fs-foundation`).
  - Slice 2: `file_operations` — copy, move/rename with `RENAME_NOREPLACE` +
    `EXDEV` fallback, separate `trashItems`/`deleteItemsPermanently`, conflict
    policies, cancellation + partial-cleanup reporting, symlink-aware
    `sandboxRoot` containment (`fs-operations`).
  - Slice 3: `directory_watcher` (inotify + `QSocketNotifier` + coalescing
    `QTimer`; net-effect coalescing, cookie-paired renames, `IN_Q_OVERFLOW` /
    `WatchInvalidated` → `rescanRequired`, clean teardown) and
    `mount_discovery` (`/proc/self/mountinfo` parser, `DriveType`-mapped
    classification, explicit pseudo-filesystem tables, per-mount `statvfs`
    capacity) (`fs-watcher`, `fs-mounts`).
  - **Nothing is wired into the shell yet.**
- **Module 7 has a prototype shell only:** `linux/src/main.cpp` (~530 lines,
  `QTabWidget` + omnibar + pinned sidebar + `QTableView` Details view + status
  bar), still backed by `QFileSystemModel` inside a generated
  `QTemporaryDir` fixture.
- **Not started:** Modules 5, 6, 8.
- **Deferred by user instruction:** all desktop/Hyprland/Wayland/Omarchy
  execution until after the full migration. State unverified items plainly in
  every slice doc; never present a partial migration as feature-complete.

## Key invariants to preserve (full rules in `AGENTS.md`)

- `src/` stays untouched; `linux/src/main.cpp` stays a working, warning-free
  shell slice — never leave it half-wired.
- Never pass the cyclic `NameComparison` to `std::sort`, `lessThan`, or any Qt
  sorting API. Ordering goes through the batch ranks in `NameOrderProxyModel`
  using raw keys. View-facing operations stay on proxy indexes, source-model
  calls on source indexes, crossing only via `ShellPane::toSource()`/`toProxy()`.
- `linux/src/fs/`: `/`-only separators; byte-exact case-sensitive paths;
  directories report size `0`; symlinks keep their `lstat` size and classify by
  target; broken symlinks are **listed** (`LinkState::Broken`); dotfiles are
  reported, never filtered; unreadable directories return typed errors, never
  empty lists; a per-entry error never aborts a listing or batch; use
  `access(2)` for process capability and `lstat(2)` `st_mode` for permission
  reporting; use `files::fs::existsNoFollow()` (`::lstat(2)`), never
  `QFileInfo::exists(path)`; default `ConflictPolicy::Fail` (never silently
  overwrite); never dereference symlinks on copy/delete; pre-flight freedesktop
  Trash before `QFile::moveToTrash`, and never fall back from failed trash to
  permanent deletion.
- Watcher: a batch is the **net effect** per path — never coalesce `Created`
  away when a `Modified` follows. `rescanRequired` means "re-enumerate instead
  of trusting the deltas"; a batch-size cap defers events and never sets it.
  `start()` idempotent, `stop()` final (no signal afterwards), watch ids
  layer-allocated, one watch per directory.
- Mounts: use `isPseudoFilesystemType()`/`isPseudoMountPoint()`, never prefix
  guessing. `/mnt` is Fixed, only `/dev/shm` is a user-facing ramdisk, a real
  filesystem bind-mounted under a system path is Virtual, a failing `statvfs`
  is per-mount data that never aborts the scan. Never mount, unmount, or write
  to a real volume in a test.
- Test **only** against in-memory models, synthetic text fixtures, or disposable
  `QTemporaryDir` trees (`/tmp`, `/dev/shm`). Never point tests or prototype
  runs at a real home directory or real system Trash.

## Environment rebuild (required every session — `/tmp` is ephemeral)

Follow `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
environment":

1. `python3 -m venv /tmp/toolsvenv && /tmp/toolsvenv/bin/pip install cmake ninja`
2. Download pinned `qtbase` `v6.5.3` from `codeload.github.com`, configure and
   build **static, `-no-icu`**, install to `/tmp/qtwidgets-install`. The
   configure flags in that section are exact; the build is ~1,274 targets and
   takes a while on 2 cores, so start it first and read the docs while it runs.
3. Build and test:
   ```bash
   export PATH=/tmp/toolsvenv/bin:$PATH
   cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
         -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
   cmake --build /tmp/proto-build -j2
   ctest --test-dir /tmp/proto-build --output-on-failure
   ```
   Expected baseline: **8/9 green** (`deterministic-order`, `fs-foundation`,
   `fs-operations`, `fs-mounts`, `fs-watcher`, `name-order-proxy`,
   `sort-parity`, `sort-parity-view`). `name-comparison` aborts solely from the
   `-no-icu` POSIX collation limitation.
4. ICU re-check:
   ```bash
   /tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
   cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
   cd /home/user/Files && python3 linux/tools/icu-recheck.py
   ```
   Expected baseline: **9/9 green**. New CTest targets in
   `linux/CMakeLists.txt` are picked up automatically — do not edit the script.

## Step 0 — review gate (before writing new feature code)

1. Rebuild the `/tmp` toolchain; confirm **0 warnings**, **8/9 CTest**, and
   **9/9 `icu-recheck.py`** on the unmodified tree.
2. Audit Module 4 slice 3 against `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`:
   `src/` and `linux/src/main.cpp` untouched, `fs-watcher`/`fs-mounts` headless
   and CTest-registered, D-5's net-effect coalescing is what the code actually
   does, and §7's unverified list is still accurate.
3. Fix any real defect found in a prior slice **first**, and record the audit
   plus any fixes in §0 of `docs/OMARCHY-FS-WIRING-SLICE.md`. Prior slices each
   found one real defect this way (slice 2: `existsNoFollow` used
   `QFileInfo::exists`; slice 3: coalescing hid `Created`) — expect to find
   something, and do not skip the gate.

## Your bounded task — Module 4, slice 4: wire the foundation into the shell

Replace `QFileSystemModel` in `linux/src/main.cpp` with the tested foundation,
still inside the prototype's disposable-fixture sandbox. **No `src/` change, no
settings, no MIME/thumbnails/archives, no Omarchy execution.**

Inspect these Windows reference files first:
- `src/Files.App/ViewModels/ShellViewModel.cs` — `RefreshItems`, the
  `DirectoryWatcher_Changed` path, and how a folder load, a refresh, and a
  watcher tick converge on one listing.
- `src/Files.App/Utils/Storage/Collection/BulkConcurrentObservableCollection.cs`
  and `GroupableBulkConcurrentObservableCollection.cs` — how listed items are
  added, removed, and replaced in place (bulk notifications) without rebuilding
  the list.
- `src/Files.App/ViewModels/UserControls/SidebarViewModel.cs` (plus
  `SidebarViewModel.FlatTree.cs` / `.TabExpansion.cs`) and
  `src/Files.App/Data/Models/DrivesViewModel.cs` +
  `src/Files.App/Data/Items/DriveItem.cs` — the Drives section's items, sort
  key, merge-by-id refresh, and space indicator.

### Read this before planning (it changes the shape of the work)

`NameOrderProxyModel` is **already source-model agnostic**: it takes
`setNameProviders()` (raw name + directory classification) and
`setSortKeyProviders()` (raw `qint64` size + `QDateTime` modified) callbacks,
and every Module 3 test drives it through an in-memory model. **Do not rewrite
or re-derive its ordering.** A new model supplies the same two provider pairs
reading `EntryMetadata` and everything keeps working. `main.cpp` currently
wires them to `QFileSystemModel::fileName()`/`isDir()`/`fileInfo()`; that
wiring is what changes.

### In scope

1. **A source model over `src/fs/`** (`linux/src/core/fs_entry_model.{h,cpp}`)
   — a `QAbstractTableModel` whose rows are `EntryMetadata` from
   `listDirectory()`, presenting the Details columns (Name, Size, Type, Date
   modified) through `Qt::DisplayRole`. It owns no ordering; it exposes row
   data and notifies with correct `beginInsertRows`/`beginRemoveRows`/
   `dataChanged`/`beginResetModel`.
2. **Reuse, don't fork, the proxy** — point `NameOrderProxyModel`'s providers
   at the new model and keep every Module 3 test green **unchanged**.
3. **Live updates from `DirectoryWatcher`.** Apply batch events in place:
   Created inserts (after a `readEntryMetadata`), Modified/AttributesChanged
   re-stat and emit `dataChanged`, Deleted removes, Renamed updates the name
   and re-ranks, MovedIn/MovedOut insert/remove. On `rescanRequired`,
   re-enumerate and reconcile. Use the watcher's own coalescing window — do not
   add a second timer. Re-target the watch when navigation changes directory,
   and re-add it after `WatchInvalidated`.
4. **A Drives section from `discoverMounts()`**, plain text rows (no eject, no
   properties, no udisks2): name, filesystem, and used/total only when
   `hasCapacity()`. Keep it visibly read-only.
5. **Keep the sandbox.** Every browsed/renamed/trashed path stays inside the
   generated `QTemporaryDir`; the existing containment checks must survive the
   rewrite.
6. **Test it.** A headless test target for the model (insert/remove/rename/
   reset signals, ordering through the proxy, reconciliation after a forced
   rescan) — the window itself stays covered by the existing offscreen
   `sort-parity-view` pattern or an equivalent. Register it in
   `linux/CMakeLists.txt`.

### Out of scope (do not start)

- Any new UI surface beyond what already exists (no Grid/Cards/Column views, no
  command palette, no settings pages), and Modules 5, 6, 8.
- Mount/unmount/eject, hotplug daemons, portals, thumbnails, previews, archives,
  MIME, git columns, or any `src/` change.
- Rewriting `NameOrderProxyModel`'s ordering rules or the Module 3 core.
- Omarchy/Hyprland/Wayland execution (deferred by user instruction).

### Acceptance criteria (record in `docs/OMARCHY-FS-WIRING-SLICE.md`)

- **C1.** The Details view lists a fixture directory through `listDirectory()`
  → new model → `NameOrderProxyModel`, and every existing Module 3 sort test
  passes **without modification**.
- **C2.** Creating, modifying, renaming, and deleting fixture entries updates
  the view from `DirectoryWatcher` batches with no manual refresh; an injected
  `IN_Q_OVERFLOW` (`rescanRequired`) reconciles correctly; navigating away and
  back re-targets the watch without leaking descriptors.
- **C3.** Broken symlinks and dotfiles appear (the foundation's documented
  difference from `QFileSystemModel`), with hidden entries dimmed rather than
  hidden.
- **C4.** The Drives list reflects `discoverMounts()` with pseudo filesystems
  absent, and shows capacity only when `hasCapacity()`.
- **C5.** Zero warnings (`-Wall -Wextra -Wpedantic`), CTest green apart from the
  documented `-no-icu` `name-comparison` abort, `icu-recheck.py` green,
  `src/` untouched, prototype builds.

### Deliverables

- `docs/OMARCHY-FS-WIRING-SLICE.md` (step-0 review of slice 3, reference
  mapping, decisions, C1–C5 results, verification matrix, not-verified list,
  next task: Module 5 settings inventory).
- Update `docs/OMARCHY-MIGRATION.md` (stage row, remaining-work table and the
  slice count), `linux/README.md`, `AGENTS.md` (invariants + new baselines),
  and this file.
- Commit on your active branch, push only that branch, open/update the PR.

## Definition of done for any slice (the bar the last three met)

1. Code compiles with **zero** warnings under `-Wall -Wextra -Wpedantic`.
2. New behaviour is covered by a CTest target that is headless and
   fixture-only; existing targets are untouched unless the defect is theirs.
3. `ctest` is 8/9 with only the documented `-no-icu` abort; `icu-recheck.py` is
   fully green.
4. New/changed code is ASan+UBSan+leak clean.
5. `git diff <base> -- src/` is empty.
6. A slice doc records the step-0 audit, the reference mapping, decisions,
   per-criterion results, a verification matrix, and an honest "not verified"
   list.
7. `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, `AGENTS.md`, and this file
   are updated; the branch is pushed and the PR is open.
