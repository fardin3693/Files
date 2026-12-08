# Handoff prompt — next migration agent

> Purpose: self-contained opening prompt for the next AI agent session
> continuing the Omarchy Linux migration. Pass the text below the horizontal
> rule to the next agent together with whatever branch note the session
> supplies. Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-08, after Module 4 slice 2 (safe file operations, PR #9).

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
3. `docs/OMARCHY-FS-OPERATIONS-SLICE.md` — most recent slice (Module 4 slice 2:
   safe copy, move/rename, trash vs permanent delete, conflict policies,
   cancellation, containment) plus §0's step-0 review of slice 1 (including the
   `existsNoFollow` `lstat(2)` fix).
4. `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — Module 4 slice 1 (paths, metadata,
   enumeration, error taxonomy). Decisions D-1..D-6 in both slice 1 and slice 2
   are load-bearing for every later filesystem slice.
5. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4), and
   desktop-integration fallbacks (§5).
6. `docs/OMARCHY-BASELINE-INVENTORY.md` — Module 1 reference inventory:
   screens, 174 actions, 12 settings pages, 16 dialogs, Windows-specific
   surface (§8), and Windows assumptions that must not carry over (§9).
7. `docs/OMARCHY-SORT-PARITY-SLICE.md` & `docs/OMARCHY-NAME-SORT-SLICE.md`
   (especially §"Reproducing the verification environment" for the exact `/tmp`
   Qt 6.5.3 build recipe).
8. `linux/README.md` — prototype scope, sandbox safety boundary, and current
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
  - **Next:** Slice 3 (filesystem watching + mounts/volumes), followed by
    Slice 4 (wiring `files-fs-foundation` into `linux/src/main.cpp`).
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
   Expected baseline: **6/7 green** (`deterministic-order`, `fs-foundation`,
   `fs-operations`, `name-order-proxy`, `sort-parity`, `sort-parity-view` pass;
   `name-comparison` aborts solely due to `-no-icu` POSIX collation).
4. Extract `PySide6-Essentials==6.5.3` and run the checked-in ICU re-check:
   ```bash
   /tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
   cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
   cd /home/user/Files && python3 linux/tools/icu-recheck.py
   ```
   Expected baseline: **7/7 green** (new CTest targets in `linux/CMakeLists.txt`
   are picked up automatically).

## Step 0 — review gate (complete before writing new feature code)

1. Rebuild `/tmp` toolchain and confirm zero warnings, **6/7 CTest**, and **7/7
   `icu-recheck.py`** on the unmodified tree.
2. Audit Module 4 slice 2 code against `docs/OMARCHY-FS-OPERATIONS-SLICE.md`:
   confirm `src/` and `linux/src/main.cpp` are untouched, `fs-operations` is
   headless and CTest-registered, and §7's unverified list is accurate.
3. Fix any real defect found in prior slices first and document the audit + any
   fixes in §0 of `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`.

## Your bounded task — Module 4, slice 3: filesystem watching & mounts/volumes

Complete the headless `files-fs-foundation` layer with Linux directory watching
and mount/volume discovery. Still **no** UI or `linux/src/main.cpp` wiring.

Inspect these exact Windows reference files first to map behavior and edge cases:
- **Watching:**
  - `src/Files.App/ViewModels/ShellViewModel.cs` (around `watcher` and
    `locationRestorationWatcher` — live directory updates, deleted/moved watched
    folder recovery)
  - `src/Files.App/Data/Items/ExpandableSidebarItemBase.cs` (around
    `subfolderWatcher` — `Created` + `LastWrite` fan-out debouncing/coalescing
    and teardown on removal)
  - `src/Files.Storage/Contracts/IWatcher.cs`,
    `src/Files.Storage/Windows/Managers/WindowsFolderChangeWatcher.cs`, and
    `src/Files.App.Server/Catalogs/CatalogWatchers.cs`
- **Drives & mounts:**
  - `src/Files.App/Data/Items/DriveItem.cs` and `DriveType` in
    `src/Files.App.Server/Contracts/DriveType.cs`
  - `src/Files.App/Data/Models/DrivesViewModel.cs`,
    `src/Files.App/Services/Storage/ServerDriveWatcher.cs`, and
    `src/Files.App/Utils/Storage/Helpers/DriveHelpers.cs`
  - `src/Files.App.Server/Services/DriveService.cs`,
    `src/Files.App.Server/Catalogs/DriveCatalog.cs`, and
    `src/Files.Storage/Windows/Managers/WindowsDriveManager.cs`

### In scope

1. **`linux/src/fs/directory_watcher.{h,cpp}`** (added to `files-fs-foundation`,
   Qt Core + Linux `inotify_init1(IN_NONBLOCK | IN_CLOEXEC)` +
   `QSocketNotifier` + coalescing `QTimer`, testable under a headless
   `QCoreApplication` event loop):
   - Watch one or more directories non-recursively (no unbounded recursive watch
     trees) and emit structured batched change notifications: entry created,
     modified, deleted, metadata/attrib changed (`IN_ATTRIB`), renamed within
     watched directory (`IN_MOVED_FROM` + `IN_MOVED_TO` cookie-paired), moved in
     / moved out (unpaired `IN_MOVED_TO` / `IN_MOVED_FROM` after flush window),
     watched directory itself moved or deleted (`IN_MOVE_SELF`, `IN_DELETE_SELF`,
     `IN_UNMOUNT`), and kernel queue overflow (`IN_Q_OVERFLOW` → explicit
     `rescanRequired` flag so callers re-enumerate instead of trusting partial
     deltas).
   - Configurable coalescing/debounce window so rapid bursts (e.g. creating or
     modifying hundreds of files) collapse redundant per-path events and deliver
     bounded batches.
   - Clean watch lifecycle: remove/re-target watches without leaking descriptors
     or firing stale callbacks after stop/destruction, plus a test hook or
     helper to inject raw/synthetic overflow events deterministically.
   - Structured watch-add errors (`ENOENT`, `EACCES`, `ENOTDIR`, `ENOSPC`
     `max_user_watches` limit, `EMFILE`) mapped onto slice 1's error taxonomy.

2. **`linux/src/fs/mount_discovery.{h,cpp}`** (added to `files-fs-foundation`,
   Qt Core + POSIX `statvfs(3)`):
   - Parse `/proc/self/mountinfo` (accepting both an injectable string / file
     path for deterministic unit tests and a live `discoverMounts()` entry point
     reading `/proc/self/mountinfo`). Properly handle the optional-fields
     separator (`" - "`) and unescape octal sequences (`\040` space, `\011` tab,
     `\012` newline, `\134` backslash).
   - Classify mounts (`MountCategory` / `DriveKind` mapping to reference
     `DriveType` concepts: Fixed, Removable, Network, RamDisk, Virtual/Pseudo)
     and provide an explicit, documented filter distinguishing user-facing
     storage volumes from Linux system/pseudo mounts (`proc`, `sysfs`,
     `devtmpfs`, `devpts`, `cgroup`, `cgroup2`, `pstore`, `bpf`, `tracefs`,
     `debugfs`, `securityfs`, `configfs`, `fusectl`, `mqueue`, `hugetlbfs`,
     `autofs`, `nsfs`, `overlay` container root plumbing where appropriate, snap
     `squashfs` loops) while keeping real filesystems (`ext4`, `btrfs`, `xfs`,
     `vfat`, `exfat`, `ntfs3`, `zfs`, user/removable mounts under `/run/media`,
     `/media`, `/mnt`, network mounts `nfs`/`nfs4`/`cifs`/`smb3`/`fuse.sshfs`,
     and explicit `tmpfs` ramdisks like `/dev/shm` when requested or classified).
   - Deduplicate bind mounts / submounts cleanly (documenting how btrfs
     subvolumes sharing a device vs duplicate bind mounts are represented).
   - Query capacity (`totalBytes`, `availableBytes`, `freeBytes`, `isReadOnly`)
     via an injectable or live `statvfs(3)` wrapper with structured per-mount
     errors (`EACCES`, `ESTALE`, `ENOENT`) that never abort enumeration of the
     remaining mounts.

### Out of scope (do not start)

- Any UI, sidebar `Drives` widget, or wiring into `linux/src/main.cpp` (shell
  wiring is Module 4, slice 4).
- D-Bus / `udisks2` / GIO mount, unmount, eject, format, or hotplug daemons
  (Module 6 desktop integrations).
- Settings, MIME, thumbnails, previews, archives, or any `src/` change.
- Never mount, unmount, or mutate real system volumes; test watching on
  `QTemporaryDir` fixtures only and mount parsing on synthetic `mountinfo`
  inputs plus a read-only smoke check of `/proc/self/mountinfo`.

### Acceptance criteria (record in `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`)

- **B1.** `directory_watcher` detects file/directory/symlink create, content
  modify, delete, permission (`chmod`) attribute change, intra-directory rename
  (paired `from` → `to`), and move-in / move-out across an unwatched directory
  on `QTemporaryDir` fixtures.
- **B2.** Burst coalescing verified on a multi-hundred-entry fixture burst;
  watched-directory deletion/move (`IN_DELETE_SELF` / `IN_MOVE_SELF`),
  missing/unreadable watch target errors, clean teardown (no post-stop signals),
  and `IN_Q_OVERFLOW` → `rescanRequired` signaling all tested.
- **B3.** `mount_discovery` parser + classifier + `statvfs` integration tested
  against synthetic `/proc/self/mountinfo` fixtures covering variable optional
  fields before `" - "`, octal-escaped spaces/backslashes, read-only mounts,
  bind mounts / btrfs subvolumes, pseudo-filesystem filtering, removable media
  (`/run/media/...`), network mounts (`nfs4`, `cifs`, `fuse.sshfs`), malformed
  lines, and per-mount `statvfs` error resilience, plus a read-only smoke test
  on live `/proc/self/mountinfo`.
- **B4.** Registered in `linux/CMakeLists.txt` with CTest, headless
  (`QCoreApplication`), fixture-only; zero warnings (`-Wall -Wextra -Wpedantic`);
  CTest green apart from the documented `-no-icu` `name-comparison` abort;
  `python3 linux/tools/icu-recheck.py` green across all targets.
- **B5.** Prototype (`files-linux-prototype`) builds and existing tests pass
  unchanged; Windows reference watcher & drive-discovery behavior is mapped to
  Linux with every difference and unverified item (`udisks2`/GVfs hotplug, FUSE
  portal mounts, real Omarchy btrfs/LUKS/removable hardware) stated plainly.

### Deliverables

- `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md` (Step 0 review, reference mapping,
  decisions, B1–B5 results, verification matrix, not-verified list, next task:
  Module 4 slice 4 — wiring `files-fs-foundation` into the prototype shell).
- Update `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, `AGENTS.md` (if new
  invariants apply), and `docs/OMARCHY-NEXT-AGENT-PROMPT.md`.
- Commit on your active branch, push only that branch, and open/update the PR.
