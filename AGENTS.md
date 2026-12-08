# Files — project instructions

Files is a desktop file manager. The current reference application is a Windows/.NET WinUI 3 app in `src/`. The migration target is **Omarchy Linux** using **C++17 + Qt6 Widgets** (Arch base, Hyprland/Wayland), decided in Module 2. Do not re-open the stack or target decision without the user asking; other distributions, desktop environments, and X11 are out of scope.

## Product constraint: preserve UI/UX

Treat `src/` as the behavioral and visual specification. Preserve its screens, information architecture, visual hierarchy, controls, interactions, shortcuts, settings, localization, and user-facing features. Do not redesign, simplify, remove, rename, or silently replace features. Inner core logic, storage, platform integration, and implementation technology may change. Linux-required differences must be explicitly documented, justified, and kept as close to the reference experience as practical.

## Start here

1. [`docs/OMARCHY-NEXT-AGENT-PROMPT.md`](docs/OMARCHY-NEXT-AGENT-PROMPT.md) — **continuation entry point**: current status, environment rebuild recipe, Step 0 review gate, and the next bounded task.
2. [`docs/OMARCHY-MIGRATION.md`](docs/OMARCHY-MIGRATION.md) — 8-module migration plan, UI/UX parity gate, current stage, and remaining-work estimate.
3. [`linux/README.md`](linux/README.md) — prototype scope, sandbox safety boundary, build/test commands, and verification status.
4. Module documents (read the relevant ones before coding):
   - [`docs/OMARCHY-BASELINE-INVENTORY.md`](docs/OMARCHY-BASELINE-INVENTORY.md) — Module 1 inventory of the Windows reference app.
   - [`docs/OMARCHY-ARCHITECTURE-DECISION.md`](docs/OMARCHY-ARCHITECTURE-DECISION.md) — Module 2 stack/scope decision, layering (§4), and integration fallbacks (§5).
   - [`docs/OMARCHY-NAME-SORT-SLICE.md`](docs/OMARCHY-NAME-SORT-SLICE.md) — Module 3 natural name-sort core, proxy integration, and `/tmp` Qt 6.5.3 build recipe.
   - [`docs/OMARCHY-SORT-PARITY-SLICE.md`](docs/OMARCHY-SORT-PARITY-SLICE.md) — Module 3 Size/Date ordering, classification predicate, B1–B10 results.
   - [`docs/OMARCHY-FS-FOUNDATION-SLICE.md`](docs/OMARCHY-FS-FOUNDATION-SLICE.md) — Module 4 slice 1: Linux path semantics, entry metadata, non-recursive enumeration, error taxonomy.
   - [`docs/OMARCHY-FS-OPERATIONS-SLICE.md`](docs/OMARCHY-FS-OPERATIONS-SLICE.md) — Module 4 slice 2: safe copy, move/rename, trash vs permanent delete, conflict policies, cancellation, containment.

## Repository-wide rules

### Code & reference integrity
- Keep `src/` completely intact; never remove, move, or modify reference files during migration.
- Keep `linux/src/main.cpp` runnable and warning-free (`-Wall -Wextra -Wpedantic`) at all times; never leave it half-wired to a new layer.
- Follow `.editorconfig` (LF line endings for Linux C++/CMake/docs), inspect the smallest relevant area first, do not read/edit generated `bin/` or `obj/` trees, and keep diffs focused.
- Record why any new external dependency is needed, its license/source, maintenance, and build impact before adopting it.

### Sorting & view/model index invariants (`linux/src/core/`)
- Never pass the reference-derived `NameComparison` to `std::sort`, `lessThan`, or any Qt sorting API — it is not a strict weak ordering. All Name, Size, and Date modified ordering goes through the batch rank computation in `NameOrderProxyModel` using raw byte/timestamp keys (never display strings), with directory grouping kept first in both directions. Type still mirrors `QFileSystemModel::sort()` (documented gap).
- Keep all view-facing operations on proxy indexes and all source-model calls on source indexes, crossing only via `ShellPane::toSource()` / `toProxy()`.

### Filesystem foundation invariants (`linux/src/fs/`)
- **Paths & metadata (`path_semantics`, `entry_metadata`, `directory_enumeration`):** `/`-only separators; case-sensitive byte-exact comparison; no drive roots, ADS, or `.lnk` assumptions; directories report size `0`; symlinks keep their own `lstat` size and classify by target; broken symlinks are listed with `SymlinkState::Broken` (never hidden); dotfiles are reported and never filtered by the `fs` layer; an unreadable directory returns a typed `DirectoryError` (never an empty list); a per-entry error never aborts a listing or batch.
- **POSIX checks vs Qt helpers:** check operational capability for the current process with `access(2)` and report permission bits from `lstat(2)` `st_mode` (never use `QFileInfo::isReadable()` / `isExecutable()` as permission metadata). Never use `QFileInfo::exists(path)` for no-follow existence — in Qt 6 it runs `stat(2)` and returns `false` on broken symlinks; always use `files::fs::existsNoFollow()` (`::lstat(2)`).
- **Safe writes (`file_operations`):** default conflict policy is `ConflictPolicy::Fail` (never silently overwrite); regular-file `Overwrite` stages into a sibling temp file before atomic `rename(2)`; copy and recursive permanent delete never dereference symlinks; `trashItems()` pre-validates freedesktop Trash before calling `QFile::moveToTrash` (preventing Qt 6.5's empty-`QDir("")` bug that moves files into `cwd`) and **never** falls back to permanent deletion; `trashItems()` and `deleteItemsPermanently()` must remain separate entry points; `sandboxRoot` containment fails closed unless `allowUnboundedPaths` is explicitly set.

### Testing & safety
- Test **only** against in-memory models or disposable `QTemporaryDir` fixtures (`/tmp`, `/dev/shm`). Never point tests or prototype runs at a real user/home directory or real system Trash.
- Register every Qt test target with CTest in `linux/CMakeLists.txt` and keep it headless (`QCoreApplication`, or `QT_QPA_PLATFORM=offscreen` for widget tests).

## Sandbox verification environment

- The base sandbox image has no Qt6, CMake, ICU headers, Hyprland, or Wayland session, and `/tmp` does **not** persist across sessions. Rebuild the `/tmp` toolchain every session (`docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment") and re-run all checks rather than citing prior session output.
- Static `-no-icu` Qt 6.5.3 runs all CTest targets except `name-comparison`, which aborts on POSIX case-insensitive collation (expected `-no-icu` limitation, currently **6/7 green**).
- Always run `python3 linux/tools/icu-recheck.py` against the extracted `PySide6-Essentials==6.5.3` wheel runtime to verify all CTest targets with ICU enabled (currently **7/7 green**). New CTest targets in `linux/CMakeLists.txt` are picked up automatically.
- Desktop/Wayland/Omarchy verification is deferred by user instruction until after the full migration. State unverified items plainly in every slice doc and never present a partial migration as feature-complete.
