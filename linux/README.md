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
sudo pacman -S --needed base-devel cmake qt6-base qt6-wayland libarchive zlib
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

Grid/Cards/Column views, dual-pane, back/forward history, path breadcrumbs/suggestions, search, command palette, the full 174-action system, status selection counts, settings/import UI, archive import/export, tag UI, git, previews, properties, cloud/WSL/network, Fluent theme reproduction, localization, accessibility audit, packaging, and non-Omarchy targets. Module 5 now has headless preference adapters, but none are wired to the shell or presented in UI.

## Settings persistence and adapters (Module 5, slices 2–3)

`src/settings/` (`files-settings-core`, Qt Core plus POSIX file/xattr APIs)
contains the headless persistence core and preference adapters from
`docs/OMARCHY-SETTINGS-INVENTORY.md` §5–§6. It is **not wired to the prototype
shell** and adds no Settings UI:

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
- `tests/settings_store_test.cpp` (`settings-store`) — 14 fixture-only groups
  on `QTemporaryDir` roots and a synthetic environment, including no-follow
  Config/Data paths, symlink rejection, FIFO/non-regular-file rejection, and
  atomic-write/recovery failures; see `docs/OMARCHY-SETTINGS-STORE-SLICE.md` §3
  and the audit addendum in `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md`.

## Preference adapters (Module 5, slice 3)

`preference_types.h`, `raw_json_values.{h,cpp}`, and
`preference_adapters.{h,cpp}` add:

- `LayoutPreferencesStore` under Config (`layout_preferences.json`), with
  global defaults, path lookup plus revalidated `(st_dev, st_ino)` rename
  fallback, raw unknown-field preservation, and explicit migration from legacy
  column objects to `Columns` / `ColumnOrder` arrays.
- `FileTagDefinitionsStore` under Config (`filetags.json`) with the four stable
  reference UIDs and a `FileTagAssociationStore` under Data (`file_tags.json`)
  that uses descriptor-based `user.files.tags` xattrs without following a
  symlink. Unsupported/denied xattrs use the versioned XDG Data fallback;
  fallback identity is validated before reattaching associations after rename
  or same-path replacement.
- `FavoritesStore` under Data (`pinned_folders.json`), preserving order,
  deduplicating normalized absolute paths, retaining unmounted paths, and
  keeping opaque entries through edits.
- `ActionSettingsAdapter` for `ActionsV2`, toolbar contexts/default metadata,
  and `ContextMenuSettingsAdapter` for reference-defined visibility keys.
  Missing/null/empty actions mean built-in defaults; an explicit empty
  `KeyBinding` means unbound; an explicit empty toolbar array remains a custom
  empty override.
- `SortOptionsSnapshot` and `HiddenItemPolicy`, plus the `FsEntryModel` roles
  and `NameOrderProxyModel` input boundary. Name/Size/Date modified sorting,
  folder/file priority toggles, and separate dotfile/explicit-hidden filtering
  are supported; Group-by rendering and Type ordering remain out of scope.
- `tests/settings_adapters_test.cpp` (`settings-adapters`) — seven headless
  groups using `QTemporaryDir`, an in-memory source model, deterministic xattr
  hooks, and one real descriptor-based xattr round-trip-or-fallback probe.
  No real `$HOME`, XDG directory, mount, or Trash is used.

Archive import/export, Windows path translation, one-click migration, and
transaction journaling are implemented in Module 5 slice 4. Settings pages
remain Module 7 work.

## Module 6, slice 1 — MIME/open-with capability detection

`src/integrations/` (`files-desktop-integrations`, Qt Core + POSIX only, no
new dependencies) contains a headless detection boundary for the freedesktop
open-with machinery:

- `mime_open_with.{h,cpp}` — `probeDesktopTools()` searches caller-injected
  absolute directories for `xdg-mime` and `gio` (regular file, execute bit,
  `access(X_OK)`; first root wins; nothing is invoked or installed).
  `resolveDefaultHandler()` reads only caller-injected synthetic
  `mimeapps.list` files (precedence order) and desktop-entry roots to resolve
  a default handler: RFC 2045-validated, lowercased MIME types; strict
  desktop-id grammar (`[A-Za-z0-9._-]` components, no `.`/`..`, `.desktop`
  suffix) plus `realpath()` containment for symlinked entries;
  `[Default Applications]` with `[Added Associations]` fallback filtered by
  per-type `[Removed Associations]`; `Hidden=true` treated as uninstalled;
  first-wins duplicates; malformed lines skipped with diagnostics; explicit
  empty default lists fall through. Structured results distinguish
  `InvalidMimeType`, `NoAssociationFiles`, `UnknownMimeType`,
  `MissingHandler`, and `Resolved`; `Resolved` carries the validated
  desktop-entry record (id, path, Name, raw `Exec`/`TryExec`/`Icon` — field
  codes are never expanded and nothing is ever executed or installed).
- `tests/mime_open_with_test.cpp` (`desktop-mime`) — six headless groups on
  disposable `QTemporaryDir` fixtures: MIME/desktop-id validation, tool
  probing, desktop-entry parsing (including symlink-escape rejection),
  association resolution (precedence, duplicates, fallbacks, removals,
  malformed lines, unknown/missing/no-configuration kinds), and the
  structured-result contract. No real `$HOME`/XDG/PATH/host configuration is
  consulted; nothing is launched.

Launching handlers, app-picker UI, portals, MIME service installation, and any
wiring into the prototype shell remain unimplemented and unverified; see
`docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`.

## Module 6, slice 2 — Trash spec capability detection

`src/integrations/trash_capability.{h,cpp}` (same `files-desktop-integrations`
library, Qt Core + POSIX only, no new dependencies) is a **read-only**
detection boundary for the freedesktop Trash specification. It reports whether
a usable Trash exists for caller-injected roots; it never creates, moves,
deletes, purges, or restores anything, never calls `trashItems()`, and never
consults the real `$HOME`/`XDG_DATA_HOME`.

- `checkTrashDirectory(trashDir, uid)` validates one Trash directory in spec
  layout order (`Trash/`, then `files/`, then `info/`) with `lstat()`-based
  checks: symlinks are refused and never followed (`TrashAvailability::Symlink`),
  non-directories report `NotDirectory`, a different owner reports
  `OwnershipMismatch`, `access(W_OK|X_OK)` failure reports `Unwritable`, and
  `statvfs()` upgrades those to `ReadOnlyFilesystem` (`ST_RDONLY`) or
  `VolumeFull` (zero available bytes) when applicable. Each report carries
  the per-path checks, device id, capacity, and diagnostics.
- `detectTrashCapabilities(inputs)` applies the spec's ordering to an injected
  data root and mount list: the home `Trash` first, then per-mount candidates.
  A mount's `$topdir/.Trash` is used only when it is a directory (not a
  symlink), has the sticky bit, and is owned by the target uid — otherwise the
  candidate resolves to `$topdir/.Trash-$uid`, and the ignored-`.Trash` reason
  is recorded. Nothing is created; missing layouts simply report `Missing`.
- `TrashCapabilityReport::selectTrashForDevice(deviceId, hasDeviceId)` picks
  the home Trash (`-1`), a per-mount fallback index (`>= 0`) for cross-device
  items, or none (`-2`). It reports candidacy only — no move is performed.
  Without a uid every result fails closed as `InvalidInput`.
- `.trashinfo` contract: `parseTrashInfoContent()` validates `[Trash Info]`,
  percent-decoded absolute `Path=` (round-tripped by
  `encodeTrashInfoPath()`/`decodeTrashInfoPath()`; rejects root, relative,
  bad escapes, NUL, invalid UTF-8), and a real calendar
  `DeletionDate=YYYY-MM-DDTHH:MM:SS`; duplicate keys are first-wins with
  diagnostics and unknown keys are ignored. `readTrashInfoFile()` opens with
  `O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW`, re-checks `fstat()` for a regular
  file (directories, FIFOs, and symlinks report `NotRegular`, so a FIFO cannot
  block the caller), and enforces a 64 KiB / 64-line cap.
- `tests/trash_capability_test.cpp` (`desktop-trash`) — seven headless groups
  on disposable `QTemporaryDir` fixtures: home layout checks (usable, missing,
  file-in-place, symlinked root/subdirectory, unwritable, wrong-uid via injected
  uid rather than `chown`, invalid input), per-mount candidates (`.Trash-<uid>`,
  sticky+owned `.Trash/<uid>`, non-sticky, foreign-owned, file/symlink `.Trash`,
  bad mount points), `.trashinfo` parsing and file reading (round-trip,
  CRLF/BOM, leap-year and calendar validation, structural violations, percent
  escapes, oversized, symlink, FIFO), input validation and diagnostics,
  cross-device selection (real `/dev/shm` vs `/tmp` device check), and the
  no-write guarantee (every fixture directory is empty afterwards). `.trashinfo`
  fixtures are written by the test and only read by the module.

`trashItems()` in `src/fs/file_operations.cpp` keeps its own freedesktop
pre-validation (Module 4, slice 2) unchanged; this slice describes and mirrors
that spec order for reporting only. Trash browsing, emptying/restoring UI,
per-mount Trash creation, portals, and any shell wiring remain unimplemented
and unverified; see `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md`.

## Settings archive and import recovery (Module 5, slice 4)

`src/settings/settings_archive.{h,cpp}` implements a bounded ZIP boundary using
libarchive (public C API) and zlib for ZIP DEFLATE. Configure requires
`LibArchive` and `ZLIB`; install the current distro-maintained packages rather
than vendoring either dependency. New ZIPs carry a versioned manifest with
payload byte lengths and SHA-256 values. Legacy imports are limited to the four
known Windows ZIP members. ZIP paths are identifiers only and are never used as
extraction destinations.

The headless `settings-archive` target exercises legacy JSON mappings, unknown
value/path retention, safety rejection, export exclusions/opt-in members, and
multi-store journal interruption/recovery against disposable `QTemporaryDir`
roots. All native Config/Data JSON changes flow through `SettingsStore`.
Recovery is exposed as `recoverSettingsArchiveTransactions()` and must run
before consumers load affected stores; the prototype shell does not yet wire
that call. Theme assets are validated/exportable only when selected, but are
not installed by the JSON importer. See
`docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` for the format, transaction/recovery
contract, threat model, dependency evaluation, and verification limitations.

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
    sorting runs through `NameOrderProxyModel`.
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

- Build: **the prototype and all 15 test executables compile with no warnings**
  (`-Wall -Wextra -Wpedantic`) against Qt 6.5.3 built from the pinned `qtbase`
  tag inside the sandbox. Settings-store (14 groups), settings-adapters (7
  groups), settings-archive (12 groups), desktop-mime (6 groups), and
  desktop-trash (7 groups) passed ASan + UBSan + LSan; see
  `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` and
  `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md` for commands and exact results.
- Tests: **14/15** CTest targets pass with the static `-no-icu` build. The sole
  failure is `name-comparison`, because POSIX collation in this Qt build does
  not support case-insensitive comparison (`A`/`a`). All **15/15** pass when
  re-linked against the ICU-enabled Qt 6.5.3 runtime
  (`PySide6-Essentials==6.5.3` wheel; recipe in
  `docs/OMARCHY-NAME-SORT-SLICE.md`). The filesystem foundation's ownership
  test reports its expected sandbox `chown` skip and exits successfully.
- Runtime: the Details view, `FsEntryModel`, `NameOrderProxyModel`, live
  `DirectoryWatcher` batches, `IN_Q_OVERFLOW` reconciliation, dotfile/broken-link
  dimming, read-only `Drives` formatting, sandboxed rename/trash, and the
  settings adapter's separate dotfile/explicit-hidden policy were exercised
  headlessly on disposable fixtures. No persisted settings are yet loaded by
  the prototype shell.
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
  directory grouping (directories first in both directions by default); when a
  `SortOptionsSnapshot` is supplied, the folder/file priority inputs replace
  those defaults. The prototype shell does not yet supply persisted options.
- Type (and unknown columns) mirror source enumeration order (`FsEntryModel::sort()`
  is a no-op), because the reference's `ItemType` is a localized
  extension-derived label — a documented gap;
- inserts, removals, renames, layout changes, and model resets invalidate the
  ranks, and `dataChanged` re-ranks when it touches column 0 or the active key
  column.

See `docs/OMARCHY-NAME-SORT-SLICE.md` for the name slice's acceptance checklist
and `docs/OMARCHY-SORT-PARITY-SLICE.md` for the sort-parity slice's recorded
decisions, B1–B10 results, verification matrix, and what remains unverified.

**Remaining gaps:** Group-by section rendering and Type-column ordering
(locale-dependent labels, not the reference's `ItemType` semantics) remain
unimplemented. `SortOptionsSnapshot` now carries sort/group/visibility values;
`NameOrderProxyModel` consumes supported sort keys, direction, folder/file
priority flags, and hidden-item switches as inputs. `linux/src/main.cpp` does
not yet load settings or call this adapter boundary, and no Settings UI exists.
Windows-only classifications (`.lnk`/`.url`, archive containers,
reparse-point shortcuts) remain Module 6 work. See B7 and the Module 5 slice 3
addendum in `docs/OMARCHY-SORT-PARITY-SLICE.md`.

To run the focused tests:

```bash
cmake -S linux -B linux/build -DCMAKE_BUILD_TYPE=Release
cmake --build linux/build -j
ctest --test-dir linux/build --output-on-failure
```

`deterministic-order`, `name-order-proxy`, `sort-parity`, `fs-foundation`,
`fs-operations`, `fs-watcher`, `fs-mounts`, `settings-store`,
`settings-adapters`, `desktop-mime`, and `desktop-trash` need no display: they use
`QCoreApplication`, in-memory models, synthetic environments/hooks, and
disposable `QTemporaryDir` fixtures. `sort-parity-view` and `fs-wiring` use
`QApplication` offscreen (`QT_QPA_PLATFORM=offscreen`). No test or manual run
may point at a real home directory or real user Trash.

For the ICU-enabled re-check (a `-no-icu` Qt cannot do case-insensitive
collation), use the checked-in helper rather than rebuilding the procedure by
hand — it reads the test targets from `CMakeLists.txt`:

```bash
python3 linux/tools/icu-recheck.py      # expects every test binary green
```

Its header lists the one-time download/extract steps for the
`PySide6-Essentials==6.5.3` wheel.
