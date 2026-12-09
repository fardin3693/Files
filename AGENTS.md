# Files — project instructions

Files is a desktop file manager. The current reference application is a Windows/.NET WinUI 3 app in `src/`. The migration target is **Omarchy Linux** using **C++17 + Qt6 Widgets** (Arch base, Hyprland/Wayland), decided in Module 2. Do not re-open the stack or target decision without the user asking; other distributions, desktop environments, and X11 are out of scope.

## Product constraint: preserve UI/UX

Treat `src/` as the behavioral and visual specification. Preserve its screens, information architecture, visual hierarchy, controls, interactions, shortcuts, settings, localization, and user-facing features. Do not redesign, simplify, remove, rename, or silently replace features. Inner core logic, storage, platform integration, and implementation technology may change. Linux-required differences must be explicitly documented, justified, and kept as close to the reference experience as practical.

## Start here

1. [`docs/OMARCHY-NEXT-AGENT-PROMPT.md`](docs/OMARCHY-NEXT-AGENT-PROMPT.md) — **continuation entry point**: current handoff, next bounded task, Step 0 gate, and definition of done. The canonical Qt/toolchain recipe is in `docs/OMARCHY-NAME-SORT-SLICE.md` so it is maintained in one place.
2. [`docs/OMARCHY-MIGRATION.md`](docs/OMARCHY-MIGRATION.md) — 8-module migration plan, UI/UX parity gate, current stage, and remaining-work estimate.
3. [`linux/README.md`](linux/README.md) — prototype scope, sandbox safety boundary, build/test commands, and verification status.
4. Module documents (read the relevant ones before coding):
   - [`docs/OMARCHY-BASELINE-INVENTORY.md`](docs/OMARCHY-BASELINE-INVENTORY.md) — Module 1 inventory of the Windows reference app.
   - [`docs/OMARCHY-ARCHITECTURE-DECISION.md`](docs/OMARCHY-ARCHITECTURE-DECISION.md) — Module 2 stack/scope decision, layering (§4), and integration fallbacks (§5).
   - [`docs/OMARCHY-NAME-SORT-SLICE.md`](docs/OMARCHY-NAME-SORT-SLICE.md) — Module 3 natural name-sort core, proxy integration, and `/tmp` Qt 6.5.3 build recipe.
   - [`docs/OMARCHY-SORT-PARITY-SLICE.md`](docs/OMARCHY-SORT-PARITY-SLICE.md) — Module 3 Size/Date ordering, classification predicate, B1–B10 results.
   - [`docs/OMARCHY-FS-FOUNDATION-SLICE.md`](docs/OMARCHY-FS-FOUNDATION-SLICE.md) — Module 4 slice 1: Linux path semantics, entry metadata, non-recursive enumeration, error taxonomy.
   - [`docs/OMARCHY-FS-OPERATIONS-SLICE.md`](docs/OMARCHY-FS-OPERATIONS-SLICE.md) — Module 4 slice 2: safe copy, move/rename, trash vs permanent delete, conflict policies, cancellation, containment.
   - [`docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`](docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md) — Module 4 slice 3: inotify directory watching with coalesced batches and rescan recovery, `/proc/self/mountinfo` + `statvfs` volume discovery.
   - [`docs/OMARCHY-FS-WIRING-SLICE.md`](docs/OMARCHY-FS-WIRING-SLICE.md) — Module 4 slice 4: `FsEntryModel` + `DirectoryWatcher` + read-only `Drives` sidebar + sandboxed `renameItem`/`trashItems` wired into `linux/src/main.cpp` replacing `QFileSystemModel`.
   - [`docs/OMARCHY-SETTINGS-INVENTORY.md`](docs/OMARCHY-SETTINGS-INVENTORY.md) — Module 5 slice 1: source-verified settings catalog and Linux storage/schema/recovery contract.
   - [`docs/OMARCHY-SETTINGS-STORE-SLICE.md`](docs/OMARCHY-SETTINGS-STORE-SLICE.md) — Module 5 slice 2: `linux/src/settings/` roots, raw-preserving flat JSON, and the locked/atomic/recoverable `SettingsStore` (headless `settings-store` test).
   - [`docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md`](docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md) — Module 5 slice 3: layout/tag/favorite/action adapters, `SortOptionsSnapshot`, hidden-item boundary, fixture-only tests, and the SettingsStore audit addendum.
   - [`docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`](docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md) — Module 5 slice 4: bounded settings import/export and transaction recovery; shell recovery is unwired and theme-asset installation is not implemented.
   - [`docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`](docs/OMARCHY-MIME-OPEN-WITH-SLICE.md) — Module 6 slice 1: headless MIME/open-with capability detection (injected-path `xdg-mime`/`gio` probing; default-handler resolution from synthetic `mimeapps.list` and desktop-entry roots; never launches handlers, never installs).
   - [`docs/OMARCHY-TRASH-CAPABILITY-SLICE.md`](docs/OMARCHY-TRASH-CAPABILITY-SLICE.md) — Module 6 slice 2: injected, read-only Trash layout and companion-info inspection, with advisory per-item storage diagnostics; not wired to `trashItems()`.
   - [`docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md`](docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md) — Module 6 slice 3: injected thumbnail layout and service observations, plus the MIME containment blocker found in its audit (remediated in slice 4).
   - [`docs/OMARCHY-MIME-CONTAINMENT-SLICE.md`](docs/OMARCHY-MIME-CONTAINMENT-SLICE.md) — Module 6 slice 4: descriptor-relative no-follow containment for desktop-entry resolution, the flipped escape reproduction, security limits (residual TOCTOU), and group-7 fixture tests.

## Repository-wide rules

### Code & reference integrity
- Keep `src/` completely intact; never remove, move, or modify reference files during migration.
- Keep `linux/src/main.cpp` runnable and warning-free (`-Wall -Wextra -Wpedantic`) at all times; never leave it half-wired to a new layer.
- Follow `.editorconfig` (LF line endings for Linux C++/CMake/docs), inspect the smallest relevant area first, do not read/edit generated `bin/` or `obj/` trees, and keep diffs focused.
- Record why any new external dependency is needed, its license/source, maintenance, and build impact before adopting it.

### Sorting & view/model index invariants (`linux/src/core/`)
- Never pass the reference-derived `NameComparison` to `std::sort`, `lessThan`, or any Qt sorting API — it is not a strict weak ordering. All Name, Size, and Date modified ordering goes through the batch rank computation in `NameOrderProxyModel` using raw byte/timestamp keys (never display strings), with directory grouping kept first in both directions.
- `FsEntryModel` (`linux/src/core/fs_entry_model.{h,cpp}`) owns **no ordering** (`FsEntryModel::sort()` is an intentional no-op); `Type` mirrors source enumeration order until Module 6 MIME/archive type labels are wired (documented gap).
- Keep all view-facing operations on proxy indexes and all source-model calls on source indexes, crossing only via `ShellPane::toSource()` / `NameOrderProxyModel::mapToSource()`.
- `FsEntryModel` owns a single `DirectoryWatcher` and uses its coalescing window directly (never layer a second debounce timer on top); navigation drops the previous watch before installing the new one (`watchCount() <= 1`), `rescanRequired`/`QueueOverflow`/`WatchInvalidated` reconcile via `listDirectory()`, and `formatDriveSummary()` displays capacity if and only if `MountInfo::hasCapacity()` is true.

### Filesystem foundation invariants (`linux/src/fs/`)
- **Paths & metadata (`path_semantics`, `entry_metadata`, `directory_enumeration`):** `/`-only separators; case-sensitive byte-exact comparison; no drive roots, ADS, or `.lnk` assumptions; directories report size `0`; symlinks keep their own `lstat` size and classify by target; broken symlinks are listed with `LinkState::Broken` (never hidden); dotfiles are reported and never filtered by the `fs` layer; an unreadable directory returns a typed `DirectoryError` (never an empty list); a per-entry error never aborts a listing or batch.
- **POSIX checks vs Qt helpers:** check operational capability for the current process with `access(2)` and report permission bits from `lstat(2)` `st_mode` (never use `QFileInfo::isReadable()` / `isExecutable()` as permission metadata). Never use `QFileInfo::exists(path)` for no-follow existence — in Qt 6 it runs `stat(2)` and returns `false` on broken symlinks; always use `files::fs::existsNoFollow()` (`::lstat(2)`).
- **Safe writes (`file_operations`):** default conflict policy is `ConflictPolicy::Fail` (never silently overwrite); regular-file `Overwrite` stages into a sibling temp file before atomic `rename(2)`; copy and recursive permanent delete never dereference symlinks; `trashItems()` pre-validates freedesktop Trash before calling `QFile::moveToTrash` (preventing Qt 6.5's empty-`QDir("")` bug that moves files into `cwd`) and **never** falls back to permanent deletion; `trashItems()` and `deleteItemsPermanently()` must remain separate entry points; `sandboxRoot` containment fails closed unless `allowUnboundedPaths` is explicitly set.

- **Watching and mounts (`directory_watcher`, `mount_discovery`):**
  - Never watch recursively and never trust a delta set as a full statement of
    what changed: `WatchBatch::rescanRequired` (kernel queue overflow, watched
    directory deleted/moved/unmounted) means the caller re-enumerates with
    `listDirectory` and reconciles. A batch-size cap defers events; it never
    sets the flag and never drops an event.
  - Coalescing is a **net effect**, not a rank: `QSocketNotifier::activated`
    drains the kernel fd (`drainKernel`) and arms `coalesceTimer` without
    short-circuiting the coalescing window, and a `maxEventsPerBatch` tail
    re-arms `coalesceTimer` so deferred events never stall. `Deleted` subsumes
    earlier kinds unless the entry is re-created/renamed back into place inside
    the same window (which nets to `Modified`/`Renamed`), same-window
    `Created`-then-`Renamed` nets to `Created(newName)`, multi-hop renames chain
    into one `Renamed(first -> last)`, `Created` subsumes `MovedIn`, `MovedOut`
    subsumes `Modified`, and the rest accumulate. Never collapse `Created` away
    when a `Modified` follows — a delta-consuming view would then never learn
    the row exists.
  - `start()` is idempotent and `stop()` is final: no signal after `stop()`
    returns, and every descriptor/watch is released. Watch ids are allocated by
    the layer (never the kernel's `wd`, which the kernel reuses after
    `IN_IGNORED`), and one watch per directory path.
  - A removed, invalidated, or never-installed watch must never deliver an
    event, and an event for an unknown descriptor is dropped silently.
  - Pseudo filesystems and system mount paths are filtered by positive tables
    (`isPseudoFilesystemType`, `isPseudoMountPoint`), never by prefix guessing;
    `/mnt` is **Fixed**, not removable; only `/dev/shm` is a user-facing
    ramdisk; a real filesystem bind-mounted under a system path is `Virtual`.
    A failing `statvfs` is per-mount structured data and never aborts the scan,
    and volume identity is `major:minor` + the mount root (bind duplicates
    collapse, btrfs subvolumes and subtree binds do not).
  - Historical watch/mount tests use `QTemporaryDir` fixtures, synthetic
    mountinfo strings, and raw-event injection, but also include live
    `/proc/self/mountinfo` and root-capacity checks. Exclude those paths when
    the current handoff requires fixture-only testing. Never mount, unmount, or
    write to a real volume.

### Settings store invariants (`linux/src/settings/`)
- Every `SettingsStore` takes constructor-injected `SettingsRoots`. Tests and the prototype use `explicitRoots()` with `QTemporaryDir` paths; `rootsFromEnvironment()` takes a `QProcessEnvironment` **value** (never an implicit `qgetenv`), fails closed on a set-but-relative `XDG_*_HOME` or an unusable `$HOME`, and never returns partial roots. Never construct a store on the real `$HOME`, `~/.config`, or an XDG directory in tests.
- The on-disk object is a flat JSON object with the reserved `"$schemaVersion": 1` first. Missing version = legacy v0; a newer version makes the store read-only and is never downgraded; a malformed/negative version is `InvalidSchemaVersion` (backup + diagnostic), never implicit v0. `set*`/`remove` on `$schemaVersion` must keep returning `false`.
- Preserve raw bytes: untouched members (keys and values) are written back verbatim through `FlatJsonObject`/`JsonToken`; never route stored values through `QJsonDocument` for re-serialization (it loses `quint64` range and number lexemes). A type-mismatched read returns the supplied default with `ReadStatus::TypeMismatch` and leaves the token until that key is explicitly set; integers (including unknown enum values) are returned verbatim, never coerced to zero.
- Defaults are read-time only: a default read never materializes a key, and `flush()` with nothing pending writes nothing (no eager default dump, no implicit v0→v1 migration — `migrateToCurrent()` is the explicit path and takes a `pre-v1` backup first).
- Writes are lock → re-read → merge pending ops on top → `O_EXCL|O_NOFOLLOW` `0600` sibling temp → full write → `fsync` → descriptor-relative `renameat(2)` → directory `fsync`. Any failure before the rename unlinks only the temp file, keeps the pending changes, and returns a structured `SettingsDiagnostic`; a directory-fsync failure after rename is reported as a failure even though the replacement is already visible and cannot be rolled back. Corrupt bytes go to `backups/<name>.corrupt-<UTC>-<pid>.bak` before anything may replace the file; if the backup fails the store stays read-only. Keep the `FailureHook` stages intact so the test can drive every failure branch deterministically.

- Store-controlled directories are walked with descriptor-relative `openat(..., O_NOFOLLOW)`; settings leaves are opened without following symlinks and must be regular files. Use `O_NONBLOCK` before `fstat` so a FIFO cannot hang startup. Config and Data stores share the same persistence machinery; corrupt/pre-migration backups remain under the Config `backups/` directory.
- All adapters use `SettingsStore` for JSON persistence. Layout/fallback associations use exact normalized absolute paths and only use device/inode rename matching after validating the identity against the current non-symlink path. Never reattach tags using a mismatched stored inode; use exact path when identity metadata is unavailable. `user.files.tags` xattrs use descriptor-based no-follow operations; symlinks are stored only in the Data fallback.
- `FavoritesStore` never tests whether a pinned path is currently mounted or drops it for being absent. `ActionsV2` missing/null/empty means built-in defaults; an empty `KeyBinding` means explicitly unbound; an empty toolbar context is a distinct customization from an absent context.
- `SortOptionsSnapshot` is an input boundary only. The proxy applies supported Name/Size/DateModified sort keys, folder/file priority inputs, and dotfile/explicit-hidden filters. Group-by rendering, settings persistence in the shell, and `.hidden` marker discovery remain unimplemented; `linux/src/fs/` never filters entries.

### Desktop integration invariants (`linux/src/integrations/`)
- `files-desktop-integrations` is headless and detection-only. It never invokes, launches, installs, or configures anything: `xdg-mime`/`gio` are probed in caller-injected absolute search paths but never executed; desktop entries' `Exec`/`TryExec` are carried raw (field codes never expanded) and are never spawned.
- Caller-injected roots only — no implicit `$HOME`, `XDG_*`, `PATH`, or host desktop configuration is consulted (same boundary style as `SettingsRoots`). Tests use disposable `QTemporaryDir` fixtures and synthetic configuration; nothing real is read or modified.
- Desktop file IDs follow the strict `[A-Za-z0-9._-]` component grammar with no `.`/`..`/absolute paths, ≤64 components and bounded sizes, validated before any filesystem access. Every filesystem component of an id is resolved descriptor-relative (`openat(O_PATH|O_DIRECTORY|O_NOFOLLOW)` per directory component with an `fstat` re-check; leaf `openat(O_RDONLY|O_NOFOLLOW)` + `fstat` for regular file, size cap, single hard link); symlinked components — dangling or in-root — are rejected as `EscapedRoot`, and a final symlink must `realpath()` into the root with its target re-walked descriptor-relative (realpath is a predicate, never opened directly). Subdirectory ids remain allowed (the desktop-entry specification permits them). The root path is caller-trusted and defines the boundary; each root is probed independently. `O_PATH` is Linux-specific (accepted for Omarchy). The residual TOCTOU (no protection against a privileged directory replacement) is documented in `docs/OMARCHY-MIME-CONTAINMENT-SLICE.md`: consumers must revalidate at use time, and the result is detection data, never an authorization token. MIME types are RFC 2045 `tchar`-validated and lowercased. `mimeapps.list` files are size-capped and opened `O_RDONLY|O_NOFOLLOW` with an `fstat` re-check.
- `[Default Applications]` wins with `[Added Associations]` fallback, filtered by per-type `[Removed Associations]`; `Hidden=true` means uninstalled; duplicates are first-wins with diagnostics; malformed lines never abort parsing. `installHint` strings are inert advisory text, never executed.
- Trash capability inspection takes injected roots and storage facts, makes no writes and never calls `trashItems()`. `Available` describes the existing layout, not authorization or a guarantee of a successful operation. Shared `.Trash/$uid` precedes `.Trash-$uid` for per-mount candidates; returned `.trashinfo` paths are display data, never restore authorization.
- Thumbnail capability inspection uses injected roots and service observations only. Layout/access evidence is never proof of a valid or displayable image. The separate `fail` directory does not represent successful thumbnails.
- MIME desktop-entry lookup containment was remediated in Module 6 slice 4 (`docs/OMARCHY-MIME-CONTAINMENT-SLICE.md`): the confirmed intermediate-symlink escape is closed by the descriptor-relative no-follow walk, verified by the flipped reproduction and group-7 tests. The documented residual TOCTOU remains: any future launcher consumer must revalidate at use time and must not treat the result as an authorization token.

### Testing & safety
- Test **only** against in-memory models, synthetic fixtures, or disposable `QTemporaryDir` fixtures. Never point tests or prototype runs at a real user/home directory, real `XDG_CONFIG_HOME` / `XDG_DATA_HOME`, or real system Trash. Some historical tests use `/dev/shm` or inspect live mounts; when the current handoff forbids that access, exclude or safely adapt those paths rather than relaxing the handoff.
- Register every Qt test target with CTest in `linux/CMakeLists.txt` and keep it headless (`QCoreApplication`, or `QT_QPA_PLATFORM=offscreen` for widget tests). Keep `linux/CMakeLists.txt` `add_library`/`add_executable`/`target_link_libraries` declarations straightforward so `linux/tools/icu-recheck.py` resolves and builds every test target without editing that script.

## Sandbox verification environment

- The base sandbox image has no Qt6, CMake, ICU headers, Hyprland, or Wayland session, and `/tmp` does **not** persist across sessions. Rebuild the `/tmp` toolchain every session (`docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment") and re-run all checks rather than citing prior session output.
- The latest slice (2026-12-09, Module 6 slice 4) rebuilt the `/tmp` toolchain from scratch and again built all 16 test executables without project warnings. Filtered native CTest passed **11/12**, with the known no-ICU `name-comparison` failure; ICU re-check passed **12/12**, with one existing `chown` skip. `fs-operations`, `fs-mounts`, `fs-wiring`, and `fs-watcher` were excluded. These are not full-suite results; see `docs/OMARCHY-MIME-CONTAINMENT-SLICE.md` (and `docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md` for the prior slice).
- New settings persistence/archive C++ and new Module 6 integration C++ must be exercised with ASan + UBSan + LSan. Prior sanitized targets include `settings-store-test`, `settings-adapters-test`, `settings-archive-test`, `desktop-mime-test`, `desktop-trash-test`, and `desktop-thumbnail-test`; follow the slice recipes and record actual results and instrumentation limitations.
- Desktop/Wayland/Omarchy verification is deferred by user instruction until after the full migration. State unverified items plainly in every slice doc and never present a partial migration as feature-complete.
