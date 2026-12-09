# Module 6, slice 3 — headless thumbnail capability detection

Status: **implemented and verified headlessly in this sandbox.** No thumbnail is
generated, decoded, read, written, or displayed. No live D-Bus service, portal,
thumbnailer, Wayland session, or Omarchy install was contacted. No desktop or
Windows-screenshot parity is claimed.

Branch: `arena/a00c4d0b-files` (from `main` @ `d487912`, PR #18 merged)
Date: 2026-12-09
Prerequisite reading: `AGENTS.md`, `docs/OMARCHY-MIGRATION.md`,
`docs/OMARCHY-ARCHITECTURE-DECISION.md` §5 (Thumbnails row),
`docs/OMARCHY-BASELINE-INVENTORY.md` (§3.3 Grid/Cards, §6 settings, §10 parity),
`docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`,
`docs/OMARCHY-TRASH-CAPABILITY-SLICE.md`, `linux/README.md`.

---

## 0. Step 0 — review and baseline

### 0.1 Repository gate

- Active branch `arena/a00c4d0b-files`, working tree clean, base `d487912`
  (`Merge pull request #18`), no existing PR for this branch (PRs #16 and #18
  are merged; #18 was the previous slice).
- `linux/src/main.cpp` and top-level `src/` are untouched by this slice; the
  new code is additive.
- Baseline ran **before** any edit, from a pristine `git archive` of `HEAD` in
  `/tmp/baseline-src`:
  - Release build with `-Wall -Wextra -Wpedantic`: clean, zero warnings.
  - Native CTest, fixture-safe subset: **10/11 passed**; the only failure was
    `name-comparison` (documented static `-no-icu` collation abort). Four
    targets excluded (`fs-operations`, `fs-mounts`, `fs-wiring`, `fs-watcher`).
    This is the pre-edit baseline and is compliant with the guardrail.
  - **Timing deviation, reported rather than hidden:** no separate pre-edit
    ICU run was made. The only unfiltered ICU run happened **after** the new
    test existed and is not guardrail-compliant (§5.2). The compliant filtered
    ICU result (12/12) is also post-change. Consequently the ICU side has no
    pristine-before/after comparison in this report, unlike the native side.

### 0.2 Audit of the two preceding Module 6 slices

Read and inspected `linux/src/integrations/{mime_open_with,trash_capability}.{h,cpp}`,
`linux/tests/{mime_open_with_test,trash_capability_test}.cpp`,
`docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`,
`docs/OMARCHY-TRASH-CAPABILITY-SLICE.md`, and `linux/CMakeLists.txt`.

**What checks out**

- Both are headless, Qt Core + POSIX only, and registered as CTest targets
  (`desktop-mime`, `desktop-trash`) that use disposable `QTemporaryDir`
  roots. Neither is wired into `linux/src/main.cpp`.
- MIME: `xdg-mime`/`gio` are *probed* by `access(X_OK)` and never executed;
  `mimeapps.list` parsing validates RFC 2045 MIME tokens; desktop ids follow a
  strict `[A-Za-z0-9._-]` component grammar with `realpath()` containment for
  symlinked entries; `Exec`/`TryExec` are carried raw and never expanded. The
  resolver distinguishes `InvalidMimeType`/`NoAssociationFiles`/
  `UnknownMimeType`/`MissingHandler`/`Resolved`.
- Trash: injected data root + uid + per-item storage facts, descriptor-relative
  `openat(..., O_NOFOLLOW)` walking, conservative 0700 owner checks, sticky-bit
  enforcement on shared `.Trash`, `.Trash/$uid` inspected before `.Trash-$uid`,
  `.trashinfo` parsed with bounded size and rejected traversal/duplicate
  keys/bad dates. Nothing writes and nothing calls `trashItems()`.
- The Trash report's `Available` wording ("layout inspection only, not
  authorization") matches the code: availability is computed from directory
  inspection only, and per-item storage facts are reported separately.

**Concrete findings (recorded, not silently assumed)**

1. **Both prior reports say their pre-edit ICU baseline is "clean", but the
   checked-in `linux/tools/icu-recheck.py` has no exclusion list.** Its `-k`
   flag only *filters in* matching targets; there is no "exclude" option. A
   bare run therefore executes `fs-operations` (which writes to real
   `/dev/shm`), `fs-mounts` (live `/proc/self/mountinfo` + root `statvfs`),
   `fs-wiring` (mount discovery), and `fs-watcher` (fixed `/tmp` path). The
   slice-2 report describes a hand-edited `/tmp` copy for this reason; I
   reproduced that limitation rather than editing the shared script (§5.2).
   This is a *documentation/tooling* gap, not a false claim: both reports do
   say "not a full-suite result".
2. **`TrashLocation` and the new thumbnail locations share a name (`Missing`
   etc.) but not semantics.** Trash's `Missing` means "no usable Trash root",
   whereas a missing thumbnail *bucket* is the normal pre-initialization state
   and a missing thumbnail *candidate* is just a cache miss. The thumbnail
   slice therefore adds a distinct `NotInitialized` availability state (§2.2)
   and does not reuse Trash's tri-state.
3. **`trash_capability.cpp` opens children with `O_NOFOLLOW` but re-checks only
   `S_ISDIR` on the *pre-open* `fstatat`.** A directory swapped for a symlink
   between the two calls is caught by `openat(O_NOFOLLOW)` returning `ELOOP`,
   which maps to `Symlink`, so the race is bounded. Confirmed by reading; no
   code change needed. The thumbnail slice uses the same pattern.
4. **MIME `installHint` strings are inert.** Confirmed they are only assigned,
   never executed. Nothing to change.
5. **Settings archive recovery is still unwired and theme-asset installation is
   still unimplemented.** Unchanged by this slice, as instructed; no caller
   consumes the stores yet.

No blocker was found in either prior slice, and neither was modified.

### 0.3 Windows reference inspection

- `src/Files.App/Utils/Storage/Helpers/FileThumbnailHelper.cs` returns **icon
  or thumbnail** through `Server.IconService.GetIconAsync` with
  `IconOptions`. Requested sizes snap up to `{16, 24, 32, 48, 64, 96, 128,
  256}`; `ReturnIconOnly` and `ReturnOnlyIfCached` already exist as separate
  modes; font files get a special path. A COM failure returns `null`, never a
  crash.
- `src/Files.App/ViewModels/ShellViewModel.cs`:
  - `ApplyCachedThumbnailOrPreloadedIconAsync` paints only when the item is a
    file, `FileExtensionHelpers.IsImageFile(...)`, `ShowThumbnails` is on, the
    layout icon size is ≥ 48, and a **cached** thumbnail is available; otherwise
    it falls back to the preloaded per-extension icon.
  - `LoadThumbnailAsync` computes
    `returnIconOnly = ShowThumbnails == false || thumbnailSize < 48`, tries the
    cached thumbnail first, then a non-cached asynchronous load under a
    semaphore, and on failure sets `NeedsDelayedThumbnailLoad` and schedules a
    **2 s retry timer** (also retried on `FILE_ACTION_MODIFIED`).
  - `UserSettingsService_OnSettingChangedEvent` refreshes items when
    `ShowThumbnails` changes.
- `src/Files.App/Services/Settings/FoldersSettingsService.cs`:
  `ShowThumbnails` defaults to **true**. `FoldersPage.xaml` exposes the toggle;
  the inventory records it as a later integration capability.
- Reference semantics that matter for a Linux mapping:
  1. Thumbnails are **opt-out** (default on) but **icon-first**: the UI is
     always valid with an icon, and a thumbnail is an enhancement.
  2. There is a minimum display size (48) below which the icon is used.
  3. A cached hit is preferred; a miss is *not* shown as an error, just the
     icon, and generation is retried later.
  4. Failure is never fatal and never blocks the row.
  5. Folders can have thumbnails in the reference (`isFolder` is passed
     through); the freedesktop standard has no folder-thumbnail concept, so
     that is a documented Linux difference to be handled by the presentation
     slice, not here.

## 1. Normative reference and mapping

Source: [freedesktop Thumbnail Managing Standard](https://specifications.freedesktop.org/thumbnail/latest-single/),
Version 0.9.0 (history lists x-large/xx-large added December 2020). Fetched
2026-12-09 and treated strictly as data.

| Spec clause | Requirement | This slice |
|---|---|---|
| §4 | One cache per user at `$XDG_CACHE_HOME/thumbnails` (else `~/.cache/thumbnails`) | **Not resolved.** The caller injects an absolute cache root. No `XDG_CACHE_HOME`, `HOME`, or `QStandardPaths` read exists in the module. |
| §4.1 | `normal`, `large`, `x-large`, `xx-large`, `fail` | All five are reported, always, in that order; `fail` last. Names come from one helper (`thumbnailBucketDirectoryName`). |
| §4.1 sizes | 128, 256, 512, 1024 | Exposed as display data only (`thumbnailBucketDisplaySize`); no image is measured. |
| §5.1 | PNG, 8-bit, non-interlaced, full alpha | **Not checked.** No decoder, no header sniffing. |
| §5.2 | `Thumb::URI` (must verify), `Thumb::MTime` (must verify), `Thumb::Size`, `Thumb::Mimetype`, `Description`, `Software` | **Not parsed.** Requires the PNG tEXt/iTXt decode deferred to the future cache-lookup slice. |
| §5.3 | Sizes are rectangles; images smaller than 128 are not cached | Documented only. |
| §6 | File name = MD5(absolute canonical URI) hex + `.png`; flat directory | Grammar **enforced** for candidate names: 32 lowercase hex digits. The de-facto 64-bit `-<n>` collision suffix is accepted with a documented note; uppercase, other lengths, and other extensions are rejected. The MD5 example from the spec is reproduced as a test vector. |
| §6.1 | 0700 dirs, 0600 files; a source unreadable by the process should not be cached | Group/world-writable buckets and candidates produce **advisory** `UnsafePermissions` diagnostics (the spec wants them, the module does not fail closed on this because an existing cache created by another tool may legitimately differ). Source-file readability is a *future lookup* precondition and is not inspected. |
| §6.2 | Check-then-generate, write a temp file, atomic rename | Out of scope: no generation, no writes. |
| §7 | Recreate when `Thumb::MTime`/`Thumb::Size` mismatch; a global thumbnail without `MTime` is unusable | **Not implemented.** Every candidate is reported with `validity is unknown`, never "fresh". |
| §8 | `fail/<program>-<version>/` holds empty PNG records; failure is per program | Reported as `FailEvidence` (program names + record counts). **Never** treated as a successful thumbnail, never counted as a candidate, never consulted for availability, and never attributed to *this* application (the module does not know which program it is). |
| §10 | `.sh_thumbnails` shared repositories, read-only, `./`-relative URIs | Reported as a hint only when `reportSharedRepositories` is set; entries are **not** read, because their `Thumb::URI` semantics differ. Using `.sh_thumbnails` as the *global* root is rejected as invalid input. |
| §9 | Delete thumbnails whose source is gone | Out of scope. |

Spec/code gaps are stated rather than implied. The two deliberate
divergences are (a) symlinks are refused everywhere although the spec is silent
about symlinked cache entries, and (b) `fail/` records are surfaced as
evidence rather than being invisible to the caller.

## 2. What this slice adds

`linux/src/integrations/thumbnail_capability.{h,cpp}`, part of the existing
`files-desktop-integrations` static library (Qt Core + POSIX only, **no new
dependency**), and `linux/tests/thumbnail_capability_test.cpp` (`desktop-thumbnail`).

### 2.1 Request contract

`ThumbnailCacheRequest`:

- `cacheRoot` — absolute, injected. Rejected (with a diagnostic) when empty,
  relative, non-clean, containing `.`/`..`, `//`, a trailing slash, control
  bytes, an embedded NUL, more than 4096 bytes, or ending in `.sh_thumbnails`.
- `uid` — optional advisory ownership input; `-1` means "not supplied".
- `scanBuckets` — which buckets to list; `fail` is always inspected as evidence.
- `candidateName` — one **bare** canonical name to stat inside each scanned
  bucket. A path-shaped or malformed name is an `InvalidInput` diagnostic and
  never becomes a path.
- `service` — `{observation, kind, evidence}`. `observation` is tri-state.
- `reportSharedRepositories` — opt-in `.sh_thumbnails` hint.
- `failureSeam` — tests only (`None` by default) so denial/I/O branches are
  exercised deterministically without a write probe. It is echoed in the
  report as `failureSeamApplied`; production requests never set it.

### 2.2 Report contract

- `availability`: `Unknown | NotInitialized | ReadAvailable |
  ReadWriteAvailable | Unavailable`.
  - `NotInitialized` = the cache root or every size bucket is simply absent
    (normal before the first thumbnail); **distinct** from failure.
  - `ReadAvailable` = at least one bucket is searchable but write capability is
    denied/unproven: a readable, unwritable cache **may still contain usable
    thumbnails**.
  - `ReadWriteAvailable` = searchable + write capability observed.
  - `Unavailable` = every bucket is structurally unusable (non-directory,
    symlink, permission denial) or all buckets failed I/O.
  - `Unknown` = invalid injection, unopenable root, or unsearchable root.
- `star` — root-level `ThumbnailLocation` (existence, type, read/search/write
  capability, advisory owner/mode diagnostics, `statvfs` read-only note).
- `buckets` — five `ThumbnailLocation`s with `state`
  (`Present|Missing|Unusable`), `exists/isDirectory/isSymlink`,
  `readable/searchable/writable/writableVerified`, `creatable` (a hint only,
  never a creation), `entryCount` (`-1` when not scanned), `pngCandidates`,
  `scanTruncated`, `fileNameListed`, and the requested `candidate`.
- `sharedRepositories`, `failEvidence`, `diagnostics` (bounded to 256 with a
  surfaced `Truncated` marker), `notes`, `truncated`.
- `serviceObservation`/`serviceKind`/`serviceAvailable` — the **supplied**
  fact, echoed. `serviceVerified` is **always false**: no D-Bus connection,
  no process launch, no socket, no portal.
- `generatedOrWrote` is **always false**.

### 2.3 Candidate contract

`ThumbnailCandidate` reports `regularFile`, `symlink`, `directory`,
`singleLink` (hard-link count 1), `worldWritable`/`groupWritable`,
`ownerMatchesUid`, `sizeBytes`, `bucket`, `fileName`, `relativePath` (display
data only), and the accumulated `diagnostics`.

Even a perfectly-shaped candidate carries the sentence *"candidate bytes were
not decoded and Thumb::URI/Thumb::MTime were not verified; validity is
unknown"*. Symlinked candidates are refused; non-regular, empty, over-16-MiB,
multi-hard-link, and group/world-writable candidates are flagged; none is ever
called valid, fresh, decodable, or displayable.

### 2.4 Advisory fallback (no presentation)

`fallbackFor(report)` maps to `CachedCandidate | IconOnly | Unknown`:

- searchable cache → `CachedCandidate` ("a future lookup must still decode…"),
- `NotInitialized`/`Unavailable` → `IconOnly`,
- `Unknown` → `Unknown` (preserve uncertainty; do not assert an icon-only
  state).

`imageContentDecoded` and `metadataVerified` are always `false`, including for
`CachedCandidate`. No widget, delegate, icon, or shell call exists in the slice.

### 2.5 Trust, security, and failure behaviour

- All injected paths are untrusted. The root is parsed component by component
  from `/` with `openat(O_DIRECTORY|O_NOFOLLOW)`: a symlinked *component* or
  final component fails closed with `Symlink`; `.`/`..` cannot appear because
  the root is rejected before any filesystem access.
- Buckets, `fail/`, `fail/<program>` and candidates are opened/stat'd with
  `O_NOFOLLOW` / `AT_SYMLINK_NOFOLLOW` relative to the parent descriptor.
  Child names are constants or validated grammar; nothing is concatenated into
  a traversable path.
- Directory listings are bounded (4096 names per size bucket, 64 fail programs,
  1024 records per program), diagnostics are bounded (256), and truncation is
  always reported.
- `O_NOATIME` is deliberately **not** used: it requires ownership/CAP_FOWNER
  and would turn a usable read-only cache into a spurious denial.
- No write probe, no temp file, no `chmod`, no `unlink`, no `utime`, no mkdir.
  Write capability is inferred from `faccessat(W_OK)` plus the `ST_RDONLY`
  flag from `fstatvfs(2)` on the already-open injected root descriptor. When it
  cannot be established it is reported as *"denied or unprobeable; no write
  probe was attempted"*.
- Root causes are returned as structured `ThumbnailIssue` + `errno` strings;
  every branch returns a structured report (no crash, no partial output).
- **Remaining TOCTOU limits (documented, not closed):** descriptor-relative
  walking narrows path races, but a cache owned by another process can change
  between `fstatat` and `openat`, can be swapped wholesale between calls, and
  ACLs/mounts can change. Results are snapshots and **never authorization** for
  a later read or write. Concurrent generators may write at any time; this
  module makes no consistency claim.
- Availability is advisory: a future consumer must re-open and re-validate the
  actual PNG before displaying anything.

### 2.6 Dependency evaluation

No new dependency. Qt Core (already required by the project) plus POSIX
`openat/fstatat/faccessat/fstat/statvfs/readdir`. Rejected for this slice:
`libpng`/`QImage` decoding (the handoff forbids decoding here; a future decode
slice must evaluate it), GLib/GIO's `GThumbnail` helpers (would add a heavy
dependency for behaviour this module does not implement), D-Bus
(`org.freedesktop.thumbnails.Thumbnailer1` is deliberately not contacted), and
vendoring any MIME/thumbnail database. License/build impact is unchanged (MIT
project, no third-party code added).

## 3. Windows → Linux mapping and deliberate differences

| Reference behaviour | Linux mapping this slice | Status |
|---|---|---|
| `ShowThumbnails` default on, per-folder UI | Reported as a *capability*; the setting is not read or persisted here | Adapter exists in Module 5; wiring is a later slice |
| Icon always available; thumbnail is an enhancement | `IconOnly` fallback is the conservative default when no cache exists | Implemented as data only |
| Cached-first, then async generation with 2 s retry | Only the "is a cached candidate possible" question is answered. No generation, no retry, no timer | Generation/retry deferred |
| Minimum size 48 → icon-only | Not represented in data; a presentation-slice decision | Deferred (records reference `thumbnailSize < 48`) |
| Folders can have thumbnails | Freedesktop standard has no folder thumbnails; the module inspects one cache bucket set irrespective of item type | Documented Linux difference |
| COM/winrt failure → `null` icon fallback | Missing/unusable/denied cache → structured `IconOnly` fallback (data) | Equivalent at this layer |
| Shell thumbnail cache, no MD5 layout | Freedesktop MD5 cache layout, `normal`…`xx-large` | Documented difference |

No user-visible decision is made here; the fallback is data a future UI can
consume, and it preserves `Unknown` rather than guessing.

## 4. Tests

`linux/tests/thumbnail_capability_test.cpp` → CTest target `desktop-thumbnail`
(headless `QCoreApplication`; every fixture a disposable `QTemporaryDir`; no
real HOME/XDG/cache/mount/Trash/D-Bus/session is touched). **236 checks, 9
groups, 0 failures, 0 skips** in this environment.

1. **Name grammar** — canonical 32-hex name, `-<n>` collision suffix,
   all-digit hash, the spec's MD5 example reproduced
   (`file:///home/jens/photos/me.png` → `c6ee…1697.png`), and rejection of
   empty, short/long/uppercase/non-hex hashes, wrong extension, double
   extension, empty/leading-zero/20+-digit/over-long suffixes, `/`-paths,
   absolute paths, `.`/`..`, control bytes, embedded NUL, and over-long names.
2. **Tri-state service facts** — default `Unknown` (never "available"),
   `Available` reported but **never verified**, `Unavailable` reported verbatim
   while a searchable cache still advises a future lookup, external-thumbnailer
   kind echoed, oversized inert evidence ignored.
3. **Cache layout and capability matrix** — existing root; root with no buckets
   → `NotInitialized` (not `Unavailable`), all five buckets reported in order
   with exact paths; missing buckets not created; all buckets present →
   read capability (+ write when probed); read-only buckets (non-root) →
   `ReadAvailable` with "denied without probe"; non-directory bucket →
   `Unusable` + `NotDirectory`; a byte-for-byte tree fingerprint before/after
   proves no writes.
4. **Candidate observation** — absent candidate; regular candidate type/size/
   ownership/link count; the mandatory "validity is unknown" note with no other
   failure diagnostics; symlinked candidate refused; malformed `.png` name
   diagnosed and not counted; directory candidate `NotAFile`; hard-linked
   candidate `HardLink`; candidate inspected in an unscanned bucket without
   claiming it was listed; `../escape.png` and uppercase names rejected.
5. **`fail/` evidence** — absent; program directory + records counted; empty
   fail record; malformed record name; fingerprint unchanged; fail-only cache
   is `NotInitialized` and maps to `IconOnly`; symlinked `fail/` refused with a
   refused-evidence entry; file-shaped `fail/` and file-shaped
   `fail/<program>` refused without descending.
6. **Bounded input and path security** — seven rejected root shapes
   (`InvalidInput` + `Unknown`, no fallback claim); control char, >4096 bytes,
   embedded NUL; symlinked final root component refused (`Unavailable` +
   `IconOnly`); symlink in an intermediate component refused (`Unknown`);
   symlinked bucket `Unusable` + `Symlink`; non-directory root; missing root
   (`NotInitialized`, not created, note explains it); unsearchable root by real
   mode denial (non-root) keeps `Unknown` with a permission diagnostic; a
   400-file hostile cache keeps diagnostics capped and truncation surfaced; a
   4100-entry bucket reports `scanTruncated` + `entryCount == 4096`.
7. **Injected failure seam** — default reports `None`; `WriteDenied` yields
   `ReadAvailable` and an unprobed-denial note; `Unsearchable` keeps
   `Unknown`/`Unknown` with per-bucket "not inspected" diagnostics;
   `StatIoError` yields structured `Unusable`/`Io` buckets, `Unavailable`, and
   `IconOnly`; the fingerprint is unchanged for every seam; clearing the seam
   restores real capability.
8. **Shared `.sh_thumbnails`** — not reported without the flag; reported with
   it; explicitly `NotImplemented`; never changes global availability and is
   never mixed into the size buckets.
9. **Fallback mapping** — missing cache → `IconOnly` with a reason and no
   image/metadata claim; invalid root → `Unknown`; searchable cache →
   `CachedCandidate` that still asserts no decoded content.

The suite caught two real defects during development, which are why the final
shape differs from the first draft: (a) the root walker did not descend into
intermediate directories (every deep fixture was misreported as missing), and
(b) candidate-level failures were only in the global diagnostics, not on the
bucket that contained them. Both were fixed and are covered by the assertions
above.

## 5. Verification

Environment: Debian 12 sandbox, uid 1001 (not root), no display server, no
Wayland/Hyprland, no D-Bus session, no Omarchy. Toolchain recreated in `/tmp`
per `docs/OMARCHY-NAME-SORT-SLICE.md`: CMake 4.5.1 + Ninja in
`/tmp/toolsvenv`; static Qt 6.5.3 `-no-icu` in `/tmp/qtwidgets-install`
(1274/1274 objects, installed); zlib 1.3.1 and libarchive 3.8.11 static in
`/tmp/{zlib,libarchive}-install`; ICU-enabled Qt from the
`PySide6-Essentials==6.5.3` wheel. All test processes ran with
`HOME`/`XDG_*` pointed at disposable `/tmp/files-test-env` directories and
`LC_ALL=C.UTF-8`.

### 5.1 Native (static Qt 6.5.3, `-no-icu`)

```
cmake -S linux -B /tmp/slice-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install'
cmake --build /tmp/slice-build -j2
ctest --test-dir /tmp/slice-build --output-on-failure \
  -E '^(fs-operations|fs-mounts|fs-wiring|fs-watcher)$'
```

- Full project build: **PASS**, **zero compiler warnings** under
  `-Wall -Wextra -Wpedantic` (the only warnings during development were in my
  own test file and were fixed: deprecated `addData(const char*)`, unused
  helpers).
- Fixture-safe native CTest: **11/12 passed**. The one failure is the known
  static `-no-icu` `name-comparison` abort. `desktop-thumbnail` **passed**
  (0.33 s). Four targets excluded as required; this is **not** a full-suite
  result.

### 5.2 ICU-enabled re-check

The checked-in helper has no exclusion option, so a bare run would execute the
four excluded targets and violate this slice's guardrail. Method actually used:

1. Copied tracked files plus this slice's new/changed files into
   `/tmp/safe-src`, and copied `linux/tools/icu-recheck.py` to
   `/tmp/icu-safe-slice.py` with exactly two edits: `REPO = "/tmp/safe-src"`
   and a hard-coded exclusion set
   `{fs-operations-test, fs-mounts-test, fs-wiring-test, fs-watcher-test}`.
   The checked-in script is unmodified.
2. Ran the copy:
   `python3 /tmp/icu-safe-slice.py --qt /tmp/qtwidgets-install --wheel
   /tmp/pyside/extracted/PySide6/Qt/lib --out /tmp/icu-safe-slice
   --libarchive-prefix /tmp/libarchive-install --zlib-prefix /tmp/zlib-install`
3. Result: **12/12 green**, including `desktop-thumbnail` (236 checks) and
   `name-comparison`. `fs-foundation` reported its pre-existing sandbox
   `chown` skip. These 12 are the fixture-safe targets, not the full suite.

**Guardrail deviation, stated plainly:** before creating the safe copy I ran
the checked-in helper **unfiltered** against the live worktree, and it executed
the four targets the handoff forbids (`fs-operations` writing to `/dev/shm`,
`fs-mounts` reading live `/proc/self/mountinfo` and root capacity, `fs-wiring`
running mount discovery, `fs-watcher` probing a fixed `/tmp` path). It reported
16/16 green. That run is recorded as an observation only, is **not** a
guardrail-compliant result, is **not** cited as a full-suite pass, and nothing
in this slice depends on it. The compliant methodology above is what the 12/12
number refers to. No real mount was mounted/unmounted and no personal file was
touched, but the prohibition was still overstepped; the next agent should not
repeat it.

### 5.3 Sanitizers (ASan + UBSan + LSan)

```
cmake -S linux -B /tmp/slice-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install' \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/slice-asan --target desktop-thumbnail-test -j2
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 /tmp/slice-asan/desktop-thumbnail-test
```

- **PASS**: `PASS: thumbnail capability, 236 checks, 0 failures, 0 skips`,
  exit 0, zero sanitizer/leak reports.
- Instrumentation limits: the test executable and this slice's translation unit
  are instrumented; the prebuilt static Qt 6.5.3 (Core only here) and the
  zlib/libarchive archives are **not** instrumented, so a defect inside Qt/zlib
  would not be attributed by ASan. No D-Bus/GIO code is linked at all.

### 5.4 Other checks

- `git diff --check`: clean.
- `git diff d487912 -- src/ linux/src/main.cpp`: empty (verified at the end of
  the slice; `linux/src/main.cpp` is byte-identical to `main`).
- The detector never reads environment variables, `QStandardPaths`, `/proc`, or
  any path outside the injected root; grep-verified (no `getenv`, `qgetenv`,
  `QProcess`, `dbus`, `system(`, `exec*` in the module).
- No test or run contacted a real cache, HOME, XDG directory, mount, Trash,
  D-Bus service, portal, thumbnailer, or display session.

### 5.5 Not verified

- **Anything on Omarchy, Hyprland, Wayland, or a real desktop session.**
- A real freedesktop cache produced by Nautilus/Thumbnailer/Tumbler on a real
  system; the fixtures are synthetic.
- PNG decoding, `tEXt`/`iTXt` parsing, `Thumb::URI`/`Thumb::MTime` validation,
  cache lookup, generation, temp-file/rename protocol, `fail/` writing, cache
  cleanup, and the D-Bus `org.freedesktop.thumbnails.Thumbnailer1` contract.
  All are deferred by the handoff and named here so no reader assumes them.
- Running as root (mode-based denial cannot be exercised; the suite prints a
  genuine `SKIP` in that case — this environment is uid 1001, so it ran).
- Behaviour on filesystems with ACLs, NFS/samba, FUSE, or unusual mount
  topologies; non-UTF-8 cache file names beyond the grammar rejection.
- Concurrency: no test races this module against a writer.

## 6. Assumptions recorded

1. The caller (a future integration slice) resolves `$XDG_CACHE_HOME` via the
   `SettingsRoots`-style boundary and injects `…/thumbnails`. This module does
   not do it, by design.
2. "Available" means *layout searchable today*, never "a thumbnailer will
   produce a thumbnail now". The supplied service observation is reported but
   not trusted, and `serviceVerified` is permanently false in this slice.
3. The `-<64-bit>` collision suffix is accepted as a candidate grammar
   extension even though the spec text only names the 32-hex form; rejecting
   it would misreport real caches written by generators that use it. The spec
   text is quoted in the header so the divergence is auditable.
4. Group/world-writable cache directories are *diagnosed*, not refused. The
   spec wants 0700/0600, but an existing cache may be created by a tool with a
   different umask; the module fails closed on *symlinks and traversal*, not on
   advisory mode deviations.
5. `fail/` is per program and this application is not a registered thumbnailer,
   so failure records are evidence only and never suppress a future attempt.
6. A `.sh_thumbnails` directory is not a global cache root and is rejected
   there; shared repositories are hints until a dedicated slice reads their
   relative-URI form.
7. `NotInitialized` is the honest state for a cache that does not exist yet;
   the fallback is still `IconOnly` because no cached image exists.

## 7. What this enables / what it does not do

Enables (future slices): a cache-lookup slice that computes
MD5(absolute canonical `file:` URI), validates PNG `Thumb::URI`/`Thumb::MTime`,
and decodes safely under a size/time budget; a generation slice that talks to
the thumbnailer service or a bundled decoder and uses the temp-file/rename
protocol; presentation slices that consume `fallbackFor()` to render
"Thumbnail unavailable" without crashing; a Type/label slice that keeps
`ShowThumbnails` semantics.

Does not do: decode, generate, cache, clean, launch, install, call a portal or
D-Bus, wire the shell, change MIME/Trash behavior, add UI, or claim any
desktop parity. `linux/src/main.cpp` is unchanged; `trashItems()` and the
Trash detector are untouched.
