# Files — project instructions

Files is a desktop file manager. The current reference application is a Windows/.NET WinUI 3 app in `src/`. The migration target is **Omarchy Linux**. This is a staged, modular migration—not a one-shot rewrite.

**Decided (Module 2):** the Linux implementation is **C++17 + Qt6 Widgets**, targeting **Omarchy only** (Arch base, Hyprland/Wayland). Do not re-open the stack decision without the user asking. Other distros, desktops, and X11 are out of scope.

## Product constraint: preserve UI/UX

Treat the current app as the product specification. Preserve its screens, information architecture, visual hierarchy, controls, interactions, shortcuts, settings, localization, and user-facing features. Do not redesign, simplify, remove, rename, or silently replace features. Core logic, storage, platform integration, and implementation technology may change. Linux-required differences must be explicitly documented, justified, and kept as close to the current experience as practical.

## Start here

- Read [`docs/OMARCHY-MIGRATION.md`](docs/OMARCHY-MIGRATION.md) for the modular plan, parity bar, and current stage.
- Read the module doc for the area you are touching before coding:
  - [`docs/OMARCHY-BASELINE-INVENTORY.md`](docs/OMARCHY-BASELINE-INVENTORY.md) — Module 1 inventory of the reference app.
  - [`docs/OMARCHY-ARCHITECTURE-DECISION.md`](docs/OMARCHY-ARCHITECTURE-DECISION.md) — Module 2 stack/scope decision and prototype plan.
  - [`docs/OMARCHY-NAME-SORT-SLICE.md`](docs/OMARCHY-NAME-SORT-SLICE.md) — Module 3 name-sort core, Details-view integration, and its verification status.
  - [`docs/OMARCHY-SORT-PARITY-SLICE.md`](docs/OMARCHY-SORT-PARITY-SLICE.md) — Module 3 Size/Date ordering, classification predicate, B1–B10 results, verification matrix.
  - [`docs/OMARCHY-FS-FOUNDATION-SLICE.md`](docs/OMARCHY-FS-FOUNDATION-SLICE.md) — Module 4 slice 1: Linux path semantics, entry metadata, enumeration, error model, B1–B7 results (and the step-0 review of the sort-parity slice).
  - [`docs/OMARCHY-FS-OPERATIONS-SLICE.md`](docs/OMARCHY-FS-OPERATIONS-SLICE.md) — Module 4 slice 2: safe file operations (copy, move/rename, trash vs permanent delete, conflict policies, cancellation, containment), B1–B7 results (and the step-0 review of slice 1).
  - [`docs/OMARCHY-NEXT-AGENT-PROMPT.md`](docs/OMARCHY-NEXT-AGENT-PROMPT.md) — handoff prompt: current status, environment rebuild, and the next bounded task (start here if you are the continuation agent).
  - [`linux/README.md`](linux/README.md) — prototype scope, safety boundary, build/run, and current verification status.
- The C# app in `src/` remains the behavioral and visual reference. Do not remove, move, or weaken it during migration.
- Keep the prototype runnable at all times: `linux/src/main.cpp` must stay a working shell slice. Do not leave it half-wired to a new model.

## Repository-wide rules

- Follow `.editorconfig`; preserve the line-ending convention of each file and keep diffs focused.
- Inspect the smallest relevant area first. Prefer targeted searches, file ranges, and focused diffs over dumping generated or large files.
- Do not read generated `bin/` or `obj/` output unless directly relevant. Do not edit generated files.
- Keep user-visible strings localized and follow existing resource conventions where applicable.
- File operations, path handling, settings migration, archives, previews, drag-and-drop, shell integration, and permissions are high-risk. Preserve edge cases and test destructive behavior safely.
- Never discard unrelated work. Record why a dependency is needed, its license/source, maintenance, and build impact before adopting it.
- Run focused checks for each module. Report exact commands, results, and any behavior that could not be verified.
- The prototype sorts names through `files::core::NameOrderProxyModel` (batch ranks), **not** Qt's own comparator. The reference-derived `NameComparison` is not a strict weak ordering; never pass it to `std::sort`, `lessThan`, or any Qt sorting API. Add new name-ordering behavior inside the batch core and its proxy.
- Size and Date modified also rank through that batch core (raw `fileInfo().size()`/`lastModified()` keys, never display strings, direction encoded in the ranks, directory grouping never reversed). Type still mirrors `QFileSystemModel::sort()`. Do not route any of these columns through Qt's own comparator or through `QSortFilterProxyModel::sort()` with a non-name key.
- Keep everything view-facing on proxy indexes and every model call on source indexes, crossing only through `ShellPane::toSource()` / `toProxy()`. Getting this wrong silently renames, trashes, or navigates to the wrong item.
- The filesystem foundation (`linux/src/fs/`) owns Linux path semantics, entry metadata, enumeration, and safe file operations. Keep its rules: `/`-only separators, case-sensitive byte-exact path comparison, no drive roots/ADS/`.lnk` assumptions, directories report size 0, a symlink keeps its own `lstat` size and is classified by its target, broken symlinks are listed (not hidden), hidden entries are reported and never filtered by the layer, an unreadable directory is an error result and never an empty list, and a per-entry failure never aborts a listing or batch operation. Ask the operational question ("will this work for this process") with `access(2)`; report the entry's own permissions from the `lstat` mode bits. Do not reintroduce `QFileInfo::isReadable()`/`isExecutable()` as permission reporting — they are `access(2)` checks — and do not use `QFileInfo::exists(path)` for no-follow existence (it follows symlinks in Qt 6; use `files::fs::existsNoFollow`, which calls `lstat(2)`). On writes (`file_operations.{h,cpp}`): never silently overwrite (default `ConflictPolicy::Fail`), never dereference symlinks during copy or recursive delete, pre-flight freedesktop Trash before `QFile::moveToTrash` (Qt 6.5's empty-`QDir` bug moves files into `cwd` when no trash dir can be created), and never fall back from failed trash to permanent deletion (`trashItems` and `deleteItemsPermanently` must stay separate entry points).
- Test only against in-memory models or disposable temporary fixtures. Never point a test or a manual run at a real home directory.
- When adding Qt-dependent tests, register them with CTest in `linux/CMakeLists.txt` and make them runnable headlessly (`QCoreApplication` + in-memory model, no display).

## Environment notes (verified)

- The sandbox has **no** Qt6, CMake, ICU headers, Hyprland, or Wayland session in its base image.
- Core and CTest checks *can* still be run by building Qt from source: the pinned `qtbase` tag is downloadable from `codeload.github.com`, and CMake/Ninja can be installed into a Python venv from PyPI. A local `-static` Qt 6.5.3 build was used successfully for compile, CTest, and headless (`QT_QPA_PLATFORM=offscreen`) runs. See `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment" for the exact recipe before spending time rediscovering it.
- A Qt build configured with `-no-icu` **cannot** honor case-insensitive collation and will fail collation-dependent tests. That is an environment limitation, not a code defect; state it as such and always re-check against an ICU-enabled Qt. **`linux/tools/icu-recheck.py` does that re-check** — it parses `linux/CMakeLists.txt`, builds every CTest target against the ICU runtime in the `PySide6-Essentials==6.5.3` wheel, and runs them offscreen. Do not rebuild that procedure by hand; if a new target breaks it, fix the script. Its header lists the wheel download/extract steps. Add a new test target and it is picked up automatically.
- The sandbox has only `C`/`C.utf8` locales. Locale-dependent ordering differences on a real Omarchy install are therefore unverified, always.
- Build artifacts outside the repository (`/tmp`) do **not** persist between sessions. Re-create the toolchain and re-run checks rather than citing earlier results for new code.

## Work style

Work in small, independently reviewable modules. Establish a known-good baseline and acceptance criteria before implementation. Keep the reference app intact. User-facing modules require tests and UI/UX parity evidence; a successful compile alone is not completion. Ask before changing product scope, UI/UX, supported targets, settings/data compatibility, or architecture. Do not present a partial migration as feature-complete.
