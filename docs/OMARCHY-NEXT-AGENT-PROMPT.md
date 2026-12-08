# Handoff prompt — next migration agent

> Purpose: a self-contained prompt for the next AI agent session continuing the
> Omarchy migration. Give this file (or the text below the rule) to the new
> agent as its opening instruction, together with whatever branch note your
> session supplies. Update this file whenever the handoff changes.

---

You are the next agent on the **Files → Omarchy Linux migration**: a staged,
modular migration of the Files file manager (Windows/.NET WinUI 3 reference
app in `src/`) to **Omarchy Linux** with **C++17 + Qt6 Widgets** (decided in
Module 2; do not re-open the stack decision). Work one bounded slice at a
time. The prototype in `linux/` must stay runnable after every change. The
reference app in `src/` is the behavioral and visual specification and must
remain untouched.

## Read first (in this order)

1. `AGENTS.md` — repository-wide standing rules. Non-negotiable.
2. `docs/OMARCHY-MIGRATION.md` — the 8-module plan, parity gate, current stage.
3. `docs/OMARCHY-BASELINE-INVENTORY.md` — Module 1 reference inventory:
   screens, 174 actions, 12 settings pages, 16 dialogs, Windows-specific
   surface (§8), Windows assumptions that must not carry over (§9).
4. `docs/OMARCHY-ARCHITECTURE-DECISION.md` — stack decision, layering (§4),
   desktop-integration fallbacks (§5).
5. `docs/OMARCHY-FS-FOUNDATION-SLICE.md` — the most recent slice: Module 4
   slice 1 (paths, metadata, enumeration), its decisions D-1..D-6, B1–B7
   results, and — in §0 — the completed step-0 review of the sort-parity slice.
6. `docs/OMARCHY-SORT-PARITY-SLICE.md` — Module 3 sort parity: decisions,
   B1–B10 results, verification matrix.
7. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
   environment" — the toolchain recipe.
8. `linux/README.md` — prototype scope, safety boundary, current status.

Trust the branch note in your session message for the current branch name and
status; do all work on that branch only (commit to it, push only it).

## Current status (as of 2026-12-08, `main` @ `a32ab1e`)

- **Done:** Module 1 (baseline inventory), Module 2 (architecture decision).
- **Nearly done:** Module 3 core behavior — name ordering, Size/Date modified
  ordering, and reference item classification. Documented gaps, deliberately
  deferred: the Type column (needs the archives/classification work) and
  `SortOptions` user toggles (needs the settings module). Do not reopen them.
- **In progress:** Module 4 — **slice 1 done**: `linux/src/fs/` (Linux path
  semantics, entry metadata, directory enumeration with structured errors),
  tested headlessly, **not wired into the shell**. Decisions, results, and the
  step-0 review of the sort-parity slice are in
  `docs/OMARCHY-FS-FOUNDATION-SLICE.md`.
- **Started:** Module 7 — shell slice only (`linux/src/main.cpp`: tabs,
  omnibar, pinned sidebar, Details view with sorting, multi-select, F2 rename,
  trash, basic keyboard nav). It still uses `QFileSystemModel`.
- **Not started:** Modules 5, 6, 8; Module 4 slices 2+.
- **Deferred by user instruction:** all desktop/Wayland/Omarchy verification
  until after the full migration. Every UI claim stays unverified until then;
  say so. Never present a partial migration as feature-complete.

## Standing rules that matter most (full text in AGENTS.md)

- Preserve the reference UI/UX and feature set; do not redesign, simplify,
  remove, or silently alter features. `src/` stays intact.
- Never hand the cyclic `NameComparison` to `std::sort`, `lessThan`, or any
  Qt sorting API — only inside the batch ordering core. Size/Date rank
  through that same core with raw byte/timestamp keys (never display
  strings); Type mirrors `QFileSystemModel::sort()`.
- View-facing indexes stay on the proxy, model calls on source indexes.
- Tests only against in-memory models or disposable temp fixtures; never a
  real home directory. Register Qt tests with CTest in `linux/CMakeLists.txt`
  and keep them headless (`QCoreApplication`,
  `QT_QPA_PLATFORM=offscreen` for widget tests).
- Warning-free builds with `-Wall -Wextra -Wpedantic`. A clean compile alone
  is not completion: user-facing modules need tests + parity evidence.
- No settings UI. Keep `linux/src/main.cpp` a working shell slice.
- Report unverified items honestly. `/tmp` does not persist between sessions:
  rebuild the toolchain and re-run checks; never cite earlier numbers for
  new code.
- The filesystem foundation's rules are load-bearing now (see `AGENTS.md`):
  `/`-only separators, case-sensitive paths, broken symlinks listed, hidden
  entries reported not filtered, unreadable directory = error (never an empty
  list), per-entry failures never abort a listing, `access(2)` for "will this
  work for this process" and `lstat` mode bits for "what are this item's
  permissions". Do not quietly restyle them.

## Environment (must be rebuilt every session)

The sandbox has no Qt6/CMake in its base image. Rebuild:

1. Python venv with `cmake` and `ninja` from PyPI.
2. Download the pinned `qtbase` 6.5.3 tarball from `codeload.github.com`,
   build **static, `-no-icu`** to `/tmp/qtwidgets-install` (~15–20 min; exact
   configure flags in `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the
   verification environment").
3. Then:

```bash
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure
```

Expected baseline: **5/6 green** — `name-comparison` aborts under `-no-icu`
(`Case insensitive sorting unsupported in the posix collation
implementation`). That is a documented environment limitation, not a
regression. The other five (`deterministic-order`, `name-order-proxy`,
`sort-parity`, `sort-parity-view`, `fs-foundation`) pass. Re-check the
ICU-enabled run as well, using the PySide6-wheel recipe recorded in
`docs/OMARCHY-SORT-PARITY-SLICE.md` §"Verification results" plus the
`-Wl,--allow-shlib-undefined` note needed to link the wheel's shared Qt
against stub `libEGL`/`libGL`/`libxkbcommon`/`libdbus-1` (all six binaries
passed under it last session).

## Step 0 — review gate (do this first, before any new work)

The sort-parity review gate was completed last session and is recorded in
`docs/OMARCHY-FS-FOUNDATION-SLICE.md` §0. Before new work, still do the cheap
version of it:

1. Rebuild the environment and run the full verification below. Confirm zero
   warnings and the expected ctest results.
2. Re-run `docs/OMARCHY-FS-FOUNDATION-SLICE.md` §5 against the current code —
   in particular that `main.cpp` is still untouched, that `fs-foundation` is
   CTest-registered and headless, and that every §7 "not verified" item is still
   honestly unverified.
3. If you find real defects, fix them and record the fix before proceeding.

## Your bounded task — Module 4, slice 2: safe file operations

Build the write side of the filesystem foundation on top of slice 1, still
without presentation wiring and still with fixture-only tests.

### In scope

- A new `linux/src/fs/file_operations.{h,cpp}` (extend the existing
  `files-fs-foundation` target) providing, for temporary fixtures only:
  - **Copy** (file → file, file → directory, directory → directory recursively)
    with explicit overwrite/conflict policy: never silently overwrite; report a
    typed conflict and let the caller choose.
  - **Move/rename** within and across directories, including the case where the
    source and destination are on the same filesystem (rename(2)) and where a
    copy+unlink fallback is needed (EXDEV). Report which path was taken.
  - **Delete**: recursive directory removal, and **trash** via Qt's freedesktop
    implementation (`QFile::moveToTrash`) with the project's standing rule —
    if trash is unavailable, report failure and **never** fall back to permanent
    deletion. Permanent delete, if provided at all, must be a separate explicit
    function, never a fallback.
  - **Cancellation**: an operation must be cancellable between items and must
    leave the tree in a described state (partial copy removed or reported).
  - **Structured errors** matching slice 1's taxonomy: a per-item failure never
    aborts a batch, and the result says exactly which items succeeded, which
    failed, and why (errno-derived kind, not a bool).
  - **Containment guard**: refuse any operation whose source or destination
    resolves outside a caller-supplied root (`isCanonicalPathInside`), so a
    future wiring cannot be tricked by a symlink.

### Out of scope (do not start)

- Any UI or wiring into `main.cpp`; any settings; file watching; mounts/network
  filesystems; thumbnails/MIME/previews/archives; progress dialogs; the
  174-action system; `src/` changes.
- No real user files: every test fixture stays a `QTemporaryDir`.

### Acceptance criteria (fill results into a new slice doc)

- B1. Copy: file, directory tree, nested, into an existing directory, and
  conflict behavior (existing destination) are each tested and produce the
  documented result; no silent overwrite ever.
- B2. Move/rename: within a directory, across directories, onto an existing
  name, and (if the sandbox allows a second filesystem) the EXDEV fallback —
  skip-with-note otherwise.
- B3. Delete/trash: recursive delete of a fixture tree; trash reports failure
  without deleting; permanent delete is only reachable through its own explicit
  entry point.
- B4. Cancellation and partial-failure behavior are tested and described.
- B5. Containment guard rejects a destination or source that escapes the root,
  including through a symlink.
- B6. CTest-registered, headless, fixture-only; warning-free build; full ctest
  green apart from the documented `-no-icu` abort, plus the ICU-enabled re-check.
- B7. Prototype still builds and its tests pass unchanged; reference mapping for
  copy/move/delete/trash (Windows `FileOperationsHelpers`, `Shell:RecycleBinFolder`)
  is documented, with every Linux difference and every unverified item stated.

### Deliverables

- New `docs/OMARCHY-FS-OPERATIONS-SLICE.md` mirroring
  `docs/OMARCHY-FS-FOUNDATION-SLICE.md` (reference behavior, decisions, B
  results, verification matrix, not-verified list).
- Update `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, `AGENTS.md` pointers,
  and this file's "Current status"/next task.
- Commit on your current branch; push only that branch.

Do not start Module 5, 6, or a presentation slice inside this task. Work
small, report exactly what you ran and what passed, and state every
unverified item plainly.
