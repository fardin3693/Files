# Files — Omarchy Linux architecture prototype

> Stack: **C++ + Qt6** (user decision recorded in `docs/OMARCHY-ARCHITECTURE-DECISION.md`).
> Scope: tabs + omnibar + pinned sidebar + Details view + status bar.
> This is a **narrow architecture prototype**, not the full migration. The Windows app in `src/` remains the behavior/visual reference.

## What this prototype covers

- `QTabWidget` tabs (Ctrl+T new, Ctrl+W close, Ctrl+1..9 switch, movable, closable)
- Omnibar path field (Ctrl+L, Enter navigates within the fixture)
- Pinned sidebar entries for the fixture root and two fixture directories
- `QFileSystemModel` + `QTableView` Details columns (name, size, type, modified), sorting, multi-select, F2 rename
- Sorting (Name, Size, Date modified) uses the reference-derived batch ordering (`NameOrderProxyModel`): byte/timestamp keys from `QFileSystemModel::fileInfo()`, natural name tie-break, directories first in both directions; Type keeps Qt's file-system-model sorting (documented gap)
- Delete key asks for confirmation and uses Qt's freedesktop trash implementation (`QFile::moveToTrash`); if trash is unavailable it reports the failure and **never falls back to permanent deletion**
- Status bar with the active folder path; system Qt style/palette (not yet parity themed)
- A filesystem foundation layer (`src/fs/`) exists and is tested, but the shell **does not use it yet** (see below)
- Keyboard navigation via Qt's table/list focus and arrow behavior; Alt+Up moves to parent within the fixture
- Accessible names on the primary controls as a starting point (AT-SPI still requires Omarchy testing)

## Safety boundary

- On launch, the app generates 1,000 small sample files plus two folders inside a unique `QTemporaryDir` under the system temporary directory. It does not enumerate the home directory or read/copy personal files.
- Navigation is sandboxed to that temporary fixture; rename and trash operations are also restricted to it (including canonical-path checks against symlinks).
- The temporary fixture is removed on normal app exit. If you explicitly test Delete, Qt may move a sample fixture item to your **system Trash**; it will remain there until you empty Trash. No personal files are involved.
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
- [ ] Name, size, and modified-date sorting work (ordering logic for all three columns is exercised headlessly by the `sort-parity`/`sort-parity-view` tests; the interactive column-switch check on Omarchy is still open)
- [ ] Keyboard-only paths work (Tab, arrows, Ctrl+L/T/W, Ctrl+1..9, Alt+Up, F2, Delete)
- [ ] AT-SPI labels can be inspected on Omarchy
- [ ] Reference screenshots and interaction notes are recorded against the Windows baseline (`docs/OMARCHY-BASELINE-INVENTORY.md` §10)
- [ ] Confirm sandbox restrictions and trash failure behavior

**Not tested in this sandbox.** Per user instruction, Omarchy testing is deferred until after the full migration; the acceptance items above remain open.

## Out of scope (later modules)

Grid/Cards/Column views, dual-pane, back/forward history, path breadcrumbs/suggestions, search, command palette, full 174-action system, status selection counts, archives, tags, git, previews, properties, settings migration, cloud/WSL/network, Fluent theme reproduction, localization, accessibility audit, packaging, and non-Omarchy targets.

## Filesystem foundation (Module 4, slices 1–2)

`src/fs/` is a Qt Core–only static library (`files-fs-foundation`) that the shell
does **not** use yet:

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

Tests: `fs-foundation` and `fs-operations` (CTest, headless `QCoreApplication`,
every fixture a disposable `QTemporaryDir`; one documented skip in
`fs-foundation` where the sandbox forbids `chown`, and real cross-mount `EXDEV`
coverage in `fs-operations` using `/dev/shm` tmpfs vs `/tmp` ext4).
`docs/OMARCHY-FS-FOUNDATION-SLICE.md` and `docs/OMARCHY-FS-OPERATIONS-SLICE.md`
record the reference mappings, decisions, B1–B7 results, verification matrices,
and what remains unverified. **Wiring this layer into `main.cpp` is a later
slice**, so the shell's behavior — including how it treats broken symlinks — is
unchanged.

## Current verification status

- Build: **the prototype and all seven test executables compile with no warnings**
  (`-Wall -Wextra -Wpedantic`) against a Qt 6.5.3 built from the pinned `qtbase`
  tag inside the sandbox. The sandbox's own package set has no CMake or Qt6, so
  that build used a locally compiled Qt, not the distro package.
- Tests: six of the seven CTest targets pass with that build (`deterministic-order`,
  `name-order-proxy`, `sort-parity`, `sort-parity-view`, `fs-foundation`,
  `fs-operations`).
  `name-comparison` aborts there only because the sandbox Qt was configured
  without ICU, which disables case-insensitive collation ("Case insensitive
  sorting unsupported in the posix collation implementation"). All seven pass when
  re-linked against an ICU-enabled Qt 6.5.3 runtime (`PySide6-Essentials==6.5.3`
  wheel; recipe in `docs/OMARCHY-NAME-SORT-SLICE.md`).
- Runtime: the Details view code paths were exercised headlessly
  (`QT_QPA_PLATFORM=offscreen`) with a disposable 1,002-entry temporary
  directory: directory grouping in both directions, index mapping, rename
  re-ranking, and external file creation.
- Desktop parity: **unverified**. No display server, AT-SPI, Hyprland, or
  Wayland session exists in the sandbox, and no Omarchy/Arch packaging was run.
  Keyboard paths, trash, and visual behavior still need the deferred Omarchy
  check. No personal files were accessed.

## Module 3 sorting (name and non-name parity)

The reference-derived name comparison and the deterministic batch ordering are
in `src/core/`. `NameOrderProxyModel` sits between `SafeFileSystemModel` and the
`QTableView`:

- every directory level is ranked in one batch by `deterministicNameOrder`, so
  the reference comparison is never given to a sorting algorithm;
- Name ranks by the natural comparison; Size and Date modified rank by raw
  `fileInfo().size()` bytes and `lastModified()` timestamps (never display
  strings); column ties fall through to the same natural name ordering — one
  ordering implementation for all migrated columns;
- the proxy compares only precomputed ranks, and always asks Qt to sort the
  active column ascending, because Qt encodes descending by swapping `lessThan`
  arguments; descending reverses the rank keys and name tie-break, never the
  directory grouping (directories first in both directions, hard-coded defaults
  in `src/core/item_classification.h`);
- Type (and unknown columns) still forward to `QFileSystemModel::sort()` and
  mirror source order, because the reference's `ItemType` is a localized
  extension-derived label — a documented gap;
- inserts, removals, renames, layout changes, and model resets invalidate the
  ranks, `dataChanged` re-ranks when it touches column 0 or the active key
  column, and `QFileSystemModel::fileRenamed` is wired to the proxy because the
  model's rename path emits no `dataChanged`.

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

`deterministic-order`, `name-order-proxy`, `sort-parity`, `fs-foundation`, and
`fs-operations` need no display: they use `QCoreApplication`, in-memory models,
and disposable `QTemporaryDir` fixtures. `sort-parity-view` uses `QApplication`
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
