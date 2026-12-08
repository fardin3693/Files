# Module 4, slice 2 — Filesystem foundation: safe file operations

Status: **implemented and fixture-tested headlessly; not wired into the shell.**
Branch: `arena/d48eadb9-files` (from `main` @ `758f535`)
Date: 2026-12-08
Prerequisite reading: `AGENTS.md`, `docs/OMARCHY-MIGRATION.md`,
`docs/OMARCHY-ARCHITECTURE-DECISION.md` (§4 layering, §5 trash/integration
fallbacks), `docs/OMARCHY-BASELINE-INVENTORY.md` (§4.2, §9),
`docs/OMARCHY-FS-FOUNDATION-SLICE.md` (the review gate this slice passed first),
`linux/README.md`.

---

## 0. Step 0 — review gate on Module 4 slice 1 (done first)

Per `docs/OMARCHY-NEXT-AGENT-PROMPT.md`, the environment was rebuilt from
scratch and Module 4 slice 1 (`758f535`, PR #8) was audited against the code
before writing new operations:

1. **Environment rebuilt from scratch** (`/tmp` does not persist across
   sessions): CMake 4.5.1 + Ninja 1.13.2 installed into `/tmp/toolsvenv`;
   pinned `qtbase` 6.5.3 downloaded from `codeload.github.com`, configured
   `-static -no-icu` per `docs/OMARCHY-NAME-SORT-SLICE.md`, compiled (1,274
   targets), and installed to `/tmp/qtwidgets-install`.
   `PySide6-Essentials==6.5.3` extracted into `/tmp/pyside/extracted` for the
   ICU runtime re-check.
2. **Unmodified-tree build + CTest:** configured and built `/tmp/proto-build`
   with **0 warnings** under `-Wall -Wextra -Wpedantic`. Baseline CTest ran
   **5/6 green** (`deterministic-order`, `fs-foundation`, `name-order-proxy`,
   `sort-parity`, `sort-parity-view`), with `name-comparison` aborting solely on
   the documented `-no-icu` POSIX collation limitation.
3. **Unmodified-tree ICU re-check:** `python3 linux/tools/icu-recheck.py` built
   and ran all 6 test targets offscreen against the wheel's ICU-enabled Qt
   6.5.3 runtime → **6/6 green** (`fs-foundation-test` reporting its documented
   1 `chown` skip).
4. **Code-vs-evidence audit of slice 1:**
   - `src/` is completely untouched; `linux/src/main.cpp` was untouched in PR #8
     (verified via `gh pr view 8 --json files`).
   - `fs-foundation` is CTest-registered, uses `QCoreApplication` +
     `QTemporaryDir`, has 16 `test*` functions, and every unverified item in
     `docs/OMARCHY-FS-FOUNDATION-SLICE.md` §7 is stated honestly.
   - **Real defect found and fixed:** `entry_metadata.h` documented
     `existsNoFollow(path)` as *"lstat(): a broken link exists"*, and
     `entry_metadata.cpp` implemented it via `QFileInfo::exists(path)` with the
     comment *"the static form uses lstat"*. Inspection of Qt 6.5.3's
     `qfileinfo.cpp` (line 707) and `qfilesystemengine_unix.cpp` (lines
     816–885) showed that `QFileInfo::exists(const QString &)` calls
     `fillMetaData(..., ExistsAttribute)` **without** `LinkType`, which runs
     `stat(2)` rather than `lstat(2)` and returns **`false` for a broken
     symlink**. Slice 1's `testCanonicalHelpers` had only called
     `existsNoFollow` on a plain file, so the bug went unnoticed in slice 1 and
     immediately surfaced when slice 2 checked `existsNoFollow` on a dangling
     symlink.
   - **Fix applied:** `existsNoFollow()` in `linux/src/fs/entry_metadata.cpp`
     now calls `::lstat(2)` directly, `directory_enumeration.cpp`'s
     `openDiagnostics()` calls `existsNoFollow(path)` / `existsFollow(path)`
     instead of `QFileInfo::exists(path)`, and `testCanonicalHelpers()` in
     `linux/tests/fs_foundation_test.cpp` now asserts both
     `!existsFollow(brokenLink)` and `existsNoFollow(brokenLink)`.

---

## 1. Scope and non-goals

This slice adds the write side of the filesystem foundation in
`linux/src/fs/file_operations.{h,cpp}` inside the existing Qt Core–only
`files-fs-foundation` static library:

- **Copy** (`copyItems`, `copyItem`): regular files, symlinks (copied as
  symlinks, including relative and broken symlinks), and recursive directory
  trees; explicit target path or into an existing directory; explicit
  `ConflictPolicy` (`Fail`, `Skip`, `Overwrite`, `Rename`) with `Fail` as the
  default so silent overwrites are impossible.
- **Move and rename** (`moveItems`, `moveItem`, `renameItem`): within a
  directory (including case-only renames on ext4), across directories, onto an
  existing name under all four conflict policies, using atomic
  `renameat2(..., RENAME_NOREPLACE)` / `rename(2)` on the same filesystem
  (`MoveMethod::AtomicRename`) and a copy-then-delete fallback on `EXDEV`
  (`MoveMethod::CopyAndDelete`) that never deletes the source unless the entire
  destination copy succeeded.
- **Trash and permanent delete** (`trashItems`/`trashItem` vs
  `deleteItemsPermanently`/`deleteItemPermanently`): separate, explicitly named
  entry points. Trash delegates to `QFile::moveToTrash` only after a pre-flight
  trash-directory check (see D-4 below) and **never** falls back to permanent
  deletion on failure. Permanent delete recursively unlinks files/symlinks and
  `rmdir`s directories without following symlinks into target directories.
- **Cancellation and partial-failure accounting**: cancellation checked between
  batch items, between recursive directory entries, and between 64 KiB file
  chunks; per-item failures never abort a batch; `ItemResult` and
  `OperationResult` report exact post-operation tree state (`completedPaths`,
  `createdDirectories`, `partialPath`, `PartialCleanupState`).
- **Containment guard**: every source and destination (including symlink
  ancestors, symlink targets, and relocated relative symlinks) is checked
  against `OperationOptions::sandboxRoot` (`isCanonicalPathInside`), failing
  closed (`Outcome::ContainmentViolation`) when `sandboxRoot` is omitted unless
  `allowUnboundedPaths` is explicitly enabled.

Explicitly **out of scope**: any UI, progress/conflict dialogs, undo/history
stack (`IStorageHistory`), wiring into `linux/src/main.cpp`, settings, file
watching, mounts/network filesystems, thumbnails, MIME, previews, archives, and
any `src/` modification.

---

## 2. What the reference does (the mapping)

Reference sources inspected for this slice:

- `src/Files.App/Utils/Storage/Operations/IFilesystemOperations.cs` — operation
  contract (`CopyAsync`, `CopyItemsAsync`, `MoveAsync`, `MoveItemsAsync`,
  `DeleteAsync`, `DeleteItemsAsync`, `RenameAsync`, `RestoreFromTrashAsync`).
- `src/Files.App/Utils/Storage/Operations/FilesystemOperations.cs` — WinRT /
  Win32 storage implementation (`CloneDirectoryAsync`, subfolder cycle check
  `PathNormalization.GetParentDir(destination).IsSubPathOf(source.Path)`,
  case-change rename handling, `$R`/`$I` Recycle Bin pair handling).
- `src/Files.App/Utils/Storage/Operations/ShellFilesystemOperations.cs` — COM
  `IFileOperation` batching (`sourceNoSkip`, `sourceReplace`, `sourceRename`),
  HResult error dispatch, cancellation token registration.
- `src/Files.App/Utils/Storage/Operations/FileOperationsHelpers.cs` —
  `CopyItemAsync`, `MoveItemAsync`, `DeleteItemAsync`, `RenameItemAsync`,
  `TestRecycleAsync`, `GetIncrementalName` (`"name (2).ext"`).
- `src/Files.App/Utils/Storage/Operations/FilesystemHelpers.cs` —
  `GetCollisions` conflict pre-scan, filename validation, delete confirmation
  policy routing.
- `src/Files.App/Utils/Shell/ShellFileOperations2.cs` — COM `IFileOperation`
  wrapper and progress sink.
- `src/Files.App/Data/Enums/FileNameConflictResolveOptionType.cs` —
  `GenerateNewName`, `ReplaceExisting`, `Skip`, `None`.
- `src/Files.App/Data/Items/ShellOperationResult.cs` — per-item `Succeeded`,
  `HResult`, `Source`, `Destination`.
- `src/Files.App/Services/Storage/StorageTrashBinService.cs` — Windows
  `FOLDERID_RecycleBinFolder` and `CanGoTrashBin`.

| Reference concept (Windows) | Linux implementation (`file_operations.{h,cpp}`) | Difference and why |
|---|---|---|
| `FileNameConflictResolveOptionType` (`None`, `Skip`, `ReplaceExisting`, `GenerateNewName`) | `ConflictPolicy` (`Fail`, `Skip`, `Overwrite`, `Rename`) | Default is `ConflictPolicy::Fail`: in a headless foundation layer with no dialog, colliding destinations are never overwritten unless the caller explicitly chooses `Overwrite`. |
| `FileOperationsHelpers.GetIncrementalName` (`"stem (2).ext"`, `"stem (3).ext"`) | `generateConflictRenamePath()` | Same `"stem (2).ext"` sequence starting at `(2)`. Leading dot alone (`".bashrc"`) is treated as stem (`".bashrc (2)"`), matching Module 3's Linux dotfile extension rule instead of `System.IO.Path.HasExtension(".bashrc") == true`. |
| `CloneDirectoryAsync` under `ReplaceExisting` (`CreateFolderAsync(..., OpenIfExists)`) | Directory merge under `ConflictPolicy::Overwrite` | Same non-destructive directory merge: colliding files inside the directory are overwritten, while non-colliding files already in the destination directory are preserved. File-vs-directory and directory-vs-file collisions are rejected as `ConflictKind::TypeMismatch`. |
| Subfolder cycle check (`GetParentDir(dest).IsSubPathOf(src)`) | Canonical ancestor projection + `isPathInside(..., canonSrc)` | Rejects copying or moving a directory into itself or any of its descendants (including through a symlink) with `ConflictKind::DestinationInsideSource`. |
| `IFileOperation.MoveItem` / `MoveFileFromApp` | `renameat2(..., RENAME_NOREPLACE)` / `rename(2)` with `EXDEV` copy-then-delete fallback | Same-filesystem moves are atomic directory-entry updates (`MoveMethod::AtomicRename`). Cross-mount moves (`EXDEV`) copy recursively and remove the source only after the entire copy succeeds (`MoveMethod::CopyAndDelete`). |
| Case-only rename (`t.Name.Equals(newName, CurrentCultureIgnoreCase)` → `ReplaceExisting`) | Standard `renameat2` / `rename` | On case-sensitive ext4, `"after.txt"` and `"AFTER.TXT"` are distinct directory entries, so `RENAME_NOREPLACE` succeeds directly without Windows/FAT32 two-step temp-name workarounds (unverified on `vfat`, noted in §7). |
| `DeleteItemsAsync(..., permanently: false)` + `FilesystemHelpers` fallback `permanently \|= !canBeSentToBin` | Separate `trashItems()` and `deleteItemsPermanently()` | **Intentional Linux safety rule** (`AGENTS.md`, architecture doc §5): `trashItems` uses freedesktop Trash (`QFile::moveToTrash`) and **never** falls back to permanent deletion when trash is unavailable or across devices (`EXDEV`); it returns `Outcome::TrashUnavailable` and leaves the item in place. Permanent delete is reachable only through `deleteItemsPermanently()`. |
| Windows Recycle Bin `$R` / `$I` sidecar files (`Shell:RecycleBinFolder`) | Freedesktop.org Trash spec (`files/` + `info/*.trashinfo`) via `QFile::moveToTrash` | Linux uses `$XDG_DATA_HOME/Trash` and per-mount `.Trash` / `.Trash-$uid` directories, not Windows `$Recycle.Bin` SIDs or `$I` metadata headers. Trash enumeration/restore belongs to Module 6. |
| Alternate data streams (`MainStreamExists`, `file.txt:stream`), `.lnk`/`.url`, UAC `asAdmin` elevation, `WhoIsLocking` Restart Manager | Not modelled | Windows-only surfaces (§8–§9 of baseline inventory). On Linux `:` is a normal filename byte, symlinks are copied/unlinked via `readlink`/`symlink`/`unlink`, and Linux has no mandatory file-locking Restart Manager API. |
| `ShellOperationResult` (`Items` list of `Source`, `Destination`, `Succeeded`, `HResult`) | `OperationResult` + per-item `ItemResult` (`Outcome`, `ConflictKind`, `MoveMethod`, `EntryError`, tree-state lists) | Replaces COM `HRESULT` codes with slice 1's `EntryError` (`EntryError::Kind` + POSIX `errno`) and adds explicit cancellation/partial-cleanup state. |

---

## 3. Decisions recorded

- **D-1 — Default conflict policy is `Fail`; overwrites are staged atomically.**
  `OperationOptions::conflictPolicy` defaults to `ConflictPolicy::Fail`. Even
  when a caller explicitly requests `ConflictPolicy::Overwrite`:
  1. File-onto-directory and directory-onto-file collisions are rejected with
     `ConflictKind::TypeMismatch` (`EISDIR` / `ENOTDIR`) so a file can never
     clobber a directory tree or vice versa.
  2. Overwriting an existing regular file writes into a unique sibling staging
     file (`.<name>.files-partial-<n>`) opened with `O_CREAT | O_EXCL` and
     atomically `rename(2)`s it over `destPath` only after all chunks, mode
     bits (`fchmod`), and timestamps (`futimens`) succeed. If the copy fails or
     is cancelled mid-file, the staged file is unlinked
     (`PartialCleanupState::PartialOutputRemoved`) and the original destination
     file remains untouched.
- **D-2 — Symlinks are never dereferenced by write operations.** Copy reads the
  raw link target with `readlink(2)` and creates a new symlink with
  `symlink(2)`, preserving relative targets and broken symlinks verbatim instead
  of copying target contents or failing on dangling targets. Recursive permanent
  delete checks `lstat(2)` (`!S_ISDIR(st.st_mode)`) and `unlink(2)`s symlinks
  — including symlinks to directories — without descending into the target
  directory.
- **D-3 — Same-FS move uses `RENAME_NOREPLACE`; `EXDEV` copies before removing
  any source.** When no overwrite is requested, `atomicRenameNoReplace` uses
  Linux `renameat2(AT_FDCWD, ..., RENAME_NOREPLACE)` (with a graceful fallback
  to `lstat` + `rename` if a filesystem returns `EINVAL`/`ENOSYS`) so a race
  against a newly created destination cannot silently clobber it. When `rename`
  fails with `EXDEV`, `executeSingleMove` runs the full recursive copy first and
  invokes `removeTreeRecursive` on the source **only** if the copy succeeded
  completely without error or cancellation.
- **D-4 — Pre-flight guard around `QFile::moveToTrash` prevents Qt's empty-`QDir`
  current-working-directory bug.** Inspecting Qt 6.5.3's
  `QFileSystemEngine::moveFileToTrash` (`qfilesystemengine_unix.cpp:1247–1293`)
  and testing it live in the sandbox revealed a subtle Qt 6.5 bug: when
  `freeDesktopTrashLocation()` cannot establish either a mount-root `.Trash` /
  `.Trash-$uid` directory or `$XDG_DATA_HOME/Trash` (for example when
  `XDG_DATA_HOME` is unset/unwritable), it returns an empty `QString()`.
  `moveFileToTrash` then constructs `QDir trashDir("")` — which `QDir` treats as
  `"."` (the current working directory!) — sees `trashDir.exists() == true`, and
  silently moves the user's file into `./files/` and `./info/` in `cwd` while
  reporting `true`! `canEstablishFreedesktopTrash()` validates that a real,
  writable freedesktop Trash location exists on the same `st_dev` before calling
  `QFile::moveToTrash`, turning both missing-trash and cross-device (`EXDEV`)
  cases into `ItemResult::Outcome::TrashUnavailable` with the source file
  untouched.
- **D-5 — Fail-closed sandbox containment, including relocated relative
  symlinks.** `OperationOptions` requires a non-empty `sandboxRoot` unless
  `allowUnboundedPaths` is explicitly set `true`. Both `checkSourceContainment`
  and `checkDestinationContainment` resolve canonical ancestor paths, reject
  operating on `sandboxRoot` itself, reject symlinks whose target escapes
  `sandboxRoot`, and re-check relative symlink targets against the *new* parent
  directory during copy/move so a relative link like `../inside.txt` inside
  `sandbox/sub/` cannot be moved up to `sandbox/` where `../inside.txt` would
  escape `sandboxRoot`.
- **D-6 — Deterministic cancellation and partial-state reporting.** Rather than
  attempting risky automatic rollback of arbitrarily merged directory trees,
  cancellation and mid-tree errors follow one explicit contract:
  - In-flight regular-file writes unlink their incomplete/staged file and report
    `PartialCleanupState::PartialOutputRemoved` (or `CleanupFailed` with
    `cleanupError` if `unlink` failed).
  - Already-completed child files/directories in a multi-entry directory copy or
    delete are kept as-is, enumerated in `completedPaths` and
    `createdDirectories`, and marked `PartialCleanupState::CompletedChildrenKept`.
  - Unreached batch items are recorded in `OperationResult::items` with
    `Outcome::Cancelled` so `items.size()` always matches the input request
    count.

---

## 4. API surface

Added to `files-fs-foundation` (`linux/src/fs/file_operations.{h,cpp}`):

- Policy & state enums: `ConflictPolicy` (`Fail`, `Skip`, `Overwrite`,
  `Rename`), `ConflictKind` (`None`, `SameItem`, `DestinationExists`,
  `TypeMismatch`, `DestinationInsideSource`), `MoveMethod` (`None`,
  `AtomicRename`, `CopyAndDelete`), `PartialCleanupState` (`NotApplicable`,
  `PartialOutputRemoved`, `CompletedChildrenKept`, `CleanupFailed`).
- Control & options: `OperationControl` (`std::atomic<bool> *cancelFlag` +
  `std::function<bool()> shouldCancel`), `OperationOptions` (`sandboxRoot`,
  `allowUnboundedPaths`, `conflictPolicy`, `control`), `TransferRequest`
  (`sourcePath`, `destinationPath`, `intoExistingDirectory`).
- Structured results: `ItemResult` (`Outcome`, `ConflictKind`, `MoveMethod`,
  `EntryError`, `completedPaths`, `createdDirectories`, `partialPath`,
  `partialCleanup`, `cleanupError`), `OperationResult` (`items`, `wasCancelled`,
  `succeededCount`, `skippedCount`, `conflictCount`, `failedCount`,
  `cancelledCount`).
- Operations: `generateConflictRenamePath`, `copyItems`, `copyItem`,
  `moveItems`, `moveItem`, `renameItem`, `trashItems`, `trashItem`,
  `deleteItemsPermanently`, `deleteItemPermanently`.

---

## 5. Verification

### 5.1 Build

```bash
export PATH=/tmp/toolsvenv/bin:$PATH
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
```

Exit 0, **0 warnings** across all libraries, the prototype executable, and all
seven test executables under `-Wall -Wextra -Wpedantic`.

### 5.2 Tests (CTest, headless static `-no-icu` Qt 6.5.3)

| Test | Result | Notes |
|---|---|---|
| `deterministic-order` | pass | unchanged |
| `fs-foundation` | pass | 16 test functions (+ broken-symlink `existsNoFollow` regression check from Step 0), 1 documented `chown` skip |
| **`fs-operations`** | **pass** | new; 9 comprehensive test suites covering B1–B5 on disposable `QTemporaryDir` fixtures |
| `name-comparison` | abort | documented `-no-icu` POSIX collation limitation, unchanged test |
| `name-order-proxy` | pass | unchanged |
| `sort-parity` | pass | unchanged |
| `sort-parity-view` | pass | unchanged (`QT_QPA_PLATFORM=offscreen`) |

Result: **6/7 green** (every test except the documented `-no-icu` abort).

### 5.3 ICU-enabled Qt 6.5.3 re-check (`linux/tools/icu-recheck.py`)

`linux/tools/icu-recheck.py` picked up the new `fs-operations-test` target and
`file_operations.cpp` source automatically from `linux/CMakeLists.txt`:

| Binary | Result |
|---|---|
| `deterministic-order-test` | exit 0 |
| `fs-foundation-test` | exit 0 (1 documented `chown` skip) |
| **`fs-operations-test`** | **exit 0** |
| `name-comparison-test` | exit 0 |
| `name-order-proxy-test` | exit 0 |
| `sort-parity-test` | exit 0 |
| `sort-parity-view-test` | exit 0 |

Result: **7/7 green**.

### 5.4 AddressSanitizer + UndefinedBehaviorSanitizer check

Compiled `path_semantics.cpp`, `entry_metadata.cpp`, `directory_enumeration.cpp`,
`file_operations.cpp`, and `fs_operations_test.cpp` with
`-fsanitize=address,undefined -fno-omit-frame-pointer -Wall -Wextra -Wpedantic`
against Qt 6.5.3 Core and ran the full `fs-operations` suite → **exit 0, 0
warnings, 0 ASan/UBSan reports**.

---

## 6. Acceptance checklist results

- [x] **B1 — Copy tested across single files, directory trees, nested trees,
      into existing directories, symlinks, and all conflict outcomes without
      silent overwrite.**
      - `testCopySingleFileAndIntoExistingDirectory`: `file -> file` and
        `file -> existing directory`, preserving byte contents, `0640` mode
        bits, and modification time (`futimens` within 1 s).
      - `testCopyDirectoryTreeAndSymlinks`: nested directories, empty
        subdirectory, dotfile, relative symlink (copied as symlink, resolves at
        destination), broken symlink (copied as broken symlink), copying tree
        into an existing parent directory, and rejecting copying a directory
        into its own child (`ConflictKind::DestinationInsideSource`).
      - `testCopyConflictPoliciesAndNoSilentOverwrite`: default
        `ConflictPolicy::Fail` refuses collision without modifying destination;
        `Skip` returns `SkippedConflict` and preserves destination; `Rename`
        produces `"doc (2).txt"`, `"doc (3).txt"`, and dotfile `".bashrc (2)"`
        while leaving originals untouched; `Overwrite` replaces compatible
        files atomically, merges compatible directories without deleting
        unrelated siblings, and rejects file↔directory `TypeMismatch`.
- [x] **B2 — Move/rename tested within a directory, across directories, onto an
      existing name, and across filesystems (`EXDEV` fallback).**
      - `testMoveAndRenameSameFilesystem`: `renameItem` within a directory
        (including case-only rename `"after.txt"` → `"AFTER.TXT"` → `"after.txt"`
        and rejecting `'/'` in `newName`), `moveItem` across directories on the
        same mount (`MoveMethod::AtomicRename`), and moving onto an existing
        name under `Fail`, `Skip`, `Rename` (`"after (2).txt"`), and `Overwrite`.
      - `testMoveExdevCrossFilesystemFallback`: verified two distinct writable
        mounts in the sandbox (`/dev/shm` tmpfs vs `/tmp` ext4, verified via
        `st_dev` inequality) and exercised real kernel `EXDEV` fallback for both
        a single file and a nested directory tree containing a symlink,
        reporting `MoveMethod::CopyAndDelete` and removing the `/dev/shm` source
        only after the `/tmp` copy completed.
- [x] **B3 — Delete and trash tested: recursive fixture removal, trash failure
      leaves files untouched, permanent delete is a separate explicit entry
      point.**
      - `testPermanentDeleteAndSymlinkSafety`: `deleteItemPermanently` removes a
        nested directory tree (including dotfiles and symlinks), records all
        unlinked/removed paths in `completedPaths`, and unlinks a
        symlink-to-directory inside the doomed tree **without** traversing or
        deleting files in the outside target directory.
      - `testTrashSuccessAndFailureNeverDeletesPermanently`:
        1. Trash unavailable (`XDG_DATA_HOME` pointed at a regular file inside
           the temp fixture) → `Outcome::TrashUnavailable`, source file
           untouched, and no `./files` created in `cwd` (confirming D-4's fix
           for Qt's empty-`QDir` pitfall).
        2. Broken symlink refused by `QFile::moveToTrash` →
           `Outcome::TrashUnavailable`, broken symlink preserved on disk.
        3. Valid isolated `XDG_DATA_HOME` inside a `QTemporaryDir` → trashes the
           fixture file into `$XDG_DATA_HOME/Trash/files/...` without touching
           any real user trash directory.
        4. Cross-filesystem trash (`XDG_DATA_HOME` on `/dev/shm` tmpfs, source
           on `/tmp` ext4 where `/` is not user-writable) →
           `Outcome::TrashUnavailable` with `errnoValue == EXDEV`, source file
           preserved on disk.
- [x] **B4 — Cancellation and partial-failure behavior tested and resulting tree
      state verified.**
      - `testBatchAndMidTreeCancellationAndPartialFailure`:
        1. Between-item batch copy cancellation: item 1 `Succeeded`, items 2–3
           `Cancelled` and absent on disk.
        2. Mid-file 64 KiB chunk cancellation during `Overwrite`: staged
           `.files-partial-*` file unlinked
           (`PartialCleanupState::PartialOutputRemoved`), original destination
           file completely intact.
        3. Mid-tree directory copy cancellation: 1 completed child kept and
           listed in `completedPaths` (`CompletedChildrenKept`), unreached
           sibling files never created.
        4. Batch partial failure (missing + `0000` unreadable middle items):
           both valid items before and after the failures still succeed; failed
           items report `NotFound` and `PermissionDenied`.
        5. Failed `EXDEV` directory move (unreadable `0000` child mid-tree):
           reports `CopyAndDelete` + `PermissionDenied` and leaves the entire
           source directory tree on `/dev/shm` untouched.
        6. Mid-tree permanent delete cancellation: 1 unlinked child recorded in
           `completedPaths` (`CompletedChildrenKept`), remaining 2 children and
           parent directory preserved on disk.
- [x] **B5 — Containment guard rejects sources and destinations escaping
      `sandboxRoot` via relative traversal or symlinks.**
      - `testContainmentGuardRelativeAndSymlinkEscapes`: empty `sandboxRoot`
        without `allowUnboundedPaths` fails closed; `..` traversal on source or
        destination rejected; writing or moving through a symlinked directory
        pointing outside `sandboxRoot` rejected; copying from or overwriting
        through a symlinked file pointing outside `sandboxRoot` rejected; moving
        a valid relative symlink (`../inside.txt` in `sandbox/sub/`) to a
        shallower directory (`sandbox/`) where its target escapes `sandboxRoot`
        rejected; deleting or trashing `sandboxRoot` itself or an outside path
        rejected.
- [x] **B6 — CTest-registered, headless, fixture-only; zero warnings; CTest and
      `icu-recheck.py` green.** Verified in §5.1–§5.4.
- [x] **B7 — Prototype builds and passes unchanged; reference mapping and
      unverified items documented.** `linux/src/main.cpp` and `src/` are
      byte-for-byte untouched (`git diff 758f535 -- src/ linux/src/main.cpp` is
      empty); reference behavior and Linux differences are recorded in §2, §3,
      and §7.

---

## 7. Not verified (stated, not claimed)

- **No desktop, Hyprland, Wayland, or Omarchy execution** — deferred by user
  instruction until after the full migration.
- **Not wired into `linux/src/main.cpp`**, so no UI or interactive workflow
  (paste, drag-and-drop, F2 rename via `src/fs/`, Delete confirmation, conflict
  dialog, progress/cancel banner in Status Center) is claimed.
- **No undo / operation history (`IStorageHistory`) or trash enumeration /
  restore.** `trashItem` moves items into freedesktop Trash and reports
  `destinationPath`, but listing `$XDG_DATA_HOME/Trash`, parsing `.trashinfo`
  for restore, and emptying Trash belong to Module 6.
- **Case-insensitive Linux mounts (`vfat`/`exfat`)** are not tested here; in
  particular, case-only rename (`"foo"` → `"Foo"`) on `vfat` where `rename(2)`
  can be a no-op or treat both names as one inode was not exercised on a `vfat`
  loopback mount.
- **Copy offload / sparse files / xattrs / ACLs**: `copySingleRegularFile` uses
  portable POSIX `read`/`write` 64 KiB chunks plus `fchmod` and `futimens`;
  `copy_file_range` / `FICLONE` reflinks (btrfs/xfs), sparse-hole preservation
  (`SEEK_HOLE`/`SEEK_DATA`), POSIX ACLs, and extended attributes (`xattr`) are
  not implemented or tested.
- **Special files** (FIFOs, Unix sockets, block/character devices) are
  explicitly rejected on copy (`ENOTSUP`) rather than recreated with `mknod`.
- **TOCTOU concurrency under adversarial parallel mutation**: containment checks
  canonicalize paths before syscalls (`open`, `renameat2`, `unlink`), not via an
  `openat2(..., RESOLVE_BENEATH)` descriptor chain across every call. Sufficient
  for accidental/symlink-escape sandboxing in the file manager, not a kernel
  container boundary.
- **Disk-full (`ENOSPC`) and read-I/O (`EIO`) mid-stream errors**: code paths
  unlink the partial/staged file and classify `errno`, but no fault-injecting
  FUSE/loopback mount was mounted to trigger real kernel `ENOSPC`/`EIO`.
- **Non-UTF-8 raw filename bytes** remain subject to `QString` /
  `QFile::encodeName` round-tripping under the active locale (`C.UTF-8` here),
  unchanged from slice 1.

---

## 8. Files

- Added: `linux/src/fs/file_operations.{h,cpp}`,
  `linux/tests/fs_operations_test.cpp`, `docs/OMARCHY-FS-OPERATIONS-SLICE.md`.
- Fixed (Step 0 defect in slice 1): `linux/src/fs/entry_metadata.cpp`
  (`existsNoFollow` raw `lstat(2)`), `linux/src/fs/directory_enumeration.cpp`
  (`existsNoFollow`/`existsFollow` in `openDiagnostics`),
  `linux/tests/fs_foundation_test.cpp` (broken-symlink `existsNoFollow` /
  `existsFollow` assertions).
- Updated: `linux/CMakeLists.txt` (`file_operations.cpp` in
  `files-fs-foundation`, new `fs-operations` CTest target),
  `docs/OMARCHY-MIGRATION.md`, `linux/README.md`, `AGENTS.md`,
  `docs/OMARCHY-NEXT-AGENT-PROMPT.md`.
- Untouched: `src/` and `linux/src/main.cpp`.

---

## 9. Next task

> Historical: slice 3 has since been delivered (see
> `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`). The current next task lives in
> `docs/OMARCHY-NEXT-AGENT-PROMPT.md`.

**Module 4, slice 3 — filesystem watching and mounts/volumes** (Linux directory
watching via `inotify` / `QFileSystemWatcher` with event coalescing, overflow /
rename-cookie / watched-dir-deleted recovery, plus mount/volume discovery via
`QStorageInfo` / `/proc/self/mountinfo` with pseudo-filesystem filtering), built
on top of slices 1–2 in `linux/src/fs/` and still headless-tested without
presentation wiring. After slice 3: wiring `src/fs/` into the prototype shell.
