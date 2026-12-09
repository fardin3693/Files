# Handoff prompt — next migration agent

> Purpose: direct, self-contained execution instructions for the next AI agent
> session continuing the Omarchy Linux migration (the user will simply point the
> agent at this file). Keep this file updated at the end of every slice.
>
> Last updated: 2026-12-09, after Module 5 slice 2 (Qt Core settings store).
> **10 bounded slices done, roughly 25–37 remaining** (authoritative table:
> `docs/OMARCHY-MIGRATION.md` §"Remaining work").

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
   catalog with enum domains (§2), `LayoutPreferencesItem` / tags / favorites /
   keybindings (§3), Linux applicability (§4), storage contract (§5), and the
   slice plan (§6) whose row "3 — preference adapters" defines your task.
4. `docs/OMARCHY-SETTINGS-STORE-SLICE.md` — Module 5 slice 2: the
   `SettingsStore` you build on (`linux/src/settings/`), its contract-to-code
   mapping, failure table (§5), and unverified list (§7). **Do not fork a
   second persistence path**; every new JSON file goes through this store's
   lock/temp/`fsync`/`rename`/backup machinery.
5. `docs/OMARCHY-SORT-PARITY-SLICE.md` (blocked `SortOptions` hooks that your
   typed snapshot unblocks) and `docs/OMARCHY-FS-WIRING-SLICE.md`
   (`FsEntryModel`, the consumer of the hidden-item policy).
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
| 3 Core behavior | Name/Size/Date ordering done; **Type ordering** (needs Module 6 MIME/archives) and **`SortOptions`/grouping toggles** (need Module 5 settings — slice 3 provides them) remain |
| 4 Filesystem foundation | Done (slices 1–4): `files-fs-foundation`, `files-shell-model`, wired into `linux/src/main.cpp` |
| 5 Settings and persistence | Slice 1 (inventory) and slice 2 (`files-settings-core`: `settings_roots`, `flat_json`, `settings_store`, `settings-store` test) done. **The store is wired to no consumer yet.** Slice 3 is next; slice 4 (archive/migration hardening) after |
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

# Project build + static -no-icu tests (expect 10/11: name-comparison aborts on
# POSIX collation only; fs-foundation prints its sandbox chown SKIP and passes)
cd /home/user/Files
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure

# ICU re-check (expect 11/11). New CTest targets are picked up automatically;
# the script adds -I src/core -I src/fs -I src -I tests, so put new headers
# under linux/src/<layer>/ and include them as "<layer>/<name>.h". Do not edit it.
/tmp/toolsvenv/bin/pip download --no-deps -d /tmp/pyside PySide6-Essentials==6.5.3
cd /tmp/pyside && python3 -m zipfile -e PySide6_Essentials-*.whl extracted
cd /home/user/Files && python3 linux/tools/icu-recheck.py

# Sanitizers for new/changed C++ (shared ICU runtime; stubs come from icu-recheck)
W=/tmp/pyside/extracted/PySide6/Qt/lib
g++ -std=c++17 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I/tmp/qtwidgets-install/include -I/tmp/qtwidgets-install/include/QtCore \
    -Ilinux/src -Ilinux/tests <sources...> -o /tmp/asan/<test> \
    -L$W -l:libQt6Core.so.6 -L/tmp/icurun/stubs -Wl,--allow-shlib-undefined -lpthread -ldl
LD_LIBRARY_PATH=$W:/tmp/icurun/stubs ASAN_OPTIONS=detect_leaks=1 \
    UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 /tmp/asan/<test>
```

Tip: the Qt build tree already has headers and `moc` before `cmake --install`
finishes, so `icu-recheck.py --qt /tmp/qtsrc --out /tmp/icurun-pre -k <name>`
lets you iterate on a new test while the static install is still building.

## Step 0 — review gate (before starting Module 5, slice 3)

1. Rebuild the toolchain and confirm the **unchanged** Linux-code baseline:
   Release build **0 compiler warnings**, static `-no-icu` **10/11**, ICU
   re-check **11/11**. Do not mask any other failure.
2. Review `docs/OMARCHY-SETTINGS-STORE-SLICE.md` and `linux/src/settings/`
   against inventory §5: root injection and fail-closed XDG resolution; raw
   preservation of keys and values; `$schemaVersion` handling (missing → v0,
   v1, newer → read-only, invalid → recoverable error); read-time defaults with
   no eager write; mismatch preservation; lock → re-read → merge → temp /
   `fsync` / `rename` / directory `fsync`; corrupt and `pre-v1` backups;
   read-only states; `FailureHook` coverage. Re-run `settings-store` under
   ASan+UBSan+LSan. Confirm `git diff <base> -- src/` is empty and
   `linux/src/main.cpp` is unchanged since slice 2 did not touch it.
3. Fix any real defect found in a prior slice **first**, with a fixture-only
   regression test, and record it in the new slice document. Do not silently
   broaden the task.

## Your bounded task — Module 5, slice 3: preference adapters

Implement the typed adapters from inventory §6 (row "3 — preference adapters")
**on top of `SettingsStore`**. No settings pages, no user-facing controls, no
Module 6 integrations (udisks2, portals, MIME), no ZIP import/export
transaction (that is slice 4). `src/` stays untouched.

### In scope

1. **Per-folder layout store** (`layout_preferences.json`; inventory §3.1,
   §5.2): object with `$schemaVersion` and an `entries` array. Each entry
   carries `lastKnownPath`, optional device/inode identity, and the serialized
   `LayoutPreferencesItem` fields — take the exact field list and numeric enum
   domains from inventory §2.10/§2.11/§3.1. Path lookup with identity fallback
   across rename; unknown entry fields preserved; defaults fall back to the
   global `LayoutSettingsService` keys read through `SettingsStore`.
2. **File-tag definitions** (`filetags.json`: `$schemaVersion` + `FileTagList`
   with uid/name/color; inventory §2.6/§3.2) and a **per-file association
   store**: an xattr adapter (name it and justify it in the doc, e.g.
   `user.files.tags`) plus the `${XDG_DATA_HOME}/files/file_tags.json` fallback
   when xattrs are unsupported (`ENOTSUP`) or not permitted. Stable tag UIDs;
   unknown definition fields preserved; never follow symlinks when reading or
   writing xattrs on an entry.
3. **Ordered favorites** (`pinned_folders.json`; inventory §3.3): ordered path
   entries with `$schemaVersion`, dedupe, move, and missing-path retention
   (never drop a pinned path because it is currently unmounted).
4. **Action keybinding / toolbar adapters** (inventory §2.1
   `ActionsSettingsService`, §2.8 toolbar/context-menu keys): typed read/write
   of `ActionWithParameterItem`-shaped records with the reference's sentinel
   semantics (empty list = "all defaults"; explicit empty hotkey = "unbound"),
   unknown members preserved.
5. **Typed `SortOptions` snapshot and hidden-item policy boundary**: a value
   type (sort column, direction, `prioritizeFilesOrFolders`, group-by,
   `ShowDotFiles`/`ShowHiddenItems`) resolved from global + per-folder
   preferences and exposed to `FsEntryModel` / `NameOrderProxyModel` **as an
   input only**. Module 3's ordering rules stay where they are; connect the
   blocked hooks in `docs/OMARCHY-SORT-PARITY-SLICE.md` only if that stays
   small, otherwise leave wiring to Module 7 and say so. The hidden-item policy
   distinguishes dotfiles from an explicit hidden marker and never filters
   inside `linux/src/fs/`.
6. **Headless CTest target(s)** on `QTemporaryDir`/in-memory fixtures only:
   path/identity fallback and rename, unknown-preference preservation, tag
   definition/association round-trip, xattr-unavailable fallback (simulate
   `ENOTSUP` deterministically through an injectable hook — do not depend on
   the sandbox filesystem), hidden-dot vs explicit-marker distinction,
   keybinding sentinels, column/order migration, favorites ordering, defaults.
   Keep the target structure compatible with `linux/tools/icu-recheck.py`.

### Out of scope

- Settings UI, settings pages, or shell controls for any of the above.
- ZIP import/export, the `transactions/` journal, legacy one-click
  translation, Windows-fixture migration (slice 4).
- Desktop services (Module 6); modifying `src/`; running on
  Omarchy/Hyprland/Wayland.

### Deliverables

- Adapters under `linux/src/settings/` (or a sibling layer you justify),
  CMake/CTest registration, fixture-only tests.
- `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md`: Step 0 results, contract-to-code
  mapping, test/build/sanitizer evidence, failure behavior, honest unverified
  list.
- Update `docs/OMARCHY-MIGRATION.md` (stage, slice counts); `AGENTS.md` if an
  invariant or baseline changes; `linux/README.md`; and this prompt to point to
  Module 5 slice 4 (or to Module 3's unblocked `SortOptions` work if slice 4 is
  judged unnecessary — write the reason). Commit, push only the active branch,
  open/update its PR.

## Definition of done for any slice

1. Zero warnings under `-Wall -Wextra -Wpedantic`.
2. New behaviour (and any Step 0 fix) covered by a headless, fixture-only
   CTest target; existing targets stay green.
3. Baselines hold: static `-no-icu` **10/11** and ICU **11/11** before your
   change; with N new targets expect **(10+N)/(11+N)** and **(11+N)/(11+N)**.
4. New/changed C++ is ASan+UBSan+LSan clean.
5. `git diff <base> -- src/` is empty.
6. The slice doc records the Step 0 audit, contract-to-code mapping,
   verification matrix, failure behavior, and a "not verified" list. The key
   catalog stays in `docs/OMARCHY-SETTINGS-INVENTORY.md`; the store contract in
   `docs/OMARCHY-SETTINGS-STORE-SLICE.md`.
7. `docs/OMARCHY-MIGRATION.md`, `AGENTS.md`, `linux/README.md` (when
   applicable), and this file are updated; branch pushed; PR open.
