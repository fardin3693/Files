# Module 5, slice 3 — preference adapters

Status: **implemented and verified headlessly in the sandbox** (Qt 6.5.3
static `-no-icu`, ICU-enabled re-check, and ASan+UBSan+LSan). This slice adds
headless adapters only: no Settings UI, no settings loading in
`linux/src/main.cpp`, no Module 6 services, and no changes under `src/`.
Omarchy/Hyprland/Wayland execution remains deferred by the user's standing
instruction.

Date: 2026-12-09. Active branch: `arena/9de94911-files`, based on
`aafe823acf1f11282f17c09d5bf38664b78635fc`.

---

## 0. Step 0 — review gate and `SettingsStore` audit

### 0.1 Base verification before this slice

The unchanged base commit was archived to `/tmp/omarchy-step0-source`, built
in Release against the pinned static Qt 6.5.3 `-no-icu` installation, and
re-checked with the ICU-enabled runtime before adapter work began.

| Check | Result | Qualification |
|---|---|---|
| Base Release build (`-Wall -Wextra -Wpedantic`) | **PASS** | Existing prototype and tests compiled without project warnings. |
| Base static `-no-icu` CTest | **10/11** | Only the known POSIX collation failure in `name-comparison`; remaining targets passed. |
| Base ICU-enabled re-check | **11/11** | The filesystem foundation's `chown` ownership case reports its expected sandbox skip and exits successfully. |
| `git diff <base> -- src/` | **empty** | The Windows reference remains untouched. |
| `linux/src/main.cpp` | unchanged | No Settings UI or settings wiring is part of this slice. |

### 0.2 `SettingsStore` contract audit

Reviewed `linux/src/settings/settings_roots.{h,cpp}`, `flat_json.{h,cpp}`,
`settings_store.{h,cpp}`, the slice-2 test, and the Linux contract in inventory
§5 against the required invariants:

| Audit area | Result |
|---|---|
| Root injection / fail-closed XDG | **PASS** — stores take `SettingsRoots`; tests use `explicitRoots()` and disposable roots; `rootsFromEnvironment()` takes a synthetic `QProcessEnvironment` value and rejects relative XDG/HOME roots. |
| Raw preservation / types | **PASS** — top-level raw keys/values survive unrelated edits; integer lexemes and `quint64` are preserved; mismatches return caller defaults and retain the raw token. |
| Schema/version handling | **PASS** — missing schema is v0; explicit v0→v1 migration backs up first; newer versions are read-only; malformed/negative versions are recoverable errors, not v0. |
| Defaults / migration | **PASS** — reads do not materialize defaults; no-op flush does not write or migrate; migration is explicit and idempotent. |
| Lock / merge / durability | **PASS** — bounded `QLockFile`; re-read/merge under lock; exclusive no-follow sibling temp; full write, file `fsync`, descriptor-relative `renameat`, and directory `fsync`; pending edits survive pre-rename failures. |
| Corruption / backup | **PASS** — exact corrupt/pre-v1 bytes are backed up before replacement; failure leaves the store read-only; backup/replace operations are descriptor-relative and no-follow. |
| Config/Data storage areas | **PASS** — both use the same store machinery; Data files, lock, and temp remain under `<dataRoot>/files/`; backup files remain under Config `files/backups/`. |
| `QLockFile` Unix behavior | **REVIEWED** — the pinned Qt 6.5.3 implementation creates the lock with `O_EXCL`, takes `flock`, writes its owner record, and fsyncs. Stale-lock handling remains Qt-managed; process-crash/stale-lock recovery is not independently fault-injected. |
| Read-path special files | **DEFECT FOUND AND FIXED** — `readDisk()` previously could block opening a FIFO at a settings path. It now uses `O_NONBLOCK`, checks `fstat()` and requires a regular file; a FIFO regression fixture proves refusal without a writer. |
| Symlink traversal | **HARDENED AND TESTED** — store directory components are walked with `openat(..., O_NOFOLLOW)`; leaf reads reject symlinks; replacement is relative to an opened directory descriptor. Config and Data app-directory symlink fixtures, and a symlinked store leaf, leave their targets unchanged. |

The no-follow and Config/Data work, including the updated diagnostic referring
to the selected XDG root, is included in this branch's `SettingsStore` diff
and is documented as a slice-3 Step 0 hardening of the slice-2 persistence
layer. The scope remains SettingsStore reuse, not a second persistence path.

### 0.3 No personal-data access

Every settings root in tests is a disposable `QTemporaryDir`. Xattr behavior
is injected with deterministic hooks except for one temporary-file
round-trip-or-fallback probe using the default descriptor-based implementation.
No test reads or writes a real `$HOME`, `~/.config`, `~/.local/share`, live
XDG directory, personal file, mount, or Trash.

---

## 1. What was added

```text
linux/src/settings/preference_types.h         numeric enum values, SortOptionsSnapshot, HiddenItemPolicy
linux/src/settings/raw_json_values.{h,cpp}    raw-preserving nested arrays/objects/string arrays
linux/src/settings/preference_adapters.{h,cpp} layout, tags, favorites, actions, xattr/fallback adapters
linux/src/core/entry_model_roles.h             shared dotfile/explicit-hidden roles
linux/src/core/fs_entry_model.{h,cpp}          explicit-hidden path input and role
linux/src/core/name_order_proxy_model.{h,cpp}  SortOptionsSnapshot sort/filter boundary
linux/tests/settings_adapters_test.cpp         seven fixture-only adapter groups
linux/tests/settings_store_test.cpp            no-follow/Data/FIFO regressions (14 groups total)
linux/CMakeLists.txt                           adapter source and CTest registration
```

Everything serializes JSON through `SettingsStore` and `FlatJsonObject`/
`JsonToken`. The adapters do not write JSON through a separate `QFile` path.
The xattr value itself is the per-file metadata boundary; the JSON fallback is
a `SettingsStoreArea::Data` store.

---

## 2. Contract-to-code mapping

| Contract | Implementation and behavior |
|---|---|
| **Per-folder layout** — `layout_preferences.json` | Config-area `LayoutPreferencesStore`; root object carries `$schemaVersion` and `entries`. Each record uses `lastKnownPath`, optional unsigned `device`/`inode`, and a `preferences` object. Lookup is exact normalized absolute path first, then `(st_dev, st_ino)` only after re-statting the current non-symlink directory; a stale caller-supplied identity is never trusted. An explicit save refreshes `lastKnownPath`, preserves unknown record/preference/root fields, and coalesces matching path/identity duplicates. |
| **Layout defaults and sync** | `layoutDefaultsFromSettings()` reads global layout keys from the supplied `SettingsStore`: layout/sort/group values, both priority toggles, column widths/visibility, property columns, and order. Adaptive global layout seeds per-folder Details with `IsAdaptiveLayoutOverridden=false`. When `SyncFolderPreferencesAcrossDirectories` is true, lookup bypasses stored folder records and save returns a diagnostic directing the caller to global layout settings. |
| **Column legacy migration** | `LayoutPreferencesItem` reads current `Columns` / `ColumnOrder` arrays and legacy per-column objects. It maps known legacy fields to `columnId|width|visible`, keeps Name visible, preserves unknown members, and converts only on explicit save; known legacy fields are removed from the nested `ColumnsViewModel` on that explicit write. Widths use invariant-culture shortest round-trip formatting; zero is accepted. `DefaultPropertyColumns` keeps unknown property IDs rather than mapping them to a different Linux property. |
| **File-tag definitions** — `filetags.json` | Config-area `FileTagDefinitionsStore`, with `FileTagList` and the four stable reference UIDs (`Home`, `Work`, `Photos`, `Important`) as read-time defaults. Definition order and unknown fields are retained. Duplicate or empty UIDs are rejected on explicit save. Reading defaults creates no file. |
| **Per-file tag associations** — xattr + fallback | Xattr name is **`user.files.tags`**; value is a JSON array of stable tag UID strings. Default Linux operations use a no-follow parent-directory walk, `openat(..., O_NOFOLLOW)`, `fgetxattr` / `fsetxattr` / `fremovexattr`; the entry is never reached through a final symlink or a symlinked parent. Symlink entries are stored only in the Data fallback. `ENODATA`, unsupported xattrs, permission denial, and size/support failures use `<dataRoot>/files/file_tags.json` with ordered `tagUids`, exact `path`, and optional device/inode identity. |
| **Fallback identity safety** | The fallback searches a validated identity first, so an association can follow a same-filesystem rename. If the current identity exists but differs from the identity stored for an exact-path record, the record is treated as stale and its tags are not attached to a replacement file. Exact path is used when identity metadata is unavailable. An explicit later `setTags()` refreshes the path and identity while preserving unknown fields. |
| **Ordered favorites** — `pinned_folders.json` | Data-area `FavoritesStore` stores an ordered `entries` array. Reads accept legacy string paths and current objects with `path`. Add/move/remove operate on normalized absolute Linux paths, deduplicate known paths, preserve unknown records/fields, and never check mount existence; an offline/missing mount stays pinned until explicit removal. |
| **Action bindings** | `ActionSettingsAdapter` exposes typed `CommandCode`, `KeyBinding`, and `CommandParameter` with unknown object members retained. Missing, `null`, or empty `ActionsV2` means built-in defaults; an empty `KeyBinding` is an explicit unbound sentinel. Non-object/future opaque records are retained on typed read/write. |
| **Toolbar and context menu** | Toolbar contexts in `CustomToolbarItems` keep optional command code/group fields, `ShowIcon`/`ShowLabel` defaults, unknown members, and other contexts. `found=false` removes that context to use built-ins; `found=true` with an empty array persists a distinct empty override. `LastKnownToolbarDefaults` preserves arbitrary command IDs and other contexts. The context-menu adapter accepts only the 14 reference-defined visibility keys and rejects unknown keys. |
| **Sort and hidden-item boundary** | `SortOptionsSnapshot` retains numeric sort/group enums (including unknown underlying values), directions, property IDs, folder/file priority toggles, and the independent `ShowDotFiles` / `ShowHiddenItems` values. `NameOrderProxyModel` consumes Name/Size/DateModified, direction, `SortFilesFirst`, and `SortDirectoriesAlongsideFiles`; Type, unknown sort options, and Group-by presentation are not silently remapped. `FsEntryModel` exposes an explicit-hidden role from a supplied absolute-path set. The proxy filters at the presentation edge; `linux/src/fs/` continues to enumerate all entries. No `.hidden` parser or Settings UI is added. |

---

## 3. Tests and regression coverage

`settings-adapters-test` uses `QCoreApplication`, an in-memory `FakeEntryModel`,
synthetic JSON, deterministic xattr hooks, and disposable `QTemporaryDir`
fixtures. It has seven groups:

| Group | Coverage |
|---|---|
| `testLayoutPathIdentityDefaultsAndMigration` | global defaults, adaptive fallback, real temp-directory rename, verified identity fallback, stale identity hint rejection, path refresh, unknown raw values, legacy columns/order, and sync bypass/refusal |
| `testTagDefinitionsRoundTrip` | four built-in definitions/UIDs with no eager write, stable UID round-trip, unknown raw fields, duplicate UID refusal |
| `testFavoritesOrderingAndRetention` | missing mount retention, string/object inputs, normalization, dedupe, move order, explicit remove, and preservation of opaque fields/records |
| `testActionsToolbarAndContextSentinels` | empty hotkey sentinel, empty ActionsV2 default sentinel, typed records, unknown fields/contexts/IDs, nullable toolbar fields, empty-vs-absent override, context-menu defaults/allowlist |
| `testXattrAndInjectedFallbackAssociations` | deterministic supported/`ENOTSUP` hooks, tag order/dedupe, fallback preservation, rename lookup/update, symlink and symlinked-parent no-follow, stale inode/path replacement rejection, path-only fallback, and default fd-based xattr round-trip or safe host fallback |
| `testSortSnapshotGroupingInputs` | Name/Size/Date inputs, folder/file grouping toggles, unknown sort option not silently mapped |
| `testHiddenPolicySeparatesDotfilesAndExplicitMarker` | all four dot/explicit-hidden combinations, `FsEntryModel` role separation, proxy filtering, visibility invalidation after marker update |

The existing `settings-store` group now contains fourteen groups, including
symlinked Config/Data app-directory and store-leaf refusal, Data-area
round-trip, and FIFO/non-regular-file refusal. Store-specific coverage is
listed in `docs/OMARCHY-SETTINGS-STORE-SLICE.md` §3 and its addendum above.

---

## 4. Failure behavior and safety boundaries

| Condition | Behavior |
|---|---|
| Invalid/non-absolute preference path | Adapter returns a structured failure; it does not write a relative path. |
| Malformed `entries` array or top-level toolbar object | Explicit mutation is refused with an adapter diagnostic; the original raw token is not replaced by that mutation. |
| Unknown nested members / raw number lexemes | Kept by `JsonToken` and written unchanged unless the caller explicitly changes that field. |
| Newer/invalid/corrupt settings schema, failed backup, lock/temp/fsync/rename failure | Inherited from `SettingsStore`: read-only or failed write with structured error; no second persistence implementation. |
| Xattr unavailable or permission denied | Use the Data fallback. If fallback persistence fails, return the underlying store diagnostic. If native xattr was already updated but stale-index cleanup fails, report `partial=true` rather than claiming a complete operation. |
| Symlink target / symlinked parent | Never call the xattr operation on the target through a symlink. Symlink itself may have a fallback association; a path requiring a symlinked parent is refused for writes and uses path fallback for reads only. |
| Replaced file at same path with a different known inode | Do not attach the old fallback tags by path; a same-path record with no usable identity may still use exact-path fallback. |
| Offline/missing favorite | Retain it in order; no mount/existence test is performed. |
| Unsupported sort/group enum | Keep the integer in the snapshot; proxy does not map unsupported sort to Name or invent Group-by rendering. |

The default fd-based xattr test is a disposable probe, not a claim that every
Omarchy target filesystem or mount permits `user.*` xattrs. Per-file fallback
uses SettingsStore's process lock and atomic-replace protocol.

---

## 5. Verification matrix (current branch, 2026-12-09)

| Check | Result |
|---|---|
| Full Release build (`/tmp/proto-build`, Qt 6.5.3 `-no-icu`, `-Wall -Wextra -Wpedantic`) | **PASS** — all libraries, prototype, and 12 test executables built; no project compiler warnings observed. |
| Native CTest | **11/12** — only `name-comparison` aborts because the static Qt build lacks ICU case-insensitive POSIX collation; `settings-store` and `settings-adapters` pass. |
| ICU-enabled re-check (`python3 linux/tools/icu-recheck.py --qt /tmp/qtwidgets-install --out /tmp/icurun-final`) | **12/12 PASS** — filesystem foundation reports its documented sandbox `chown` skip; the target exits 0. |
| ASan + UBSan + LeakSanitizer — `settings-store-test` | **PASS** — 14 groups, `ASAN_OPTIONS=detect_leaks=1`, `UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1`. |
| ASan + UBSan + LeakSanitizer — `settings-adapters-test` | **PASS** — 7 groups, same sanitizer options. |
| `git diff <base> -- src/` | **empty** — no Windows reference changes. |
| `linux/src/main.cpp` | unchanged — adapters are not wired into the prototype shell. |

The filesystem foundation's `chown` skip is expected in the sandbox; no test
failure is hidden or ignored. Build/test directories and the Qt toolchain are
under `/tmp` and must be recreated in a new sandbox session.

Commands used:

```bash
export PATH=/tmp/toolsvenv/bin:$PATH
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure
python3 linux/tools/icu-recheck.py --qt /tmp/qtwidgets-install --out /tmp/icurun-final

cmake -S linux -B /tmp/proto-asan-build -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
      -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
      -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/proto-asan-build \
      --target settings-store-test settings-adapters-test -j2
ASAN_OPTIONS=detect_leaks=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
      /tmp/proto-asan-build/settings-store-test
QT_QPA_PLATFORM=offscreen ASAN_OPTIONS=detect_leaks=1 \
      UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
      /tmp/proto-asan-build/settings-adapters-test
```

---

## 6. Not verified / next bounded task

- No settings page, user-facing control, shell preference wiring, or
  `SettingsStore` construction in `linux/src/main.cpp`; the adapter boundary is
  tested independently only.
- No Omarchy, Hyprland, Wayland, AT-SPI, or real XDG directory was used. No
  real user settings were read or modified.
- Xattr support/permissions are filesystem- and mount-dependent; the default
  adapter probe covers only the sandbox filesystem. Other filesystems, FUSE,
  network mounts, ACLs, SELinux/AppArmor, crash recovery, and concurrent
  cross-process mutation under real XDG roots remain unverified.
- `.hidden` marker discovery is not implemented; explicit hidden paths enter
  through `FsEntryModel::setExplicitlyHiddenPaths()`. Group-by display,
  unsupported Type sorting, and persistence-driven model updates remain later
  work.
- ZIP import/export, manifest/path validation, transactional multi-file
  recovery, legacy one-click translation, and representative Windows settings
  migration fixtures remain Module 5 slice 4. Settings UI remains Module 7.

**Next bounded task:** Module 5, slice 4 — migration/archive hardening per
`docs/OMARCHY-SETTINGS-INVENTORY.md` §5.5–§6 and
`docs/OMARCHY-NEXT-AGENT-PROMPT.md`.
