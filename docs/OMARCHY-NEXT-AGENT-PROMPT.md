# Handoff prompt — next Omarchy migration agent

> **Updated:** 2026-12-09, after implementation and verification of Module 6,
> slice 2.
> **Current estimate:** 14 bounded slices complete; about 21–32 remain. This is
> an effort-range estimate, not a schedule. Breakdown and assumptions are in
> `docs/OMARCHY-MIGRATION.md`.
> **Next task:** Module 6, slice 3 — archive format capability detection
> (libarchive-backed: what this build can read/write, bounded content sniffing,
> encrypted/unsupported failure modes). Detection only: no extraction, no
> archive creation UI, no shell wiring, and no Module 7/8 behavior.
>
> To use: paste everything under **Copy-ready instruction** into the next agent;
> it is self-contained and does not need to be re-summarized.

## Copy-ready instruction

Continue the Files → Omarchy Linux migration by completing exactly one bounded
slice: **Module 6, slice 3 — archive format capability detection**. Do not ask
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
- Do not add UI, shell wiring, handler launching, portal calls, file extraction,
  archive creation, package installation, or Module 7/8 behavior. This slice
  only detects and reports archive read/write capabilities and failure modes.
- Tests may use only synthetic data, injected environment/data roots,
  in-memory models, and disposable `QTemporaryDir` fixtures. Never inspect or
  modify real `$HOME`, `XDG_DATA_HOME`, or `XDG_CONFIG_HOME`; never extract into
  or read from a real user archive location; never touch real mounts, user
  files, or a live desktop session. Do not execute Omarchy, Hyprland, or
  Wayland.
- Preserve existing behavior unless source evidence requires a documented
  difference. Do not claim desktop parity from headless tests.

**Read before implementation**

1. `AGENTS.md` and the latest Arena branch/status note.
2. `docs/OMARCHY-MIGRATION.md` for module state, estimate, and parity gate.
3. `docs/OMARCHY-ARCHITECTURE-DECISION.md` §5 for optional desktop-service
   detection, dependency choices, and failure fallbacks (the archive row).
4. `docs/OMARCHY-BASELINE-INVENTORY.md` for the reference archive/compression
   behavior (Windows `ZipFile`/`SevenZip`/`TarFile`/`GzipFile` paths and the
   "unsupported format" surface).
5. `linux/README.md` for the current prototype boundary and test policy.
6. `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md` and
   `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md` for the Module 6 injection-roots,
   detection-only boundary pattern this slice must reuse (structured result
   kinds, bounded reads, no writes, no execution, diagnostics that name the
   path).
7. `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` for the existing libarchive
   integration conventions: bounded entry counts/sizes, path containment,
   error mapping, and the fixture-only test style. Reuse those conventions; do
   not duplicate the ZIP reader/writer or the migration archive logic.

**Step 0 — audit and verification gate**

- Confirm the current branch, working tree, baseline commit, and any existing
  PR. Review the relevant reference behavior and the current Linux architecture
  before editing.
- Recreate the prescribed Qt 6.5.3 verification toolchain from
  `docs/OMARCHY-NAME-SORT-SLICE.md`; `/tmp` artifacts do not persist between
  sessions. Use the project warning flags (`-Wall -Wextra -Wpedantic`).
- Build and run native CTest plus the ICU re-check. Report actual counts. The
  current baseline is 14/15 native because static `-no-icu` Qt cannot satisfy
  the locale-dependent `name-comparison` test; the ICU-enabled baseline is
  15/15. Do not describe the native suite as fully passing if that exception
  remains.
- For new C++, build/run the relevant tests under ASan + UBSan + LSan and
  record actual outcomes.
- Check `git diff <base> -- src/` is empty and verify `linux/src/main.cpp` has
  not changed. Use only the synthetic/disposable test roots specified above.

**Bounded implementation scope**

Extend the existing headless `files-desktop-integrations` library (Qt Core +
libarchive; no new dependency — libarchive is already linked for Module 5)
with a read-only archive capability boundary that:

- Reports which archive formats and compression filters this **build** can
  actually read and write, derived from libarchive's runtime support lists
  (`archive_support_format_*`/`archive_support_filter_*`), rather than from a
  hard-coded table. Expose a stable enum/`QStringList` mapping for the formats
  the reference supports (ZIP, 7z, TAR, GZIP, BZIP2, XZ, plus whatever else the
  build reports) and record the build's support state per format.
- Probes a caller-supplied archive path **without extracting**: open read-only,
  require a regular non-symlink file (`O_NOFOLLOW` + `fstat`), enforce a caller-
  injectable size cap, sniff the format from contents (not just the extension),
  report the detected format/filter chain, entry count when cheaply available,
  and clearly separate `NotAnArchive`, `UnsupportedFormat`, `Encrypted`,
  `Corrupt`, `TooLarge`, and `IoError` outcomes.
- Never calls extraction or creation APIs on caller data, never writes a byte,
  never executes anything, and never consults the real `$HOME`/XDG/PATH.
- Reports failure modes as structured results with diagnostics that name the
  path and reason, and fails closed on invalid input (empty/relative/NUL paths,
  missing uid-style inputs if any, unknown mount/size-cap values).

**Tests**

Fixture-only tests should cover: a valid synthetic ZIP/TAR built **by the test**
(never by the module) and read back for detection; a non-archive file with an
archive-looking extension; a truncated/corrupt archive; an archive whose format
the build does not support (skip gracefully if everything is supported); a
symlink and a FIFO in place of the archive; a directory; an oversized file; a
password-encrypted fixture if the test can construct one cheaply (otherwise
record why not); and the build's format/filter support report. Assert failure
output is useful. Register the target with CTest and keep it headless. Do not
add private APIs or shell-command execution, and do not claim archive browsing
works on any real system.

**Deliverables and completion criteria**

- The focused detection service and headless fixture tests compile with no new
  project warnings and pass under the required sanitizer configuration.
- A slice report (`docs/OMARCHY-ARCHIVE-CAPABILITY-SLICE.md`) documents
  reference audit, design and dependency evaluation, trust/security boundary,
  failure behavior, test commands/results, and what remains unverified on
  Omarchy/Wayland.
- Update `linux/README.md`, `docs/OMARCHY-MIGRATION.md`, this handoff, and other
  status/inventory files only where their current facts change. Update
  `AGENTS.md` only if a repository-wide rule or verified baseline changes.
- Run `git diff --check`, verify the scope boundaries, then commit/push only the
  active branch and update/open its PR. Report incomplete checks and limitations
  honestly.

## Current project state

- Modules 1–2 are complete. Module 3 still has Group-by presentation and
  Type-column ordering open. Module 4 slices 1–4 are complete.
- Module 5 slices 1–4 have implementation reports. Release build passed; the
  sanitized targets (settings-store, settings-adapters, settings-archive,
  desktop-mime, desktop-trash) all pass ASan + UBSan + LSan. Archive recovery
  remains a headless API and is not called from `linux/src/main.cpp`; a future
  shell/settings-consumption slice must recover before reading affected stores.
  Selected theme-asset installation and import/export UI remain unimplemented.
- Module 6 slice 1 (headless MIME/open-with capability detection) is
  implemented and verified in `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`.
- Module 6 slice 2 (headless freedesktop Trash capability detection) is
  implemented and verified in `docs/OMARCHY-TRASH-CAPABILITY-SLICE.md`:
  read-only `checkTrashDirectory()` (`lstat`-based symlink refusal, injected-uid
  ownership, `access()` writability, `statvfs` read-only/full),
  `detectTrashCapabilities()` (home `Trash` first, then caller-supplied
  per-mount candidates with the `.Trash` sticky/owned rule),
  `selectTrashForDevice()` candidacy reporting, and a strict `.trashinfo`
  contract with bounded `O_NOFOLLOW` reads. Nothing is created, moved, purged,
  or restored; `trashItems()` is unchanged. Native CTest was 14/15 with only
  the documented `-no-icu` `name-comparison` exception; the ICU re-check was
  15/15; the new target is clean under ASan + UBSan + LSan. No Omarchy,
  Hyprland, or Wayland runtime verification is claimed.
- Module 7 remains a prototype shell. No Omarchy, Hyprland, or Wayland runtime
  verification is claimed.

## Remaining-work estimate

The current plan estimates **about 21–32 bounded slices remaining**: Module 3
(1–2), Module 4 (0), Module 5 (0 for the persistence milestone), Module 6
(4–6), Module 7 (12–18), and Module 8 (4–6). The estimate separates roughly
13–20 engineering slices from 9–13 verification/hardening slices. It is a
rough scope estimate, not a timeline; cross-cutting Omarchy/Wayland verification
and future shell recovery/theme-asset decisions remain explicit open work. See
`docs/OMARCHY-MIGRATION.md` for the full basis and caveats.
