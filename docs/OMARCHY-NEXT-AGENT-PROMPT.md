# Handoff — next Omarchy migration agent

> Updated 2026-12-09, after Module 6 slice 3 (thumbnail detection).
> **Next task:** repair the confirmed MIME desktop-entry containment blocker.
> Approximate remaining work: **21–32 bounded slices**, not a schedule; this
> range includes a slot for the newly discovered blocker. See the migration plan.

## Copy-ready instruction

Complete exactly one bounded slice: **harden MIME desktop-entry root
containment**. Do not ask questions; record assumptions and do not start UI,
portal, release, or launcher work. The latest Arena branch note determines the
active branch and status, not any historical branch in these documents.

### Step 0

Read `AGENTS.md`, `docs/OMARCHY-MIGRATION.md`, `linux/README.md`,
`docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`, and
`docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md`, especially the concrete audit
finding: `readDesktopEntry` rejects final symlink escapes but an intermediate
symlink in a slash-containing ID can traverse outside an injected root.
Reproduce with only `QTemporaryDir` fixtures. Review the existing MIME tests,
API contracts and trust boundaries before choosing a fix. Record branch,
status, base and PR, and run the safe baseline **before edits**.

### Scope and safety

- Keep top-level `src/` and `linux/src/main.cpp` unchanged. Do not switch,
  create, rename or push a different branch. Never overwrite user changes.
- Remediate intermediate and final symlink containment with descriptor-relative
  operations or another rigorously justified approach. Preserve legitimate
  behavior where safe; document any deliberately stricter compatibility
  decision. Handle races, roots, file types and limits explicitly. Avoid
  introducing a launch or treating results as operation authorization.
- No ambient HOME/XDG/PATH, real desktop configuration, personal files, real
  Trash or cache, live mounts, desktop sessions, Omarchy, Hyprland or Wayland.
  All test processes use disposable HOME/XDG roots; all fixtures are temporary.
  Do not alter settings archive recovery until a future consumer is ready.
- No new dependencies without documenting necessity, maintenance, license,
  API/security posture and build impact.

### Verification and deliverables

Recreate the Qt 6.5.3 toolchain using the recipe in
`docs/OMARCHY-NAME-SORT-SLICE.md`, but unpack tools directly; do not run its
`pip install`, install packages, or use an unfiltered CTest. Exclude
`fs-operations`, `fs-mounts`, `fs-wiring`, and `fs-watcher`:
`-E '^(fs-operations|fs-mounts|fs-wiring|fs-watcher)$'`. For ICU, use `-k`
or a temporary helper copy with an explicit exclusion and correct repo root.
Run filtered native and ICU baselines before edits and rerun after; report
counts, failures and skips. Last slice: native 11/12 (known no-ICU collation
failure), ICU 12/12 with one chown skip; four excluded. These are historical,
not full-suite passes. Exercise modified security code with ASan + UBSan + LSan,
noting dependency instrumentation. Add fixtures for intermediate/final and
raced symlinks, malformed roots, non-regular inputs, permissions and diagnostics.
Do not claim untested race or denial coverage.

Write a slice report with prior audit, decisions, exact commands/results,
security limits and unverified desktop behavior. Update migration plan,
README and this handoff; update AGENTS only for verified baseline or lasting
rules. Run `git diff --check` and verify `git diff <base> -- src/ linux/src/main.cpp`
is empty; commit and push only the active branch and update its existing PR or
open one if needed. Report limitations honestly.

## Current state

Modules 1–2 complete; Module 3 has Group-by presentation and Type ordering
open; Module 4 slices 1–4 complete; Module 5 persistence slices 1–4 exist but
startup recovery is unwired and theme-asset installation is open. Module 6
slices 1–3 are headless MIME, Trash and thumbnail capability detection, not
shell integrations or thumbnail generation. MIME containment needs remediation
before a security-sensitive consumer. Module 7 remains a prototype. No
Omarchy/Wayland, thumbnail generation, or Windows screenshot parity is claimed.
Fifteen slices are implemented. Estimates are low confidence and exclude
separately sizing the deferred settings integration.
