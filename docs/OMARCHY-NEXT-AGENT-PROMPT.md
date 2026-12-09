# Handoff prompt — next Omarchy migration agent

> **Updated:** 2026-12-09, after Module 5 slice 4 (migration/archive hardening).
> **Progress estimate:** 12 bounded slices complete; about 23–34 remain. See
> `docs/OMARCHY-MIGRATION.md` for assumptions.
> **Next bounded task:** Module 6, slice 1 — headless MIME/open-with capability
> detection (no handler launching, UI, or shell wiring).

Continue the Files → Omarchy Linux migration on the active branch named in the
latest Arena branch note. Do not switch or rename branches. Keep `src/`
untouched. Finish one bounded slice, document and verify it, then commit and push
only the active branch and update its existing PR (or open one if none exists).

## Read first

1. `AGENTS.md` — repository-wide rules and data-safety invariants.
2. `docs/OMARCHY-MIGRATION.md` — module state, parity gate, and estimate.
3. `docs/OMARCHY-ARCHITECTURE-DECISION.md` §5 — desktop integration detection
   and failure fallbacks.
4. `docs/OMARCHY-BASELINE-INVENTORY.md` — Windows open-with/MIME behaviors.
5. `linux/README.md` — prototype scope and fixture-only safety boundary.
6. `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` — completed Module 5 archive,
   import, backup, and recovery contracts.
7. `docs/OMARCHY-NAME-SORT-SLICE.md` — canonical Qt 6.5.3 and libarchive/zlib
   build recipe. `/tmp` artifacts do not persist between sessions.

## Current state

- Modules 1–2 are complete; Module 3 still has Group-by presentation and Type
  ordering open. Module 4 slices 1–4 are complete.
- Module 5 persistence slices 1–4 have implementation reports: settings
  inventory, `SettingsStore`, typed preference adapters, and bounded ZIP
  import/export with Config backups, a durable journal, deterministic
  `SettingsStore` merge order, and roll-forward recovery.
- The archive boundary is headless. `linux/src/main.cpp` does not construct
  settings stores or call `recoverSettingsArchiveTransactions()`; a future
  shell/settings-consumption slice must recover before reading affected stores.
  Selected theme assets can be explicitly exported and safely named, but their
  installation is not implemented. No import/export UI exists.
- Module 6 desktop integrations have not started. Module 7 remains a prototype
  shell. No Omarchy, Hyprland, or Wayland execution is claimed.

## Step 0 — verification and audit gate

Before changing code:

1. Recreate the prescribed Qt 6.5.3 + libarchive + zlib environment using the
   recipe in `docs/OMARCHY-NAME-SORT-SLICE.md`; do not invent a second toolchain.
2. Build Release with `-Wall -Wextra -Wpedantic` and resolve new project
   warnings. Run native CTest and report the known `-no-icu` collation
   limitation honestly. With 13 targets, the expected baseline is **12/13**
   native and **13/13** with `linux/tools/icu-recheck.py` when the only native
   failure remains `name-comparison`.
3. Run `settings-store-test` (14 groups), `settings-adapters-test` (7 groups),
   and `settings-archive-test` (12 groups) with ASan + UBSan + LSan. Use the
   recorded sanitizer CMake pattern in the Module 5 slice reports.
4. Check `git diff <base> -- src/` is empty and `linux/src/main.cpp` is
   unchanged. Never test against real `$HOME`, XDG directories, user files,
   Trash, mounts, or desktop services; use synthetic values and disposable
   `QTemporaryDir` roots.

Current-session build, native/ICU tests, and sanitizer evidence is recorded in
`docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`; re-run it because `/tmp` is ephemeral.

## Bounded task — Module 6, slice 1: MIME/open-with capability detection

Build a headless detection boundary based on architecture decision §5 and the
reference behavior. Detect availability of `xdg-mime` and `gio`, inspect only
caller-injected `mimeapps.list`/environment roots, and return structured
capability and “no handler” diagnostics. Keep the fallback behavior explicit:
use a default handler when available; otherwise report the missing handler and
an install hint. Do not launch an application or execute a handler in this
slice.

Fixture-only tests should cover injected executable search paths, missing
commands, synthetic MIME associations, malformed desktop-entry references,
unknown MIME values, and failure diagnostics. Do not inspect the sandbox's real
user MIME database or read a real user's files. Do not add shell wiring, a
Settings UI, portal invocation, or changes under `src/`.

## Deliverables and done criteria

- Small C++17/Qt Core detection service with structured results and headless
  CTest coverage; zero new compiler warnings.
- A slice report recording reference behavior, dependency/license/build impact,
  security boundary, failure behavior, verification, and unverified Omarchy
  behavior.
- Update `linux/README.md`, `docs/OMARCHY-MIGRATION.md`, this handoff, and any
  inventory status that has genuinely changed. Update `AGENTS.md` only if a
  repository-wide invariant changes.
- Inspect `git diff --check`; commit/push only the active branch; update or open
  its PR. Report limitations rather than claiming desktop parity.
