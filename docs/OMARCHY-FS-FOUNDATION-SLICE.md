# Module 4, slice 1 — Filesystem foundation: Linux paths, entry metadata, enumeration

Status: **implemented and fixture-tested headlessly; not wired into the shell.**
Branch: `arena/00aefe01-files` (from `main` @ `a32ab1e`)
Date: 2026-12-08
Prerequisite reading: `AGENTS.md`, `docs/OMARCHY-MIGRATION.md`,
`docs/OMARCHY-ARCHITECTURE-DECISION.md` §4, `docs/OMARCHY-BASELINE-INVENTORY.md`
§9, `docs/OMARCHY-SORT-PARITY-SLICE.md` (the review gate this slice passed
first), `linux/README.md`.

---

## 0. Step 0 — review gate on the sort-parity slice (done first)

The plan gates Module 4 on reviewing the sort-parity slice. That review was
performed at the start of this session, before any new code was written, and it
passed:

1. **Environment rebuilt from scratch** (`/tmp` does not persist): CMake 4.5.1 +
   Ninja 1.13 into `/tmp/toolsvenv` from PyPI; `qtbase` 6.5.3 from
   `codeload.github.com` configured `-static -no-icu` per the recorded recipe and
   installed to `/tmp/qtwidgets-install` (1,274 build steps).
2. **Clean-tree build:** `cmake -S linux -B /tmp/review-build
   -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install` +
   `cmake --build` → exit 0, **0 warnings** under `-Wall -Wextra -Wpedantic`.
3. **CTest on the unmodified tree:** `deterministic-order`, `name-order-proxy`,
   `sort-parity`, `sort-parity-view` pass; `name-comparison` aborts with the
   documented `-no-icu` message. That is exactly the baseline the sort-parity
   slice recorded (4/5 at the time; this slice's `fs-foundation` makes it 5/6).
4. **B1–B10 evidence checked against the code**, not just the document:
   - B1/B2 — `buildLevel()` takes Size from `QFileSystemModel::fileInfo().size()`
     with directories pinned to 0 (matching the reference's `FileSizeBytes = 0`
     folder branch) and Date from `lastModified()`; never `data()`. ✓
   - B3/B7 — the tie-break calls `m_comparison.compare()` inside the single
     `deterministicNameOrder` batch; Type (column 2) forwards to
     `QFileSystemModel::sort()` and mirrors source order via `sort(-1, ...)`. ✓
   - B4 — `deterministicNameOrder()` applies the grouping flag as a
     `stable_sort` predicate that is direction-independent; `descending` only
     reaches the insertion phase. ✓
   - B5 — `item_classification.h` maps `prioritizeFilesOrFolders` with the
     documented `IsShortcut`/archive limits and the POSIX-symlink decision. ✓
   - B8/B9 — `lessThan()` compares stored ranks only; `dataChanged` invalidates
     on column 0 or the active key column; `handleNamesChanged()` is driven by
     `QFileSystemModel::fileRenamed`. ✓
   - The claim "11 cases incl. the live `QFileSystemModel` e2e" is accurate:
     `grep -c '^void test' tests/sort_parity_test.cpp` = 11, the last two
     against a real model on a disposable `QTemporaryDir`.
5. **Slice tests re-run**, including the ICU-enabled re-check: all six binaries
   (five previous + this slice's `fs-foundation`) pass against the ICU Qt 6.5.3
   runtime from the `PySide6-Essentials==6.5.3` wheel (§6).
6. `git diff fff2483..fa74f1f -- linux/ docs/` reviewed: the diff matches the
   document, `src/` is untouched, and no test touches a real home directory.

**Findings:** no defects found; no fixes were needed. Two forward-looking risks
were carried into this slice's notes rather than changed here:
`QFSFileEngine::fileFlags` does not report the read bit of a `0100`/`0400` file
to `QFileInfo::isReadable()`, and `QFileSystemModel` does not emit `dataChanged`
for Size/DirectorySize at all (see §5, D-2 and the verification appendix). Both
are latent gaps in the *presentation wiring*, not in the reviewed slice, and they
are recorded so the wiring slice cannot rediscover them as surprises.

---

## 1. Scope and non-goals

This slice builds a filesystem foundation **layer** only:

- Linux path semantics (join, parent, basename, normalization, containment,
  file-URL conversion).
- Per-entry metadata from `lstat()`/`stat()`: name, path, type, raw byte size,
  mtime/atime/btime, read/write/execute bits, hidden flag, per-entry error state.
- Non-recursive directory enumeration with a structured directory-level error.

Explicitly **not** in this slice: any write operation (copy/move/delete/trash/
rename), file watching, mounts/network filesystems, thumbnails/MIME/previews/
archives/settings, any new column or UI, any `src/` change, and **any wiring of
the layer into `linux/src/main.cpp`** — the prototype keeps using
`QFileSystemModel` until the presentation-wiring slice. The shell slice is
unchanged, so there is nothing new to verify on the UI side and nothing was
claimed.

## 2. What the reference does (the mapping)

Reference sources read for this slice:

- `src/Files.App/Utils/Storage/Enumerators/Win32StorageEnumerator.cs` —
  `ListEntries()` (the `WIN32_FIND_DATA` walk), `GetFile()`, `GetFolder()`.
- `src/Files.App/Helpers/PathNormalization.cs` — `Combine`, `NormalizePath`,
  `GetParentDir`, `TrimPath`.
- `src/Files.App/Data/Items/ListedItem.cs` — `ItemNameRaw`, `ItemPath`,
  `PrimaryItemAttribute`, `FileSizeBytes`, `ItemDateModifiedReal`,
  `IsHiddenItem`, `IsSymlink`, `IsShortcut`, `IsArchive`.
- `src/Files.App/Services/Settings/FoldersSettingsService.cs` — the visibility
  defaults.
- `src/Files.App/Utils/Storage/Collection/SortingHelper.cs` — the consumer of
  the grouping predicate (Module 3).

| Reference field / rule | Linux implementation | Difference and why |
|---|---|---|
| `ItemNameRaw` | `EntryMetadata::name`, the raw directory entry name | none |
| `ItemPath` (`Path.Combine`) | `path_semantics::joinPath` + `normalizePath`, absolute | no drive roots, no `\` separator, no drive-letter collapsing |
| `PrimaryItemAttribute` (File/Folder) | `EntryType::File` / `EntryType::Directory` | Windows has one file/folder pair; Linux adds symlinks, which are described separately (below) |
| `FileSizeBytes` (long) | `sizeBytes` from `lstat()`; **0 for directories** | same rule as the reference's folder branch; a symlink carries the link's own size (its target string length), which is what `lstat()` reports |
| `ItemDateModifiedReal` (DateTimeOffset) | `lastModified()` (mtime) | atime/btime captured too; Windows creation time maps to `statx()` birth time when the filesystem has one |
| `IsHiddenItem` (Hidden attribute) | `isHidden` = name starts with `.` | Linux has no Hidden attribute; the dotfile convention is the only portable notion. **Reporting only** — never filtered here |
| `ShowHiddenItems` + `ShowProtectedSystemFiles` + `ShowDotFiles` | not implemented (no settings) | `ShowHiddenItems`/`ShowProtectedSystemFiles` describe Windows attribute bits that do not exist; only `ShowDotFiles` (default **true** in the reference) has a Linux meaning. Filtering is presentation |
| Symlinked entries | `isSymlink` + `linkState` + `linkTarget`/`resolvedTarget` | the reference wraps NTFS symlinks in `ShortcutItem` (`PrimaryItemAttribute = File`, `IsSymLink = true`), i.e. groups them with **files**. Linux classifies by target (symlink-to-dir is a directory) per Module 3's D2. This slice is consistent with D2 |
| `.lnk`/`.url` shortcuts | not modelled | ordinary files on Linux; deferred to the archives/integrations module (unchanged from Module 3) |
| Zip containers presented as folders | not modelled | same deferral; a `.zip` is a plain file and already groups with files |
| Alternate data streams (`name:stream`) | not modelled | no ADS on Linux; `:` is an ordinary filename character and is preserved |
| Case-insensitive paths (`NormalizePath().ToUpperInvariant()`) | byte-exact, case-sensitive comparison | ext4 is case-sensitive; folding case would merge distinct paths. This is the sharpest Linux/Windows difference in the slice and is tested |
| Broken `.lnk` listed as a shortcut | **broken POSIX symlinks are listed** | the Windows enumerator never stats the target, so it lists broken `.lnk`s; `QFileSystemModel` hides broken POSIX links (`QDir::System` + default filter). Hiding an entry that exists is indistinguishable from data loss, so the layer lists it with `linkState == Broken` |

## 3. Decisions recorded

- **D-1 — `QFileInfo` + raw `lstat()`/`stat()`, not `std::filesystem`.** The
  prototype and every later layer already speak Qt Core types (`QString`,
  `QDateTime`), so there is one string/path model and no UTF-8 conversion at the
  boundary. `QFileInfo` also exposes the exact distinction this layer needs —
  `isSymLink()` (lstat) vs `exists()` (stat) — and Qt is a hard dependency
  already. `std::filesystem` would add a second path type for no syscall-level
  benefit. Qt is not sufficient on its own in two places, so the implementation
  adds **one raw `lstat()` and, for symlinks, one `stat()` per entry**:
  `QFileInfo::size()` follows a link (wrong number for a symlink), and
  `QFileInfo` discards `errno` (no way to classify `EACCES` vs `ENOENT`).
- **D-2 — error model.** Two independent error channels, because they mean
  different things:
  - `DirectoryError cause` on the listing: the directory could not be listed.
    `failed()` ⇒ `entries` is empty. **An unreadable directory is never reported
    as an empty one** (the `QDir` trap: it returns an empty list, not an error).
  - `EntryError error` on an entry: that entry's metadata could not be read.
    The entry stays in the list with its name and path, so the view can show
    "permission denied" for a name that is known to exist.
  - A broken symlink is **not** an entry error: the link exists and is usable
    (rename, trash, inspect); only its target is missing. That goes in the
    separate `linkTargetError`.
  - **Two different permission questions, kept apart** (this distinction cost a
    correction during the slice and is now pinned by tests):
    - *"Will a listing attempt work for this process?"* — answered with
      `access(2)`/the kernel contract, because that is what an error result must
      predict. Not with mode bits, which are wrong in both directions
      (an `0111` directory has no read bit yet is still not listable by its
      owner; a `0700` directory owned by another user has a read bit this
      process cannot use, verified: `chown` is not permitted in this sandbox but
      the rule follows from `access(2)`), and not with
      `QFileInfo::isReadable()`, which also uses `access(2)` but collapses
      "cannot see it" and "cannot read it" into one boolean.
    - *"What are this entry's own permission bits?"* — reported from `lstat()`
      mode in `PermissionFlags`, never filtered by ownership, because the view
      has to describe the item, not the caller (`testMetadataPermissionFlags`).
  - Read permission is an open failure; search (execute) alone is not. A
    read-only-plus-search directory lists its names but cannot `stat()` them, so
    the listing succeeds, the names are all present, and every entry carries
    `PermissionDenied` (`unreadableEntryCount` counts them). The reference
    behaves the same way — `FindFirstFile` lists names, the per-entry record is
    what fails later.
- **D-3 — no filtering, no ordering.** The layer reports `isHidden` and never
  drops an entry; the reference's filtering is driven by three settings, and
  baking one of them into the foundation would pre-empt Module 5. The layer
  returns entries in filesystem order, sorted later by the Module 3 core — no
  second ordering implementation is introduced.
- **D-4 — grouping predicate reuse.** `EntryMetadata::groupsWithDirectories()`
  is exactly `type == Directory`, the same value Module 3's
  `prioritizeFilesOrFolders()` consumes, so a future wiring cannot grow a second
  classification rule. Symlinks classify by target; broken links group with
  files.
- **D-5 — path layer is lexical.** `normalizePath()` never touches the disk
  (`a/../b` → `b` even if `a` is missing); real-path resolution is
  `canonicalPath()`/`isCanonicalPathInside()` and is only used for containment
  checks. Mixing the two would make normalization fail on unreadable parents and
  silently change semantics.
- **D-6 — file-URL conversion lives in the foundation.** `localPathFromUrl()`
  rejects every non-`file:` scheme (no remote mount, no `smb://`, no `ftp://`):
  this project has no URI-backed browsing yet, and silently accepting a remote
  URL as a local path is a data-safety bug.

## 4. API surface

`linux/src/fs/` — one static library, `files-fs-foundation` (Qt Core only):

- `path_semantics.{h,cpp}` — `isAbsolutePath`, `joinPath`, `normalizePath`,
  `parentPath`/`dirName`, `baseName`, `pathComponents`, `samePath`,
  `isPathInside`, `localPathFromUrl`, `urlFromLocalPath`.
- `entry_metadata.{h,cpp}` — `EntryType`, `LinkState`, `MetadataSource`,
  `EntryError` (+ `Kind`), `PermissionFlags`, `EntryMetadata` (`name`, `path`,
  `type`, `isSymlink`, `linkState`, `linkTarget`, `resolvedTarget`, `sizeBytes`,
  `lastModified`, `lastAccessed`, `created`, `permissions`, `isHidden`, `error`,
  `linkTargetError`, `source`), `readEntryMetadata`, `isDirectoryPath`,
  `existsFollow`, `existsNoFollow`, `canonicalPath`, `isCanonicalPathInside`.
- `directory_enumeration.{h,cpp}` — `DirectoryErrorKind`, `DirectoryError`,
  `DirectoryListing` (`path`, `entries`, `cause`, `unreadableEntryCount`),
  `listDirectory`.

Header comments carry the reference mapping inline, next to the code that
implements it.

## 5. Verification

### 5.1 Build

```
cmake -S linux -B /tmp/review-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/review-build -j2
```

Exit 0, **0 warnings** under `-Wall -Wextra -Wpedantic` (the new library and test
inherit the project's `files_enable_warnings()`).

### 5.2 Tests (CTest, headless)

| Test | Result | Notes |
|---|---|---|
| `deterministic-order` | pass | unchanged |
| `name-comparison` | abort | documented `-no-icu` limitation, unchanged test |
| `name-order-proxy` | pass | unchanged |
| `sort-parity` | pass | unchanged |
| `sort-parity-view` | pass | unchanged |
| **`fs-foundation`** | **pass** | new; 16 test functions, 1 documented skip (foreign-owner `chown`, see B4) |

`fs-foundation-test` uses `QCoreApplication` + `QTemporaryDir` only: no display,
no `QApplication`, no real user path. The unreadable-directory case needs a
non-root user (root ignores the mode bits); the test asserts the real outcome at
uid 1001 and prints a `SKIP:` note instead of asserting when `geteuid() == 0`.
One test (`testDirectoryOwnedByAnotherUser`) skips for a different reason —
`chown` is not permitted in this sandbox — so it is written but **not**
claimed as verified.

### 5.3 ICU-enabled re-check

Same procedure as the sort-parity slice: 6.5.3 headers and `moc` from the static
build, test sources re-linked against the ICU runtime inside the
`PySide6-Essentials==6.5.3` wheel, no-op stub `.so`s for the sandbox's missing
`libEGL`/`libGL`/`libxkbcommon`/`libdbus-1` (never reached headlessly), run with
`QT_QPA_PLATFORM=offscreen`:

| Binary | Result |
|---|---|
| `deterministic-order` | exit 0 |
| `name-comparison` | exit 0 (the ICU re-check of the environment-limited test) |
| `name-order-proxy` | exit 0 |
| `sort-parity` | exit 0 |
| `sort-parity-view` | exit 0 |
| `fs-foundation` | exit 0 |

**All six green under ICU-enabled Qt**, which closes the collation question for
this slice too.

## 6. Acceptance checklist results

- [x] **B1 — path semantics tested.** `testPathJoin`, `testPathNormalize`,
      `testPathParentAndBase`, `testPathContainment`, `testPathUrls`. Covers
      joining (including "a rooted child replaces the base" and "a Windows drive
      path is a relative name, not a root"), parent/basename (root is its own
      parent, `.` for a relative single component), normalization (duplicate
      separators, `.`, `..`, trailing slash, root, relative dot-dot), and the
      documented Windows differences: **case sensitivity**
      (`samePath("/Home/a","/home/a") == false`, `normalizePath` preserves case
      instead of `ToUpperInvariant`), **separators** (`\` is a filename
      character), **no drive roots** (`C:\Users` is not absolute), **no ADS**
      (`file.txt:stream` is one name), **no `.lnk`** (a `.lnk` is an ordinary
      file — nothing to test beyond name preservation, which the unicode/space
      cases cover). File-URL round trip is tested for percent-escapes and UTF-8
      names.
- [x] **B2 — metadata tested for files, directories, symlinks (to file, to
      directory, broken), raw byte sizes and mtimes, symlink grouping consistent
      with `item_classification.h`.** `testMetadataForFilesAndDirectories`
      (1,234-byte file, mtime set to a known past instant and round-tripped
      within 1 s, directory size pinned to 0),
      `testMetadataForSymlinks` (link-to-dir → `Directory` and
      `groupsWithDirectories() == true`; link-to-file → `File`; broken → `File`,
      `LinkState::Broken`, `linkTargetError.kind == NotFound`; the link's size is
      its own `lstat` size, asserted against the target path's byte length),
      `testMetadataPermissionFlags` (0640 and 0000 modes),
      `testMetadataForHiddenAndMissing` (dotfile reported hidden, missing entry
      reports `NotFound` with the name preserved, empty path reports
      `NotFound`).
- [x] **B3 — enumeration tested on a disposable `QTemporaryDir` fixture tree.**
      `testEnumerationFixtureTree`: nested directories, an empty directory, a
      dotfile, a space name, a unicode/em-dash name, a symlink, and a **broken
      symlink** — the full listing equals the expected set exactly once (no `.`,
      no `..`; the broken link is present with `linkState == Broken`, which is
      the documented "expose broken links" decision and the opposite of
      `QFileSystemModel`'s default filtering), is not recursive, and the empty
      directory yields an empty-but-successful listing.
      `testEnumerationErrors`: non-existent path → `NotFound`; path that is a
      file → `NotADirectory`; empty path → `InvalidArgument`; dangling symlink as
      a directory → `NotFound`; and a valid listing still works afterwards.
      `testEnumerationUnreadableDirectory`: `chmod 000` **and** `chmod 0111` →
      `PermissionDenied` with **no entries**, distinguished from an empty
      directory (the 0111 case was verified against the kernel directly:
      `access(R_OK)` fails and `readdir()` returns `EACCES` for the owner); the
      test skips with a note under root. No case crashes.
- [x] **B4 — error/recovery.** `testPerEntryErrorsDoNotAbortTheListing`: a
      `0111` child directory neither fails the parent listing nor loses the
      other entries; a `0444` parent lists its child while the child carries
      `PermissionDenied`, `unreadableEntryCount == 1`, and the child keeps its
      name. `testDirectoryOwnedByAnotherUser` encodes the foreign-owner rule but
      **skips** in this sandbox, where `chown` is not permitted (reported as a
      skip, not claimed as a pass). `testEnumerationIsStableAcrossRepeats`: 20
      files, two listings, same entries. `testCanonicalHelpers`: canonical containment (inside, self,
      outside) and follow/no-follow existence.
- [x] **B5 — CTest-registered, headless, fixture-only; warning-free; full ctest
      green** apart from the documented `-no-icu` attribution (§5.2), and green
      under ICU-enabled Qt (§5.3). `fs-foundation` is registered in
      `linux/CMakeLists.txt`; its fixture is a `QTemporaryDir` per test; the only
      path outside it that appears in an assertion is `/` (never enumerated) and
      one `/tmp` file created and removed by the test itself.
- [x] **B6 — prototype unchanged and still passing.** `main.cpp` is byte-identical
      to the base commit (`git diff a32ab1e..HEAD -- linux/src/main.cpp` is
      empty); all pre-existing tests pass unchanged; the prototype target builds
      warning-free. No wiring was done, by design.
- [x] **B7 — reference mapping and Linux differences documented** (§2, §3, §7);
      everything unverified is listed below and not claimed.

## 7. Not verified (stated, not claimed)

- **No real Omarchy filesystem.** Everything ran on the sandbox's ext4/overlay
  `/tmp` at uid 1001. btrfs/xfs/zfs `statx` birth time, `noexec`/`nosuid`
  mounts, case-insensitive (`vfat`) mounts, NFS/`gvfs`/FUSE, and overlay
  quirks are **unverified**.
- **No mounts/network filesystems** were enumerated — out of scope this slice.
  A network path that hangs would hang `lstat()`: there is no timeout here and
  none is claimed.
- **Performance is unmeasured** at user scale; the slice has no timing claims.
  (Prior slices' smoke numbers do not cover this code.)
- **No desktop/Wayland/Omarchy run** — deferred by user instruction.
- **No presentation wiring**, so no UI claim of any kind. In particular the
  documented broken-link behavior (listed, not hidden) only becomes user-visible
  when the shell is wired to this layer in a later slice.
- **POSIX ACLs, SELinux/AppArmor labels, xattrs, and file capabilities** are not
  consulted; `PermissionFlags` describes the nine mode bits only.
- **Non-UTF-8 filename bytes** are still unaddressed: the layer carries `QString`
  names, so the representation is whatever Qt's local-8-bit decoding produced.
  Undecodable bytes are not round-tripped byte-exactly, and nothing tests that.
- **Loops** (`LinkState::TargetLoop`) are classified from `ELOOP`, but creating a
  real symlink loop in a fixture that would exercise the *enumeration* path is
  not done; only the classification constant is defined and the broken case is
  tested.
- **`QFileInfo::isReadable()` / `isExecutable()` are `access(2)` checks**, not
  mode-bit reads (verified in Qt 6.5.3's `qfileinfo.cpp`: `checkAttribute` with
  `QFileSystemMetaData::UserReadPermission`, which Qt fills from
  `QT_ACCESS(.., R_OK)` in `qfilesystemengine_unix.cpp`). That is why this layer
  uses `access(2)` for the operational question and `QFileInfo::permissions()`
  mode bits for the reporting question instead of the two booleans. Any later
  module that needs "can this process write here" can use `isWritable()` safely;
  any module that needs the item's own mode must use `permissions()`.
- **`chown` is not permitted in this sandbox**, so the foreign-owner
  permission case is written but skipped. It is not claimed as verified.
- **ACLs and mount flags** (`noexec`, `nosuid`, `ro`) can make a file
  unreadable or unlistable with all mode bits set; only the `access(2)` path
  catches those at listing time, and no ACL-enabled filesystem was exercised.

## 8. Files

- Added: `linux/src/fs/path_semantics.{h,cpp}`,
  `linux/src/fs/entry_metadata.{h,cpp}`,
  `linux/src/fs/directory_enumeration.{h,cpp}`,
  `linux/tests/fs_foundation_test.cpp`, `docs/OMARCHY-FS-FOUNDATION-SLICE.md`.
- Changed: `linux/CMakeLists.txt` (new `files-fs-foundation` library +
  `fs-foundation` CTest target), `docs/OMARCHY-MIGRATION.md`,
  `linux/README.md`, `AGENTS.md` (pointers/rules).
- `src/` untouched; `linux/src/main.cpp` untouched.

## 9. Next task

**Module 4, slice 2 — safe file operations with fixture tests** (copy, move,
rename, delete/trash, conflict handling, cancellation, and permission/error
recovery), built *on top of this layer* and still without presentation wiring.
Then: watching + mounts, then the presentation-wiring slice (which must carry
D-2's error channels into the view, honour the broken-link decision, and add a
`dataChanged` path for Size/DirectorySize that `QFileSystemModel` does not
produce — see §0 finding 2).
