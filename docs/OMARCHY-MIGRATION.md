# Omarchy Linux migration plan

## Goal and guardrails

Bring Files to Omarchy Linux in small, testable modules. The current application in `src/` is the behavioral and visual reference. The implementation language and GUI/runtime are intentionally undecided; select them only after documenting the existing UI and evaluating viable options.

**Preserve the existing UI/UX and feature set.** Keep the same screens, hierarchy, layout, controls, visual style, navigation, keyboard behavior, settings, localization, and interaction states. The inner core and platform layers may change. Do not redesign, simplify, remove, or silently alter features. Where Linux requires a user-visible difference, document the reason and impact, seek approval for meaningful compromises, and implement the closest equivalent experience.

Do not remove or disconnect the current C# reference during the migration. No module is done merely because it builds.

## Target environment

Primary target: Omarchy Linux, including its Arch Linux base and Hyprland/Wayland desktop. Verify desktop-dependent behavior on Omarchy or document the exact substitute and its limitations. Do not assume all installations have the same optional packages or services. Detect portals, MIME handlers, thumbnailers, archive backends, and other integrations; define safe fallback/error behavior.

Support for other distributions, desktop environments, X11, or architectures is not implied. Confirm scope before promising it. Record distro/version, architecture, session, service versions, test commands, and results for environment-sensitive work.

## Modular sequence

Work one bounded module at a time. Dependencies and acceptance criteria must be explicit; modules can run in parallel only when their boundaries and ownership do not overlap.

1. **Baseline inventory — first task.** Catalog screens, controls, features, user workflows, shortcuts, settings and defaults, themes, localization, data formats, and Windows-specific dependencies. Capture reproducible reference screenshots and interaction states at known window size, scale, theme, and locale. Create a parity/acceptance checklist. This is documentation and inspection only; do not change app UI or behavior.
2. **Architecture decision.** Compare implementation language, GUI/runtime, and layering using the inventory. Evaluate fidelity, text shaping, accessibility, keyboard/focus behavior, responsiveness, theming, localization, Wayland/Hyprland integration, maintainability, packaging, and testability. Prototype narrowly. Record tradeoffs and ask the user when the choice materially affects scope or experience. Do not begin a broad UI rewrite first.
3. **Core behavior.** Port or replace pure rules with tests against reference behavior. Revisit Windows assumptions such as path casing, drive roots, separators, sorting, and culture; do not carry them into Linux without evidence.
4. **Filesystem foundation.** Define Linux path/metadata/permission behavior, symlinks, hidden files, mounts, enumeration, watching, and safe file operations. Test with temporary fixtures, including errors and recovery. Account for Linux filename and case-sensitivity semantics.
5. **Settings and persistence.** Inventory current keys, types, defaults, and existing user data. Choose compatible storage and a safe migration strategy. Migrations must be tested, atomic where possible, and must not overwrite user data without protection.
6. **Desktop integrations and feature services.** Migrate MIME/open-with, trash, portals, thumbnails, previews, archives, cloud/provider features, and other services as separate modules. Record optional dependencies, failure behavior, permissions, and parity status for each.
7. **Presentation modules.** Recreate the current shell and views using the selected architecture. Work screen/control/interaction slice by slice. Compare the Linux implementation with the reference after each slice; preserve all features, states, and access paths.
8. **Hardening and release.** Validate keyboard and accessibility behavior, localization, resizing/scaling, performance, data safety, packaging, clean installation, launch/update/uninstall behavior, and required permissions on Omarchy.

The first task is the baseline inventory. Do not skip directly to app-shell implementation.

## Current stage

| Module | State | Doc |
|---|---|---|
| 1. Baseline inventory | Done (documentation only) | `docs/OMARCHY-BASELINE-INVENTORY.md` |
| 2. Architecture decision | Done — **C++17 + Qt6 Widgets, Omarchy only** | `docs/OMARCHY-ARCHITECTURE-DECISION.md` |
| 3. Core behavior | In progress — name ordering **and** non-name sort parity (Size/Date keys, name tie-break, classification) done; Type column, `SortOptions`, and grouping remain as documented gaps, blocked on Modules 5/6 | `docs/OMARCHY-NAME-SORT-SLICE.md`, `docs/OMARCHY-SORT-PARITY-SLICE.md` |
| 4. Filesystem foundation | In progress — slices 1–2 done: Linux path semantics, entry metadata, enumeration with structured errors, and safe file operations (copy, move/rename, trash vs permanent delete, conflict policies, cancellation, containment) with headless fixture tests. Watching/mounts + shell wiring next; not yet wired into the shell | `docs/OMARCHY-FS-FOUNDATION-SLICE.md`, `docs/OMARCHY-FS-OPERATIONS-SLICE.md` |
| 5. Settings and persistence | Not started | — |
| 6. Desktop integrations | Not started | — |
| 7. Presentation modules | Shell slice only (`linux/src/main.cpp`, `QFileSystemModel`-based; not yet on `src/fs/`) | `linux/README.md` |
| 8. Hardening and release | Not started | — |

**Module 3 continuation (sort parity) is implemented** (commit `fa74f1f`,
pushed). Decisions, the B1–B10 checklist results, and the verification matrix
(static `-no-icu` Qt plus an ICU-enabled re-check) are recorded in
`docs/OMARCHY-SORT-PARITY-SLICE.md`.

**Module 4, slice 1 is implemented** (filesystem foundation: Linux path
semantics, entry metadata from `lstat()`/`stat()`, non-recursive enumeration
with structured directory and per-entry errors). Its design decisions, B1–B7
results, and verification matrix are in `docs/OMARCHY-FS-FOUNDATION-SLICE.md`,
whose §0 also records the **step-0 review of the sort-parity slice** that gated
this work (rebuilt environment, clean build with zero warnings, 5/6 baseline
minus the documented `-no-icu` abort, all six binaries green under ICU-enabled
Qt, B1–B10 claims checked against the code, no defects found).

**Module 4, slice 2 is implemented** (safe file operations in
`linux/src/fs/file_operations.{h,cpp}`: copy, move/rename with `RENAME_NOREPLACE`
and cross-device `EXDEV` copy-then-delete fallback, separate freedesktop Trash vs
permanent delete entry points, explicit conflict policies without silent
overwrite, cancellation + partial-cleanup state reporting, and symlink-aware
containment guards). Its design decisions, B1–B7 results, and verification
matrix are in `docs/OMARCHY-FS-OPERATIONS-SLICE.md`, whose §0 also records the
**step-0 review of slice 1** (including fixing a latent `existsNoFollow` broken-symlink
bug in `entry_metadata.cpp`).

**Next bounded task: Module 4, slice 3 — filesystem watching and mounts/volumes
with fixture tests** (directory watching with event coalescing and overflow /
move / deletion recovery, plus Linux mount/volume discovery and pseudo-filesystem
filtering), built on slices 1–2 and still without presentation wiring. The
handoff specification is in `docs/OMARCHY-NEXT-AGENT-PROMPT.md`. Do not start
Module 5, 6, or a presentation slice inside that task; presentation parity gates
still need the Windows reference capture that no sandbox has.

## Remaining work (estimate)

An estimate, not a schedule: the migration has no committed timeline, the
sandbox cannot verify any desktop claim, and every user-facing slice still owes
a parity gate that needs a Windows capture no sandbox has. Counts are of
**bounded slices**, sized like the ones completed so far (one layer or one
screen/interaction area per slice, each with tests, a slice doc, and its own
verification run). The reference is ~149k lines of C# and 138 XAML files; the
prototype is ~3.5k lines of C++ src plus ~3.7k lines of tests, so the shape of
the work ahead is much larger than the work done.

| Module | Slices left (est.) | What is left | Notes |
|---|---|---|---|
| 3. Core behavior | 2–3 | Type column ordering; `SortOptions`/grouping toggles once settings exist; grouping helper (`GroupingHelper`) for the Group-by modes | Blocked on Modules 5/6 respectively, not on effort |
| 4. Filesystem foundation | 2–3 | Slice 3 file watching (inotify + coalescing) and mounts/volumes (`QStorageInfo`, `/proc/self/mountinfo`, removable media); wiring the layer into the shell | Slice 3 is specified and ready to start |
| 5. Settings and persistence | 3–4 | Key inventory + types/defaults; storage format; atomic migration/backup of existing user data; export/import; folder overrides | Gates Type/SortOptions and most of Module 7 |
| 6. Desktop integrations | 6–8 | Trash spec, MIME/open-with, portals, thumbnails, previews, archives, git columns, cloud/network (gvfs), status center | Each service needs its own detect/fallback contract (§5 of the architecture doc) |
| 7. Presentation modules | 12–18 | Shell chrome (toolbar, breadcrumbs, command palette), 4 layouts (Details/Grid/Cards/Column), dual-pane, sidebar sections, panes (info/preview/shelf), home widgets (5), 12 settings pages, 11 properties pages, 16 dialogs, 174 actions + keybindings, theming, localization (49 locales), accessibility | The largest module by far; every slice needs the Windows parity gate |
| 8. Hardening and release | 4–6 | Keyboard/AT-SPI audit, scaling/localization pass, performance at 10k+ items, packaging, install/update/uninstall, clean-room Omarchy test | Cannot start meaningfully before 5–7 |
| Cross-cutting | ongoing | ICU/locale verification, non-UTF-8 names, Wayland/Omarchy execution of every deferred check | User-deferred until after the migration |

**Size estimate:** roughly **30–45 bounded slices** remain — of the order of 20
slices of engineering plus 10–15 of verification/hardening. At the pace of the
last two sessions (one slice each, including the review gate and the environment
rebuild) that is dozens of sessions, not a few. The presentation module alone is
larger than everything completed so far combined.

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
- The prototype fixture is a disposable temporary directory. It cannot browse a real
  filesystem. The filesystem foundation layer now exists and is fixture-tested, but it
  is **not wired into the shell**, so anything depending on real user files, real
  mounts, or Omarchy filesystems (btrfs/xfs birth time, `noexec`/`nosuid`, ACLs, FUSE,
  network paths) stays unverified.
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
