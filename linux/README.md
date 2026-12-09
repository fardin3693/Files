# Files — Omarchy Linux architecture prototype

> Stack: **C++ + Qt6** (user decision recorded in `docs/OMARCHY-ARCHITECTURE-DECISION.md`).
> Scope: tabs + omnibar + pinned & read-only Drives sidebar + Details view + status bar.
> This is a **narrow architecture prototype**, not the full migration. The Windows app in `src/` remains the behavior/visual reference.

## What this prototype covers

- `QTabWidget` tabs (Ctrl+T new, Ctrl+W close, Ctrl+1..9 switch, movable, closable)
- Omnibar path field (Ctrl+L, Enter navigates within the fixture)
- Pinned sidebar entries for the fixture root and two fixture directories, plus a read-only **Drives** section populated from `files::fs::discoverMounts()` (pseudo filesystems excluded; capacity shown only when `MountInfo::hasCapacity()`)
- `FsEntryModel` (`listDirectory()` + `DirectoryWatcher`) + `NameOrderProxyModel` + `QTableView` Details columns (name, size, type, modified), sorting, multi-select, F2 rename (`files::fs::renameItem` with `ConflictPolicy::Fail`)
- Live directory updates via `DirectoryWatcher`: create, modify, attrib, rename, move-in/out, and delete update rows in place without manual refresh; `rescanRequired` / `IN_Q_OVERFLOW` reconciles via `listDirectory()`; navigating away and back re-targets the watch cleanly
- Broken symlinks and dotfiles are listed and visually dimmed (`Qt::ForegroundRole` at 50% alpha, matching `DimItemOpacity`) rather than hidden
- Sorting (Name, Size, Date modified) uses the reference-derived batch ordering (`NameOrderProxyModel`): byte/timestamp keys from `EntryMetadata` (`sizeBytes`, `lastModified`), natural name tie-break, directories first in both directions; Type mirrors source enumeration order (`FsEntryModel::sort()` is a no-op; documented gap)
- Delete key asks for confirmation and uses `files::fs::trashItems()` into an isolated disposable `XDG_DATA_HOME` Trash directory; if trash is unavailable it reports the failure and **never falls back to permanent deletion**
- Status bar with the active folder path; system Qt style/palette (not yet parity themed)
- Keyboard navigation via Qt's table/list focus and arrow behavior; Alt+Up moves to parent within the fixture
- Accessible names on the primary controls as a starting point (AT-SPI still requires Omarchy testing)

## Safety boundary

- On launch, the app generates 1,000 small sample files, two folders, one dotfile, and one broken symlink inside a unique `QTemporaryDir` under the system temporary directory, plus a sibling disposable `QTemporaryDir` for `XDG_DATA_HOME` Trash. It does not enumerate the home directory or read/copy personal files.
- Navigation is sandboxed to that temporary fixture; rename (`renameItem`) and trash (`trashItems`) operations are also restricted to it (`OperationOptions::sandboxRoot`, including canonical-path and symlink-escape checks).
- Both temporary directories (fixture and sandboxed Trash) are removed on normal app exit, so testing Delete does not touch your personal `~/.local/share/Trash`. No personal files are involved.
- Do not add an untrusted or personal directory as a fixture. This prototype intentionally cannot browse outside its generated test tree.

## Build and run on Omarchy (Arch)

```bash
sudo pacman -S --needed base-devel cmake qt6-base qt6-wayland
cmake -S linux -B linux/build -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build -j
QT_QPA_PLATFORM=wayland ./linux/build/files-linux-prototype
```

The build requires Qt **6.3+** (`QFile::moveToTrash`). `QT_QPA_PLATFORM=wayland` makes the native Wayland test explicit; if Qt Wayland or the session integration is missing, the launch should fail visibly rather than silently proving XWayland behavior.

Record the exact environment/results after the full migration, as requested:

```bash
cat /etc/os-release
uname -a
echo "XDG_SESSION_TYPE=$XDG_SESSION_TYPE WAYLAND_DISPLAY=$WAYLAND_DISPLAY QT_QPA_PLATFORM=$QT_QPA_PLATFORM"
pacman -Q qt6-base qt6-wayland cmake
```

## Prototype acceptance (decision doc §7)

- [ ] Builds on Arch/Omarchy and launches on Hyprland/Wayland
- [ ] Generated 1,000-item fixture scrolls without jank
- [ ] Name, size, and modified-date sorting work (ordering logic for all three columns is exercised headlessly by the `sort-parity`, `sort-parity-view`, and `fs-wiring` tests; the interactive column-switch check on Omarchy is still open)
- [ ] Keyboard-only paths work (Tab, arrows, Ctrl+L/T/W, Ctrl+1..9, Alt+Up, F2, Delete)
- [ ] AT-SPI labels can be inspected on Omarchy
- [ ] Reference screenshots and interaction notes are recorded against the Windows baseline (`docs/OMARCHY-BASELINE-INVENTORY.md` §10)
- [ ] Confirm sandbox restrictions and trash failure behavior

**Not tested in this sandbox.** Per user instruction, Omarchy testing is deferred until after the full migration; the acceptance items above remain open.

## Out of scope (later modules)

Grid/Cards/Column views, dual-pane, back/forward history, path breadcrumbs/suggestions, search, command palette, full 174-action system, status selection counts, archives, tags, git, previews, properties, settings migration, cloud/WSL/network, Fluent theme reproduction, localization, accessibility audit, packaging, and non-Omarchy targets.

## Settings store core (Module 5, slice 2)

`src/settings/` (`files-settings-core`, Qt Core only) is the headless
persistence core from `docs/OMARCHY-SETTINGS-INVENTORY.md` §5; it is **not yet
wired to the shell or to any preference** (that is Module 5 slice 3 / Module 7):

- `settings_roots.{h,cpp}` — `SettingsRoots` (config/data/cache) with
  `explicitRoots()` for tests/prototype and `rootsFromEnvironment()` for
  production XDG resolution from a `QProcessEnvironment` value (set-but-relative
  `XDG_*_HOME` or unusable `$HOME` fails closed; nothing falls through to a real
  home directory in tests).
- `flat_json.{h,cpp}` — validating RFC 8259 scanner that keeps each top-level
  member as decoded key + exact raw bytes, so unknown keys, number lexemes
  (`1.0`, `1e3`, `quint64`), and nested values round-trip untouched.
- `settings_store.{h,cpp}` — `SettingsStore`: `load()`, typed `get*(key,
  default)` with `ReadStatus::{Default,Stored,TypeMismatch}`, `set*/remove`
  pending ops, `flush()` (bounded `QLockFile` → re-read → merge → `O_EXCL|
  O_NOFOLLOW` temp → `fsync` → `rename` → directory `fsync`),
  `migrateToCurrent()` (explicit v0→v1 with a `pre-v1` backup), `update()`
  (read-modify-write under the lock), corrupt-file backups under
  `<config>/files/backups/`, read-only behavior for newer schemas / failed
  backups / unreadable files, and an injectable `FailureHook` for tests.
- `tests/settings_store_test.cpp` (`settings-store`) — 13 fixture-only groups
  on `QTemporaryDir` roots and a synthetic environment; see
  `docs/OMARCHY-SETTINGS-STORE-SLICE.md` §3.

## Filesystem foundation & shell wiring (Module 4, slices 1–4)

`src/fs/` (`files-fs-foundation`, Qt Core only) and `src/core/fs_entry_model.{h,cpp}`
(`files-shell-model`) now power `linux/src/main.cpp`, replacing `QFileSystemModel`:

- `path_semantics.{h,cpp}` — Linux join/parent/basename/normalization,
  component-boundary containment, and `file:` URL conversion. No drive roots, no
  `\` separators, no case folding, no alternate data streams. The header records
  each Windows rule from `src/Files.App/Helpers/PathNormalization.cs` that does
  not apply and why.
- `entry_metadata.{h,cpp}` — one entry from `lstat()`/`stat()`: raw name and
  absolute path, file/directory/symlink type (symlink classified by target, so a
  symlink to a directory groups with directories — consistent with
  `src/core/item_classification.h`), raw byte size (directories 0, like the
  reference's folder `FileSizeBytes`; a symlink keeps its own `lstat` size),
  mtime/atime/birth time, the nine permission bits, the dotfile hidden flag, and
  a per-entry error state. Broken symlinks are **listed** with a `Broken` state,
  unlike `QFileSystemModel`, which hides them. `existsNoFollow()` uses raw
  `lstat(2)` (not `QFileInfo::exists(path)`, which follows symlinks in Qt 6).
- `directory_enumeration.{h,cpp}` — non-recursive `listDirectory()` returning
  entries plus a structured `DirectoryError`. An unreadable or absent directory
  is an error result, never an empty list; a failing entry never aborts the
  listing. Hidden entries are reported, never filtered (filtering is
  presentation, and the reference's `ShowDotFiles` defaults to true anyway).
- `file_operations.{h,cpp}` — safe copy, move/rename, trash, and permanent
  delete:
  - Explicit `ConflictPolicy` (`Fail`, `Skip`, `Overwrite`, `Rename` via
    `"stem (2).ext"`); `Fail` is default so silent overwrites cannot occur, and
    `Overwrite` stages regular-file replacements in a sibling temp file before
    atomic `rename(2)`.
  - Move/rename uses `renameat2(..., RENAME_NOREPLACE)` / `rename(2)` on the
    same mount (`MoveMethod::AtomicRename`) and a copy-then-delete fallback on
    `EXDEV` (`MoveMethod::CopyAndDelete`) that never removes the source unless
    the entire destination copy succeeded.
  - Separate `trashItems()` and `deleteItemsPermanently()` entry points;
    `trashItems()` pre-validates freedesktop Trash (avoiding Qt 6.5's empty-`QDir`
    `cwd` fallback bug) and **never** falls back to permanent deletion.
  - Cooperative cancellation + partial-cleanup state reporting (`completedPaths`,
    `createdDirectories`, `partialPath`, `PartialCleanupState`), plus
    symlink-aware containment checks against `sandboxRoot`.
- `directory_watcher.{h,cpp}` — `DirectoryWatcher` (`QObject`) over one
  `inotify_init1(IN_NONBLOCK | IN_CLOEXEC)` instance, a `QSocketNotifier`, and a
  single-shot `QTimer` coalescing window:
  - Non-recursive watches, one per directory (`addWatch`/`removeWatch` by id or
    path, idempotent, safe before `start()` and between batches), kernel
    descriptor released by `stop()`; `start()` re-applies recorded watches.
  - Structured `WatchBatch`es: `Created`, `Modified`, `AttributesChanged`,
    `Deleted`, cookie-paired `Renamed` (both names), `MovedIn`, `MovedOut`,
    `WatchInvalidated` (watched directory deleted/moved/unmounted) and
    `QueueOverflow`.
  - Coalescing is a **net effect**, so a create-then-write burst still reports
    `Created` (not only `Modified`) and a create-then-delete nets to `Deleted`;
    batches are capped (`maxEventsPerBatch`) and the tail defers to the next
    flush rather than being dropped.
  - `rescanRequired` on the batch means the deltas are provably incomplete
    (kernel overflow, vanished watch) and the caller must re-enumerate with
    `listDirectory` instead of trusting them.
  - `WatchError` maps `ENOENT`/`EACCES`/`ENOTDIR`/`ENOSPC` (`max_user_watches`)/
    `EMFILE` onto a slice-1-compatible taxonomy, and
    `watchErrorKindFromEntryError()` bridges the two enums.
- `mount_discovery.{h,cpp}` — `/proc/self/mountinfo` parsing plus `statvfs(3)`:
  - Field-table parser for the variable optional-fields section before `" - "`,
    octal unescaping (`\040`, `\011`, `\012`, `\134`, generic octal), and
    malformed-line counting that never discards the rest of the table.
  - `DriveKind` (`Fixed`, `Removable`, `Network`, `RamDisk`, `CdRom`, `Virtual`,
    `Unknown`) + `MountCategory`, mapped from the reference's `DriveType`;
    explicit pseudo-filesystem and system-path tables; `/mnt` is Fixed (Arch's
    manual mount point), only `/dev/shm` is a user-facing ramdisk, and a real
    filesystem bind-mounted under a system path is `Virtual`.
  - `MountCapacity` (`totalBytes`, `freeBytes`, `availableBytes`, block size,
    inode counts, `readOnly`/`noSuid`/`noExec`/`noDev`) with per-mount
    structured errors (`NotFound`, `PermissionDenied`, `Stale`, `Io`,
    `OverUnavailable`, `NotQueried`); one failed `statvfs` never aborts the scan.
  - Volume identity is `major:minor` + the mount root, so duplicate bind mounts
    collapse while btrfs subvolumes and subtree binds stay separate rows.
- `core/fs_entry_model.{h,cpp}` (`files-shell-model`) — `QAbstractTableModel`
  over `listDirectory()` + `DirectoryWatcher` plus `formatDriveSummary()`:
  - Presents Name, Size (blank for directories, IEC bytes for files/symlinks),
    Type, and Date modified; dims hidden entries and broken/loop symlinks via
    `Qt::ForegroundRole`; owns no ordering (`sort()` is a no-op) so all migrated
    sorting runs through unmodified `NameOrderProxyModel`.
  - Applies `DirectoryWatcher` batches in place (`Created`, `Modified`,
    `AttributesChanged`, `Deleted`, `Renamed`, `MovedIn`, `MovedOut`), reconciles
    via `listDirectory()` on `rescanRequired`, re-targets its single active
    watch on navigation, and re-adds the watch after `WatchInvalidated`.
  - Gates F2 inline rename to a single armed item inside `sandboxRoot` via
    `renameItem(..., ConflictPolicy::Fail)`.

Tests: `fs-foundation`, `fs-operations`, `fs-watcher`, `fs-mounts`, and
`fs-wiring` (CTest; headless `QCoreApplication` for slices 1–3 and offscreen
`QApplication` for `fs-wiring`, every fixture a disposable `QTemporaryDir`,
synthetic mountinfo strings, and raw inotify-event injection; one documented
skip in `fs-foundation` where the sandbox forbids `chown`, and real cross-mount
`EXDEV` coverage in `fs-operations` using `/dev/shm` tmpfs vs `/tmp` ext4). The
only live system access is a read-only `/proc/self/mountinfo` read; no test
mounts, unmounts, or writes to a real volume or real user Trash.
`docs/OMARCHY-FS-FOUNDATION-SLICE.md`, `docs/OMARCHY-FS-OPERATIONS-SLICE.md`,
`docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`, and `docs/OMARCHY-FS-WIRING-SLICE.md`
record the reference mappings, decisions, verification matrices, and what
remains unverified.

## Current verification status

- Build: **the prototype and all ten test executables compile with no warnings**
  (`-Wall -Wextra -Wpedantic`) against a Qt 6.5.3 built from the pinned `qtbase`
  tag inside the sandbox, and pass AddressSanitizer + UndefinedBehaviorSanitizer +
  LeakSanitizer cleanly.
- Tests: nine of the ten CTest targets pass with that static `-no-icu` build
  (`deterministic-order`, `name-order-proxy`, `sort-parity`, `sort-parity-view`,
  `fs-foundation`, `fs-operations`, `fs-watcher`, `fs-mounts`, `fs-wiring`).
  `name-comparison` aborts there only because the sandbox Qt was configured
  without ICU, which disables case-insensitive collation ("Case insensitive
  sorting unsupported in the posix collation implementation"). All ten pass when
  re-linked against an ICU-enabled Qt 6.5.3 runtime (`PySide6-Essentials==6.5.3`
  wheel; recipe in `docs/OMARCHY-NAME-SORT-SLICE.md`).
- Runtime: the Details view, `FsEntryModel`, `NameOrderProxyModel`, live
  `DirectoryWatcher` batches, `IN_Q_OVERFLOW` reconciliation, dotfile/broken-link
  dimming, read-only `Drives` formatting, and sandboxed rename/trash were
  exercised headlessly (`QT_QPA_PLATFORM=offscreen`) on disposable temporary
  directories.
- Desktop parity: **unverified**. No display server, AT-SPI, Hyprland, or
  Wayland session exists in the sandbox, and no Omarchy/Arch packaging was run.
  Keyboard paths, trash, and visual behavior still need the deferred Omarchy
  check. No personal files were accessed.

## Module 3 sorting (name and non-name parity)

The reference-derived name comparison and the deterministic batch ordering are
in `src/core/`. `NameOrderProxyModel` sits between `FsEntryModel` and the
`QTableView`:

- every directory level is ranked in one batch by `deterministicNameOrder`, so
  the reference comparison is never given to a sorting algorithm;
- Name ranks by the natural comparison; Size and Date modified rank by raw
  `EntryMetadata` `sizeBytes` and `lastModified` timestamps (never display
  strings); column ties fall through to the same natural name ordering — one
  ordering implementation for all migrated columns;
- the proxy compares only precomputed ranks, and always asks Qt to sort the
  active column ascending, because Qt encodes descending by swapping `lessThan`
  arguments; descending reverses the rank keys and name tie-break, never the
  directory grouping (directories first in both directions, hard-coded defaults
  in `src/core/item_classification.h`);
- Type (and unknown columns) mirror source enumeration order (`FsEntryModel::sort()`
  is a no-op), because the reference's `ItemType` is a localized
  extension-derived label — a documented gap;
- inserts, removals, renames, layout changes, and model resets invalidate the
  ranks, and `dataChanged` re-ranks when it touches column 0 or the active key
  column.

See `docs/OMARCHY-NAME-SORT-SLICE.md` for the name slice's acceptance checklist
and `docs/OMARCHY-SORT-PARITY-SLICE.md` for the sort-parity slice's recorded
decisions, B1–B10 results, verification matrix, and what remains unverified.

**Remaining gaps:** Type column ordering (locale-dependent label order, not the
reference's `ItemType` semantics), the reference's `SortOptions` surface
(user-facing grouping toggles, extra sort options — no settings UI by design),
and Windows-only classifications (`.lnk`/`.url`, archive containers, reparse-point
shortcuts), which belong to the archives/integrations module. All are listed in
`docs/OMARCHY-SORT-PARITY-SLICE.md` (B7).

To run the focused tests:

```bash
cmake -S linux -B linux/build -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build -j
ctest --test-dir linux/build --output-on-failure
```

`deterministic-order`, `name-order-proxy`, `sort-parity`, `fs-foundation`,
`fs-operations`, `fs-watcher`, `fs-mounts`, and `settings-store` need no
display: they use `QCoreApplication`, in-memory models, synthetic environments,
and disposable `QTemporaryDir` fixtures. `sort-parity-view` and `fs-wiring` use `QApplication`
offscreen (`QT_QPA_PLATFORM=offscreen`). No test or manual run may point at a
real home directory or real user Trash.

For the ICU-enabled re-check (a `-no-icu` Qt cannot do case-insensitive
collation), use the checked-in helper rather than rebuilding the procedure by
hand — it reads the test targets from `CMakeLists.txt`:

```bash
python3 linux/tools/icu-recheck.py      # expects every test binary green
```

Its header lists the one-time download/extract steps for the
`PySide6-Essentials==6.5.3` wheel.
