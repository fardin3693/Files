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
5. `docs/OMARCHY-SORT-PARITY-SLICE.md` — the most recent slice: recorded
   decisions, B1–B10 results, verification matrix. This is your step-0 review
   target.
6. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
   environment" — the toolchain recipe.
7. `linux/README.md` — prototype scope, safety boundary, current status.

Trust the branch note in your session message for the current branch name and
status; do all work on that branch only (commit to it, push only it).

## Current status (as of 2026-12-08, commit `fa74f1f` pushed)

- **Done:** Module 1 (baseline inventory), Module 2 (architecture decision).
- **Nearly done:** Module 3 core behavior — name ordering (name-sort slice)
  and Size/Date modified ordering plus reference item classification
  (sort-parity slice). Documented gaps, deliberately deferred: the Type
  column (needs the archives/classification work) and `SortOptions` user
  toggles (needs the settings module). Do not reopen them in your slice.
- **Started:** Module 7 — shell slice only (`linux/src/main.cpp`: tabs,
  omnibar, pinned sidebar, Details view with sorting, multi-select, F2
  rename, trash, basic keyboard nav).
- **Not started:** Modules 4, 5, 6, 8.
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

Expected baseline: **4/5 green** — `name-comparison` aborts under `-no-icu`
(`Case insensitive sorting unsupported in the posix collation
implementation`). That is a documented environment limitation, not a
regression. If your slice touches collation or ordering, re-check against
ICU-enabled Qt using the PySide6-wheel recipe recorded in
`docs/OMARCHY-SORT-PARITY-SLICE.md` §"Verification results" (all five test
binaries passed under it last slice).

## Step 0 — review gate (do this first, before any new work)

The plan gates Module 4 (or any new presentation slice) on review of the
sort-parity slice:

1. Rebuild the environment and run the full verification above. Confirm
   zero warnings and the expected ctest results.
2. Read `docs/OMARCHY-SORT-PARITY-SLICE.md` end to end and check every
   B1–B10 evidence claim against the actual code
   (`git show fa74f1f`, or `git diff fff2483..HEAD -- linux/ docs/`).
3. Re-run the slice's tests, including the offscreen widget e2e.

Report the review results (exact commands, outcomes, findings) at the start
of your completion report. If you find real defects, fix them before
proceeding.

## Your bounded task — Module 4, slice 1: filesystem foundation (paths, metadata, enumeration)

Module 4 is the right next target because it is fixture-testable headlessly;
presentation slices are blocked in this environment (their parity gate needs
the Windows reference screenshot capture, which no sandbox has). This slice
closes the path/separators portion of Module 3's Windows-assumption audit
along the way (baseline inventory §9).

### In scope

- A filesystem foundation layer (suggest `linux/src/fs/`, following the
  layering in `OMARCHY-ARCHITECTURE-DECISION.md` §4) providing:
  - **Linux path semantics:** join/parent/basename, normalization, no drive
    roots or `\\` separators, case-sensitivity rules documented against the
    reference's Windows path assumptions; an explicit statement of which
    reference path rules do not apply on Linux and why.
  - **Entry metadata** from `stat`/`lstat` (Qt `QFileInfo` or
    `std::filesystem` — pick one, record the rationale): name, path, type
    (file/directory/symlink with link-target classification consistent with
    `linux/src/core/item_classification.h`: symlink-to-dir is a directory),
    raw size in bytes, mtime, read/execute permission flags, hidden flag
    (dotfile), and per-entry error state (stat failed, unreadable).
  - **Enumeration** of a directory returning entries plus a structured
    error: a directory that cannot be read (e.g. `chmod 000`) must produce
    an error result, not a crash and not a silent empty list, and must not
    prevent other operations from working (recovery). Broken symlinks:
    decide and document whether the layer exposes them (the reference's
    Windows enumerator and Qt's `QFileSystemModel` disagree here — record
    the choice and its UI impact).
  - Hidden-file *reporting* only; filtering is presentation (no settings).
- Consult `src/Files.App/Utils/Storage/Enumerators/Win32StorageEnumerator.cs`
  and the listed-item fields for the reference semantics you are mapping;
  document every Linux difference in the slice doc.

### Out of scope (do not start)

- Any write operations (copy/move/delete/trash/rename) — slice 2.
- File watching, mounts/network filesystems — later slices.
- Thumbnails, MIME, previews, archives, settings, Type/`SortOptions`.
- Any UI redesign or new columns; no `src/` changes; no settings UI.
- Replacing `QFileSystemModel` in the shell — wiring the layer into the
  presentation is a later slice; the prototype keeps using it for now.

### Acceptance criteria (fill results into your slice doc)

- B1. Path semantics tested: joining, parent/basename, normalization, and
  documented Linux-vs-Windows differences (case sensitivity, separators,
  no drive roots/ADS/`.lnk`).
- B2. Metadata tested for regular files, directories, symlinks (to file,
  to directory, broken), with raw byte sizes and mtimes; symlink grouping
  consistent with `item_classification.h`.
- B3. Enumeration tested on a disposable `QTemporaryDir` fixture tree:
  nested directories, hidden dotfiles, unicode/space names, empty
  directories, non-existent path, path-that-is-a-file, and an unreadable
  directory (`chmod 000`, skip-with-note if running as root) — each yields
  the documented result and never a crash.
- B4. Error/recovery: per-entry failures (stat races, permission denied)
  are reported per entry; one bad entry or directory never aborts an
  otherwise valid listing.
- B5. Tests are CTest-registered, headless, fixture-only; build is
  warning-free; full ctest stays green (with the `-no-icu` attribution if
  applicable).
- B6. The prototype still builds and its existing tests pass unchanged
  (no wiring required this slice).
- B7. Reference mapping and all Linux differences are documented; anything
  not verified (real Omarchy filesystems, mounts, performance) is reported
  as unverified, not claimed.

### Deliverables

- New slice doc following the existing pattern (e.g.
  `docs/OMARCHY-FS-FOUNDATION-SLICE.md`): reference behavior, decisions
  recorded, B-checklist results, verification matrix — mirror the structure
  of `docs/OMARCHY-SORT-PARITY-SLICE.md`.
- Update `docs/OMARCHY-MIGRATION.md` (stage table + next task),
  `linux/README.md`, and `AGENTS.md` pointers if behavior or rules changed.
- Commit on your current branch with a descriptive message; push only that
  branch.
- Leave a precise next task when stopping (plan rule). Suggested follow-ups:
  Module 4 slice 2 (safe file operations with fixture tests), then
  watching/mounts, then presentation wiring.

Do not start Module 5, 6, or a presentation slice inside this task. Work
small, report exactly what you ran and what passed, and state every
unverified item plainly.
