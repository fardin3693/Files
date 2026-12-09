# Module 5, slice 2 — Qt Core settings store

Status: **implemented and verified headlessly in the sandbox** (static
`-no-icu` Qt 6.5.3, ICU-enabled Qt 6.5.3 runtime, ASan+UBSan+LSan). No
Settings UI, no preference wiring in the prototype shell, no `src/` change, no
Omarchy/Hyprland/Wayland execution (deferred by the user's standing
instruction). Module 5 slice 3 re-audited this store and added no-follow path
and non-regular-file protections; see the audit addendum in
`docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` for current verification.
Date: 2026-12-09. Active migration target: C++17 + Qt 6 Widgets, Omarchy only.

This slice implements the reusable, headless persistence core specified in
`docs/OMARCHY-SETTINGS-INVENTORY.md` §5–§6: injected roots, a raw-preserving
flat-JSON store with `$schemaVersion`, typed defaults, per-store locking,
durable atomic replacement, corrupt-file backup/recovery, and the v0 → v1
migration. The key catalog and the Linux contract remain in the inventory;
this document records how the contract maps to code and what was verified.

---

## 0. Step 0 — review gate (done before implementation)

### 0.1 Clean-tree verification baseline

The pinned static `-no-icu` Qt 6.5.3 toolchain was rebuilt from the recipe in
`docs/OMARCHY-NAME-SORT-SLICE.md` (`/tmp/toolsvenv`, `/tmp/qtsrc`,
`/tmp/qtwidgets-install`), then the unchanged Linux tree (base commit
`7e25fc4a54591e255d066f0d47e6de927f8b047e`) was configured and built in
Release.

| Check | Result | Evidence / qualification |
|---|---|---|
| Release configure + build (`-Wall -Wextra -Wpedantic`) | **PASS** | zero `warning:` lines in the project build log (Qt's own configure emits its usual CMake policy / CUPS notes, which are not project warnings) |
| Static `-no-icu` CTest | **9/10 PASS** | only `name-comparison` fails, with the documented POSIX case-insensitive-collation abort |
| ICU-enabled re-check (`linux/tools/icu-recheck.py`) | **10/10 PASS** | `fs-foundation-test` reports its documented sandbox `chown` skip (uid 1001 cannot `chown`); the target exits 0 |
| `git diff <base> -- src/` | **empty** | `src/` untouched by slice 1 and by this slice |

### 0.2 Module 5, slice 1 audit (`docs/OMARCHY-SETTINGS-INVENTORY.md`)

| Audit item | Result |
|---|---|
| 180 typed properties across the ten property-bearing services | **CONFIRMED** against `src/Files.App/Services/Settings/*.cs`: Actions 1, App 3, Appearance 25, Application 4, DevTools 3, FileTags 1, Folders 19, General 71, InfoPane 5, Layout 48 (counted as getters per service; `LayoutSettingsService` has 48 `get` accessors, of which two `List<string>?` properties and 46 `Get(...)` calls). |
| Shared `ISettingsSharingContext` root and `BaseJsonSettings.Get/Set` using `CallerMemberName` → PascalCase JSON keys | **CONFIRMED** (`src/Files.App/Utils/Serialization/BaseJsonSettings.cs`). |
| `SettingsStore.cs` reference write path: `<path>.<guid>.tmp`, `Flush(true)`, `File.Move(temp, path, true)`, `.lock` lease with 20 ms retries up to 5 s, pending writes retained on failure, JSON parse failure → cached fallback, zero-length file → empty object, duplicate keys → last value wins (`Dictionary` indexer) | **CONFIRMED** (`src/Files.App.Server/Settings/SettingsStore.cs`, `FileWriteLease.cs`). The Linux store keeps the 5 s bound, the empty-file rule, and last-wins duplicate keys. |
| Enum domains numeric, nullable collections default `null`, unknown keys retained as `JsonElement` | **CONFIRMED** (§1.1, §2.11 spot-checked against `LayoutSettingsService.cs` / `GeneralSettingsService.cs`). |
| §0 Module 4 slice 4 audit and §7 "no Linux settings code exists" statement | **ACCURATE** — no Linux implementation or `src/` change was introduced by slice 1. |
| Defects found in prior slices requiring a fix | **NONE** — no Step 0 code fix or regression test was needed. |

`LayoutPreferencesItem`, file-tag/Registry/ADS behavior, ZIP member names, and
`WindowEx` auxiliary state were re-read for scope only; they are consumed by
slices 3–4, not by this store.

---

## 1. What was added

```text
linux/src/settings/settings_roots.{h,cpp}   SettingsRoots, explicitRoots(), rootsFromEnvironment()
linux/src/settings/flat_json.{h,cpp}        JsonToken, JsonMember, FlatJsonObject (validating scanner + raw tokens)
linux/src/settings/settings_store.{h,cpp}   SettingsStore (load / typed get / set / flush / migrate / update)
linux/tests/settings_store_test.cpp         headless fixture-only CTest target `settings-store`
linux/CMakeLists.txt                        files-settings-core (Qt6::Core only) + settings-store test
```

Headers are included as `"settings/<name>.h"` from the `linux/src` root so
`linux/tools/icu-recheck.py` (which adds `-I src`) resolves them without
edits. `linux/src/main.cpp` is unchanged: no prototype code constructs a store
yet, so nothing in the shell can touch a real XDG directory.

## 2. Contract-to-code mapping

| Inventory contract | Implementation |
|---|---|
| §5.1 injected roots; production XDG resolution; set-but-relative XDG is an error; never fall through to a real home in tests | `SettingsRoots { configRoot, dataRoot, cacheRoot }` + `appConfigDir()/appDataDir()/appCacheDir()/backupsDir()/transactionsDir()`. `explicitRoots()` rejects empty/relative paths (`RootsErrorKind::EmptyRoot`). `rootsFromEnvironment(QProcessEnvironment)` takes the environment **by value** (never reads `qgetenv` implicitly): absolute `XDG_*_HOME` wins, empty counts as unset, a relative value is `RelativeXdgPath`, and an unset/relative `$HOME` needed for a fallback is `HomeUnavailable`. No partial roots are returned on failure. A store on invalid roots is read-only and never touches the disk. |
| §5.1 `0700` dirs / `0600` files, no symlink following in store-controlled paths | `makeDirectoryTreeNoFollow()` walks each component with descriptor-relative `openat(..., O_NOFOLLOW)` and creates missing directories with `mkdirat(..., 0700)` (umask applies). Existing ordinary directories are accepted whatever their mode; a symlink in the XDG root, app-directory path, or settings leaf is rejected. Temp files/backups use `O_EXCL\|O_NOFOLLOW\|O_CLOEXEC, 0600`; final replacement is `renameat()` relative to the already-open settings directory. |
| Regular settings leaves only | `readDisk()` opens with `O_NOFOLLOW|O_NONBLOCK`, then `fstat()` requires `S_ISREG`. `O_NONBLOCK` prevents a FIFO placed at a store path from blocking startup; directories, devices, pipes, and sockets are refused as `ReadFailed` / read-only. |
| Config and Data roots | `SettingsStoreArea::{Config,Data}` chooses `<configRoot>/files/` or `<dataRoot>/files/` for the store, lock, and sibling temp. Both use the same lock/merge/fsync/rename logic; backups (including Data-area corrupt/pre-v1 stores) remain under the Config `files/backups/` directory. |
| §5.2 flat object, `"$schemaVersion": 1` reserved, not a service property | `FlatJsonObject` is an ordered flat object; `SettingsStore::merge()` always places `$schemaVersion` first; `set*`/`remove` on that key return `false`; `keys()` hides it. |
| §5.2 missing version = legacy v0; idempotent explicit migration; unknown members unchanged | Missing member → `diskSchemaVersion() == 0`. Plain `flush()` with no pending change is a no-op on a v0 file (no implicit migration). `migrateToCurrent()` or the first real change writes v1 after a `pre-v1` backup of the exact legacy bytes; a second call is a no-op and creates no second backup. Every untouched member is written back with its source bytes (`JsonMember::rawKey` + `JsonToken::raw`), including nested whitespace, `1.0` vs `1`, `1e3`, and 64-bit unsigned integers. |
| §5.2 newer version → refuse writes, never downgrade; malformed/negative version → recoverable schema error, not v0 | `$schemaVersion > 1` → `LoadState::ReadOnlyNewer`, reads allowed, `flush()`/`migrateToCurrent()` return `SettingsErrorKind::ReadOnly`, bytes untouched. A non-integer or negative version → `InvalidSchemaVersion` (backup + diagnostic), sibling members are kept in memory, `diskSchemaVersion() == -1`, and the next explicit change rewrites the version. |
| §5.2 defaults at read time; no eager default dump | `getBool/getInt/getUInt/getDouble/getString/getArray/getObject(key, default)` return `SettingsRead<T>{ value, status, message }` with `ReadStatus::Default` when absent; a default read never materializes a key; `flush()` with nothing pending writes nothing (the file stays absent). |
| §5.2 unknown enum integers never coerced to zero | Integers are returned verbatim (`DefaultLayoutMode: 99` reads as 99); the store has no enum knowledge. |
| §5.3 per-store bounded lock | `QLockFile(<store>.lock).tryLock(lockTimeoutMs)` (default 5000 ms, matching the reference lease bound). Timeout → `LockTimeout`; permission/other → `LockFailed`. |
| §5.3 unique sibling temp, exclusive/no-follow, full write, `fsync`, `rename(2)`, directory `fsync` | `atomicReplace()`: `<store>.<pid>.<random36>.tmp` with `O_EXCL\|O_NOFOLLOW`, `writeAll()` loop (EINTR-safe), `fsync(fd)`, `close`, `rename(2)`, `fsync(dirfd)`. Any failure before the rename unlinks only the temp file. |
| §5.3 re-read/merge under lock; retain pending on failure; never report a failed write as success | `flushLocked()`: lock → `readDisk()` → `applyDiskRead()` → apply the ordered pending ops on top of the fresh on-disk object → write. Failure returns `FlushResult{ ok=false, error }` with pending retained; success clears pending. A failed *directory* fsync (rename already done) returns `ok=false, wroteFile=true, DirectoryFsyncFailed` and clears pending because the content is on disk. |
| §5.4 malformed JSON / non-object root / invalid schema → structured diagnostic (path, category, offset, backup path, recovery action) | `SettingsDiagnostic{ kind, errnoValue, offset, storePath, backupPath, message, recoveryAction }` from `load()` and `lastDiagnostic()`. |
| §5.4 exact corrupt bytes to `backups/<name>.corrupt-YYYYMMDDTHHMMSSZ-<pid>.bak`, fsync file + dir; backup failure → read-only | `writeBackup()`; name collisions add `-N`; `BackupFailed` → `LoadState::ReadOnlyRecovery`, `flush()` → `ReadOnly`, the only copy is never overwritten; a half-written backup is unlinked. Re-reading the same corrupt bytes (load then flush) reuses the confirmed backup instead of creating another. |
| §5.4 continue with in-memory defaults; do not silently replace the bad file; a later explicit edit may write after the backup is confirmed | `LoadState::Recovered`: reads return defaults, `flush()` with no pending change writes nothing, and the first explicit change writes a fresh valid file. |
| §5.4 typed mismatch → default + diagnostic, raw token retained until the key is changed | `ReadStatus::TypeMismatch` with a message; the raw token is written back unchanged by unrelated flushes and replaced only by an explicit `set*` on that key. |
| §5.3/§6 concurrent updates | `update(mutate)` is a read-modify-write under the lock (used for the threaded counter test); two independent instances merging different keys keep both. |
| Deterministic failure injection (slice brief) | `SettingsStoreOptions::failureHook(WriteStage) -> errno` at `EnsureDirectory`, `Lock`, `ReadForMerge`, `CreateTemp`, `Write`, `FsyncFile`, `Rename`, `FsyncDirectory`, `BackupCreate`, `BackupWrite`, `BackupFsync`. Tests only; the default hook is empty. |

### Deliberate deviations and notes

- **Own JSON scanner.** `QJsonDocument` normalizes every number to `double`
  and cannot hold an opaque token, so it cannot satisfy "preserve raw values"
  or `quint64`. `flat_json.cpp` is an RFC 8259 validator (strings, escapes,
  `\u` surrogates, numbers, literals, depth cap 64) that records each
  top-level member's raw bytes; nested arrays/objects are decoded through
  `QJsonArray`/`QJsonObject` **for convenience access only**, and their raw
  bytes are what is written back unless the member is replaced.
- **Empty / whitespace-only file** is an empty v0 object, not corruption,
  matching the reference's `stream.Length == 0` rule; it gets no `pre-v1`
  backup because there are no bytes worth preserving.
- **Unreadable existing file** (`EACCES`, `EIO`) is `ReadFailed` →
  `LoadState::ReadOnlyUnreadable`: the store refuses to overwrite a file it
  cannot read.
- **Legacy one-click key translation** (`OpenItemsWithOneClick` /
  `OpenFoldersWithOneClick`, inventory §2.7/§5.4) is a preference adapter
  concern and is left to slice 3/4; this store does not interpret any key.
- **Invalid UTF-8 inside string tokens** is not validated by the scanner
  (control characters are rejected; bytes ≥ 0x80 pass through). Such a
  value is preserved byte-for-byte and `toString()` would decode it with
  replacement characters.

## 3. Tests (`settings-store`, headless `QCoreApplication`)

Every root is a `QTemporaryDir`; XDG tests use a synthetic
`QProcessEnvironment` built from scratch. No test reads or writes `$HOME`,
`~/.config`, `~/.local/share`, a real `XDG_*` directory, or Trash. At the
original slice-2 verification there were thirteen groups; Module 5 slice 3's
Step 0 audit added no-follow Config/Data paths and non-regular-file refusal,
bringing the current test to fourteen groups (see the addendum in
`docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md`). The slice-2 group list was:

| Group | Covers |
|---|---|
| `testRoots` | explicit roots (normalization, relative/empty rejection), XDG precedence and `$HOME` fallbacks, empty-as-unset, set-but-relative XDG → `RelativeXdgPath`, missing/relative `$HOME` → `HomeUnavailable`, invalid roots → read-only store that creates nothing |
| `testFlatJson` | duplicate keys (first position, last value), `\u00e9` and surrogate-pair decoding, nested raw bytes verbatim, syntax error offsets, non-object root, trailing garbage, raw control char, leading zero, depth cap, string encoding, shortest double lexeme, non-finite rejection, `uint64` max / overflow / negative, `1.0` not an integer but a double |
| `testMissingFileDefaults` | missing file → `Missing`, defaults for bool/int/string/array, no key materialization, no-op flush leaves the file absent, first write content, no temp leftovers, `0600` file / `0700` dir |
| `testTypesAndUnknownRoundTrip` | legacy v0 fixture with bool, int, negative, `uint64` max, double, `1.0`, `1e3`, escaped string, null, array, nested object, mismatch, escaped key, unknown object; typed reads incl. mismatches and opaque enum 99; set/remove/raw/reserved-key rejections; pending shadows; byte-exact expected v1 output; `pre-v1` backup byte-exact; reload, idempotent `migrateToCurrent()`, single backup; mismatch token replaced only on explicit set |
| `testExplicitMigrationAndEmptyFile` | plain flush never migrates implicitly; explicit migration with backup; idempotence; whitespace-only file loads as empty and needs no backup |
| `testConcurrentInstancesMerge` | two instances: A's key survives B's later write, B's remove applies, unknown member preserved |
| `testThreadedCounter` | 4 threads × 20 `update()` increments on separate instances → exactly 80, no failures, no temp leftovers |
| `testLockTimeout` | foreign `QLockFile` holder → `LockTimeout` within the bound, pending retained, file untouched, success after release |
| `testCorruptBackupAndRecovery` | parse error with offset and store path, backup under the injected root with the documented name and exact bytes, `Recovered` + defaults, load and no-op flush never replace the file, single backup across re-reads, explicit change writes a fresh file; non-object root; negative and string `$schemaVersion` keep siblings and repair on write |
| `testNewerSchemaReadOnly` | `$schemaVersion: 2` → `ReadOnlyNewer`, reads work, `flush()`/`migrateToCurrent()` → `ReadOnly`, bytes untouched, no backup |
| `testInjectedWriteFailures` | `EnsureDirectory`, `Lock` (timeout and failure), `ReadForMerge`, `CreateTemp`, `Write`, `FsyncFile`, `Rename`: not ok, expected kind and errno, recovery action, pending retained, last good file intact, no temp leftover, retry succeeds; `FsyncDirectory`: `ok=false, wroteFile=true`, content in place |
| `testInjectedBackupFailures` | corrupt file + `BackupCreate` failure → `ReadOnlyRecovery`, write refused, no partial backup, recovers once the backup succeeds; `BackupWrite`/`BackupFsync` leave no half backup; `pre-v1` backup failure blocks migration with pending retained |
| `testUnreadableExistingFile` | `chmod 0` file → `ReadFailed` / `ReadOnlyUnreadable`, write refused, file intact (skips with a note under root) |

## 4. Verification matrix (this session, sandbox)

| Check | Result |
|---|---|
| Release build, `-Wall -Wextra -Wpedantic` | **0 warnings** (new library, test, and unchanged targets) |
| Static `-no-icu` CTest | **10/11** — `settings-store` passes; `name-comparison` keeps its documented POSIX collation abort |
| `python3 linux/tools/icu-recheck.py` (PySide6-Essentials 6.5.3 runtime) | **11/11** — picked up `settings-store-test` automatically, no script edit |
| ASan + UBSan + LeakSanitizer (`settings-store-test`, `-fsanitize=address,undefined`, `detect_leaks=1`) | **clean**, exit 0 |
| `git diff <base> -- src/` | **empty** |
| `linux/src/main.cpp` | unchanged, still warning-free |

Commands are listed in §6.

## 5. Failure behavior summary

| Situation | `load()` / `loadState()` | Reads | `flush()` |
|---|---|---|---|
| No file | `Missing` | defaults | no-op until a change; then creates v1 |
| Valid v0 | `Loaded`, `diskSchemaVersion()==0` | stored | no-op without changes; `pre-v1` backup then v1 on first change or `migrateToCurrent()` |
| Valid v1 | `Loaded` | stored | writes only when something is pending |
| Malformed / non-object | `Recovered` + `ParseError`/`NonObjectRoot` + backup path | defaults | no-op without changes; fresh v1 file on first change |
| Invalid `$schemaVersion` | `Recovered` + `InvalidSchemaVersion` + backup path | stored siblings | schema rewritten with the first change |
| Newer `$schemaVersion` | `ReadOnlyNewer` + `UnsupportedNewerSchema` | stored | `ReadOnly`, file untouched |
| Corrupt and backup impossible | `ReadOnlyRecovery` + `BackupFailed` | defaults | `ReadOnly`; recovers when a later backup succeeds |
| File exists but unreadable | `ReadOnlyUnreadable` + `ReadFailed` | previous/none | `ReadFailed`, file untouched |
| Lock held beyond `lockTimeoutMs` | — | — | `LockTimeout`, pending retained |
| Temp create / write / fsync / rename fails | — | — | matching kind + errno, temp removed, last good file intact, pending retained |
| Directory fsync fails after rename | — | — | `ok=false`, `wroteFile=true`, `DirectoryFsyncFailed`; content is in place |

## 6. Commands

```bash
export PATH=/tmp/toolsvenv/bin:$PATH
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure        # expect 10/11
python3 linux/tools/icu-recheck.py                            # expect 11/11

# Sanitizers (shared ICU runtime from the PySide6 wheel; stubs from icu-recheck)
W=/tmp/pyside/extracted/PySide6/Qt/lib
g++ -std=c++17 -g -O1 -fsanitize=address,undefined -fno-omit-frame-pointer \
    -I/tmp/qtwidgets-install/include -I/tmp/qtwidgets-install/include/QtCore \
    -Ilinux/src -Ilinux/tests linux/src/settings/*.cpp linux/tests/settings_store_test.cpp \
    -o /tmp/asan/settings-store-test -L$W -l:libQt6Core.so.6 -L/tmp/icurun/stubs \
    -Wl,--allow-shlib-undefined -lpthread -ldl
LD_LIBRARY_PATH=$W:/tmp/icurun/stubs ASAN_OPTIONS=detect_leaks=1 \
    UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 /tmp/asan/settings-store-test
```

## 7. Not verified / known gaps (honest list)

- No Omarchy, Hyprland, or Wayland execution; no real `$HOME` or XDG directory
  was used anywhere (by design). Behavior on a real `~/.config/files` with
  user-set umask, NFS/FUSE semantics of `O_EXCL`/`rename`/`fsync`, or
  SELinux/AppArmor policies is unmeasured.
- Cross-**process** lock contention was exercised only in-process (threads
  with separate instances plus a foreign `QLockFile` holder); `QLockFile`'s
  stale-lock recovery across crashed processes relies on Qt's implementation
  and was not fault-injected.
- Crash-consistency (power loss between `rename` and directory `fsync`) is
  reasoned from the POSIX sequence, not tested with a crash harness.
- The scanner does not validate UTF-8 inside strings (see §2 notes).
- Nested arrays/objects decoded via `QJsonArray`/`QJsonObject` lose
  integer precision above 2^53 **in the decoded view only**; the raw token on
  disk is unaffected.
- **At this slice-2 checkpoint**, `filetags.json`, `layout_preferences.json`,
  `pinned_folders.json`, xattr tag association, keybinding/toolbar adapters, and
  `SortOptionsSnapshot` were not yet implemented. Module 5 slice 3 now provides
  those headless adapters (see `docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md`); they
  remain unwired to the prototype shell and Settings UI. `window_state.json`,
  the ZIP import/export transaction journal in `transactions/`, legacy one-click
  translation, and all settings pages remain future work (slice 4 / Module 7).
