# Handoff prompt — next Omarchy migration agent

> **Updated:** 2026-12-09, after implementation and verification of Module 5,
> slice 4.
> **Current estimate:** 12 bounded slices complete; about 23–34 remain. This is
> an effort-range estimate, not a schedule. Breakdown and assumptions are in
> `docs/OMARCHY-MIGRATION.md`.
> **Next task:** Module 6, slice 1 — headless MIME/open-with capability
> detection. Do not launch handlers or add UI/shell wiring.

## Copy-ready instruction

Continue the Files → Omarchy Linux migration by completing exactly one bounded
slice: **Module 6, slice 1 — MIME/open-with capability detection**. Do not ask
the user questions; use the best judgment within the constraints below and
record unresolved assumptions instead of expanding scope.

### Mandatory guardrails

- Work only on the current branch named in the latest Arena branch note. Never
  switch, create, rename, or push another branch. Commit and push only the
  active branch, then update its existing PR or open one if none exists.
- Keep top-level `src/` and `linux/src/main.cpp` unchanged. Do not disconnect or
  alter the C# reference.
- Do not add UI, shell wiring, handler launching, portal calls, MIME service
  installation, or Module 7/8 behavior. This slice only detects and reports
  capabilities and resolves a default-handler association when present.
- Tests may use only synthetic data, injected environment/executable roots,
  in-memory models, and disposable `QTemporaryDir` fixtures. Never inspect or
  modify real `$HOME`, XDG settings, user `mimeapps.list`, desktop entries,
  user files, mounts, Trash, or a live desktop session. Do not execute Omarchy,
  Hyprland, or Wayland.
- Preserve existing behavior unless source evidence requires a documented
  difference. Do not claim desktop parity from headless tests.

### Read before implementation

1. `AGENTS.md` and the latest Arena branch/status note.
2. `docs/OMARCHY-MIGRATION.md` for module state, estimate, and parity gate.
3. `docs/OMARCHY-ARCHITECTURE-DECISION.md` §5 for optional desktop-service
   detection, dependency choices, and failure fallbacks.
4. `docs/OMARCHY-BASELINE-INVENTORY.md` for reference MIME/open-with behavior.
5. `linux/README.md` for the current prototype boundary and test policy.
6. `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` for current dependency/build/test
   conventions and the rule that settings recovery remains unwired until a
   future caller consumes those stores.

### Step 0 — audit and verification gate

- Confirm the current branch, working tree, baseline commit, and any existing
  PR. Review the relevant reference behavior and the current Linux architecture
  before editing.
- Recreate the prescribed Qt 6.5.3 verification toolchain from
  `docs/OMARCHY-NAME-SORT-SLICE.md`; `/tmp` artifacts do not persist between
  sessions. Use the project warning flags (`-Wall -Wextra -Wpedantic`).
- Build and run native CTest plus the ICU re-check. Report actual counts. The
  current baseline is 12/13 native because static `-no-icu` Qt cannot satisfy
  the locale-dependent `name-comparison` test; the ICU-enabled baseline is
  13/13. Do not describe the native suite as fully passing if that exception
  remains.
- For new C++, build/run the relevant tests under ASan + UBSan + LSan and
  record actual outcomes.
- Check `git diff <base> -- src/` is empty and verify `linux/src/main.cpp` has
  not changed. Use only the synthetic/disposable test roots specified above.

### Bounded implementation scope

Create a small headless C++17/Qt Core capability boundary that:

- Detects whether `xdg-mime` and `gio` are available using caller-injected
  executable search paths; do not invoke either command.
- Reads only caller-injected synthetic `mimeapps.list` and desktop-entry roots
  to resolve a default handler for a supplied MIME type. No implicit lookup of
  the current user's home, XDG directories, or host desktop configuration.
- Returns structured results that distinguish available tools, a resolved
  default handler, unknown/unsupported MIME types, missing handlers, malformed
  associations, and I/O/parse diagnostics. Keep an install hint advisory; do
  not install packages or run the handler.
- Treat MIME types and desktop-entry references as untrusted input. Validate
  boundaries and reject malformed references without path traversal or
  executing content. Avoid adding dependencies unless their maintenance,
  license, API/security posture, and build impact are documented.

Fixture-only tests should cover available/missing injected executables,
synthetic default associations, malformed desktop-entry references, unknown
MIME types, and useful failure diagnostics. Add further cases where the audit
finds concrete security or parsing boundaries. Register the target with CTest
and keep it headless. Do not add private Qt APIs or shell-command execution.

### Deliverables and completion criteria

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
  passed; native CTest was 12/13 due only to the documented static no-ICU
  collation limitation, ICU CTest was 13/13, and the three settings targets
  passed ASan + UBSan + LSan. Archive recovery remains a headless API and is not
  called from `linux/src/main.cpp`; a future shell/settings-consumption slice
  must recover before reading affected stores. Selected theme-asset installation
  and import/export UI remain unimplemented.
- Module 6 has not started. Module 7 remains a prototype shell. No Omarchy,
  Hyprland, or Wayland runtime verification is claimed.

## Remaining-work estimate

The current plan estimates **about 23–34 bounded slices remaining**: Module 3
(1–2), Module 4 (0), Module 5 (0 for the persistence milestone), Module 6
(6–8), Module 7 (12–18), and Module 8 (4–6). The estimate separates roughly
14–21 engineering slices from 9–13 verification/hardening slices. It is a
rough scope estimate, not a timeline; cross-cutting Omarchy/Wayland verification
and future shell recovery/theme-asset decisions remain explicit open work. See
`docs/OMARCHY-MIGRATION.md` for the full basis and caveats.
