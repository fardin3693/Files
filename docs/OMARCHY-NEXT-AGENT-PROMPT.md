# Handoff prompt — next migration agent

> Purpose: direct, self-contained execution instructions for the next AI agent
> session continuing the Omarchy Linux migration (the user will simply point the
> agent at this file). Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-08, after Module 5 slice 1 (settings inventory/schema
> contract). **9 bounded slices done, roughly 26–38 remaining** (table:
> `docs/OMARCHY-MIGRATION.md` §"Remaining work").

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

1. `AGENTS.md` — authoritative repository-wide rules, safety invariants, and
   current verification baselines (the expected counts are repeated below for
   this slice).
2. `docs/OMARCHY-MIGRATION.md` — 8-module plan, parity gate, current stage, and
   the remaining-work table (the authoritative slice count).
3. `docs/OMARCHY-FS-WIRING-SLICE.md` — Module 4 slice 4 implementation
   (`FsEntryModel` + `DirectoryWatcher` + read-only `Drives` wired into
   `linux/src/main.cpp`), including §0's Step 0 review of slice 3 and §6's
   unverified list.
4. `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`,
   `docs/OMARCHY-FS-OPERATIONS-SLICE.md`, and
   `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — Module 4 slices 1–3 contracts and
   decisions.
5. `docs/OMARCHY-SETTINGS-INVENTORY.md` — completed Module 5 slice 1 catalog,
   Step 0 slice-4 audit, Linux settings contract, XDG roots, schema, atomic
   writes, recovery, and next-slice scope.
6. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4),
   desktop-integration fallbacks (§5), and persistence expectations.
7. `docs/OMARCHY-BASELINE-INVENTORY.md` — Module 1 inventory: screens, 174
   actions, 12 settings pages, 16 dialogs, Windows-only surface (§8), Windows
   assumptions that must not carry over (§9).
8. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment"
   — the exact `/tmp` Qt 6.5.3 recipe. Also read
   `docs/OMARCHY-SORT-PARITY-SLICE.md` for the non-name ordering and blocked
   `SortOptions` hooks.
9. `linux/README.md` — prototype scope, sandbox safety boundary, verification
   status.

Trust the branch note in your session message for the active branch name and
status; do all git work on that branch only (commit to it, push only it).

## Current status

- **Done (9 bounded slices):** Module 1 (baseline inventory), Module 2
  (architecture decision), Module 3 (name sort; sort parity), Module 4 slices
  1–4 (filesystem foundation + shell wiring), and Module 5 slice 1 (settings
  inventory/schema contract only).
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
- **Module 5 is in progress:** slice 1 inventory/schema contract is complete;
  the Qt Core settings-store implementation is next. **Not started:** Modules 6
  and 8.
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

## Step 0 — review gate (before starting Module 5, slice 2)

1. Rebuild the prescribed `/tmp` Qt 6.5.3 toolchain in this session. Confirm the
   unchanged Linux-code baseline: Release build has **0 compiler warnings**,
   current static `-no-icu` tests are **9/10**, and current ICU re-check is
   **10/10**. The expected POSIX `name-comparison` failure and sandbox
   `chown` skip are documented above; do not mask other failures.
2. Review `docs/OMARCHY-SETTINGS-INVENTORY.md` end-to-end against its named C#
   sources before implementing: all 180 typed properties, interfaces, numeric
   enum domains, defaults, consumers, `LayoutPreferencesItem`, file-tag and
   Registry/ADS behavior, ZIP boundaries, `WindowEx` auxiliary state, and the
   proposed XDG/schema/recovery contract. Recheck its §0 Module 4 slice 4 audit
   and confirm no `src/` or Linux implementation changes were introduced by
   slice 1.
3. Fix any real defect found in a prior slice **first**, with a fixture-only
   regression test. Record the review and any fix in the new slice document;
   do not silently broaden the task.

## Your bounded task — Module 5, slice 2: Qt Core settings store

Implement the reusable, headless C++ settings/persistence core specified in
`docs/OMARCHY-SETTINGS-INVENTORY.md` §§5–6. Do **not** implement settings pages,
wire user-facing controls, or start Module 6 integrations in this slice. Keep
`src/` completely untouched.

### In scope

1. Add an injected `SettingsRoots` (or equivalent) carrying config/data/cache
   roots. Production XDG resolution must reject set-but-relative XDG paths and
   fail closed on unusable paths. Tests and any prototype caller must inject
   disposable roots explicitly; never let tests fall through to a real `$HOME`,
   `~/.config`, `~/.local/share`, XDG directory, or Trash.
2. Add a typed flat-JSON store for the shared settings object. It must read
   existing schema-v0 flat JSON, write schema-v1 with reserved
   `"$schemaVersion": 1`, provide caller defaults without eagerly writing all
   defaults, support bool/signed and unsigned integer/double/string/null/array/
   object JSON values, and preserve all unknown keys and raw values on updates.
   Unknown enum integers are opaque values; never coerce them to zero. A
   type-mismatched read returns its supplied default and diagnostic while
   preserving the original raw token until that key is explicitly changed.
3. Implement bounded per-store process locking, merge-under-lock read/modify/
   write, unique sibling temporary files, exclusive/no-follow creation, full
   writes, file `fsync`, atomic `rename(2)`, containing-directory `fsync`, and
   structured failures that retain pending updates. A failed operation must
   not be reported as success or damage the last good file.
4. On malformed JSON, preserve exact corrupt bytes as a timestamped `.bak`
   under the injected config root, report a structured diagnostic, and allow
   in-memory defaults without silently replacing the bad file. If backup
   creation fails, keep the store read-only. Include schema-v0 to v1 migration
   and unknown-member preservation.
5. Add a headless CTest target using only `QTemporaryDir`/in-memory fixtures:
   defaults and missing files, common JSON types and null, unknown-key round
   trip, raw mismatch preservation, v0 migration/idempotence, concurrent
   updates/locking, durable replace behavior, backup/recovery, and deterministic
   injected write/backup failures. No test may read or write real user/system
   paths. Keep the target structure compatible with `linux/tools/icu-recheck.py`
   without editing that script.

### Out of scope

- Settings UI or user-facing preference wiring.
- Per-folder `layout_preferences.json`, tags/xattrs, favorites, keybindings,
  archive migration/import UI, and desktop services; those are later Module 5/6
  slices described in the inventory.
- Modifying `src/`, or running on Omarchy/Hyprland/Wayland.

### Deliverables

- Core store, root injection, CMake/CTest registration, and fixture-only tests.
- `docs/OMARCHY-SETTINGS-STORE-SLICE.md` with Step 0 results, contract-to-code
  mapping, tests/build/sanitizer evidence, failure behavior, and an honest
  unverified list.
- Update `docs/OMARCHY-MIGRATION.md` stage and Module 5 slice count; update
  `AGENTS.md` if a standing invariant or verification baseline changes;
  update `linux/README.md` if Linux code/scope changes; update this prompt to
  point to Module 5, slice 3. Preserve all work on the active branch, then
  commit, push only that branch, and open/update its PR.

## Definition of done for any slice

1. Code compiles with **zero** warnings under `-Wall -Wextra -Wpedantic`.
2. New behaviour (or any Step 0 fix) is covered by a CTest target that is
   headless and fixture-only; existing targets stay green.
3. All pre-existing targets retain the documented baseline (9/10 on static
   `-no-icu`, 10/10 under ICU); every new target passes. With the one new
   `settings-store` target in slice 2, expect **10/11** static and **11/11** ICU.
4. Any new/changed C++ code is ASan+UBSan+leak clean.
5. `git diff <base> -- src/` is empty.
6. The slice doc records the Step 0 audit, contract-to-code mapping, test and
   verification matrix, failure behavior, and an honest "not verified" list;
   the source-complete key catalog and Linux contract remain in
   `docs/OMARCHY-SETTINGS-INVENTORY.md`.
7. `docs/OMARCHY-MIGRATION.md`, `AGENTS.md`, `linux/README.md` (when applicable),
   and this file are updated; the branch is pushed and the PR is open.
