# Handoff prompt — next Omarchy migration agent

> **Updated:** 2026-12-09, after implementation and verification of Module 6,
> slice 1.
> **Current estimate:** 13 bounded slices complete; about 22–33 remain. This is
> an effort-range estimate, not a schedule. Breakdown and assumptions are in
> `docs/OMARCHY-MIGRATION.md`.
> **Next task:** Module 6, slice 2 — Trash spec capability detection (freedesktop
> Trash availability/detection only; no moving files to Trash, no UI). Do not add
> launchers, portals, or Module 7/8 behavior.
>
> To use: paste everything under **Copy-ready instruction** into the next agent;
> it is self-contained and does not need to be re-summarized.

## Copy-ready instruction

Continue the Files → Omarchy Linux migration by completing exactly one bounded
slice: **Module 6, slice 2 — Trash spec capability detection**. Do not ask
the user questions; use the best judgment within the constraints below and
record unresolved assumptions instead of expanding scope. (If you find that a
different Module 6 service is a better fit, record the substitution and its
reason in the slice doc, but complete exactly one service.)

**Mandatory guardrails**

- Work only on the current branch named in the latest Arena branch note. Never
  switch, create, rename, or push another branch. Commit and push only the
  active branch, then update its existing PR or open one if none exists.
- Keep top-level `src/` and `linux/src/main.cpp` unchanged. Do not disconnect or
  alter the C# reference.
- Do not add UI, shell wiring, handler launching, portal calls, Trash writes,
  package installation, or Module 7/8 behavior. This slice only detects and
  reports freedesktop Trash capabilities and failure modes.
- Tests may use only synthetic data, injected environment/data roots,
  in-memory models, and disposable `QTemporaryDir` fixtures. Never inspect or
  modify real `$HOME`, `XDG_DATA_HOME`, or `XDG_CONFIG_HOME`; never create,
  move, purge, or restore items in a real Trash; never touch real mounts,
  user files, or a live desktop session. Do not execute Omarchy, Hyprland,
  or Wayland.
- Preserve existing behavior unless source evidence requires a documented
  difference. Do not claim desktop parity from headless tests.

**Read before implementation**

1. `AGENTS.md` and the latest Arena branch/status note.
2. `docs/OMARCHY-MIGRATION.md` for module state, estimate, and parity gate.
3. `docs/OMARCHY-ARCHITECTURE-DECISION.md` §5 for optional desktop-service
   detection, dependency choices, and failure fallbacks.
4. `docs/OMARCHY-BASELINE-INVENTORY.md` for reference Recycle Bin/Trash behavior.
5. `linux/README.md` for the current prototype boundary and test policy.
6. `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` for current dependency/build/test
   conventions and the rule that settings recovery remains unwired until a
   future caller consumes those stores.
7. `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md` for the Module 6 injection-roots
   boundary pattern to reuse, and `docs/OMARCHY-FS-OPERATIONS-SLICE.md` for the
   existing `trashItems()` freedesktop-Trash pre-validation behavior this slice
   must describe, not duplicate or alter.

**Step 0 — audit and verification gate**

- Confirm the current branch, working tree, baseline commit, and any existing
  PR. Review the relevant reference behavior and the current Linux architecture
  before editing.
- Recreate the prescribed Qt 6.5.3 verification toolchain from
  `docs/OMARCHY-NAME-SORT-SLICE.md`; `/tmp` artifacts do not persist between
  sessions. Use the project warning flags (`-Wall -Wextra -Wpedantic`).
- Build and run native CTest plus the ICU re-check. Report actual counts. The
  current baseline is 13/14 native because static `-no-icu` Qt cannot satisfy
  the locale-dependent `name-comparison` test; the ICU-enabled baseline is
  14/14. Do not describe the native suite as fully passing if that exception
  remains.
- For new C++, build/run the relevant tests under ASan + UBSan + LSan and
  record actual outcomes.
- Check `git diff <base> -- src/` is empty and verify `linux/src/main.cpp` has
  not changed. Use only the synthetic/disposable test roots specified above.

**Bounded implementation scope**

Create a small headless C++17/Qt Core capability boundary for the freedesktop
Trash specification that:

- Detects, without writing anything, whether a usable freedesktop Trash
  location is configured for a supplied data root (caller-injected roots;
  never the real `$HOME`, `XDG_DATA_HOME`, or host trash): the `Trash`
  directory layout (`files/`/`info/`), permissions, and the `.trashinfo`
  companion-file contract. Report per-item failure modes (read-only file
  system, missing fsck-capable storage, `$topdir/.Trash` ownership rules,
  cross-device moves, full volumes) following the spec's own ordering:
  `$XDG_DATA_HOME/Trash` first, then per-mount `.Trash-$uid`/`.Trash` roots.
- Returns structured results that distinguish available/unavailable Trash,
  per-mount fallback candidacy (not performed), and I/O/permission
  diagnostics. Never move, delete, purge, or restore anything; never touch a
  real Trash; never call `trashItems()`.
- Treat all paths and mount information as untrusted input; validate
  boundaries and never execute content. Avoid adding dependencies unless their
  maintenance, license, API/security posture, and build impact are documented.

**Tests**

Fixture-only tests should cover usable/missing/unwritable synthetic Trash
roots, `.trashinfo`-style round-trip fixtures (written and read back by the
test, never by the module), per-mount candidate diagnostics, and useful
failure output. Add further cases where the audit finds concrete security or
parsing boundaries. Register the target with CTest and keep it headless. Do
not add private Qt APIs or shell-command execution, and do not claim Trash
works on any real system.

**Deliverables and completion criteria**

- The focused detection service and headless fixture tests compile with no new
  project warnings and pass under the required sanitizer configuration.
- A slice report documents reference audit, design and dependency evaluation,
  trust/security boundary, failure behavior, test commands/results, and what
  remains unverified on Omarchy/Wayland.
- Update `linux/README.md`, `docs/OMARCHY-MIGRATION.md`, this handoff, and other
  status/inventory files only where their current facts change. Update
  `AGENTS.md` only if a repository-wide rule or verified baseline changes.
- Run `git diff --check`, verify the scope boundaries, then commit/push only the
  active branch and update/open its PR. Report incomplete checks and limitations
  honestly.

## Current project state

- Modules 1–2 are complete. Module 3 still has Group-by presentation and
  Type-column ordering open. Module 4 slices 1–4 are complete.
- Module 5 slices 1–4 have implementation reports. The slice-4 Release build
  passed; the four sanitized targets (settings-store, settings-adapters,
  settings-archive, desktop-mime) all pass ASan + UBSan + LSan. Archive
  recovery remains a headless API and is not called from
  `linux/src/main.cpp`; a future shell/settings-consumption slice must recover
  before reading affected stores. Selected theme-asset installation and
  import/export UI remain unimplemented.
- Module 6 slice 1 (headless MIME/open-with capability detection) is
  implemented and verified in `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`: injected
  `xdg-mime`/`gio` probing (never invoked), RFC 2045 MIME validation, strict
  desktop-id grammar with realpath containment, synthetic `mimeapps.list`
  resolution with `[Added]` fallback and `[Removed]` filtering, structured
  results, no handler launching, no install, no shell wiring. Native CTest
  was 13/14 with only the documented `-no-icu` `name-comparison` exception;
  the ICU re-check was 14/14. No Omarchy, Hyprland, or Wayland runtime
  verification is claimed. At the time this handoff was written, PR #16
  carrying that slice was still open; do not re-implement it.
- Module 7 remains a prototype shell. No Omarchy, Hyprland, or Wayland runtime
  verification is claimed.

## Remaining-work estimate

The current plan estimates **about 22–33 bounded slices remaining**: Module 3
(1–2), Module 4 (0), Module 5 (0 for the persistence milestone), Module 6
(5–7), Module 7 (12–18), and Module 8 (4–6). The estimate separates roughly
13–20 engineering slices from 9–13 verification/hardening slices. It is a
rough scope estimate, not a timeline; cross-cutting Omarchy/Wayland verification
and future shell recovery/theme-asset decisions remain explicit open work. See
`docs/OMARCHY-MIGRATION.md` for the full basis and caveats.
