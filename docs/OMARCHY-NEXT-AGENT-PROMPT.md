# Handoff prompt — next migration agent

> Purpose: a self-contained prompt for the next AI agent session continuing the
> Omarchy migration. Give this file (or the text below the rule) to the new
> agent as its opening instruction, together with whatever branch note the
> session supplies. Update this file whenever the handoff changes.
>
> Last updated: 2026-12-08, after Module 4 slice 2 (safe file operations on
> `arena/d48eadb9-files` from `main` @ `758f535`).

---

You are the next agent on the **Files → Omarchy Linux migration**: a staged,
modular migration of the Files file manager (a Windows/.NET WinUI 3 reference
app in `src/`) to **Omarchy Linux** with **C++17 + Qt6 Widgets** (decided in
Module 2; do not re-open that decision). Work one bounded slice at a time. The
prototype in `linux/` must stay runnable and warning-free after every change.
The reference app in `src/` is the behavioral and visual specification and must
remain untouched.

## Read first (in this order)

1. `AGENTS.md` — repository-wide standing rules. Non-negotiable.
2. `docs/OMARCHY-MIGRATION.md` — the 8-module plan, parity gate, current stage,
   and the remaining-work table.
3. `docs/OMARCHY-FS-OPERATIONS-SLICE.md` — the most recent slice (Module 4
   slice 2: safe copy, move/rename, trash vs permanent delete, conflict
   policies, cancellation, containment) plus, in §0, the completed step-0 review
   of slice 1 (including the `existsNoFollow` broken-symlink fix).
4. `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — Module 4 slice 1 (paths, metadata,
   enumeration, error model). Its decisions D-1..D-6 and slice 2's decisions
   D-1..D-6 are load-bearing for every later filesystem slice.
5. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4),
   desktop-integration fallbacks (§5).
6. `docs/OMARCHY-BASELINE-INVENTORY.md` — the Module 1 reference inventory:
   screens, 174 actions, 12 settings pages, 16 dialogs, the Windows-specific
   surface (§8), and the Windows assumptions that must not carry over (§9).
7. `docs/OMARCHY-SORT-PARITY-SLICE.md` — Module 3 sort parity: decisions,
   B1–B10 results, verification matrix.
8. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
   environment" — the toolchain recipe. Reuse it verbatim.
9. `linux/README.md` — prototype scope, safety boundary, current status.

Trust the branch note in your session message for the branch name and status;
do all work on that branch only (commit to it, push only it).

## Current status (as of 2026-12-08)

- **Done:** Module 1 (baseline inventory), Module 2 (architecture decision).
- **Nearly done:** Module 3 core behavior — name ordering, Size/Date modified
  ordering, and reference item classification, all tested. Two documented gaps
  are deliberately deferred: the Type column (needs the archives/
  classification work) and the `SortOptions` user toggles (need settings). Do
  not reopen them.
- **In progress:** Module 4 — **slices 1 and 2 done**: `linux/src/fs/`
  (`files-fs-foundation`) provides Linux path semantics, entry metadata,
  directory enumeration with structured errors, and safe file operations
  (copy, move/rename with `RENAME_NOREPLACE` and cross-mount `EXDEV` fallback,
  separate freedesktop Trash vs permanent delete, explicit conflict policies,
  cancellation + partial-cleanup state reporting, and symlink-aware containment
  guards). It is tested headlessly (`fs-foundation` and `fs-operations`) and
  **not wired into the shell**.
- **Started:** Module 7 — shell slice only (`linux/src/main.cpp`: tabs, omnibar,
  pinned sidebar, Details view with sorting, multi-select, F2 rename, trash,
  basic keyboard nav). It still uses `QFileSystemModel` and none of `src/fs/`.
- **Not started:** Modules 5, 6, 8; Module 4 slice 3 + shell wiring.
- **Deferred by user instruction:** all desktop/Wayland/Omarchy verification
  until after the full migration. Every UI claim stays unverified until then;
  say so explicitly. Never present a partial migration as feature-complete.

## Standing rules that matter most (full text in AGENTS.md)

- Preserve the reference UI/UX and feature set; do not redesign, simplify,
  remove, or silently alter features. `src/` stays intact.
- Never hand the cyclic `NameComparison` to `std::sort`, `lessThan`, or any Qt
  sorting API — only inside the batch ordering core. Size/Date rank through that
  same core with raw byte/timestamp keys (never display strings); Type mirrors
  `QFileSystemModel::sort()`.
- View-facing indexes stay on the proxy; model calls use source indexes.
- **Filesystem rules are load-bearing** (Module 4 slices 1–2): `/`-only
  separators, case-sensitive byte-exact path comparison, no drive
  roots/ADS/`.lnk` assumptions, directories report size 0, a symlink keeps its
  own `lstat` size and is classified by its target, broken symlinks are
  **listed** (not hidden), hidden entries are reported and never filtered by the
  layer, an unreadable directory is a typed error and never an empty list, and a
  per-entry failure never aborts a listing or batch operation. Ask "will this
  work for this process" with `access(2)`; report the entry's own permissions
  from `lstat` mode bits. Never reintroduce `QFileInfo::isReadable()` as
  permission reporting, and never use `QFileInfo::exists(path)` for no-follow
  existence (use `files::fs::existsNoFollow`, which calls `lstat(2)`). On
  writes: never silently overwrite (`ConflictPolicy::Fail` default), never
  dereference symlinks during copy or recursive delete, pre-flight freedesktop
  Trash before `QFile::moveToTrash` (Qt 6.5's empty-`QDir` bug moves files into
  `cwd` when no trash dir can be created), and never fall back from failed trash
  to permanent deletion (`trashItems` and `deleteItemsPermanently` stay
  separate).
- Tests only against in-memory models or disposable `QTemporaryDir` fixtures;
  never a real home directory. Register Qt tests with CTest in
  `linux/CMakeLists.txt` and keep them headless (`QCoreApplication`;
  `QT_QPA_PLATFORM=offscreen` for widget tests).
- Warning-free builds with `-Wall -Wextra -Wpedantic`. A clean compile alone is
  not completion: user-facing modules need tests and parity evidence.
- No settings UI. Keep `linux/src/main.cpp` a working shell slice.
- Report unverified items honestly. `/tmp` does not persist between sessions:
  rebuild the toolchain and re-run every check; never cite an earlier session's
  numbers for new code.

## Environment (must be rebuilt every session)

The sandbox has no Qt6/CMake in its base image and `/tmp` is wiped between
sessions. Full recipe (commands, flags, and the traps that cost time) is in
`docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment".
Summary:

1. `python3 -m venv /tmp/toolsvenv && /tmp/toolsvenv/bin/pip install cmake ninja`.
2. Download the pinned `qtbase` 6.5.3 tarball from `codeload.github.com`, build
   **static, `-no-icu`**, install to `/tmp/qtwidgets-install` (~15–20 min).
3. Build and test:

```bash
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure
```

Expected baseline: **6/7 green**. `name-comparison` aborts under `-no-icu`
(`Case insensitive sorting unsupported in the posix collation implementation`).
That is a documented environment limitation, not a regression. The other six
(`deterministic-order`, `fs-foundation`, `fs-operations`, `name-order-proxy`,
`sort-parity`, `sort-parity-view`) must pass.

Then run the ICU-enabled re-check — it is checked in, so do not rebuild the
procedure by hand:

```bash
/tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
cd - && python3 linux/tools/icu-recheck.py      # expects 7/7 green
```

It parses `linux/CMakeLists.txt`, builds every CTest target against the
wheel's ICU-enabled Qt 6.5.3 runtime, and runs them offscreen; new test targets
are picked up automatically. Last session: 7/7 green.

## Step 0 — review gate (do this before any new work)

1. Rebuild the environment and run both verifications above. Confirm zero
   warnings and the expected results (6/7 CTest + 7/7 `icu-recheck.py`).
2. Check the last slice's evidence against the code, not just its prose: that
   `linux/src/main.cpp` is unchanged since the shell slice, that `src/` is
   untouched, that `fs-operations` is CTest-registered and headless, and that
   every "not verified" item in `docs/OMARCHY-FS-OPERATIONS-SLICE.md` §7 is
   still honest.
3. If you find real defects, fix them and record the fix in your slice doc's
   step-0 section before starting new work. Do not silently paper over them.

## Your bounded task — Module 4, slice 3: filesystem watching and mounts/volumes

Complete the headless `files-fs-foundation` layer before wiring `src/fs/` into
the prototype shell. Still no presentation wiring, still fixture-only /
synthetic-fixture tests.

Read first: `docs/OMARCHY-FS-FOUNDATION-SLICE.md`,
`docs/OMARCHY-FS-OPERATIONS-SLICE.md`, `docs/OMARCHY-BASELINE-INVENTORY.md`
(§4.1 sidebar drives, §8–§9 Windows watcher/drive assumptions), and reference
sources in `src/`:
- `src/Files.App/ViewModels/Layouts/BaseLayoutViewModel.cs` and
  `src/Files.App/Utils/Storage/Filesystem/FilesystemWatcher*.cs` (or storage
  watcher classes under `src/Files.Storage` / `src/Files.App/Services/Storage`)
  for how directory changes, renames, overflows, and deleted watched folders are
  surfaced.
- `src/Files.App/Data/Items/DriveItem.cs` and
  `src/Files.App/Services/Storage/Drives/` (`DrivesViewModel`,
  `StorageDevicesService`) for how drives/mounts, capacity/free bytes,
  filesystem type, read-only state, and removable vs fixed classification work.

### In scope

- New `linux/src/fs/directory_watcher.{h,cpp}` in `files-fs-foundation` (Qt Core
  + Linux `inotify(7)`, `QSocketNotifier` + coalescing `QTimer`, headless
  `QCoreApplication` event-loop testable):
  - Watch one or more directories without recursion explosions; emit structured
    batched notifications (created, modified, deleted, renamed/moved in/out,
    attribute changed, watched-directory moved/deleted, queue overflow ->
    full-rescan signal).
  - Coalesce rapid bursts within a configurable window so bulk operations (e.g.
    creating 1,000 files) emit bounded batches rather than 1,000 UI refreshes.
  - Handle Linux `IN_MOVED_FROM` / `IN_MOVED_TO` cookie pairing (including
    unmatched move-in / move-out across unwatched directories) and clean watch
    teardown / re-arming when the watched directory itself is deleted or
    replaced (`IN_DELETE_SELF`, `IN_MOVE_SELF`).
  - Structured error reporting (`EMFILE`/`ENOSPC` `max_user_watches` exhaustion,
    `ENOENT`, `EACCES`) reusing `EntryError` / `DirectoryErrorKind` semantics.
- New `linux/src/fs/mount_discovery.{h,cpp}` in `files-fs-foundation` (Qt Core):
  - Parse Linux mount tables (`/proc/self/mountinfo` format, accepting an
    injectable text/file path for deterministic fixture tests alongside live
    `/proc/self/mountinfo` + `statvfs(3)` / `QStorageInfo` queries).
  - Classify real user-relevant volumes vs Linux pseudo/system filesystems
    (`proc`, `sysfs`, `devtmpfs`, `devpts`, `cgroup2`, `pstore`, `bpf`,
    `tracefs`, `securityfs`, `nsfs`, `overlay` container plumbing, snap
    `squashfs` loops) without hiding legitimate `tmpfs` ramdisks or removable /
    `/run/media/$USER` / `/mnt` mounts when appropriate; document exact filter
    rules and unescape octal sequences (`\040` space, `\011` tab, `\134`
    backslash) in `mountinfo`.
  - Report mount point, device/source, filesystem type, read-only flag,
    removable/network/pseudo hints, and total/available bytes (`statvfs`) with
    structured error handling when a mount point is unreachable (`EACCES`,
    stale mount).

### Out of scope (do not start)

- Any UI, any wiring into `linux/src/main.cpp`, sidebar `Drives` UI, udisks2 /
  GIO D-Bus mount/eject portals (those belong to Module 6).
- Settings, thumbnails, MIME, previews, archives.
- Any `src/` change. Never modify or unmount real system mounts; test watching
  only on `QTemporaryDir` fixtures and test mount-table edge cases via synthetic
  `mountinfo` fixtures plus read-only inspection of the sandbox's `/proc/self/mountinfo`.

### Acceptance criteria (fill results into the new slice doc)

- **B1.** Directory watcher detects file/dir/symlink creation, modification,
  deletion, metadata (`chmod`) change, intra-directory rename (`IN_MOVED_FROM` +
  `IN_MOVED_TO` paired), and move-in / move-out across an unwatched directory.
- **B2.** Burst coalescing verified on a multi-hundred-file fixture burst, plus
  clean handling of watched-directory deletion/replacement (`IN_DELETE_SELF` /
  `IN_MOVE_SELF`), unreadable/missing watch target errors, and simulated
  `IN_Q_OVERFLOW` rescan signaling.
- **B3.** Mount parser + classifier tested against synthetic `/proc/self/mountinfo`
  fixtures covering octal-escaped paths (spaces, backslashes), bind mounts,
  read-only mounts, pseudo-filesystems, removable media paths
  (`/run/media/...`), network filesystems (`nfs4`, `cifs`, `fuse.sshfs`), and
  malformed lines, plus a read-only smoke check on live `/proc/self/mountinfo`.
- **B4.** CTest-registered, headless (`QCoreApplication`), fixture-only;
  warning-free build (`-Wall -Wextra -Wpedantic`); full ctest green apart from
  the documented `-no-icu` abort; `linux/tools/icu-recheck.py` green.
- **B5.** Prototype builds and existing tests pass unchanged; Windows reference
  watcher and `DriveItem`/`StorageDevicesService` behavior documented alongside
  every Linux difference and every unverified item (udisks2/GVfs hotplug, FUSE
  edge cases, real Omarchy btrfs subvolumes).

### Deliverables

- New `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`, mirroring
  `docs/OMARCHY-FS-OPERATIONS-SLICE.md`: step-0 review, reference mapping,
  decisions, B1–B5 results, verification matrix, not-verified list, next task
  (Module 4 slice 4: wiring `files-fs-foundation` into `linux/src/main.cpp`).
- Update `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, `AGENTS.md` if rules
  change, and this file's status/next-task sections.
- Commit on your current branch; push only that branch; open a PR.

Do not start Module 5, 6, or a presentation slice inside this task. Work small,
report exactly what you ran and what passed, and state every unverified item
plainly.
