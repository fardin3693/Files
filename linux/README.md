# Files — Omarchy Linux architecture prototype

> Stack: **C++ + Qt6** (user decision recorded in `docs/OMARCHY-ARCHITECTURE-DECISION.md`).
> Scope: tabs + omnibar + pinned sidebar + Details view + status bar.
> This is a **narrow architecture prototype**, not the full migration. The Windows app in `src/` remains the behavior/visual reference.

## What this prototype covers

- `QTabWidget` tabs (Ctrl+T new, Ctrl+W close, Ctrl+1..9 switch, movable, closable)
- Omnibar path field (Ctrl+L, Enter navigates within the fixture)
- Pinned sidebar entries for the fixture root and two fixture directories
- `QFileSystemModel` + `QTableView` Details columns (name, size, type, modified), sorting, multi-select, F2 rename
- Delete key asks for confirmation and uses Qt's freedesktop trash implementation (`QFile::moveToTrash`); if trash is unavailable it reports the failure and **never falls back to permanent deletion**
- Status bar with the active folder path; system Qt style/palette (not yet parity themed)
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
- [ ] Name, size, and modified-date sorting work
- [ ] Keyboard-only paths work (Tab, arrows, Ctrl+L/T/W, Ctrl+1..9, Alt+Up, F2, Delete)
- [ ] AT-SPI labels can be inspected on Omarchy
- [ ] Reference screenshots and interaction notes are recorded against the Windows baseline (`docs/OMARCHY-BASELINE-INVENTORY.md` §10)
- [ ] Confirm sandbox restrictions and trash failure behavior

**Not tested in this sandbox.** Per user instruction, Omarchy testing is deferred until after the full migration; the acceptance items above remain open.

## Out of scope (later modules)

Grid/Cards/Column views, dual-pane, back/forward history, path breadcrumbs/suggestions, search, command palette, full 174-action system, status selection counts, archives, tags, git, previews, properties, settings migration, cloud/WSL/network, Fluent theme reproduction, localization, accessibility audit, packaging, and non-Omarchy targets.

## Current verification status

- Code and build configuration: **not compiled here** — sandbox has no CMake, Qt6 headers/libraries, `pkg-config`, Hyprland, or Wayland session.
- Tests: none run (no Qt toolchain; no personal files accessed).
- Desktop parity: unverified until Omarchy/Wayland test after the full migration.

## Module 3 name-sort core (not yet connected)

A reference-derived name comparison and deterministic cycle-resolving batch
ordering are under `src/core/`. The existing Details view still uses Qt's
built-in name sort: connecting a batch ranking safely to the asynchronous
filesystem model requires separate integration work. See
`docs/OMARCHY-NAME-SORT-SLICE.md` for the acceptance checklist, decisions,
limitations, and verification status. To run the focused tests on a machine
with the Qt6/CMake toolchain, build as above and run:

```bash
ctest --test-dir linux/build --output-on-failure
```
