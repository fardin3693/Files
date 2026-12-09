# Handoff prompt — next migration agent

> Purpose: direct, self-contained execution instructions for the next AI agent
> session continuing the Omarchy Linux migration (the user will simply point the
> agent at this file). Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-09, after Module 5 slice 2 (Qt Core settings store).
> **10 bounded slices done, roughly 25–37 remaining** (table:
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
5. `docs/OMARCHY-SETTINGS-INVENTORY.md` — completed Module 5 slice 1 catalog
   (180 keys, enum domains, `LayoutPreferencesItem`, tags, favorites,
   keybindings), Linux settings contract, XDG roots, schema, recovery, and the
   slice plan (§6) that defines slice 3.
6. `docs/OMARCHY-SETTINGS-STORE-SLICE.md` — completed Module 5 slice 2:
   `linux/src/settings/` (`SettingsRoots`, `FlatJsonObject`/`JsonToken`,
   `SettingsStore`), contract-to-code mapping, failure table, and §7's
   unverified list. Slice 3 builds **on** this store; do not fork a second
   persistence path.
7. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4),
   desktop-integration fallbacks (§5), and persistence expectations.
8. `docs/OMARCHY-BASELINE-INVENTORY.md` — Module 1 inventory: screens, 174
   actions, 12 settings pages, 16 dialogs, Windows-only surface (§8), Windows
   assumptions that must not carry over (§9).
9. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment"
   — the exact `/tmp` Qt 6.5.3 recipe. Also read
   `docs/OMARCHY-SORT-PARITY-SLICE.md` for the non-name ordering and blocked
   `SortOptions` hooks (slice 3 provides the typed snapshot they wait for).
10. `linux/README.md` — prototype scope, sandbox safety boundary, verification
   status.

Trust the branch note in your session message for the active branch name and
status; do all git work on that branch only (commit to it, push only it).

## Current status

- **Done (10 bounded slices):** Module 1 (baseline inventory), Module 2
  (architecture decision), Module 3 (name sort; sort parity), Module 4 slices
  1–4 (filesystem foundation + shell wiring), Module 5 slice 1 (settings
  inventory/schema contract), and Module 5 slice 2 (Qt Core settings store).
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
- **Module 5 is in progress:** slice 1 (inventory/schema contract) and slice 2
  (`files-settings-core`: `linux/src/settings/settings_roots`, `flat_json`,
  `settings_store` + headless `settings-store` test) are complete. The store is
  **not yet wired to any consumer**; slice 3 (preference adapters) is next.
  **Not started:** Modules 6 and 8.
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
- Settings store (`linux/src/settings/`): constructor-injected `SettingsRoots`
  only (`explicitRoots()` with `QTemporaryDir` in tests; `rootsFromEnvironment()`
  takes a `QProcessEnvironment` value and fails closed on relative XDG /
  unusable `$HOME`); `"$schemaVersion": 1` reserved and first; untouched
  members round-trip byte-exact through `FlatJsonObject`/`JsonToken` (never
  re-serialize stored values through `QJsonDocument`); mismatches return the
  default and keep the token; integers/enums are never coerced to zero;
  defaults are read-time only (no eager dump, no implicit migration —
  `migrateToCurrent()` is explicit and backed up); writes are lock → re-read →
  merge → `O_EXCL|O_NOFOLLOW` temp → `fsync` → `rename` → dir `fsync`, failures
  keep pending changes and never report `ok`; corrupt bytes are backed up
  before any replacement and a failed backup keeps the store read-only.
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
   Expected baseline: **10/11 green** (`deterministic-order`, `fs-foundation`,
   `fs-operations`, `fs-mounts`, `fs-watcher`, `name-order-proxy`,
   `sort-parity`, `sort-parity-view`, `fs-wiring`, `settings-store`).
   `name-comparison` aborts solely from the `-no-icu` POSIX collation
   limitation.
4. ICU re-check:
   ```bash
   /tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
   cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
   cd /home/user/Files && python3 linux/tools/icu-recheck.py
   ```
   Expected baseline: **11/11 green**. New CTest targets in
   `linux/CMakeLists.txt` are picked up automatically — do not edit the script
   (it adds `-I src/core -I src/fs -I src -I tests`; put new headers under
   `linux/src/<layer>/` and include them as `"<layer>/<name>.h"`).
5. Sanitizers for new/changed C++ (shared ICU runtime from the wheel; stubs
   come from the icu-recheck run): see `docs/OMARCHY-SETTINGS-STORE-SLICE.md`
   §6 for the exact `g++ -fsanitize=address,undefined` command shape.

## Step 0 — review gate (before starting Module 5, slice 3)

1. Rebuild the prescribed `/tmp` Qt 6.5.3 toolchain in this session. Confirm the
   unchanged Linux-code baseline: Release build has **0 compiler warnings**,
   current static `-no-icu` tests are **10/11**, and current ICU re-check is
   **11/11**. The expected POSIX `name-comparison` failure and sandbox
   `chown` skip are documented above; do not mask other failures.
2. Review `docs/OMARCHY-SETTINGS-STORE-SLICE.md` and `linux/src/settings/`
   against inventory §5: root injection and fail-closed XDG resolution, raw
   preservation (keys and values), `$schemaVersion` handling (v0, v1, newer,
   invalid), read-time defaults with no eager write, mismatch preservation,
   lock → re-read → merge → temp/`fsync`/`rename`/dir-`fsync`, corrupt and
   `pre-v1` backups, read-only states, and the `FailureHook` coverage. Run
   `settings-store` under ASan+UBSan+LSan again. Confirm `git diff <base> --
   src/` is empty and `linux/src/main.cpp` is unchanged.
3. Fix any real defect found in a prior slice **first**, with a fixture-only
   regression test. Record the review and any fix in the new slice document;
   do not silently broaden the task.

## Your bounded task — Module 5, slice 3: preference adapters

Implement the typed adapters from `docs/OMARCHY-SETTINGS-INVENTORY.md` §6
(row "3 — preference adapters") **on top of `SettingsStore`**. Do **not**
implement settings pages, wire user-facing controls, start Module 6
integrations (udisks2, portals, MIME), or build the ZIP import/export
transaction (slice 4). Keep `src/` completely untouched.

### In scope

1. **Per-folder layout store** (`layout_preferences.json`, inventory §3.1 and
   §5.2): object with `$schemaVersion` and an `entries` array; each entry
   carries `lastKnownPath`, optional device/inode identity, and the serialized
   `LayoutPreferencesItem` fields (layout mode, sort/group options and
   directions, column visibility/width/order, etc. — take the exact field list
   and numeric enum domains from the inventory §2.10/§2.11/§3.1). Path-based
   lookup with identity fallback across rename; unknown entry fields preserved;
   defaults fall back to the global `LayoutSettingsService` keys read through
   `SettingsStore`. Reuse the store's locking/atomic/recovery machinery — do not
   write files any other way.
2. **File-tag definitions** (`filetags.json`: `$schemaVersion` + `FileTagList`
   with uid/name/color, inventory §2.6/§3.2) and a **per-file association
   store** with an xattr adapter (`user.files.tags` or the name you justify in
   the doc) plus the `${XDG_DATA_HOME}/files/file_tags.json` fallback when
   xattrs are unsupported (`ENOTSUP`) or not permitted. Tag UIDs are stable;
   unknown definition fields preserved; never follow symlinks when setting
   xattrs on an entry.
3. **Ordered favorites** (`pinned_folders.json`, inventory §3.3): ordered path
   entries with `$schemaVersion`, dedupe, move, and missing-path retention
   (never silently drop a pinned path because it is currently unmounted).
4. **Action keybinding / toolbar adapters** (inventory §2.1 `ActionsSettingsService`
   and §2.8 toolbar/context-menu keys): typed read/write of the
   `ActionWithParameterItem`-shaped records with the reference's sentinel
   semantics (an empty list means "all defaults", an explicit empty hotkey
   means "unbound"), preserving unknown members.
5. **Typed `SortOptions` snapshot and hidden-item policy boundary**: a value
   type (sort column, direction, directories-first/`prioritizeFilesOrFolders`,
   group-by, `ShowDotFiles`/`ShowHiddenItems`) resolved from global +
   per-folder preferences, exposed to `FsEntryModel` / `NameOrderProxyModel`
   **as an input only** (the ordering rules of Module 3 stay where they are;
   the blocked hooks in `docs/OMARCHY-SORT-PARITY-SLICE.md` may now be
   connected if that stays small — otherwise leave wiring to Module 7 and say
   so). The hidden-item policy distinguishes dotfiles from an explicit hidden
   marker and never filters inside `linux/src/fs/`.
6. **Headless CTest target(s)** using only `QTemporaryDir`/in-memory fixtures:
   path/identity fallback and rename, unknown preference preservation, tag
   definition/association round-trip, xattr-unavailable fallback (simulate
   `ENOTSUP` deterministically — do not depend on the sandbox filesystem),
   hidden-dot vs explicit-marker distinction, keybinding sentinels,
   column/order migration, favorites ordering, and defaults. Keep the target
   structure compatible with `linux/tools/icu-recheck.py` without editing it.

### Out of scope

- Settings UI, settings pages, or shell controls for any of the above.
- ZIP import/export, `transactions/` journal, legacy one-click translation,
  Windows-fixture migration (slice 4).
- Desktop services (Module 6), modifying `src/`, running on Omarchy/Hyprland/
  Wayland.

### Deliverables

- Adapters under `linux/src/settings/` (or a sibling layer you justify),
  CMake/CTest registration, fixture-only tests.
- `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` with Step 0 results,
  contract-to-code mapping, tests/build/sanitizer evidence, failure behavior,
  and an honest unverified list.
- Update `docs/OMARCHY-MIGRATION.md` stage and Module 5 slice count; update
  `AGENTS.md` if a standing invariant or verification baseline changes; update
  `linux/README.md`; update this prompt to point to Module 5, slice 4 (or
  Module 3's unblocked `SortOptions` work if slice 4 is judged unnecessary —
  write the reason). Preserve all work on the active branch, then commit, push
  only that branch, and open/update its PR.

## Definition of done for any slice

1. Code compiles with **zero** warnings under `-Wall -Wextra -Wpedantic`.
2. New behaviour (or any Step 0 fix) is covered by a CTest target that is
   headless and fixture-only; existing targets stay green.
3. All pre-existing targets retain the documented baseline (10/11 on static
   `-no-icu`, 11/11 under ICU); every new target passes. With N new targets in
   slice 3, expect **(10+N)/(11+N)** static and **(11+N)/(11+N)** ICU.
4. Any new/changed C++ code is ASan+UBSan+leak clean.
5. `git diff <base> -- src/` is empty.
6. The slice doc records the Step 0 audit, contract-to-code mapping, test and
   verification matrix, failure behavior, and an honest "not verified" list;
   the source-complete key catalog and Linux contract remain in
   `docs/OMARCHY-SETTINGS-INVENTORY.md`, and the store contract in
   `docs/OMARCHY-SETTINGS-STORE-SLICE.md`.
7. `docs/OMARCHY-MIGRATION.md`, `AGENTS.md`, `linux/README.md` (when applicable),
   and this file are updated; the branch is pushed and the PR is open.
