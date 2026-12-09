# Omarchy Linux migration plan

## Goal and guardrails

Bring Files to Omarchy Linux in small, testable modules. The current application in `src/` is the behavioral and visual reference. Per Module 2 (`docs/OMARCHY-ARCHITECTURE-DECISION.md`), the Linux implementation stack is **C++17 + Qt6 Widgets** targeting **Omarchy Linux** (Arch base, Hyprland/Wayland).

**Preserve the existing UI/UX and feature set.** Keep the same screens, hierarchy, layout, controls, visual style, navigation, keyboard behavior, settings, localization, and interaction states. The inner core and platform layers may change. Do not redesign, simplify, remove, or silently alter features. Where Linux requires a user-visible difference, document the reason and impact, seek approval for meaningful compromises, and implement the closest equivalent experience.

Do not remove or disconnect the current C# reference during the migration. No module is done merely because it builds.

## Target environment

Primary target: Omarchy Linux, including its Arch Linux base and Hyprland/Wayland desktop. Verify desktop-dependent behavior on Omarchy or document the exact substitute and its limitations. Do not assume all installations have the same optional packages or services. Detect portals, MIME handlers, thumbnailers, archive backends, and other integrations; define safe fallback/error behavior.

Support for other distributions, desktop environments, X11, or architectures is not implied. Confirm scope before promising it. Record distro/version, architecture, session, service versions, test commands, and results for environment-sensitive work.

## Modular sequence

Work one bounded slice at a time within the modules below. Dependencies and acceptance criteria must be explicit; modules can run in parallel only when their boundaries and ownership do not overlap.

1. **Baseline inventory — complete.** Catalog screens, controls, features, user workflows, shortcuts, settings and defaults, themes, localization, data formats, and Windows-specific dependencies. Capture reproducible reference screenshots and interaction states at known window size, scale, theme, and locale. Create a parity/acceptance checklist. This was documentation and inspection only; do not change app UI or behavior.
2. **Architecture decision.** Compare implementation language, GUI/runtime, and layering using the inventory. Evaluate fidelity, text shaping, accessibility, keyboard/focus behavior, responsiveness, theming, localization, Wayland/Hyprland integration, maintainability, packaging, and testability. Prototype narrowly. Record tradeoffs and ask the user when the choice materially affects scope or experience. Do not begin a broad UI rewrite first.
3. **Core behavior.** Port or replace pure rules with tests against reference behavior. Revisit Windows assumptions such as path casing, drive roots, separators, sorting, and culture; do not carry them into Linux without evidence.
4. **Filesystem foundation.** Define Linux path/metadata/permission behavior, symlinks, hidden files, mounts, enumeration, watching, and safe file operations. Test with temporary fixtures, including errors and recovery. Account for Linux filename and case-sensitivity semantics.
5. **Settings and persistence.** Inventory current keys, types, defaults, and existing user data. Choose compatible storage and a safe migration strategy. Migrations must be tested, atomic where possible, and must not overwrite user data without protection.
6. **Desktop integrations and feature services.** Migrate MIME/open-with, trash, portals, thumbnails, previews, archives, cloud/provider features, and other services as separate modules. Record optional dependencies, failure behavior, permissions, and parity status for each.
7. **Presentation modules.** Recreate the current shell and views using the selected architecture. Work screen/control/interaction slice by slice. Compare the Linux implementation with the reference after each slice; preserve all features, states, and access paths.
8. **Hardening and release.** Validate keyboard and accessibility behavior, localization, resizing/scaling, performance, data safety, packaging, clean installation, launch/update/uninstall behavior, and required permissions on Omarchy.

**Current continuation point (2026-12-09):** Module 6 slice 2 (headless
freedesktop Trash capability detection) is implemented and verified in
`docs/OMARCHY-TRASH-CAPABILITY-SLICE.md` on the `arena/0240f711-files` branch.
Module 6 slice 1 (headless MIME/open-with capability detection) is documented in
`docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`. Archive recovery remains a headless API
and is not wired into the prototype shell; selected theme-asset installation is
not implemented. Do not skip ahead to settings or Module 7 UI work.

## Current stage

| Module | State | Doc |
|---|---|---|
| 1. Baseline inventory | Done (documentation only) | `docs/OMARCHY-BASELINE-INVENTORY.md` |
| 2. Architecture decision | Done — **C++17 + Qt6 Widgets, Omarchy only** | `docs/OMARCHY-ARCHITECTURE-DECISION.md` |
| 3. Core behavior | In progress — name/Size/Date ordering and classification are done; Module 5 slice 3 now supplies the typed `SortOptions` snapshot, proxy inputs for sort direction and folder/file priority, and hidden-item filtering. Group-by rendering and Type-column parity remain (Type depends on Module 6 MIME/archive classification) | `docs/OMARCHY-NAME-SORT-SLICE.md`, `docs/OMARCHY-SORT-PARITY-SLICE.md`, `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` |
| 4. Filesystem foundation | Done (slices 1–4) — Linux path semantics, entry metadata, enumeration with structured errors, safe file operations (copy, move/rename, trash vs permanent delete, conflict policies, cancellation, containment), inotify directory watching with coalesced batches and rescan recovery, `/proc/self/mountinfo` + `statvfs` volume discovery, and `FsEntryModel` + `DirectoryWatcher` + read-only `Drives` wired into `linux/src/main.cpp` replacing `QFileSystemModel` (udisks2 hotplug/mount/eject remain Module 6) | `docs/OMARCHY-FS-FOUNDATION-SLICE.md`, `docs/OMARCHY-FS-OPERATIONS-SLICE.md`, `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`, `docs/OMARCHY-FS-WIRING-SLICE.md` |
| 5. Settings and persistence | Persistence slices 1–4 implemented: source-verified inventory/schema; `SettingsStore`; typed adapters; bounded ZIP import/export, legacy mappings, and durable multi-file roll-forward/recovery. Recovery is not called by the prototype shell; selected theme-asset installation remains open. No Settings UI or shell preference wiring has been added. | `docs/OMARCHY-SETTINGS-INVENTORY.md`, `docs/OMARCHY-SETTINGS-STORE-SLICE.md`, `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md`, `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` |
| 6. Desktop integrations | In progress — slice 1 complete: headless MIME/open-with capability detection (`xdg-mime`/`gio` probing against injected search paths; default-handler resolution from synthetic `mimeapps.list` and desktop-entry roots; structured results, no handler launching, no shell wiring). Slice 2 complete: read-only freedesktop Trash capability detection (Trash layout/ownership/permissions/capacity checks, spec-ordered per-mount `.Trash-<uid>`/`.Trash` candidacy, strict `.trashinfo` parsing and bounded no-follow reads; nothing created, moved, purged, or restored) | `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`, `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md` |
| 7. Presentation modules | Shell slice only (`linux/src/main.cpp`, now backed by `src/fs/` + `FsEntryModel` + `DirectoryWatcher` + read-only `Drives` inside a disposable `QTemporaryDir` sandbox) | `linux/README.md` |
| 8. Hardening and release | Not started | — |

Completed bounded slices and their verification/step-0 review records:
- **Module 3 (Name sort + Size/Date sort parity):** `docs/OMARCHY-NAME-SORT-SLICE.md`, `docs/OMARCHY-SORT-PARITY-SLICE.md`.
- **Module 4, slice 1 (Paths, metadata, enumeration):** `docs/OMARCHY-FS-FOUNDATION-SLICE.md`.
- **Module 4, slice 2 (Safe file operations):** `docs/OMARCHY-FS-OPERATIONS-SLICE.md` (copy, move/rename with `RENAME_NOREPLACE` and `EXDEV` fallback, separate freedesktop Trash vs permanent delete, conflict policies, cancellation + partial-cleanup reporting, symlink-aware containment, plus Step 0 fix for `existsNoFollow` on broken symlinks).
- **Module 4, slice 3 (Watching and mounts/volumes):** `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md` (inotify directory watching with net-effect coalescing, cookie-paired renames, `IN_Q_OVERFLOW`/`WatchInvalidated` → `rescanRequired`, clean teardown; `/proc/self/mountinfo` parsing + `DriveType`-mapped classification + explicit pseudo-filesystem filter + per-mount `statvfs` capacity).
- **Module 4, slice 4 (Shell wiring):** `docs/OMARCHY-FS-WIRING-SLICE.md` (`FsEntryModel` + unmodified `NameOrderProxyModel` + live `DirectoryWatcher` delta/reconcile updates + read-only `Drives` sidebar + sandboxed `renameItem`/`trashItems` replacing `QFileSystemModel` in `linux/src/main.cpp`, plus Step 0 fixes for `QSocketNotifier` coalescing window, `maxEventsPerBatch` tail re-arming, same-window staging/chained/reborn rename coalescing, and `unescapeMountInfoField` octal/UTF-8 decoding).
- **Module 5, slice 1 (Settings inventory/schema contract):** `docs/OMARCHY-SETTINGS-INVENTORY.md` (source-verified catalog of 180 typed keys; enum domains and consumers; Windows Registry/ADS/LocalSettings/archive state; Linux applicability; XDG layout, atomic writes, schema, recovery and import/export contract; Step 0 audit of Module 4 slice 4 passed with no defect requiring code changes).
- **Module 5, slice 2 (Qt Core settings store):** `docs/OMARCHY-SETTINGS-STORE-SLICE.md` (`linux/src/settings/`: `SettingsRoots` with fail-closed XDG resolution, `FlatJsonObject`/`JsonToken` raw-preserving JSON, `SettingsStore` with typed defaults, mismatch preservation, opaque enum integers, bounded `QLockFile` merge-under-lock, `O_EXCL|O_NOFOLLOW` temp + `fsync` + `rename` + directory `fsync`, timestamped corrupt/`pre-v1` backups, read-only on newer schema or failed backup, injectable failure stages; headless `settings-store` CTest target; Step 0 re-verified the 180-key inventory).
- **Module 5, slice 3 (preference adapters):** `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` (`layout_preferences.json` path + verified device/inode lookup, unknown-preserving column migration, `filetags.json` definitions, descriptor-based `user.files.tags` xattrs with XDG data fallback, ordered/missing-path-safe favorites, action/toolbar/context-menu adapters, `SortOptionsSnapshot`, and hidden-item roles/filtering; 7 fixture-only test groups. Step 0 audit hardened non-following store reads/replacements and rejects non-regular settings paths).
- **Module 5, slice 4 (migration/archive hardening):** `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` (libarchive-based bounded ZIP reader/writer; v1 SHA-256 manifest and strict Windows legacy allowlist; raw-preserving settings/tag/layout mappings; pinned folders and explicitly selected theme export; Config backups + durable transactions journal + deterministic SettingsStore merge/roll-forward recovery; headless fixture tests. Theme asset installation and shell startup recovery remain open.)
- **Module 6, slice 1 (MIME/open-with capability detection):** `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md` (headless `files-desktop-integrations`: injected-path `xdg-mime`/`gio` probing without invoking them; RFC 2045-validated MIME types; strict desktop-id grammar with `realpath` containment for symlinked entries; synthetic `mimeapps.list`/desktop-entry resolution — Default Applications with `[Added Associations]` fallback filtered by `[Removed Associations]`; structured results distinguishing invalid type, no configuration, unknown type, missing handler, and resolved handler; no handler is launched, nothing is installed, no real `$HOME`/XDG/PATH/host configuration is consulted; headless `desktop-mime` CTest target.)
- **Module 6, slice 2 (freedesktop Trash capability detection):** `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md` (headless `files-desktop-integrations`: `checkTrashDirectory()` validating `Trash/`, `files/`, `info/` with `lstat`-based symlink refusal, ownership against an injected uid, `access(W_OK|X_OK)` writability, and `statvfs` read-only/full detection; `detectTrashCapabilities()` resolving the home `Trash` first and then caller-supplied per-mount candidates, where `$topdir/.Trash` is honoured only when it is a non-symlink sticky directory owned by the uid and otherwise falls back to `.Trash-<uid>` with a recorded reason; `selectTrashForDevice()` reporting fallback candidacy (cross-device) without moving anything; strict `.trashinfo` contract — percent-encoded absolute `Path=`, real-calendar `DeletionDate=`, first-wins duplicates, 64 KiB/64-line caps, `O_NOFOLLOW` bounded reads rejecting symlinks/FIFOs/directories; fails closed without an injected uid; no Trash writes, no `trashItems()` call, no real `$HOME`/XDG/mount/Trash access; headless `desktop-trash` CTest target with 7 groups.)

**Next bounded task:** Module 6, slice 3 — archive format capability detection (libarchive-backed: which read/write formats and filters this build actually supports, bounded content sniffing without extracting, encrypted/unsupported failure modes; detection/reporting only, no extraction, no UI). The copy-ready prompt is in `docs/OMARCHY-NEXT-AGENT-PROMPT.md`. Module 6 slices 1–2 (MIME/open-with and freedesktop Trash capability detection) are implemented in `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md` and `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md`. Module 5 retains its headless archive/import/export and recovery boundary in `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`. Startup recovery is not yet called by the prototype shell, and selected-theme-asset installation is not implemented; settings UI remains Module 7 work. The `SortOptions` input boundary is already unblocked; actual group-by presentation remains later core/presentation work. Keep Module 6 separate and leave `src/` untouched.

## Remaining work (estimate)

**Snapshot: 2026-12-09, after Module 6 slice 2.** Fourteen bounded slices are
complete and approximately **21–32 remain** (about **60–70%** of the estimated
slice count). This is an effort-range estimate, not a schedule.

There is no committed timeline. Every user-facing slice still owes a parity
gate requiring Windows captures that this sandbox cannot produce. Counts are
of **bounded slices**, sized like the ones completed so far (one layer or one
screen/interaction area per slice, each with tests, a slice doc, and its own
verification run). The reference is ~149k lines of C# and 138 XAML files; the
prototype is ~10.2k lines of C++ src plus ~8.1k lines of tests, so the shape of
the work ahead is much larger than the work done.

| Module | Slices left (est.) | What is left | Notes |
|---|---|---|---|
| 3. Core behavior | 1–2 | Group-by presentation/helper and Type-column ordering | The basic `SortOptions` snapshot, sort-key selection, folder/file priority flags, and hidden-item filter boundary are in slice 3; Type ordering still depends on Module 6 |
| 4. Filesystem foundation | 0 | Complete (slices 1–4 done and wired into the prototype shell) | udisks2-style hotplug/mount/eject and background off-UI-thread enumeration belong to Modules 6/8 |
| 5. Settings and persistence | 0 | Complete for this bounded persistence milestone; shell startup recovery and theme-asset installation remain intentionally unwired/open | Slices 1–4 (inventory, Qt Core store, adapters, archive/import hardening) are implemented; see the slice-4 verification record for the native no-ICU exception and ICU/sanitizer results |
| 6. Desktop integrations | 4–6 | Portals, thumbnails, previews, archives, git columns, cloud/network (gvfs), status center | MIME/open-with and Trash capability detection done in slices 1–2; each remaining service needs its own detect/fallback contract (§5 of the architecture doc) |
| 7. Presentation modules | 12–18 | Shell chrome (toolbar, breadcrumbs, command palette), 4 layouts (Details/Grid/Cards/Column), dual-pane, sidebar sections, panes (info/preview/shelf), home widgets (5), 12 settings pages, 11 properties pages, 16 dialogs, 174 actions + keybindings, theming, localization (49 locales), accessibility | The largest module by far; every slice needs the Windows parity gate |
| 8. Hardening and release | 4–6 | Keyboard/AT-SPI audit, scaling/localization pass, performance at 10k+ items, packaging, install/update/uninstall, clean-room Omarchy test | Cannot start meaningfully before 5–7 |
| Cross-cutting | ongoing | ICU/locale verification, non-UTF-8 names, Wayland/Omarchy execution of every deferred check | User-deferred until after the migration |

**Progress ledger — how much is left:**

| | Slices |
|---|---|
| **Completed** | **14** (Module 1: 1, Module 2: 1, Module 3: 2, Module 4: 4, Module 5: 4, Module 6: 2) |
| **Remaining** | **~21–32** |
| — engineering | ~13–20 |
| — verification / hardening | ~9–13 |
| **Total scope** | **~35–46** |

By module, the remaining slices are Module 3: 1–2, Module 4: 0, Module 5: 0,
Module 6: 4–6, Module 7: 12–18, Module 8: 4–6.

**Roughly 30–40% of the slice work is done, but only a small fraction of the
*line* work:** the reference is ~149k lines of C# and 138 XAML files, and the
prototype is ~10.2k lines of C++ src plus ~8.1k lines of tests. The foundation
layers are the cheap, highly testable third of the migration; the presentation
and integration modules (Modules 6–7, ~18–26 slices of the remainder) are the
bulk of the effort and are the ones that cannot be *verified* in a sandbox.
This remains a multi-slice program, not a short final polish pass. The
presentation module alone is larger than everything completed so far combined.

**Confidence is asymmetric.** Modules 4 and 5 are the most predictable — pure
data and filesystem work, fully fixture-testable, no display needed. Modules 6
and 7 are where estimates usually slip: their acceptance criteria depend on
services and a compositor that do not exist in the sandbox, and Module 7 owes a
Windows screenshot capture that no sandbox can produce, so its slices can be
implemented but not *verified* until a real Omarchy machine runs them.

Cross-cutting debt that must be paid before release, and should not be silently
absorbed into an unrelated module:

- **Desktop/Wayland verification is deferred by user instruction** until after the
  full migration. Every UI claim is unverified until then; say so.
- The prototype fixture is a disposable temporary directory. It intentionally
  cannot browse a real filesystem even though `src/fs/` is now wired into the
  shell (`FsEntryModel` + `DirectoryWatcher` + read-only `discoverMounts()`).
  Until sandbox limits are lifted in later modules and tested on Omarchy,
  anything depending on real user files, real mounts, or Omarchy filesystems
  (btrfs/xfs birth time, `noexec`/`nosuid`, ACLs, FUSE, network paths) stays
  unverified.
- Locale collation behavior on a real Omarchy install (ICU, glibc locales) is unmeasured.

## UI/UX parity gate

Before changing a user-facing module, capture:

- the relevant C# views, controls, resources, and feature flows;
- reference screenshots for relevant states and display settings;
- layout/hierarchy, focus order, accessibility labels, keyboard shortcuts, and expected interaction results;
- empty, loading, error, permission, and other important states.

After implementation, repeat the same scenarios and compare visuals and behavior. Check mouse and keyboard paths, focus, resizing, theme, localization, high-DPI scaling, settings, and error states as applicable. A screenshot alone is insufficient. Report every difference; do not hand-wave drift as “native look and feel.”

## Verification and module completion

- Core behavior: unit tests for normal, boundary, invalid, and legacy-reference cases.
- Filesystem: temporary fixture trees for names, permissions, symlinks, hidden files, mounts, safe operations, and failures. Never test destructive actions on personal files.
- Desktop integration: tests for missing services and failures plus a real Omarchy/Wayland run.
- UI: scripted workflows where practical plus the parity gate above.
- Persistence: test preservation and migration of representative existing settings/data.

A module is complete only when its acceptance criteria pass, relevant tests are recorded, Linux behavior has been verified at the right level, dependencies and deviations are documented, and UI parity evidence exists for user-facing work. Keep changes small and leave a precise next task when stopping.
