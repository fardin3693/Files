# Omarchy settings archive and migration hardening — Module 5, slice 4

> Status: implemented and verified in this sandbox. Native Release build passed;
> native CTest is 12/13 with only the documented static no-ICU collation test
> failing; the ICU-enabled re-check is 13/13; settings-store, adapters, and
> archive tests passed under ASan + UBSan + LSan. No archive or settings test
> uses a real XDG directory, home directory, user file, mount, or Trash.

## Step 0 audit

- Re-read `AGENTS.md`, the Module 5 inventory, SettingsStore/adapters reports,
  architecture decision, and the canonical Qt 6.5.3 toolchain recipe.
- `src/` remains unchanged; `linux/src/main.cpp` remains unchanged. Adapters
  remain headless and the shell does not invoke import or recovery.
- Re-audited SettingsStore and adapter boundaries: archive writes use
  `SettingsStore::update()` for native JSON files, so existing locking,
  merge-under-lock, schema handling, backup, temp-file, fsync, and descriptor-
  relative rename behavior remains authoritative. The ZIP layer never calls
  Qt private ZIP APIs and never extracts to an archive-derived path.
- The slice requires an external ZIP implementation. **libarchive** was chosen
  over a custom ZIP/DEFLATE parser: public C API; mature, actively released
  project; ZIP reader/writer support; BSD-style licensing (the distribution
  summary allows BSD-2-Clause, while individual source-file notices control);
  system package rather than vendored source. Upstream's release endpoint
  reports v3.8.11 (2026-10-30); its NEWS file records historical security and
  critical-fix releases, so this is not treated as a parser with a clean or
  risk-free history. The unauthenticated GitHub Security Advisories endpoint
  did not provide a usable advisory list in this sandbox; active advisories
  were not independently audited. Use the current distribution-maintained
  package and security updates. `zlib` is required for DEFLATE compatibility;
  zlib uses its permissive zlib license and is a mature upstream DEFLATE
  implementation consumed through libarchive.
- Build impact: CMake now requires `LibArchive` and `ZLIB`; no Qt module or
  vendored parser sources are added. Omarchy/Arch package availability and
  package build/runtime integration were not tested here.

## Format and threat boundary

`linux/src/settings/settings_archive.{h,cpp}` reads ZIP bytes in memory through
libarchive. Newly written archives contain a UTF-8 `manifest.json`:

```json
{
  "format": "files-settings-archive",
  "version": 1,
  "appVersion": "<caller-supplied>",
  "members": [
    { "name": "user_settings.json", "length": 123, "sha256": "<lowercase hex>" }
  ]
}
```

Descriptors are sorted by member name and cover every payload member (not the
manifest). Length is uncompressed byte length; digest is SHA-256 over the exact
member bytes. Version/format, descriptor set, length, and digest are verified
before a plan can be imported. The manifest is not signed: hashes detect
mismatch against the supplied manifest, not archive authenticity. Treat every
archive as untrusted. JSON object values are retained through the
raw-token `FlatJsonObject`/`JsonToken` machinery, not QJson reserialization.

Strict resource defaults: compressed archive ≤20 MiB; each entry ≤8 MiB; total
expanded payload ≤16 MiB; at most 64 ZIP entries; selected theme asset ≤2 MiB.
The member allowlist is the four historical Windows names, optional
`pinned_folders.json`, `manifest.json`, and the `themes/<theme-id>/<asset-name>`
namespace with a bounded asset extension allowlist. Legacy archives may omit a
manifest but then accept only the four historical names. Members are never
written to disk based on their names.

Rejects include: malformed/non-ZIP input; executable preambles; path traversal,
absolute/drive paths, backslashes, empty/dot path components, control bytes,
unsupported names; duplicate names; symlinks, hardlinks, non-regular/sparse
entries, executable permission bits, encryption or unknown encryption status;
oversized compressed/expanded data; malformed JSON; unsupported manifest
versions; member length/hash mismatch; and unknown legacy members. Only ZIP
compression supported by the linked libarchive build is accepted; store and
DEFLATE are exercised by fixtures. ZIP feature handling remains delegated to
libarchive; no custom DEFLATE code is present.

## Import mapping and preservation

`makeImportPlan()` has no persistence side effects. `importSettingsArchive()`
revalidates the original ZIP bytes and the complete JSON plan before it creates
backups, a journal, or writes any target store.

- `user_settings.json`: raw-preserving key merge. The six reference-defined
  session/history keys are retained on import if present. `OpenItemsWithOneClick`
  maps `true→OpenFilesWithSingleClick=Always(3)` and
  `false→Never(0)`. `OpenFoldersWithOneClick` maps `0→folders Never / Columns
  Always`, `1→both Always`, `2→both Never`. An existing modern key wins. Invalid
  types and unknown legacy mode integers remain as dormant original keys with
  diagnostics. The reserved Linux `$schemaVersion` member is not imported as a
  user setting.
- `filetags.json`: imports the `FileTagList` definitions. Records retain raw
  unknown fields; valid incoming definitions merge by stable `Uid`, preserving
  definitions not represented by the archive. Duplicate non-empty UIDs and
  malformed known fields are rejected before persistence. Other top-level raw
  values are merged too.
- `filetags.db`: validated as a UTF-8 JSON `TaggedFile` array, never SQLite.
  `FilePath`, `Tags`, and row shape are validated. Absolute Linux paths become
  Data-area `file_tags.json` fallback association records (`path`, `tagUids`)
  with raw extra fields retained; Windows/non-absolute paths remain byte-exact
  in `legacyWindowsRows` with diagnostics. FRNs are retained dormant and never
  used as Linux identity. No file is probed, no ADS/xattr is read or written.
- `user_settings.db`: validated as a UTF-8 JSON layout array, never SQLite.
  Records with absolute Linux `FilePath` and an object-valued
  `LayoutPreferencesManager` use `LayoutPreferencesItem::fromJson()` and map to
  `layout_preferences.json` `entries` with `lastKnownPath`; raw enum values and
  unknown members survive. Windows/unrecognized rows are retained byte-exact
  in `legacyWindowsRows`; `Frn` is copied to dormant `legacyWindowsFrn`, never
  used as a Linux identity.
- Optional `pinned_folders.json`: only absolute Linux paths in the supported
  string/object forms are accepted; incoming entries merge without dropping
  other paths/unknown fields. Missing/offline paths are not checked.
- Optional namespaced theme asset members are validated and can be emitted by
  export, but asset installation is deliberately not done by this JSON-store
  importer. An archive containing such assets is refused before any mutation;
  an upper-layer asset import policy remains open.

Export excludes exactly `LastSessionTabList`, `LastSessionSelectedTabIndex`,
`LastCrashedTabList`, `PathHistoryList`, `PreviousSearchQueriesList`, and
`PreviousArchiveExtractionLocations` by default. It never reads files or
recents/caches. Pins and theme assets are opt-in; arbitrary file contents,
Trash, telemetry, caches, and unrelated data are not export inputs.

## Multi-store transaction and recovery

Targets use injected `SettingsRoots`. Backups are stored in the Config
`backups/` directory, staging and `.txn` journals in Config `transactions/`;
Data-area stores remain under the injected Data root. All store JSON final
writes go through `SettingsStore`. Backups are exact pre-import bytes (or an
explicit `.missing` marker), created exclusively, mode 0600, fsynced, and their
directory is fsynced before a journal can authorize changes. The staged ZIP is
also durable before the journal. The journal records the safe backup leaf names;
recovery validates each backup exists as a bounded regular file (and each
`.missing` marker is empty) before applying any store write.

Deterministic order: `user_settings.json` → `filetags.json` →
`layout_preferences.json` → Data `file_tags.json` → Data `pinned_folders.json`,
with absent member targets skipped. A transaction lock serializes importer and
recovery invocations. Recovery validates a fixed transaction ID, re-reads and
revalidates the staged archive, then **rolls forward idempotently** through all
stores. There is no explicit replace mode and no automatic rollback mode.

| Interruption/failure point | Durable state and next result |
|---|---|
| Before archive validation completes | No settings mutation, backup, or journal. |
| During pre-import backups | No target store mutation; any completed exclusive backup may remain orphaned. |
| After all backups but before journal | No target store mutation; orphan backups are harmless and retained. |
| After staged ZIP, before journal | No target mutation; unreferenced staging ZIP may remain. |
| After durable journal, before first store write | Recovery revalidates and rolls the whole transaction forward. |
| Between store commits | Some files may already contain new values; journal remains. Recovery replays all targets idempotently. Call recovery before exposing/reading affected settings after restart. |
| Store write/fsync failure | Import reports failure and leaves the journal/backups; recovery retries the full idempotent plan. A failed directory fsync is not called success. |
| All stores committed, before journal cleanup | Recovery repeats merges safely; backups remain. |
| Journal removed, staged ZIP cleanup fails | All target writes completed; an orphan ZIP may remain, but no journal means no incomplete transaction. |
| Journal or staged ZIP corrupt/missing | Recovery fails closed and leaves evidence/backups for manual recovery; no success is claimed. |

This is not cross-file POSIX atomicity. A caller that ignores the required
startup recovery call may observe a partially committed import. Recovery is a
headless API; no shell startup wiring was added in this slice.

## Tests and verification

`settings-archive-test` is headless and builds synthetic ZIPs in memory. The
suite covers legacy no-manifest imports; v1 manifest and SHA/length checks;
store/DEFLATE; all four legacy members and one-click translations; stable tag
UIDs and unknown JSON values; safe path/FRN/layout retention; traversal,
absolute/drive paths, duplicate names, symlink, executable, oversized archive,
member and expansion, malformed JSON/ZIP, unknown member and manifest version;
no mutation on full-plan validation failure; interruption after backups, after
journal creation, and after each store commit; missing-backup refusal;
roll-forward; exact pre-import backup bytes;
export member manifest/exclusion rules; and opt-in pins/theme assets. All roots
are disposable `QTemporaryDir`s.

Reproduction commands from this session (all build and fixture roots are under
`/tmp`; none address user data):

```bash
export PATH=/tmp/toolsvenv/bin:$PATH
cmake -S linux -B /tmp/module5-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
  -DZLIB_ROOT=/tmp/zlib-install \
  -DLibArchive_ROOT=/tmp/libarchive-latest-install
cmake --build /tmp/module5-build -j2
ctest --test-dir /tmp/module5-build --output-on-failure
python3 linux/tools/icu-recheck.py --qt /tmp/qtwidgets-install \
  --wheel /tmp/pyside/extracted/PySide6/Qt/lib --out /tmp/module5-icu \
  --libarchive-prefix /tmp/libarchive-latest-install \
  --zlib-prefix /tmp/zlib-install
cmake -S linux -B /tmp/module5-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
  -DZLIB_ROOT=/tmp/zlib-install -DLibArchive_ROOT=/tmp/libarchive-latest-install \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/module5-asan \
  --target settings-store-test settings-adapters-test settings-archive-test -j2
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  /tmp/module5-asan/settings-store-test
# Repeat the last invocation for settings-adapters-test and settings-archive-test.
```

| Check | Result |
|---|---|
| Prescribed Qt Release build with full warning set | **PASS** — configure and full project build completed with Qt 6.5.3 static `-no-icu`, LibArchive 3.8.11, and zlib 1.3.1. |
| Native CTest (12 baseline targets + `settings-archive`) | **12/13 passed** — only `name-comparison` failed because this static no-ICU Qt build lacks locale-aware case-insensitive collation; all 12 other tests passed, including `settings-archive`. This is the documented native baseline limitation, not a full-suite pass. |
| ICU-enabled re-check | **13/13 passed** — same Qt 6.5.3 headers with the ICU-enabled PySide6 Qt 6.5.3 runtime; one existing filesystem test reported its expected sandbox `chown` skip. |
| ASan + UBSan + LSan: settings-store (14 groups) | **PASS** — 14 groups, `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`, UBSan halt-on-error. |
| ASan + UBSan + LSan: settings-adapters (7 groups) | **PASS** — 7 groups, same sanitizer options. |
| ASan + UBSan + LSan: settings-archive (12 groups) | **PASS** — 12 groups, same sanitizer options. |
| `git diff <base> -- src/`; `linux/src/main.cpp` | Final check pending below. |
| Omarchy, Hyprland, Wayland, Arch packaging, real XDG roots | Not run / outside sandbox verification.

## Remaining limitations

- Theme assets can be exported explicitly and validated, but this persistence
  importer refuses to install them. No image contents outside caller-selected
  assets are touched.
- Startup recovery must be called before affected stores are consumed; the
  prototype shell was intentionally not wired.
- Only fixture ZIPs and library-generated ZIPs were exercised; no real Windows
  archive corpus was imported. No zip-bomb fuzzing, external security audit,
  race/fault injection at the kernel/filesystem layer, or Omarchy package test
  was performed.
- libarchive has a history of security fixes. Distribution updates remain
  necessary; this implementation's limits reduce exposure but do not prove the
  parser vulnerability-free.
