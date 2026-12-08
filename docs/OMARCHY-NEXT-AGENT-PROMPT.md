# Handoff prompt — next migration agent

> Purpose: a self-contained prompt for the next AI agent session continuing the
> Omarchy migration. Give this file (or the text below the rule) to the new
> agent as its opening instruction, together with whatever branch note the
> session supplies. Update this file whenever the handoff changes.
>
> Last updated: 2026-12-08, after Module 4 slice 1 (`8a66e36`, PR #8).

---

You are the next agent on the **Files → Omarchy Linux migration**: a staged,
modular migration of the Files file manager (a Windows/.NET WinUI 3 reference
app in `src/`) to **Omarchy Linux** with **C++17 + Qt6 Widgets** (decided in
Module 2; do not re-open that decision). Work one bounded slice at a time. The
prototype in `linux/` must stay runnable and warning-free after every change.
The reference app in `src/` is the behavioral and visual specification and must
remain untouched.

## Read first (in this order)

1. `AGENTS.md` — repository-wide standing rules. Non-negotiable.
2. `docs/OMARCHY-MIGRATION.md` — the 8-module plan, parity gate, current stage,
   and the remaining-work table.
3. `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — the most recent slice (Module 4
   slice 1: paths, metadata, enumeration) plus, in §0, the completed step-0
   review of the sort-parity slice. Its decisions D-1..D-6 are load-bearing for
   every later filesystem slice.
4. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4),
   desktop-integration fallbacks (§5).
5. `docs/OMARCHY-BASELINE-INVENTORY.md` — the Module 1 reference inventory:
   screens, 174 actions, 12 settings pages, 16 dialogs, the Windows-specific
   surface (§8), and the Windows assumptions that must not carry over (§9).
6. `docs/OMARCHY-SORT-PARITY-SLICE.md` — Module 3 sort parity: decisions,
   B1–B10 results, verification matrix.
7. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
   environment" — the toolchain recipe. Reuse it verbatim.
8. `linux/README.md` — prototype scope, safety boundary, current status.

Trust the branch note in your session message for the branch name and status;
do all work on that branch only (commit to it, push only it).

## Current status (as of 2026-12-08, `main` @ `a32ab1e`, branch head `8a66e36`)

- **Done:** Module 1 (baseline inventory), Module 2 (architecture decision).
- **Nearly done:** Module 3 core behavior — name ordering, Size/Date modified
  ordering, and reference item classification, all tested. Two documented gaps
  are deliberately deferred: the Type column (needs the archives/
  classification work) and the `SortOptions` user toggles (need settings). Do
  not reopen them.
- **In progress:** Module 4 — **slice 1 done**: `linux/src/fs/` provides Linux
  path semantics, entry metadata, and directory enumeration with structured
  errors. It is tested headlessly and **not wired into the shell**. Decisions,
  B1–B7 results, and the step-0 review are in
  `docs/OMARCHY-FS-FOUNDATION-SLICE.md`.
- **Started:** Module 7 — shell slice only (`linux/src/main.cpp`: tabs, omnibar,
  pinned sidebar, Details view with sorting, multi-select, F2 rename, trash,
  basic keyboard nav). It still uses `QFileSystemModel` and none of `src/fs/`.
- **Not started:** Modules 5, 6, 8; Module 4 slices 2+.
- **Deferred by user instruction:** all desktop/Wayland/Omarchy verification
  until after the full migration. Every UI claim stays unverified until then;
  say so explicitly. Never present a partial migration as feature-complete.

## Standing rules that matter most (full text in AGENTS.md)

- Preserve the reference UI/UX and feature set; do not redesign, simplify,
  remove, or silently alter features. `src/` stays intact.
- Never hand the cyclic `NameComparison` to `std::sort`, `lessThan`, or any Qt
  sorting API — only inside the batch ordering core. Size/Date rank through that
  same core with raw byte/timestamp keys (never display strings); Type mirrors
  `QFileSystemModel::sort()`.
- View-facing indexes stay on the proxy; model calls use source indexes.
- **Filesystem rules are now load-bearing** (Module 4 slice 1): `/`-only
  separators, case-sensitive byte-exact path comparison, no drive
  roots/ADS/`.lnk` assumptions, directories report size 0, a symlink keeps its
  own `lstat` size and is classified by its target, broken symlinks are
  **listed** (not hidden), hidden entries are reported and never filtered by the
  layer, an unreadable directory is a typed error and never an empty list, and a
  per-entry failure never aborts a listing. Ask "will this work for this
  process" with `access(2)`; report the entry's own permissions from `lstat`
  mode bits. Never reintroduce `QFileInfo::isReadable()` as permission reporting.
- Tests only against in-memory models or disposable `QTemporaryDir` fixtures;
  never a real home directory. Register Qt tests with CTest in
  `linux/CMakeLists.txt` and keep them headless (`QCoreApplication`;
  `QT_QPA_PLATFORM=offscreen` for widget tests).
- Warning-free builds with `-Wall -Wextra -Wpedantic`. A clean compile alone is
  not completion: user-facing modules need tests and parity evidence.
- No settings UI. Keep `linux/src/main.cpp` a working shell slice.
- Report unverified items honestly. `/tmp` does not persist between sessions:
  rebuild the toolchain and re-run every check; never cite an earlier session's
  numbers for new code.

## Environment (must be rebuilt every session)

The sandbox has no Qt6/CMake in its base image and `/tmp` is wiped between
sessions. Full recipe (commands, flags, and the traps that cost time) is in
`docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment".
Summary:

1. `python3 -m venv /tmp/toolsvenv && /tmp/toolsvenv/bin/pip install cmake ninja`.
2. Download the pinned `qtbase` 6.5.3 tarball from `codeload.github.com`, build
   **static, `-no-icu`**, install to `/tmp/qtwidgets-install` (~15–20 min).
3. Build and test:

```bash
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure
```

Expected baseline: **5/6 green**. `name-comparison` aborts under `-no-icu`
(`Case insensitive sorting unsupported in the posix collation implementation`).
That is a documented environment limitation, not a regression. The other five
(`deterministic-order`, `fs-foundation`, `name-order-proxy`, `sort-parity`,
`sort-parity-view`) must pass.

Then run the ICU-enabled re-check — it is checked in, so do not rebuild the
procedure by hand:

```bash
/tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
cd - && python3 linux/tools/icu-recheck.py      # expects 6/6 green
```

It parses `linux/CMakeLists.txt`, builds every CTest target against the
wheel's ICU-enabled Qt 6.5.3 runtime, and runs them offscreen; new test targets
are picked up automatically. Last session: 6/6 green.

## Step 0 — review gate (do this before any new work)

1. Rebuild the environment and run both verifications above. Confirm zero
   warnings and the expected results.
2. Check the last slice's evidence against the code, not just its prose: that
   `linux/src/main.cpp` is unchanged since the shell slice, that `src/` is
   untouched, that `fs-foundation` is CTest-registered and headless, and that
   every "not verified" item in `docs/OMARCHY-FS-FOUNDATION-SLICE.md` §7 is
   still honest.
3. If you find real defects, fix them and record the fix in your slice doc's
   step-0 section before starting new work. Do not silently paper over them.

## Your bounded task — Module 4, slice 2: safe file operations

Build the write side of the filesystem foundation on top of slice 1. Still no
presentation wiring, still fixture-only tests.

Read first: `docs/OMARCHY-FS-FOUNDATION-SLICE.md` (§2 mapping, §3 decisions,
§5 error model) and the reference sources it names, plus
`src/Files.App/Utils/FileOperations/` (copy/move/delete helpers),
`src/Files.App/Utils/Shell/ShellItemOperations.cs` if present, and
`src/Files.App/Utils/Storage/Operations/` for conflict/collision handling.

### In scope

- New `linux/src/fs/file_operations.{h,cpp}`, added to the existing
  `files-fs-foundation` target (Qt Core only, so it stays headless-testable):
  - **Copy**: file → file, file → existing directory, directory → directory
    (recursive). Explicit conflict policy: **never silently overwrite**; return
    a typed conflict (destination exists, name collision, type mismatch) and let
    the caller decide. Support skip / overwrite / rename-on-conflict as caller
    choices, not defaults.
  - **Move/rename**: within a directory, across directories, onto an existing
    name. Use `rename(2)` when source and destination share a filesystem and a
    copy-then-remove fallback on `EXDEV`; report which path was taken in the
    result.
  - **Delete**: recursive directory removal, and **trash** via
    `QFile::moveToTrash`. Standing project rule: if trash is unavailable, report
    the failure and **never** fall back to permanent deletion. Permanent delete
    must be its own explicitly named entry point, never a fallback path.
  - **Cancellation**: cancel between items; the result must describe the exact
    tree state left behind (what completed, what did not, what was partially
    written and whether it was cleaned up).
  - **Structured results**: reuse slice 1's error taxonomy
    (`EntryError::Kind`, errno) — a per-item failure never aborts a batch, and
    the result says what succeeded, what failed, and why. No bare booleans.
  - **Containment guard**: refuse any source or destination that resolves
    outside a caller-supplied root (`isCanonicalPathInside`), including through
    a symlink, so a future wiring cannot be tricked into writing outside its
    sandbox.

### Out of scope (do not start)

- Any UI, any wiring into `main.cpp`, progress dialogs, the 174-action system.
- Settings, file watching, mounts/network filesystems, thumbnails, MIME,
  previews, archives.
- Any `src/` change. Any real user file: every fixture stays a `QTemporaryDir`.

### Acceptance criteria (fill results into the new slice doc)

- **B1.** Copy: single file, directory tree, nested tree, into an existing
  directory, and all three conflict outcomes (skip / overwrite / rename) each
  tested; no silent overwrite in any path.
- **B2.** Move/rename: within a directory, across directories, onto an existing
  name, and the `EXDEV` fallback — or a skip-with-note if the sandbox has only
  one writable filesystem (verify, do not assume).
- **B3.** Delete: recursive removal of a fixture tree; trash failure reports
  without deleting anything; permanent delete is reachable only through its own
  explicit entry point.
- **B4.** Cancellation and partial-failure behavior are tested and their
  resulting tree state is described (including what cleanup happened).
- **B5.** The containment guard rejects a source or destination escaping the
  root, both by relative path and through a symlink.
- **B6.** CTest-registered, headless, fixture-only; warning-free build; full
  ctest green apart from the documented `-no-icu` abort; `linux/tools/icu-recheck.py`
  green.
- **B7.** The prototype still builds and its existing tests pass unchanged;
  copy/move/delete/trash reference behavior (Windows `FileOperationsHelpers`,
  Recycle Bin) is documented with every Linux difference and every unverified
  item stated plainly.

### Deliverables

- New `docs/OMARCHY-FS-OPERATIONS-SLICE.md`, mirroring
  `docs/OMARCHY-FS-FOUNDATION-SLICE.md`: step-0 review, reference mapping,
  decisions, B1–B7 results, verification matrix, not-verified list, next task.
- Update `docs/OMARCHY-MIGRATION.md` (stage table + remaining-work table),
  `linux/README.md`, `AGENTS.md` rules if behavior changed, and this file's
  status/next-task sections.
- Commit on your current branch; push only that branch; open a PR.

Do not start Module 5, 6, or a presentation slice inside this task. Work small,
report exactly what you ran and what passed, and state every unverified item
plainly.
