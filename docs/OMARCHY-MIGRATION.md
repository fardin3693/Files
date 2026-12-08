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
| 3. Core behavior | In progress — name ordering **and** non-name sort parity (Size/Date keys, name tie-break, classification) done; Type column and `SortOptions` remain as documented gaps; the path/separators/culture audit continues with the filesystem foundation (M4) | `docs/OMARCHY-NAME-SORT-SLICE.md`, `docs/OMARCHY-SORT-PARITY-SLICE.md` |
| 4. Filesystem foundation | In progress — slice 1 done: Linux path semantics, entry metadata, enumeration with structured errors (headless fixture tests). Writes/watching/mounts next; not yet wired into the shell | `docs/OMARCHY-FS-FOUNDATION-SLICE.md` |
| 5. Settings and persistence | Not started | — |
| 6. Desktop integrations | Not started | — |
| 7. Presentation modules | Shell slice only (`linux/src/main.cpp`) | `linux/README.md` |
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
this work (rebuilt environment, clean build with zero warnings, 4/5 baseline
minus the documented `-no-icu` abort, all six binaries green under ICU-enabled
Qt, B1–B10 claims checked against the code, no defects found).

**Next bounded task: Module 4, slice 2 — safe file operations with fixture
tests** (copy, move, rename, delete/trash, conflict handling, cancellation,
permission and error recovery), built on the slice-1 layer and still without
presentation wiring; then watching and mounts, then the presentation-wiring
slice. The handoff specification is in `docs/OMARCHY-NEXT-AGENT-PROMPT.md`.
Do not start Module 5, 6, or a presentation slice inside that task;
presentation parity gates still need the Windows reference capture that no
sandbox has.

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
