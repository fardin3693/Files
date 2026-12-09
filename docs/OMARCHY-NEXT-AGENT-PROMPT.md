# Handoff — next Omarchy migration agent

> Updated: 2026-12-09, after Module 6 slice 4 target selection.
> **Next task:** harden MIME desktop-entry root containment (fix the confirmed
> intermediate-symlink escape before any security-sensitive consumer exists).
> **Remaining:** about **21–32 bounded slices** (~35–40% of the estimated
> count). Low-confidence planning range, not a schedule; see the breakdown at
> the end of this file and `docs/OMARCHY-MIGRATION.md`.
>
> The latest Arena branch note — not any branch named here — defines the active
> branch and its status. Read this file top to bottom before editing.

## Copy-ready instruction

Continue the Files → Omarchy Linux migration with exactly **one** bounded slice:
**Module 6, slice 4 — MIME desktop-entry containment hardening**. Do not ask the
user questions; use best judgment and record unresolved assumptions. Do not
substitute a different service. Do not start presentation, portal, launcher,
thumbnail generation, release, or packaging work.

### Step 0 — audit and baseline before any edit

1. Read `AGENTS.md`, the latest Arena branch note, `docs/OMARCHY-MIGRATION.md`,
   architecture decision §4–§5, and `linux/README.md`.
2. Read `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md` (implementation contract) and the
   Step 0 audit in `docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md` (the finding
   below). Then read `linux/src/integrations/mime_open_with.{h,cpp}` and
   `linux/tests/mime_open_with_test.cpp` in full.
3. Reproduce the defect with disposable `QTemporaryDir` fixtures only:
   `desktopRoot/sub -> outsideDir`, a valid entry at `outsideDir/evil.desktop`,
   then `readDesktopEntry("sub/evil.desktop", {desktopRoot})` currently returns
   `Found`. The final file is `lstat`-checked, but every intermediate component
   is followed. A caller-injected "root" is therefore not a containment
   boundary today.
4. Record the branch, clean/dirty status, base commit, and any existing PR. Run
   the fixture-safe baseline checks in "Verification" before editing. Do not
   overwrite pre-existing user work.

### Bounded implementation

- Make desktop-entry resolution fail closed for **every** component of a
  slash-separated desktop file ID: open each directory component relative to a
  descriptor with `O_PATH|O_DIRECTORY|O_NOFOLLOW`, reject symlinked
  components, then `openat(..., O_RDONLY|O_NOFOLLOW|O_CLOEXEC)` the leaf and
  `fstat` it (regular file, size cap, single link if applicable). Validate the
  ID grammar and separators before touching the filesystem, and probe each
  injected root independently so one bad root cannot suppress another.
- Keep the existing public contract and diagnostic vocabulary unless a change
  is required for security; then update the header docs and report it. Preserve
  bounded reads, first-wins ordering, `Hidden`, `Removed Associations`, and the
  inert `Exec`/`TryExec` values exactly. Do not execute, launch, install, or
  configure anything, and do not make the result an authorization token.
- Prefer one robust mechanism over patching `realpath` after the fact. If a
  post-open identity check remains, state precisely what it does and does not
  prove. Bound component count, total path length, and encoded sizes. Reject
  empty components, `.`/`..`, absolute or root-escaping IDs, NULs, and
  non-regular leaves with structured diagnostics and no partial success.
- Document the remaining TOCTOU window honestly: descriptor-relative
  `O_NOFOLLOW` prevents symlink swaps but not a privileged directory
  replacement; consumers must still revalidate at use time. Note platform
  limits (`O_PATH` is Linux-specific, which is acceptable here).
- Do not change Trash, thumbnail, settings, or shell behavior. Do not wire MIME
  into `linux/src/main.cpp`. Leave top-level `src/` untouched.

### Verification

- Toolchain: rebuild the disposable Qt 6.5.3 setup from
  `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
  environment". Download and **unpack** tools; never run the recipe's
  `pip install`, never install system packages, never run an unfiltered CTest.
  `/tmp` does not persist between sessions.
- Set `HOME` and all `XDG_*_HOME` to disposable fixtures for every test run.
  Keep `QT_QPA_PLATFORM=offscreen` for widget tests. Never point anything at a
  real home directory, desktop configuration, Trash, cache, or mount table.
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
  existing sandbox `chown` skip; four targets excluded.
- Run the modified/added C++ under **ASan + UBSan + LSan** with
  `-g -O1 -fno-omit-frame-pointer`, and report whether dependencies (static Qt)
  were instrumented. Compile with `-Wall -Wextra -Wpedantic`; no project
  warnings allowed.
- New tests must cover: intermediate symlink (single and nested), final symlink,
  dangling symlink, `..`/absolute/empty-component IDs, non-regular leaves,
  oversize files, unreadable directory, multiple roots where the first is
  hostile and the second valid, diagnostics, and unchanged fixture metadata.
  If a mode-based denial is bypassed by privileges, print a skip; never claim
  an untested denial. Races must be described as designed-for, not proven.

### Deliverables

- Code plus fixture-only tests, and a new slice report
  `docs/OMARCHY-MIME-CONTAINMENT-SLICE.md` containing the audit reproduction,
  chosen mechanism, API/compat decisions, exact commands and results,
  security limits, dependency check (expected: none new), assumptions, and
  everything still unverified on Omarchy/Wayland.
- Update `linux/README.md`, `docs/OMARCHY-MIGRATION.md`, and this handoff as
  facts change. Add to `AGENTS.md` only verified baselines or lasting rules.
  Correct any statement the audit disproves; never rewrite historical slice
  results.
- Run `git diff --check`; verify
  `git diff <base> -- src/ linux/src/main.cpp` is empty; commit and push only
  the active branch; update its PR or open one if none exists. Report partial
  or skipped checks explicitly.

### Definition of done

The reproduction no longer returns `Found`; legitimate entries still resolve;
the existing MIME/Trash tests pass unchanged; new containment tests cover the
cases above; filtered native and ICU runs are recorded; sanitizer run is clean;
docs state the residual TOCTOU and unverified desktop behavior. Nothing outside
`linux/src/integrations/`, `linux/tests/`, `linux/CMakeLists.txt`, and the
docs changes.

## Why this task, and what not to assume

Thumbnail detection (slice 3) deliberately stops at layout facts: it does not
read image bytes, so it can never certify a valid thumbnail. MIME is the only
audited boundary with a **demonstrated** security defect, and later launch and
UI slices will consume it. Fix the boundary before building on it. The
containment finding, its reproduction transcript, and the exact limits of the
test coverage are in `docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md`; the
original report's broad containment claim is not established.

Do not "fix" this by rejecting all slash-containing IDs unless the reference
behavior truly forbids subdirectories; check the Windows reference and the
desktop-entry specification first and document the decision.

## Current state

- Modules 1–2 complete. Module 3: name/Size/Date ordering and the bidirectional
  proxy are done; Group-by rendering and Type-column ordering remain.
- Module 4 (filesystem) slices 1–4 complete and wired into the prototype.
- Module 5 persistence slices 1–4 implemented; **startup archive recovery is
  unwired** and theme-asset installation is unimplemented. Do not change that
  without a real consumer.
- Module 6 slices 1–3: headless MIME/open-with, Trash, and thumbnail capability
  detection. No shell wiring, no thumbnail generation, no portal use. Slice 3 is
  under review in PR #19; earlier work merged in PR #18.
- Module 7 is a prototype shell. No Omarchy/Wayland, thumbnail, trash-restore,
  or Windows screenshot parity is claimed.

## Remaining work (low confidence)

| Area | Slices (est.) | Notes |
|---|---|---|
| Module 3 | 1–2 | Group-by presentation; Type-column ordering (depends on MIME/archive classification) |
| Module 6 | 4–6 | MIME containment (this task) inside that range; then Trash operations/restore wiring, portals/file chooser, thumbnail lookup + validation + generation, previews, archives, git columns, cloud/network (gvfs), status center |
| Module 7 | 12–18 | Shell chrome, 4 layouts, dual-pane, sidebar, panes, home widgets, 12 settings pages, 11 properties pages, 16 dialogs, 174 actions, theming, 49 locales, accessibility — each needs the Windows parity gate |
| Module 8 | 4–6 | Keyboard/AT-SPI audit, scaling/localization, 10k-item performance, packaging, install/update, clean-room Omarchy test |
| **Total remaining** | **21–32** | ~35–40% of a ~36–47 slice scope is implemented |

Implemented: **15** slices (Module 1: 1, Module 2: 1, Module 3: 2, Module 4: 4,
Module 5: 4, Module 6: 3). Settings archive/theme integration and deferred
Omarchy verification are not separately sized and may add slices. This is a
count of bounded slices, not elapsed time, and excludes the verification debt
listed below.

## Cross-cutting debt that stays open

- Real Omarchy/Hyprland/Wayland, AT-SPI, and Windows screenshot parity are
  unverified and deferred by user instruction; never present them as done.
- The prototype still runs against a disposable sandbox root; real mounts,
  btrfs/xfs metadata, ACLs, FUSE, and network paths are unmeasured.
- ICU/glibc collation on a real install is unmeasured; the sandbox run needs the
  ICU re-check to exercise case-insensitive ordering.
- Four legacy filesystem tests remain excluded from fixture-safe runs.
