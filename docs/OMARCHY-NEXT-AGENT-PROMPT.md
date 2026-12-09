# Handoff prompt — next migration agent

> Purpose: direct, self-contained execution instructions for the next AI agent
> session continuing the Omarchy Linux migration (the user will simply point the
> agent at this file). Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-09, after Module 5 slice 3 (preference adapters).
> **11 bounded slices done, roughly 24–35 remaining** (authoritative table:
> `docs/OMARCHY-MIGRATION.md` §"Remaining work"). The next bounded task is
> Module 5, slice 4 — migration/archive hardening.

---

You are the next agent on the **Files → Omarchy Linux migration**: a staged,
modular migration of the Files file manager (Windows/.NET WinUI 3 reference app
in `src/`) to **Omarchy Linux** using **C++17 + Qt6 Widgets** (decided in
Module 2; do not re-open that decision). Work one bounded slice at a time. Keep
`linux/` runnable and warning-free (`-Wall -Wextra -Wpedantic`) after every
change, and keep `src/` completely untouched.

Execute the task in this document end-to-end autonomously: do not ask
clarifying questions unless a genuine user-visible product compromise requires
explicit approval, do not skip the Step 0 review gate, and finish by
committing, pushing your active branch, and opening/updating the PR. Trust the
branch note in your session message for the active branch name and status; do
all git work on that branch only.

## Read first (in this order)

1. `AGENTS.md` — repository-wide rules, safety invariants per layer, and the
   current verification baselines.
2. `docs/OMARCHY-MIGRATION.md` — 8-module plan, parity gate, current stage,
   remaining-work table.
3. `docs/OMARCHY-SETTINGS-INVENTORY.md` — Module 5 slice 1: the 180-key
   catalog, enum domains, data formats, migration contract, archive boundary,
   and slice plan (§6), especially row "4 — migration/archive hardening."
4. `docs/OMARCHY-SETTINGS-STORE-SLICE.md` and
   `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` — the locked/atomic/recoverable
   `SettingsStore`, typed adapters, Step 0 audit, current test baselines, and
   limitations. **Do not fork a second persistence path**; imported JSON and
   every settings file must use `SettingsStore`.
5. `docs/OMARCHY-SORT-PARITY-SLICE.md` (Module 5 now supplies the input
   boundary; actual Group-by presentation remains unimplemented) and
   `docs/OMARCHY-FS-WIRING-SLICE.md` (`FsEntryModel`, hidden-item role consumer).
6. `docs/OMARCHY-FS-FOUNDATION-SLICE.md`, `docs/OMARCHY-FS-OPERATIONS-SLICE.md`,
   `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md` — Module 4 contracts (symlink,
   dotfile, error-taxonomy rules you must not violate when touching xattrs).
7. `docs/OMARCHY-ARCHITECTURE-DECISION.md` §4–§5 and
   `docs/OMARCHY-BASELINE-INVENTORY.md` §8–§9 — layering, integration
   fallbacks, Windows assumptions that must not carry over.
8. `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
   environment" — the exact `/tmp` Qt 6.5.3 recipe.
9. `linux/README.md` — prototype scope, sandbox safety boundary, test list.

## Current status (details live in the slice docs, not here)

| Module | State |
|---|---|
| 1 Baseline inventory, 2 Architecture decision | Done |
| 3 Core behavior | Name/Size/Date ordering done; Module 5 slice 3 now provides the `SortOptionsSnapshot`, folder/file priority, and hidden-item inputs. Group-by presentation and **Type ordering** (needs Module 6 MIME/archives) remain. |
| 4 Filesystem foundation | Done (slices 1–4): `files-fs-foundation`, `files-shell-model`, wired into `linux/src/main.cpp` |
| 5 Settings and persistence | Slices 1–3 done: inventory, `SettingsStore`, layout/tag/favorite/action adapters, and sort/hidden boundary. Adapters are not wired into the shell or Settings UI. Slice 4 (archive/migration hardening) is next. |
| 6 Desktop integrations, 8 Hardening | Not started |
| 7 Presentation | Prototype shell only (`linux/src/main.cpp` in a disposable `QTemporaryDir` sandbox) |

Deferred by user instruction: all desktop/Hyprland/Wayland/Omarchy execution
until after the full migration. State unverified items plainly in every slice
doc; never present a partial migration as feature-complete.

## Key invariants (full rules in `AGENTS.md` — read them)

- `src/` untouched; `linux/src/main.cpp` always runnable and warning-free,
  never half-wired.
- Ordering: never hand `NameComparison` to `std::sort`/`lessThan`/Qt sorting;
  all ordering is `NameOrderProxyModel` batch ranks on raw keys; `FsEntryModel`
  owns no ordering; proxy indexes in the view, source indexes in the model.
- `linux/src/fs/`: `/`-only, byte-exact paths; directories size 0; symlinks
  classify by target and are never dereferenced on copy/delete/xattr; broken
  symlinks are listed; dotfiles are reported, never filtered in `fs`; typed
  errors, never empty lists; `existsNoFollow()` not `QFileInfo::exists()`;
  `ConflictPolicy::Fail` default; trash never falls back to permanent delete.
- Watcher/mounts: coalescing window is never bypassed; `rescanRequired` means
  re-enumerate; pseudo filesystems filtered by positive tables only.
- Settings store: constructor-injected `SettingsRoots` only (tests use
  `explicitRoots()` + `QTemporaryDir`; `rootsFromEnvironment()` fails closed);
  `"$schemaVersion"` reserved and first; untouched members round-trip
  byte-exact through `FlatJsonObject`/`JsonToken` (never re-serialize stored
  values via `QJsonDocument`); mismatches return the default and keep the
  token; integers/enums never coerced to zero; defaults are read-time only (no
  eager dump, no implicit migration); failed writes keep pending changes and
  never report `ok`; corrupt bytes are backed up before any replacement.
  Store paths use component-wise no-follow directory walks; store leaves are
  no-follow regular files (`O_NONBLOCK` + `fstat` prevents FIFO hangs).
- Adapters: all JSON files use `SettingsStore`; validate directory identities
  against the current path before rename fallback; never attach tag data using
  a mismatched stored inode; xattrs use `user.files.tags` via no-follow file
  descriptors; missing favorites are retained; empty action `KeyBinding` means
  unbound. `SortOptionsSnapshot` supports only existing sort keys and
  presentation-edge hidden filtering; `linux/src/fs/` never filters entries.
- Tests only against in-memory models, synthetic fixtures, or disposable
  `QTemporaryDir` trees. Never a real home, XDG directory, or Trash.

## Environment rebuild (required every session — `/tmp` is ephemeral)

Start the Qt build first (~1,274 targets, ~25 min on 2 cores) and read the
docs while it runs.

```bash
python3 -m venv /tmp/toolsvenv && /tmp/toolsvenv/bin/pip install cmake ninja
export PATH=/tmp/toolsvenv/bin:$PATH
curl -sL -o /tmp/qtbase-6.5.3.tar.gz https://codeload.github.com/qt/qtbase/tar.gz/refs/tags/v6.5.3
mkdir -p /tmp/qtsrc && tar -xzf /tmp/qtbase-6.5.3.tar.gz -C /tmp/qtsrc --strip-components=1
cd /tmp/qtsrc && ./configure -prefix /tmp/qtwidgets-install -opensource -confirm-license \
  -release -static -nomake examples -nomake tests -no-icu -no-openssl -no-dbus -no-cups \
  -no-feature-sql -no-feature-network -no-feature-testlib -no-feature-concurrent \
  -no-feature-printsupport -no-feature-opengl -no-feature-vulkan -no-feature-xcb \
  -no-feature-egl -no-pch && cmake --build . --parallel 2 && cmake --install .

# Project build + static -no-icu tests (expect 11/12: name-comparison aborts on
# POSIX collation only; fs-foundation prints its sandbox chown SKIP and passes)
cd /home/user/Files
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure

# ICU re-check (expect 12/12). New CTest targets are picked up automatically;
# the script adds -I src/core -I src/fs -I src -I tests, so put new headers
# under linux/src/<layer>/ and include them as "<layer>/<name>.h". Do not edit it.
/tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
cd /home/user/Files && python3 linux/tools/icu-recheck.py

# Sanitizers for new/changed C++ (reconfigure this separate build as needed)
cmake -S linux -B /tmp/proto-asan-build -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/proto-asan-build --target <new-test> -j2
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  /tmp/proto-asan-build/<new-test>
# For widget tests, also set QT_QPA_PLATFORM=offscreen.
```

Tip: the Qt build tree already has headers and `moc` before `cmake --install`
finishes, so `icu-recheck.py --qt /tmp/qtsrc --out /tmp/icurun-pre -k <name>`
lets you iterate on a new test while the static install is still building.

## Step 0 — review gate (before starting Module 5, slice 4)

1. Rebuild the toolchain and verify the completed slices 1–3 as the baseline:
   Release build **0 project compiler warnings**, static `-no-icu` **11/12**
   (only `name-comparison` may abort on POSIX collation), ICU re-check **12/12**,
   and both `settings-store-test` (14 groups) and `settings-adapters-test` (7
   groups) clean under ASan+UBSan+LSan. Do not mask any other failure.
2. Read `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` and audit the existing
   persistence/adapters against inventory §5–§6: no-follow store paths and
   regular-file check; Config/Data roots; raw-value/schema preservation;
   identity validation; xattr/fallback behavior; action/favorite sentinels;
   `SortOptionsSnapshot` and hidden policy. Reconfirm
   `git diff <base> -- src/` is empty and `linux/src/main.cpp` remains unchanged.
3. Fix any real prior-slice defect **first**, with a fixture-only regression
   test and a written addendum. Do not broaden the archive task or add UI.

## Your bounded task — Module 5, slice 4: migration/archive hardening

Implement inventory §5.5 and §6 row "4 — migration/archive hardening" on top of
`SettingsStore` and the slice-3 adapters. Slice 4 is required to complete Module
5's persistence contract: the Windows-compatible import/export members and
recoverable multi-file import remain outstanding. No settings pages or
import/export UI, no Module 6 services, and no `src/` edits.

### In scope

1. **Windows JSON/ZIP reader and manifest** — recognize the current four
   Windows member names (`user_settings.json`, `filetags.json`, `filetags.db`,
   `user_settings.db`; the `.db` members are JSON, not SQLite). Define a
   versioned `manifest.json` for Linux-created archives; also accept legacy
   Windows ZIPs that lack a manifest, using only the allowlisted legacy members
   and strict resource limits. Validate member names, lengths/hashes where
   available, duplicate entries, absolute paths, `..`, symlinks,
   compression/size limits, and unsupported archive features before extracting
   or mutating any store.
2. **Legacy import adapters** — migrate `OpenItemsWithOneClick` and
   `OpenFoldersWithOneClick` using the exact mappings in inventory §2.7;
   translate supported per-folder layout records and tag definitions/association
   records without losing unknown keys or fields. Preserve unresolved Windows
   drive paths, shell IDs, FRNs, ADS references, and unknown values as dormant
   import data plus diagnostics; never guess Linux path mappings or touch ADS.
3. **Staged multi-file transaction/recovery** — validate every member first,
   stage safe writes and pre-import backups under the injected Config roots, and
   write a durable journal in `transactions/`. Commit stores in a deterministic
   order with locks and directory fsyncs; recover interrupted work on next load
   by explicit deterministic roll-forward or rollback. Never report partial
   import success. Do not promise atomicity across files without a journal and
   recovery test.
4. **Export rules** — emit the versioned manifest and compatible JSON members;
   exclude the six session/history keys per inventory §5.5 by default. Only
   include explicitly selected app theme assets under safe names and size caps;
   do not package arbitrary file contents, caches, Trash, recents, or telemetry.
5. **Fixture-only tests** — synthetic Windows JSON/ZIP fixtures in the test
   tree, temporary roots, corrupt/partial archives, unknown-member preservation,
   one-click mappings, unsupported path retention, traversal/absolute/duplicate
   member rejection, hash/length failures, interrupted transaction recovery,
   backup restoration, and export member/manifest rules. No personal or real
   XDG paths.

### Out of scope

- Settings/import/export UI or changes to `linux/src/main.cpp`.
- Module 6 desktop integrations; Settings pages and cross-platform controls
  (Module 7); modifications to the Windows reference under `src/`.
- Arbitrary file migration, automatic Windows-to-Linux path translation, NTFS
  ADS reads/writes, copying user theme files without explicit selection, or
  claims of Omarchy/Wayland behavior.

### Deliverables

- A safe archive/migration layer under `linux/src/settings/` or a justified
  sibling layer, using the existing store and transaction/backups directories.
- Fixture-only CTest coverage, CMake registration, and zero-warning build.
- `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` with Step 0 review, formats and
  decisions, threat/failure model, transaction recovery rules, test/build/
  sanitizer evidence, and unverified list.
- Update `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, `AGENTS.md` if an
  invariant/baseline changes, the settings inventory status, and this prompt.
  Commit, push only the active branch, and open/update its PR.

## Definition of done for any slice

1. Zero warnings under `-Wall -Wextra -Wpedantic`.
2. New behaviour (and any Step 0 fix) covered by a headless, fixture-only
   CTest target; existing targets stay green.
3. Baselines hold: static `-no-icu` **11/12** (only `name-comparison` is
   environment-limited) and ICU **12/12** before your change; with N new targets
   expect **(11+N)/(12+N)** native and **(12+N)/(12+N)** ICU.
4. New/changed C++ is ASan+UBSan+LSan clean.
5. `git diff <base> -- src/` is empty.
6. The slice doc records the Step 0 audit, contract-to-code mapping,
   verification matrix, failure behavior, and a "not verified" list. The key
   catalog stays in `docs/OMARCHY-SETTINGS-INVENTORY.md`; the store contract in
   `docs/OMARCHY-SETTINGS-STORE-SLICE.md`.
7. `docs/OMARCHY-MIGRATION.md`, `AGENTS.md`, `linux/README.md` (when
   applicable), and this file are updated; branch pushed; PR open.
