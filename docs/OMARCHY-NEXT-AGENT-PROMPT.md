# Handoff — next Omarchy migration agent

> Updated: 2026-12-09, after Module 6 slice 4 (MIME containment) was
> completed on this branch and pushed to PR #21.
> **Next task:** Module 6, slice 5 — Trash operations/restore: turn the
> read-only Trash capability detection into bounded, fixture-tested restore
> and explicit purge operations against injected roots.
> **Remaining:** about **20–31 bounded slices** (~55–65% of the estimated
> count). Low-confidence planning range, not a schedule; see the breakdown at
> the end of this file and `docs/OMARCHY-MIGRATION.md`.
>
> The latest Arena branch note — not any branch named here — defines the active
> branch and its status. Read this file top to bottom before editing.

## Copy-ready instruction

Continue the Files → Omarchy Linux migration with exactly **one** bounded
slice: **Module 6, slice 5 — Trash operations/restore**. Do not ask the user
questions; use best judgment and record unresolved assumptions. Do not
substitute a different service. Do not start presentation, portal, launcher,
thumbnail, archive, git, release, or packaging work.

### Step 0 — audit and baseline before any edit

1. Read `AGENTS.md`, the latest Arena branch note, `docs/OMARCHY-MIGRATION.md`,
   architecture decision §4–§5, and `linux/README.md`.
2. Read `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md` (the detection contract:
   `Available` is not authorization, `.trashinfo` paths are display data,
   shared `.Trash/$uid` precedes `.Trash-$uid`), `docs/OMARCHY-FS-OPERATIONS-SLICE.md`
   (the existing `trashItems()`/`deleteItemsPermanently()` split and the
   Qt 6.5 empty-`QDir` guard), and the Delete/Recycle Bin rows of
   `docs/OMARCHY-BASELINE-INVENTORY.md`. Then read
   `linux/src/integrations/trash_capability.{h,cpp}`,
   `linux/src/fs/file_operations.{h,cpp}` (trash-related parts),
   `linux/tests/trash_capability_test.cpp`, and the trash-related parts of
   `linux/tests/fs_operations_test.cpp` in full.
3. Confirm current behavior with disposable `QTemporaryDir` fixtures only:
   `trashItems()` can move an item into an injected Trash layout, but
   **nothing in the repository can restore an item back out of Trash or
   purge a Trash**, and `trash_capability` never mutates. Restore/empty are
   the missing operations; record what each existing entry point does and
   does not guarantee.
4. Record the branch, clean/dirty status, base commit, and any existing PR.
   Run the fixture-safe baseline checks in "Verification" before editing. Do
   not overwrite pre-existing user work.

### Bounded implementation

- Add a headless, Qt Core + POSIX **operations** boundary for Trash
  (suggested: `linux/src/integrations/trash_operations.{h,cpp}` with a new
  fixture-only CTest target) so the four excluded legacy targets and
  `fs/file_operations.cpp` stay untouched. If a safe adaptation of existing
  code is genuinely required, document exactly why; do not silently widen
  scope.
- **Restore** per [freedesktop Trash Specification 1.0](https://specifications.freedesktop.org/trash/1.0/)
  §4/§6: locate the item under an injected root (`files/` plus matching
  `info/*.trashinfo`), validate the companion (size cap, no-follow open,
  regular single-link file, path must resolve back to the trashed name),
  move the file back with `rename(2)` on the same device (structured error
  on `EXDEV`, never a silent copy), remove the `.trashinfo` only after the
  move succeeded, and apply the default `ConflictPolicy::Fail` at the
  destination — never overwrite an existing file. A failed restore leaves
  the Trash item intact; report structured diagnostics and never a
  partial success.
- **Purge/empty** only as a separate, explicitly named entry point that
  deletes *already-trashed* items inside injected roots, with no fallback
  path into normal filesystem items. Keep `trashItems()`,
  `deleteItemsPermanently()`, restore, and purge as four distinct entry
  points; nothing may call purge implicitly, and no permanent-delete
  fallback may ever be added to trashing (architecture §5, `AGENTS.md`).
- Keep the detection contract intact: `Available`/`.trashinfo` output from
  `trash_capability` stays advisory — the operations layer revalidates
  everything itself at operation time. Caller-injected roots only: no
  `$HOME`, no `XDG_*`, no `PATH`, no host Trash, no mount guessing.
  Preserve first-wins/spec ordering (`.Trash/$uid` before `.Trash-$uid`),
  bounded reads, and the existing diagnostic vocabulary unless a change is
  required for security; then update the header docs and report it.
- Do not execute, launch, install, or configure anything; do not make any
  result an authorization token; do not wire new UI or calls into
  `linux/src/main.cpp`; leave top-level `src/` untouched; do not change
  Trash *detection*, MIME, thumbnail, settings, or shell behavior.
- Bound component counts, total path lengths, and encoded sizes; reject
  empty components, `.`/`..`, absolute/root-escaping ids, NULs, symlinked
  components, and non-regular leaves with structured diagnostics. Prefer
  descriptor-relative `openat`/`renameat` walks with `O_NOFOLLOW` over
  path-string checks — the same mechanism documented in
  `docs/OMARCHY-MIME-CONTAINMENT-SLICE.md`, including its honest residual
  TOCTOU statement (consumers revalidate at use time).

### Verification

- Toolchain: rebuild the disposable Qt 6.5.3 setup from
  `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
  environment". Download and **unpack** tools; never run the recipe's
  `pip install`, never install system packages, never run an unfiltered CTest.
  `/tmp` does not persist between sessions.
- Set `HOME` and all `XDG_*_HOME` to disposable fixtures for every test run.
  Keep `QT_QPA_PLATFORM=offscreen` for widget tests. Never point anything at
  a real home directory, desktop configuration, Trash, cache, or mount table.
- Native subset:
  `ctest --test-dir <build> -E '^(fs-operations|fs-mounts|fs-wiring|fs-watcher)$'`.
  `fs-operations` uses `/dev/shm`, `fs-mounts`/`fs-wiring` read live mounts, and
  `fs-watcher` probes a fixed non-fixture path; these stay excluded unless
  safely adapted. This is not a full-suite pass.
- ICU re-check: `python3 linux/tools/icu-recheck.py`, or a temporary copy with
  the repository root pinned to this checkout and the same four targets
  excluded. Report exact counts and skips.
- Historical reference (re-run, do not cite as current): native **11/12** with
  the known static no-ICU `name-comparison` failure; ICU **12/12** with one
  existing sandbox `chown` skip; four targets excluded; 16 test executables
  with zero project warnings. Your new test target will grow these
  denominators — record both the pre-edit baseline and the post-change
  numbers, with skips stated explicitly.
- Run the modified/added C++ under **ASan + UBSan + LSan** with
  `-g -O1 -fno-omit-frame-pointer`, and report whether dependencies (static Qt)
  were instrumented. Compile with `-Wall -Wextra -Wpedantic`; no project
  warnings allowed.
- New tests must cover: successful restore from home Trash and from both
  per-mount layouts; destination collision (`Fail`, never overwrite);
  missing/oversized/malformed/lying `.trashinfo`; symlinked and non-regular
  Trash entries; wrong-uid/unsafe-mode Trash directories (print a skip when
  `euid == 0` rather than claiming an untested denial); EXDEV/structured
  failure with the Trash item left intact; purge confined to injected roots
  with an item outside untouched; unchanged metadata for untouched items;
  and the four-entry-point separation. Races must be described as
  designed-for, not proven.

### Deliverables

- Code plus fixture-only tests, and a new slice report
  `docs/OMARCHY-TRASH-OPERATIONS-SLICE.md` containing the Step-0 audit, the
  reference/spec mapping (restore, collision, purge rules), chosen mechanism,
  API/compat decisions, exact commands and results, security limits
  (residual TOCTOU, `Available` ≠ success, `.trashinfo` ≠ authorization),
  dependency check (expected: none new), assumptions, and everything still
  unverified on Omarchy/Wayland.
- Update `linux/README.md`, `docs/OMARCHY-MIGRATION.md`, and this handoff as
  facts change. Add to `AGENTS.md` only verified baselines or lasting rules.
  Correct any statement the audit disproves; never rewrite historical slice
  results.
- Run `git diff --check`; verify
  `git diff <base> -- src/ linux/src/main.cpp` is empty; commit and push only
  the active branch; update its PR or open one if none exists. Report partial
  or skipped checks explicitly.

### Definition of done

Restore works for all three spec layouts in fixture tests; collisions and
every malformed/hostile input fail closed with structured diagnostics and no
partial success; purge is a separate explicit entry point confined to
injected roots; `trashItems()`/`deleteItemsPermanently()` behavior and their
tests are unchanged; filtered native and ICU runs are recorded; sanitizer run
is clean; docs state the residual TOCTOU and unverified desktop behavior.
Nothing outside `linux/src/integrations/`, `linux/tests/`,
`linux/CMakeLists.txt`, and the docs changes (plus any strictly necessary,
documented touch of `linux/src/fs/`).

## Why this task, and what not to assume

Slice 2 proved Trash *layout* detection but deliberately never moves
anything, and Module 4's `trashItems()` only goes one direction. The
reference's Delete flow has restore/empty/undo on the Windows Recycle Bin
(`docs/OMARCHY-BASELINE-INVENTORY.md`), architecture §5 forbids a
permanent-delete fallback, and no other Module 6 slice depends on restore —
but every later UI slice that shows "Restore" will. Build the operation
boundary now, headless and fixture-tested, before any UI.

Do not "fix" a failed restore by copying-and-deleting across devices, do
not treat `trash_capability`'s `Available` as proof an operation will
succeed, do not trust a `.trashinfo` path without revalidating it, and do
not let purge become a fallback of anything.

## Current state

- Modules 1–2 complete. Module 3: name/Size/Date ordering and the bidirectional
  proxy are done; Group-by rendering and Type-column ordering remain.
- Module 4 (filesystem) slices 1–4 complete and wired into the prototype.
- Module 5 persistence slices 1–4 implemented; **startup archive recovery is
  unwired** and theme-asset installation is unimplemented. Do not change that
  without a real consumer.
- Module 6 slices 1–4: headless MIME/open-with, Trash and thumbnail
  capability detection, and MIME desktop-entry containment hardening
  (descriptor-relative no-follow walk; reproduction flipped from `Found=1`
  to `EscapedRoot`; residual TOCTOU documented). No shell wiring, no
  thumbnail generation, no portal use, no launcher. Slice 4 is on this
  branch's PR; earlier work merged in PRs #16, #18, #19.
- Module 7 is a prototype shell. No Omarchy/Wayland, thumbnail, trash-restore,
  or Windows screenshot parity is claimed.

## Remaining work (low confidence)

| Area | Slices (est.) | Notes |
|---|---|---|
| Module 3 | 1–2 | Group-by presentation; Type-column ordering (depends on MIME/archive classification) |
| Module 6 | 3–5 | Trash operations/restore (this task); then portals/file chooser, thumbnail lookup + validation + generation, previews, archives, git columns, cloud/network (gvfs), status center |
| Module 7 | 12–18 | Shell chrome, 4 layouts, dual-pane, sidebar, panes, home widgets, 12 settings pages, 11 properties pages, 16 dialogs, 174 actions, theming, 49 locales, accessibility — each needs the Windows parity gate |
| Module 8 | 4–6 | Keyboard/AT-SPI audit, scaling/localization, 10k-item performance, packaging, install/update, clean-room Omarchy test |
| **Total remaining** | **20–31** | ~55–65% of a ~36–47 slice scope is implemented |

Implemented: **16** slices (Module 1: 1, Module 2: 1, Module 3: 2, Module 4: 4,
Module 5: 4, Module 6: 4). Settings archive/theme integration and deferred
Omarchy verification are not separately sized and may add slices. This is a
count of bounded slices, not elapsed time, and excludes the verification debt
listed below.

## Cross-cutting debt that stays open

- Real Omarchy/Hyprland/Wayland, AT-SPI, and Windows screenshot parity are
  unverified and deferred by user instruction; never present them as done.
- The prototype still runs against a disposable sandbox root; real mounts,
  btrfs/xfs metadata, ACLs, FUSE, and network paths are unmeasured.
- ICU/glibc collation on a real install is unmeasured; the sandbox run needs
  the ICU re-check to exercise case-insensitive ordering.
- Four legacy filesystem tests remain excluded from fixture-safe runs.
