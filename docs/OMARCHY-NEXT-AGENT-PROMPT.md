# Handoff — next Omarchy migration agent

> Updated 2026-12-09 after Module 6 slice 2, Trash capability detection.
> Fourteen bounded slices are complete; roughly 21–32 remain (an effort-range
> estimate, not a schedule). See `docs/OMARCHY-MIGRATION.md`.

## Copy-ready instruction

Continue exactly one bounded Module 6 service: **thumbnail capability
inspection**, headless and read-only, using caller-injected synthetic service
and cache inputs. Do not implement thumbnail generation, launch processes,
call portals, wire the shell, add UI, or start Module 7/8. If a different
Module 6 service is a better fit, document the substitution and reason.
Do not ask the user questions.

Work on the active branch in the latest Arena note only. Inspect `AGENTS.md`,
the migration plan, architecture decision §5, reference inventory,
`linux/README.md`, and the MIME and Trash slice reports. Keep top-level `src/`
and `linux/src/main.cpp` unchanged. Never touch real HOME, XDG directories,
user files, Trash, live mounts, or a desktop session; use injected synthetic
facts and `QTemporaryDir` fixtures. Do not run Omarchy, Hyprland or Wayland.
Keep settings archive recovery unwired until a future consumer invokes it.

Audit branch/status/base and any PR first. Recreate Qt 6.5.3 using the recipe
in `docs/OMARCHY-NAME-SORT-SLICE.md` with `-Wall -Wextra -Wpedantic`; run safe
headless baseline and post-change checks, ICU re-check, and ASan/UBSan/LSan on
new C++. Existing tests `fs-operations`, `fs-mounts`, and `fs-wiring` include
live mount access or `/dev/shm`, and `fs-watcher` probes a fixed non-fixture
path; do not run those paths under the stricter
fixture-only guardrail unless safely adapted, and report actual coverage and
counts. Static no-ICU Qt has a known `name-comparison` failure. Never claim a
full suite pass from an excluded suite. Document dependencies, security,
failure modes, source mapping, commands/results, and Omarchy/Wayland gaps.
Run `git diff --check` and scope checks, commit and push only the active branch,
and update/open its PR.

## Current state

Modules 1–2 complete; Module 3 has Group-by and Type ordering open; Module 4
slices 1–4 complete; Module 5 persistence slices 1–4 implemented (startup
recovery remains unwired and selected theme-asset installation unimplemented).
Module 6 slice 1 provides MIME/open-with detection; slice 2 provides Trash
layout and companion-info detection only. Module 7 remains a prototype shell.
No Omarchy/Wayland desktop parity is claimed. See the slice reports for actual
verification and limitations; do not reimplement completed slices.
