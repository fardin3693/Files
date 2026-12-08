# Handoff prompt — next migration agent

> Purpose: direct, self-contained execution instructions for the next AI agent
> session continuing the Omarchy Linux migration (the user will simply point the
> agent at this file). Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-08, after Module 4 slice 4 (wiring `files-fs-foundation`
> into the prototype shell), PR #11. **8 bounded slices done, roughly 27–39
> remaining** (table: `docs/OMARCHY-MIGRATION.md` §"Remaining work").

---

You are the next agent on the **Files → Omarchy Linux migration**: a staged,
modular migration of the Files file manager (Windows/.NET WinUI 3 reference app
in `src/`) to **Omarchy Linux** using **C++17 + Qt6 Widgets** (decided in
Module 2; do not re-open that decision). Work one bounded slice at a time. Keep
`linux/` runnable and warning-free (`-Wall -Wextra -Wpedantic`) after every
change, and keep `src/` completely untouched.

Execute the task in this document end-to-end autonomously for the best result:
do not ask clarifying questions unless a genuine user-visible product compromise
requires explicit approval, do not skip the Step 0 review gate, and finish by
committing, pushing your active branch, and opening/updating the PR.

## Read first (in this order)

1. `AGENTS.md` — repository-wide standing rules and invariants. Non-negotiable,
   and the only place that carries the current verification baselines.
2. `docs/OMARCHY-MIGRATION.md` — 8-module plan, parity gate, current stage, and
   the remaining-work table (the authoritative slice count).
3. `docs/OMARCHY-FS-WIRING-SLICE.md` — most recent slice (Module 4 slice 4:
   `FsEntryModel` + `DirectoryWatcher` + read-only `Drives` wired into
   `linux/src/main.cpp`), including §0's Step 0 review of slice 3 and §6's
   unverified list.
4. `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`,
   `docs/OMARCHY-FS-OPERATIONS-SLICE.md`, and
   `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — Module 4 slices 1–3 contracts and
   decisions.
5. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4),
   desktop-integration fallbacks (§5), and persistence expectations.
6. `docs/OMARCHY-BASELINE-INVENTORY.md` — Module 1 inventory: screens, 174
   actions, 12 settings pages, 16 dialogs, Windows-only surface (§8), Windows
   assumptions that must not carry over (§9).
7. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment"
   — the exact `/tmp` Qt 6.5.3 recipe. Also read
   `docs/OMARCHY-SORT-PARITY-SLICE.md` for the non-name ordering and blocked
   `SortOptions` hooks.
8. `linux/README.md` — prototype scope, sandbox safety boundary, verification
   status.

Trust the branch note in your session message for the active branch name and
status; do all git work on that branch only (commit to it, push only it).

## Current status

- **Done (8 bounded slices):** Module 1 (baseline inventory), Module 2
  (architecture decision), Module 3 (name sort; sort parity), Module 4 slices
  1–4 (filesystem foundation + shell wiring).
- **Module 3 is intentionally incomplete** (blocked on Modules 5/6): Type column
  ordering is blocked on archives/MIME classification (Module 6) and
  `SortOptions`/grouping toggles (`prioritizeFilesOrFolders`, `ShowDotFiles`)
  await Module 5 settings.
- **Module 4 (`files-fs-foundation` + `files-shell-model`) is complete:**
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
  - Slice 4: `fs_entry_model` (`FsEntryModel` + `formatDriveSummary()`) wired
    into `linux/src/main.cpp` replacing `QFileSystemModel` completely, with
    unmodified `NameOrderProxyModel`, live `DirectoryWatcher` delta/reconcile
    updates, dotfile/broken-link dimming, read-only `Drives` sidebar, and
    sandboxed `renameItem`/`trashItems` (`fs-wiring`).
- **Module 7 has a prototype shell:** `linux/src/main.cpp`, backed by
  `FsEntryModel` + `NameOrderProxyModel` + `DirectoryWatcher` + read-only
  `discoverMounts()` inside a disposable `QTemporaryDir` sandbox.
- **Not started:** Modules 5, 6, 8.
- **Deferred by user instruction:** all desktop/Hyprland/Wayland/Omarchy
  execution until after the full migration. State unverified items plainly in
  every slice doc; never present a partial migration as feature-complete.

## Key invariants to preserve (full rules in `AGENTS.md`)

- `src/` stays untouched; `linux/src/main.cpp` stays a working, warning-free
  shell slice — never leave it half-wired.
- Never pass the cyclic `NameComparison` to `std::sort`, `lessThan`, or any Qt
  sorting API. Ordering goes through the batch ranks in `NameOrderProxyModel`
  using raw keys. `FsEntryModel` owns **no ordering** (`sort()` is a no-op).
  View-facing operations stay on proxy indexes, source-model calls on source
  indexes.
- `linux/src/fs/`: `/`-only separators; byte-exact case-sensitive paths;
  directories report size `0`; symlinks keep their `lstat` size and classify by
  target; broken symlinks are **listed** (`LinkState::Broken`); dotfiles are
  reported, never filtered by `src/fs/`; unreadable directories return typed
  errors, never empty lists; a per-entry error never aborts a listing or batch;
  use `access(2)` for process capability and `lstat(2)` `st_mode` for permission
  reporting; use `files::fs::existsNoFollow()` (`::lstat(2)`), never
  `QFileInfo::exists(path)`; default `ConflictPolicy::Fail` (never silently
  overwrite); never dereference symlinks on copy/delete; pre-flight freedesktop
  Trash before `QFile::moveToTrash`, and never fall back from failed trash to
  permanent deletion.
- Watcher & mounts: `QSocketNotifier` drains into the coalescing window without
  bypassing `coalesceWindowMs`; `maxEventsPerBatch` tails re-arm `coalesceTimer`;
  `rescanRequired` triggers re-enumeration/reconciliation; `isPseudoFilesystemType()`
  / `isPseudoMountPoint()` filter mounts by positive table; `formatDriveSummary()`
  includes capacity iff `MountInfo::hasCapacity()`.
- Test **only** against in-memory models, synthetic text fixtures, or disposable
  `QTemporaryDir` trees (`/tmp`, `/dev/shm`). Never point tests or prototype
  runs at a real home directory, real `XDG_CONFIG_HOME`, or real system Trash.

## Environment rebuild (required every session — `/tmp` is ephemeral)

Follow `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
environment":

1. `python3 -m venv /tmp/toolsvenv && /tmp/toolsvenv/bin/pip install cmake ninja`
2. Download pinned `qtbase` `v6.5.3` from `codeload.github.com`, configure and
   build **static, `-no-icu`**, install to `/tmp/qtwidgets-install`. Start the
   build first (~1,274 targets on 2 cores) and read the docs/reference files
   while it runs.
3. Build and test:
   ```bash
   export PATH=/tmp/toolsvenv/bin:$PATH
   cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
         -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
   cmake --build /tmp/proto-build -j2
   ctest --test-dir /tmp/proto-build --output-on-failure
   ```
   Expected baseline: **9/10 green** (`deterministic-order`, `fs-foundation`,
   `fs-operations`, `fs-mounts`, `fs-watcher`, `name-order-proxy`,
   `sort-parity`, `sort-parity-view`, `fs-wiring`). `name-comparison` aborts
   solely from the `-no-icu` POSIX collation limitation.
4. ICU re-check:
   ```bash
   /tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
   cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
   cd /home/user/Files && python3 linux/tools/icu-recheck.py
   ```
   Expected baseline: **10/10 green**. New CTest targets in
   `linux/CMakeLists.txt` are picked up automatically — do not edit the script.

## Step 0 — review gate (before starting Module 5)

1. Rebuild the `/tmp` toolchain; confirm **0 warnings**, **9/10 CTest**, and
   **10/10 `icu-recheck.py`** on the unmodified tree.
2. Audit Module 4 slice 4 against `docs/OMARCHY-FS-WIRING-SLICE.md`:
   `src/` untouched, `QFileSystemModel` completely gone from `linux/src/main.cpp`,
   `fs-wiring` headless/offscreen and CTest-registered, Module 3 tests untouched,
   and §6's unverified list still accurate.
3. Fix any real defect found in a prior slice **first**, with a regression test,
   and record the audit plus any fixes in §0 of
   `docs/OMARCHY-SETTINGS-INVENTORY.md`.

## Your bounded task — Module 5, slice 1: Settings & persistence inventory and schema contract

Before writing any C++ settings persistence engine or UI, produce the complete,
source-verified **Module 5 settings inventory and Linux storage/migration
specification** (`docs/OMARCHY-SETTINGS-INVENTORY.md`), plus any Step 0 fix
uncovered in slice 4.

Inspect these Windows reference files thoroughly:
- `src/Files.App/Services/Settings/*.cs` (all 11 services:
  `UserSettingsService`, `GeneralSettingsService`, `FoldersSettingsService`,
  `AppearanceSettingsService`, `InfoPaneSettingsService`, `LayoutSettingsService`,
  `AppSettingsService`, `ActionsSettingsService`, `FileTagsSettingsService`,
  `ApplicationSettingsService`, `DevToolsSettingsService`) and their interfaces
  in `src/Files.App/Data/Contracts/I*SettingsService.cs`.
- `src/Files.App/Utils/Serialization/` (`BaseJsonSettings.cs`,
  `BaseObservableJsonSettings.cs`, `DefaultJsonSettingsSerializer.cs`,
  `Implementation/*`) — how JSON files are named, serialized, flushed,
  shared across sub-services (`ISettingsSharingContext`), and exported/imported.
- `src/Files.App/Helpers/Layout/LayoutPreferences*.cs` — per-folder layout,
  sort, group, column-visibility, and view-size overrides (`LayoutPreferencesItem`,
  database keys, inheritance/fallback rules, FRN vs path identity).
- Other persisted user state in `src/Files.App/`: pinned sidebar favorites,
  file tags database, recent items / jump-list / session tab persistence, custom
  themes/backgrounds.

### In scope

1. **Complete key-by-key catalog** across every settings service and persisted
   database: exact JSON key name, C# property/interface, value type/enum values,
   exact default value, and which UI/module consumes it (explicitly flagging the
   keys that unblock Module 3 `SortOptions`, `FoldersSettingsService.ShowDotFiles`
   / `ShowHiddenItems`, and `LayoutPreferencesItem`).
2. **Linux applicability & mapping classification** for every key:
   - *Preserve as-is* (pure app behavior/layout/appearance/shortcut).
   - *Linux-adapted* (document exact Linux meaning — e.g. `ShowHiddenItems` +
     `ShowDotFiles` vs Windows `System`/`Hidden` bits; FRN-keyed folder
     preferences vs Linux `(st_dev, st_ino)` / canonical path; startup/default
     file manager registration).
   - *Windows-only / N/A on Omarchy* (e.g. Win32 context-menu shell extensions,
     WSL distro list, Windows Registry / Explorer default-file-manager toggle,
     Store updates, `.lnk` specifics) — document why and ensure imported/unknown
     JSON keys are preserved or safely ignored without data loss.
3. **Storage layout, atomic write, schema versioning, and backup/recovery
   contract** for Omarchy Linux:
   - Exact directory layout under `XDG_CONFIG_HOME/files` and
     `XDG_DATA_HOME/files` (with mandatory injectable root override so tests and
     the sandboxed prototype never touch real user config directories).
   - Atomic write protocol (temp file in same directory + `fsync` + `rename(2)`),
     corrupt-JSON recovery (preserve corrupt file as timestamped `.bak`, surface
     structured diagnostic, fall back to defaults without silently overwriting
     user data), schema version stamping, and settings export/import archive
     boundaries.
4. **Slice plan for the rest of Module 5** (e.g. Slice 2: Qt Core JSON settings
   store + schema defaults + atomic persistence + corrupt-file backup + unit
   tests; Slice 3: per-folder `LayoutPreferences` store + keybinding/tags stores
   + wiring `ShowDotFiles`/`SortOptions` into `FsEntryModel`/`NameOrderProxyModel`).

### Out of scope (do not start in Slice 1)

- Writing Settings UI pages (Module 7) or Module 6 desktop services.
- Modifying `src/`.
- Touching any real user `~/.config` or `~/.local/share` directory.
- Omarchy/Hyprland/Wayland execution (deferred by user instruction).

### Deliverables

- `docs/OMARCHY-SETTINGS-INVENTORY.md` (§0 Step 0 review of Module 4 slice 4,
  complete service-by-service key/type/default tables, per-folder layout
  preferences & auxiliary stores, Windows-to-Linux mapping & N/A ledger, atomic
  storage/backup/versioning specification, verification results, and Module 5
  slice 2 handoff).
- Update `docs/OMARCHY-MIGRATION.md` (Module 5 stage + slice count),
  `AGENTS.md` (if any new standing rule or baseline changed), `linux/README.md`
  (if any `linux/` code changed during Step 0), and this file (pointing to
  Module 5 slice 2).
- Commit on your active branch, push only that branch, open/update the PR.

## Definition of done for any slice

1. Code compiles with **zero** warnings under `-Wall -Wextra -Wpedantic`.
2. New behaviour (or any Step 0 fix) is covered by a CTest target that is
   headless and fixture-only; existing targets stay green.
3. `ctest` is 9/10 with only the documented `-no-icu` abort; `icu-recheck.py` is
   10/10 green.
4. Any new/changed C++ code is ASan+UBSan+leak clean.
5. `git diff <base> -- src/` is empty.
6. The slice doc records the Step 0 audit, complete evidence-backed tables/specs,
   verification matrix, and an honest "not verified" list.
7. `docs/OMARCHY-MIGRATION.md`, `AGENTS.md`, `linux/README.md` (when applicable),
   and this file are updated; the branch is pushed and the PR is open.
