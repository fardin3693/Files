# Handoff prompt — next Omarchy migration agent

> **Updated:** 2026-12-09, after Module 5 slice 3 (preference adapters).
> **Next task:** Module 5 slice 4 — migration/archive hardening.
> **Progress estimate:** 11 bounded slices complete; about 24–35 remain. See
> `docs/OMARCHY-MIGRATION.md` for the current estimate and its assumptions.

You are continuing the Files → Omarchy Linux migration: a staged port of the
Windows/.NET WinUI reference in `src/` to C++17 + Qt 6 Widgets. Work only on
the active branch named in the session's branch note. Do not switch or rename
branches. Keep `src/` untouched. Complete the bounded task below, document and
verify it, then commit and push only the active branch and update its existing
PR (or open one if none exists).

## Read first

1. `AGENTS.md` — repository-wide rules and safety invariants.
2. `docs/OMARCHY-MIGRATION.md` — module state, parity gate, and remaining-work
   estimate.
3. `docs/OMARCHY-SETTINGS-INVENTORY.md` — Module 5 contracts, especially
   §§2.7, 3.2, 3.6, 5.4–5.5, and the slice-4 row in §6.
4. `docs/OMARCHY-SETTINGS-STORE-SLICE.md` and
   `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` — the existing SettingsStore,
   adapters, failure behavior, safety rules, and current test evidence. Do not
   create a parallel JSON persistence path.
5. `docs/OMARCHY-ARCHITECTURE-DECISION.md` §§4–5 — layering and dependency
   fallbacks.
6. `linux/README.md` and the relevant `linux/src/settings/` implementation and
   tests.
7. `docs/OMARCHY-NAME-SORT-SLICE.md` — the canonical Qt 6.5.3 toolchain recipe
   and ICU re-check notes. `/tmp` build artifacts are not portable between
   sessions; use that recipe rather than maintaining a second one here.

## Current state and Step 0 gate

Modules 1–2 are complete; Module 3 has name/Size/Date sorting and the typed
settings input boundary, with Group-by presentation and Type ordering still
open. Module 4 slices 1–4 are complete. Module 5 slices 1–3 are complete:
the settings inventory, `SettingsStore`, preference adapters, and hidden-item
boundary. The adapters are headless and are **not** loaded by the prototype
shell. Module 6 has not started; Module 7 is still a prototype shell.

Before changing code:

1. Rebuild/verify the prescribed Qt environment using the canonical recipe.
2. Build Release with `-Wall -Wextra -Wpedantic`; resolve any new warning.
3. Run the native CTest suite. Current baseline is **11/12**: only
   `name-comparison` aborts because the static `-no-icu` Qt build cannot do the
   POSIX case-insensitive collation check (`A` vs `a`). Do not mask any other
   failure.
4. Run the ICU-enabled re-check; the current baseline is **12/12**. The
   filesystem foundation's sandbox `chown` case prints its documented skip
   and exits successfully.
5. Re-run `settings-store-test` (14 groups) and
   `settings-adapters-test` (7 groups) under ASan+UBSan+LSan. Use the tested
   CMake sanitizer pattern from the slice report; set
   `QT_QPA_PLATFORM=offscreen` for widget tests if needed.
6. Audit the SettingsStore/adapters against their slice reports. Confirm
   `git diff <base> -- src/` is empty and `linux/src/main.cpp` remains
   unchanged. Fix a real prior-slice defect first only if found; add a focused
   fixture regression and record it in this slice's report.

Keep tests to synthetic inputs and disposable `QTemporaryDir` roots. Never
read or write a real home directory, XDG directory, personal settings/archive,
mount, or Trash. No Omarchy/Hyprland/Wayland execution is in scope.

## Bounded task — Module 5, slice 4: migration/archive hardening

Complete the import/export and migration contract in inventory §§5.4–5.5 and
§6. This is required to complete Module 5's persistence layer. Do not add
Settings UI, shell wiring, Module 6 services, or modify `src/`.

### 1. ZIP reader, legacy compatibility, and manifest

- Recognize the four existing Windows ZIP members:
  `user_settings.json`, `filetags.json`, `filetags.db`, and
  `user_settings.db`. The `.db` files are UTF-8 JSON exports, **not SQLite**:
  `filetags.db` contains `TaggedFile` path/FRN/tag-ID rows, and
  `user_settings.db` contains per-folder layout records.
- Define a versioned `manifest.json` for newly produced Linux archives with
  format/version, app version, member names, byte lengths, and hashes. Accept
  legacy Windows ZIPs without a manifest, but only under a strict allowlist and
  resource limits.
- Validate all archive metadata and member data before extraction or store
  mutation. Reject absolute paths, `..`, duplicate names, symlinks, oversized
  entries/archives, hash or length mismatches, and unsupported executable or
  archive features. Do not trust archive paths as filesystem destinations.
- If a ZIP library is needed, evaluate its license, maintenance, API stability,
  security history, and build impact in the slice report. Do not silently rely
  on Qt private ZIP APIs or hand-roll DEFLATE handling without a documented
  security review.

### 2. Import mapping and preservation

- Translate `OpenItemsWithOneClick` and `OpenFoldersWithOneClick` using the
  exact mappings in inventory §2.7. Migrate supported layout records, tag
  definitions, and tag-association records through the Module 5 adapters.
- Preserve unknown JSON members and unresolved Windows paths, Shell IDs, FRNs,
  ADS references, and unknown enum/value data as dormant import data with
  diagnostics. Never guess a Windows-to-Linux path mapping or read/write ADS.
- Default import merges keys/records represented by the archive and retains
  existing unknown values not mentioned by it. Any explicit replace mode must
  identify the stores it replaces and take recoverable pre-import backups.

### 3. Multi-file transaction and recovery

- Validate every archive member before changing any store.
- Keep pre-import backups under the injected Config `backups/` directory and
  the durable journal/staging under Config `transactions/`, as inventory §5.1
  specifies. Coordinate final writes to every affected Config **and Data**
  store through injected roots; never route an archive member to a path supplied
  by the archive.
- Define a deterministic commit order and deterministic roll-forward or
  rollback on restart; test interruption at each meaningful stage.
- Use the existing `SettingsStore` locking, merge, backup, and durable-write
  behavior for settings JSON. Do not claim cross-file atomicity or success when
  only part of an import is committed. Document the unavoidable crash/failure
  states and the recovery result for each.

### 4. Export behavior

- Emit a versioned manifest and compatible JSON members. Exclude the six
  session/history keys listed in inventory §5.5 by default.
- Linux archives may include `pinned_folders.json`. Include app theme assets
  only when explicitly selected, under namespaced safe member names and
  documented size limits. Do not include arbitrary file contents, caches,
  Trash, recents, telemetry, or unrelated user data.

### 5. Fixture-only tests

Add synthetic archive/JSON fixtures and headless CTest coverage for at least:
legacy no-manifest Windows imports; manifest validation; each supported member
mapping; unknown-member preservation; one-click mappings; unresolved path/FRN
retention; traversal, absolute, duplicate, symlink, oversized, malformed,
hash/length mismatch and unsupported-feature rejection; no mutation before full
validation; interrupted transaction recovery/backup restoration; and export
member/manifest/exclusion rules. Tests must use temporary roots and must not
access real user data.

## Out of scope

- Settings/import/export UI, settings pages, and changes to `linux/src/main.cpp`.
- Module 6 desktop services; Module 7 presentation beyond this headless
  persistence boundary; any change under `src/`.
- Arbitrary file migration, guessed Windows path conversion, ADS access, or
  claims of real Omarchy/Wayland behavior.

## Deliverables and done criteria

- Safe archive/migration code in `linux/src/settings/` or a justified sibling
  layer; CMake/CTest registration; fixture-only tests; zero compiler warnings.
- `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` with Step 0 audit, archive format,
  import/export mapping, threat/failure model, transaction/recovery rules,
  test/build/sanitizer evidence, and an honest unverified list.
- Update `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, the inventory status,
  and this handoff. Update `AGENTS.md` only if a repository-wide invariant or
  verification baseline changes.
- Existing baseline remains native **11/12** (the documented no-ICU exception)
  and ICU **12/12**, before new targets; with `N` new CTest targets, expect
  **(11+N)/(12+N)** native and **(12+N)/(12+N)** ICU if all new tests pass.
  New/changed C++ must pass ASan+UBSan+LSan. `git diff <base> -- src/` must be
  empty.
- Check all acceptance criteria, inspect `git diff --check`, commit/push only
  the active branch, and update/open the PR. Report the known native collation
  limitation rather than disguising it as a passing full suite.
