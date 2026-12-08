# Handoff prompt — next migration agent

> Purpose: self-contained opening prompt for the next AI agent session
> continuing the Omarchy Linux migration. Pass the text below the horizontal
> rule to the next agent together with whatever branch note the session
> supplies. Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-08, after Module 4 slice 3 (watching + mounts/volumes).

---

You are the next agent on the **Files → Omarchy Linux migration**: a staged,
modular migration of the Files file manager (Windows/.NET WinUI 3 reference app
in `src/`) to **Omarchy Linux** using **C++17 + Qt6 Widgets** (decided in
Module 2; do not re-open that decision). Work one bounded slice at a time. Keep
`linux/` runnable and warning-free (`-Wall -Wextra -Wpedantic`) after every
change, and keep `src/` completely untouched.

## Read first (in this order)

1. `AGENTS.md` — repository-wide standing rules and invariants. Non-negotiable.
2. `docs/OMARCHY-MIGRATION.md` — 8-module plan, parity gate, current stage, and
   remaining-work table.
3. `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md` — most recent slice (Module 4 slice
   3: inotify directory watching with coalesced batches and `rescanRequired`
   recovery, `/proc/self/mountinfo` + `statvfs` volume discovery) plus §0's
   step-0 review of slice 2.
4. `docs/OMARCHY-FS-OPERATIONS-SLICE.md` — Module 4 slice 2 (safe copy,
   move/rename, trash vs permanent delete, conflict policies, cancellation,
   containment).
5. `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — Module 4 slice 1 (paths, metadata,
   enumeration, error taxonomy). Decisions D-1..D-14 across slices 1–3 are
   load-bearing for every later filesystem slice.
6. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4), and
   desktop-integration fallbacks (§5).
7. `docs/OMARCHY-BASELINE-INVENTORY.md` — Module 1 reference inventory:
   screens, 174 actions, 12 settings pages, 16 dialogs, Windows-specific
   surface (§8), and Windows assumptions that must not carry over (§9).
8. `docs/OMARCHY-SORT-PARITY-SLICE.md` & `docs/OMARCHY-NAME-SORT-SLICE.md`
   (especially §"Reproducing the verification environment" for the exact `/tmp`
   Qt 6.5.3 build recipe).
9. `linux/README.md` — prototype scope, sandbox safety boundary, and current
   verification status.

Trust the branch note in your session message for the active branch name and
status; do all git work on that branch only (commit to it, push only it).

## Current status

- **Done:** Module 1 (baseline inventory), Module 2 (architecture decision).
- **Nearly done:** Module 3 core behavior — natural Name ordering, Size/Date
  modified ordering, and reference item classification (`deterministic-order`,
  `name-comparison`, `name-order-proxy`, `sort-parity`, `sort-parity-view`).
  Two documented gaps remain intentionally deferred: Type column ordering
  (blocked on archives/MIME classification) and `SortOptions` user toggles
  (blocked on settings). Do not reopen them here.
- **In progress:** Module 4 (`linux/src/fs/`, `files-fs-foundation` static Qt
  Core library, **not yet wired into the shell**):
  - **Slice 1 done:** `path_semantics.{h,cpp}`, `entry_metadata.{h,cpp}`,
    `directory_enumeration.{h,cpp}` (`fs-foundation` CTest).
  - **Slice 2 done:** `file_operations.{h,cpp}` — copy, move/rename with
    `RENAME_NOREPLACE` + `EXDEV` copy-then-delete fallback, separate
    `trashItems` vs `deleteItemsPermanently`, conflict policies (`Fail`,
    `Skip`, `Overwrite`, `Rename`), cooperative cancellation + partial-cleanup
    reporting, and symlink-aware `sandboxRoot` containment (`fs-operations`
    CTest).
  - **Slice 3 done:** `directory_watcher.{h,cpp}` (inotify + `QSocketNotifier`
    + coalescing `QTimer`; net-effect coalescing, cookie-paired renames,
    `IN_Q_OVERFLOW`/`WatchInvalidated` → `rescanRequired`, `ENOSPC`/
    `EMFILE`/`EACCES` taxonomy, clean teardown; `fs-watcher` CTest) and
    `mount_discovery.{h,cpp}` (`/proc/self/mountinfo` parser with optional
    fields and octal unescaping, `DriveType`-mapped classification, explicit
    pseudo-filesystem/system-path tables, bind/subvolume identity, per-mount
    `statvfs` capacity; `fs-mounts` CTest).
  - **Next:** Slice 4 (wiring `files-fs-foundation` into `linux/src/main.cpp`).
- **Started:** Module 7 — prototype shell slice (`linux/src/main.cpp`), still
  backed by `QFileSystemModel`.
- **Not started:** Modules 5, 6, 8.
- **Deferred by user instruction:** all desktop/Hyprland/Wayland/Omarchy
  execution until after the full migration. State unverified items plainly in
  every slice doc; never present a partial migration as feature-complete.

## Key invariants to preserve (full rules in `AGENTS.md`)

- `src/` stays untouched; `linux/src/main.cpp` stays a working shell slice.
- Never pass cyclic `NameComparison` to `std::sort`, `lessThan`, or Qt sorting
  APIs; view indexes stay on the proxy and model calls stay on source indexes.
- In `linux/src/fs/`: `/`-only separators; case-sensitive byte-exact paths;
  directories report size `0`; symlinks keep their `lstat` size and classify by
  target; broken symlinks are listed (`SymlinkState::Broken`); dotfiles are
  reported, never filtered; unreadable directories return typed errors, never
  empty lists; per-entry errors never abort listings or batches; use
  `access(2)` for process capability and `lstat(2)` `st_mode` for permission
  reporting; use `files::fs::existsNoFollow()` (`::lstat(2)`), never
  `QFileInfo::exists(path)`; never silently overwrite (`ConflictPolicy::Fail`
  default); never dereference symlinks on copy/delete; pre-flight freedesktop
  Trash before `QFile::moveToTrash` and never fall back from failed trash to
  permanent deletion.
- Never coalesce `Created` away when a `Modified` follows inside one window: a
  batch is the *net effect* per path, and a delta-consuming caller must still
  learn the row exists. `rescanRequired` (kernel overflow, watched directory
  deleted/moved/unmounted) is the only signal that says "re-enumerate instead
  of trusting the deltas"; a batch-size cap defers events and never sets it.
  `start()` is idempotent, `stop()` is final (no signal afterwards), watch ids
  are layer-allocated (never the kernel `wd`), and one watch per directory.
- Mounts: never guess pseudo filesystems by prefix; use
  `isPseudoFilesystemType()`/`isPseudoMountPoint()`. `/mnt` is Fixed, only
  `/dev/shm` is a user-facing ramdisk, a real filesystem bind-mounted under a
  system path is `Virtual`, and a failing `statvfs` is per-mount data that never
  aborts the scan. Never mount, unmount, or write to a real volume in a test.
- Test **only** on in-memory models, synthetic text fixtures, or disposable
  `QTemporaryDir` trees (`/tmp`, `/dev/shm`); never touch a real home directory
  or real user Trash.

## Environment rebuild (required every session — `/tmp` is ephemeral)

Follow `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
environment":

1. `python3 -m venv /tmp/toolsvenv && /tmp/toolsvenv/bin/pip install cmake ninja`
2. Download pinned `qtbase` `v6.5.3` from `codeload.github.com`, configure and
   build **static, `-no-icu`**, install to `/tmp/qtwidgets-install`.
3. Configure, build, and run CTest:
   ```bash
   export PATH=/tmp/toolsvenv/bin:$PATH
   cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
         -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
   cmake --build /tmp/proto-build -j2
   ctest --test-dir /tmp/proto-build --output-on-failure
   ```
   Expected baseline: **8/9 green** (`deterministic-order`, `fs-foundation`,
   `fs-operations`, `fs-mounts`, `fs-watcher`, `name-order-proxy`,
   `sort-parity`, `sort-parity-view` pass; `name-comparison` aborts solely due
   to `-no-icu` POSIX collation).
4. Extract `PySide6-Essentials==6.5.3` and run the checked-in ICU re-check:
   ```bash
   /tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
   cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
   cd /home/user/Files && python3 linux/tools/icu-recheck.py
   ```
   Expected baseline: **9/9 green** (new CTest targets in `linux/CMakeLists.txt`
   are picked up automatically).

## Step 0 — review gate (complete before writing new feature code)

1. Rebuild `/tmp` toolchain and confirm zero warnings, **8/9 CTest**, and **9/9
   `icu-recheck.py`** on the unmodified tree.
2. Audit Module 4 slice 3 code against `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`:
   confirm `src/` and `linux/src/main.cpp` are untouched, `fs-watcher` and
   `fs-mounts` are headless and CTest-registered, the net-effect coalescing rule
   in D-5 is what the code does, and §7's unverified list is accurate.
3. Fix any real defect found in prior slices first and document the audit + any
   fixes in §0 of `docs/OMARCHY-FS-WIRING-SLICE.md`.

## Your bounded task — Module 4, slice 4: wire the foundation into the shell

Replace `QFileSystemModel` in `linux/src/main.cpp` with the tested foundation
layer, still inside the prototype's disposable-fixture sandbox. **No `src/`
change, no settings, no MIME/thumbnails/archives, no Omarchy execution.**

Inspect these Windows reference files first:
- `src/Files.App/ViewModels/ShellViewModel.cs` — `RefreshItems`, the
  `DirectoryWatcher_Changed` path, and how a folder load, a refresh, and a
  watcher tick converge on one listing.
- `src/Files.App/Utils/Storage/Collection/ItemViewModel.cs` (or the equivalent
  bulk-observable collection) — how listed items are added, removed, and
  replaced in place without rebuilding the list.
- `src/Files.App/ViewModels/SidebarViewModel.cs` and
  `src/Files.App/Data/Items/DriveItem.cs` — the Drives section's items, their
  sort key, and the space indicator.

### In scope

1. **A source model over `src/fs/`** (`linux/src/core/fs_entry_model.h`,
   `fs_entry_model.cpp` or similar) — a `QAbstractItemModel` (probably
   `QAbstractTableModel`) whose rows are `EntryMetadata` from
   `listDirectory()`, exposing Name, Size, Type, and Date modified through
   `Qt::DisplayRole` and raw sort keys through a role the proxy can read. It
   must not re-implement ordering; `NameOrderProxyModel` keeps that job.
2. **Proxy compatibility.** `NameOrderProxyModel` currently reads keys from
   `QFileSystemModel::fileInfo()`; extend it (without changing the Module 3
   ordering rules) so it can consume the new model's roles, and keep every
   Module 3 test green unchanged.
3. **Live updates from `DirectoryWatcher`.** On a batch, apply create/modify/
   delete/rename in place; on `rescanRequired`, re-enumerate and reconcile.
   Debounce with the watcher's own window rather than a second timer.
4. **A Drives listing from `discoverMounts()`** rendered as plain text rows in
   the sidebar (no eject, no properties, no udisks2). It must show the same
   information the reference's drive rows show to the extent the data exists:
   name, filesystem, and used/total when `hasCapacity()`.
5. **Kitchen-sink safety:** every path stays inside the generated
   `QTemporaryDir` fixture; `discoverMounts()` is called with the filter that
   keeps pseudo mounts out, and its results are displayed read-only.

### Out of scope (do not start)

- Any new UI surface beyond what already exists (no Grid/Cards/Column views, no
  command palette, no settings pages), Module 5, Module 6, or Module 8.
- Mount/unmount/eject, hotplug daemons, portals, thumbnails, previews, archives,
  MIME, git columns, or any `src/` change.
- Omarchy/Hyprland/Wayland execution (deferred by user instruction).

### Acceptance criteria (record in `docs/OMARCHY-FS-WIRING-SLICE.md`)

- **C1.** The shell lists a fixture directory through `listDirectory()` +
  the new model + `NameOrderProxyModel`, with the Module 3 ordering unchanged
  (every existing sort test still passes untouched).
- **C2.** Creating, modifying, renaming, and deleting fixture entries updates
  the view from `DirectoryWatcher` batches without a manual refresh, and a
  forced `rescanRequired` (injected overflow) reconciles correctly.
- **C3.** Broken symlinks and dotfiles appear (the foundation's documented
  difference from `QFileSystemModel`), and the view dims hidden entries instead
  of hiding them.
- **C4.** The sidebar Drives list reflects `discoverMounts()` with pseudo
  filesystems absent, and capacity is shown only when `hasCapacity()`.
- **C5.** Zero warnings (`-Wall -Wextra -Wpedantic`), CTest green apart from the
  documented `-no-icu` `name-comparison` abort, `icu-recheck.py` green, and
  `src/` untouched.

### Deliverables

- `docs/OMARCHY-FS-WIRING-SLICE.md` (Step 0 review of slice 3, reference
  mapping, decisions, C1–C5 results, verification matrix, not-verified list,
  next task: Module 5 settings inventory).
- Update `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, `AGENTS.md` (if new
  invariants apply), and this file.
- Commit on your active branch, push only that branch, and open/update the PR.
