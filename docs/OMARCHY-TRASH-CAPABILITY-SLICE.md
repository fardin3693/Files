# Module 6, slice 2 — freedesktop Trash capability detection

**Date:** 2026-12-09
**Branch:** `arena/0240f711-files` (branched from `main` @ `0e70056`)
**Scope:** one bounded slice — headless, read-only detection of freedesktop
Trash availability and failure modes for caller-injected roots. No Trash
writes, no UI, no portals, no shell wiring, no Module 7/8 behavior.

## 1. Reference audit

| Reference | Behavior | Linux slice-2 mapping |
| --- | --- | --- |
| `src/Files.App/Services/Storage/StorageTrashBinService.cs` | `CanGoTrashBin` uses `FileOperationsHelpers.TestRecycleAsync`; `HasItems`, `EmptyTrashBin`, `RestoreAllTrashesAsync` enumerate and act on Recycle Bin contents | Only the *capability* subset is mapped: "can this location use Trash at all, and if not, why". Emptying/restoring/enumerating are out of scope. |
| `src/Files.App/Utils/Storage/Operations/FileOperationsHelpers.cs` (`TestRecycleAsync`) | Creates a probe file and recycles it to prove Recycle Bin usability | Deliberately **not** ported: the freedesktop analogue is a write, and this slice is read-only. Usability is inferred from layout, ownership, permissions, and `statvfs()` instead. |
| `linux/src/fs/file_operations.cpp` — `canEstablishFreedesktopTrash()` / `trashItems()` (Module 4, slice 2) | Pre-validates freedesktop Trash before `QFile::moveToTrash`: home Trash from `XDG_DATA_HOME`, else `$topdir/.Trash` (sticky only) then `$topdir/.Trash-$uid`; `EXDEV` check via `st_dev`; returns `TrashUnavailable`, never falls back to permanent delete (guards a Qt 6.5 empty-`QDir("")` bug) | Slice 2 mirrors the same spec ordering and device comparison **without writing**, so a future UI/operation layer can ask "is Trash usable here, and which root would be chosen" before attempting a move. `trashItems()` and its validation are unchanged. |
| `docs/OMARCHY-ARCHITECTURE-DECISION.md` §5 (Trash row) | Qt trash API / `gio trash` / `$XDG_DATA_HOME/Trash`; no permanent-delete fallback | Consistent: detection only; no Qt trash call, no `gio` invocation (nothing is executed by this slice). |
| `docs/OMARCHY-BASELINE-INVENTORY.md` | Windows Recycle Bin reference; Linux implication = Trash spec | Confirms spec (`Trash/files`, `Trash/info`, `.trashinfo`) as the contract to validate. |
| freedesktop.org Trash specification 1.0 | `$XDG_DATA_HOME/Trash` with `files/`+`info/`; per-mount `$topdir/.Trash/$uid` (only when `$topdir/.Trash` is sticky and owned by the user) and `$topdir/.Trash-$uid`; `.trashinfo` contains `[Trash Info]`, percent-encoded absolute `Path=`, and `DeletionDate=` in ISO 8601 local time | Implemented as the detection and parsing contract, with stricter-than-spec input validation where untrusted input is parsed. |

No Windows behavior is claimed to be reproduced; the mapping is the constrained
detection subset above.

## 2. Design

New files, same static library and dependency set as slice 1 (`Qt6::Core` plus
POSIX; **no new dependency**):

- `linux/src/integrations/trash_capability.h`
- `linux/src/integrations/trash_capability.cpp`

### 2.1 Directory detection

`checkTrashDirectory(trashDir, uid)` returns a `TrashDirectoryReport`:

- `trashDir` must be absolute, NUL-free, and lexically normalizable; otherwise
  the result is `InvalidInput` (fail closed, no filesystem access).
- Three `TrashLayoutCheck`s run in spec order: `Trash/`, `Trash/files/`,
  `Trash/info/`. Each uses `lstat()` first, so a symlink is reported as
  `Symlink` and is **never followed**; non-directories report `NotDirectory`;
  a `st_uid` mismatch against the injected uid reports `OwnershipMismatch`;
  `access(W_OK|X_OK)` failure reports `Unwritable`; missing paths report
  `Missing`; other `lstat`/`access` errors report `IoError`.
- `statvfs(3)` then upgrades the result: `ST_RDONLY` → `ReadOnlyFilesystem`,
  zero available bytes → `VolumeFull`. Capacity and device id are
  reported for callers that need to reason about cross-device moves.
- The first non-available check in layout order becomes the reported
  availability; every per-path check and message is retained for diagnostics.

### 2.2 Spec-ordered candidate resolution

`detectTrashCapabilities(TrashDetectionInputs{dataRoot, mountPoints, uid,
hasUid})`:

1. Without a uid (`hasUid == false`) **everything fails closed** as
   `InvalidInput` — no guesswork about "the current user".
2. Home Trash: `<dataRoot>/Trash` (the caller passes the already-resolved
   `$XDG_DATA_HOME`, so the module never reads XDG environment variables).
3. Per-mount candidates in caller order: the mount point must be an existing
   non-symlink directory. `$topdir/.Trash` is used only when it exists as a
   directory, is not a symlink, has `S_ISVTX`, and is owned by the uid; each
   rejected condition is recorded as a diagnostic and the candidate falls back
   to `$topdir/.Trash-<uid>` (`PerUserTopdir`) or
   `$topdir/.Trash/<uid>` (`PerUserSubdir`).
4. Each candidate records its device id, whether it matches the home Trash's
   device, and `isFallbackCandidate` (different device, or home unavailable).
   Nothing is created, so an absent layout simply reports `Missing`.

`TrashCapabilityReport::selectTrashForDevice(deviceId, hasDeviceId)` returns
`-1` (home Trash), a mount index `>= 0` (per-mount fallback that the caller
*would* use for that device), or `-2` (none). This is candidacy only: the
function performs no move and creates nothing.

### 2.3 `.trashinfo` contract

- `encodeTrashInfoPath()` percent-encodes a UTF-8 absolute path (conservative
  unreserved set, uppercase hex); `decodeTrashInfoPath()` validates every
  `%XX` escape, rejects `%00`/NUL, non-UTF-8 output, relative or `/` results,
  and paths over 4096 bytes.
- `parseTrashInfoContent()` validates the whole bounded file: 64 KiB / 64 line
  caps, UTF-8 only, optional BOM, CRLF tolerated, `[Trash Info]` must be the
  first non-empty line, `Path=` and `DeletionDate=` are required, duplicate
  keys are first-wins with diagnostics, unknown keys are ignored with
  diagnostics, and `DeletionDate` must be a real calendar timestamp
  (`QDate`/`QTime` validity, so `2023-02-29` and hour `24` are rejected).
- `readTrashInfoFile()` opens with
  `O_RDONLY|O_CLOEXEC|O_NONBLOCK|O_NOFOLLOW`, re-checks with `fstat()` that the
  descriptor is a **regular file** (directories, FIFOs, sockets, and symlinks
  report `NotRegular`; `ELOOP` is mapped to `NotRegular` rather than a generic
  I/O error), enforces the size cap both before and while reading, and maps
  `ENOENT` to `MissingFile`. A FIFO therefore cannot block the caller.

## 3. Trust and security boundary

- All inputs are untrusted: paths, mount points, uids, and `.trashinfo` bytes.
  Nothing is opened for writing; the module holds no file-descriptor write
  path at all.
- Symlinks are never followed for the Trash root, its subdirectories, or the
  `.trashinfo` file (`O_NOFOLLOW` plus `lstat`). This blocks the classic
  redirect-a-Trash-into-elsewhere attack used by trash implementations that
  follow links.
- Ownership is taken from the injected uid, not from the environment, so a
  caller can reason about a different user's Trash without reading `/etc/passwd`
  or `getuid()` implicitly.
- `.trashinfo` parsing is bounded (size, lines, decoded path length) and
  rejects NUL, invalid UTF-8, and malformed escapes; no content is interpreted
  as a path to open, and no `Path=` value is ever resolved on the filesystem.
- Nothing is executed: no `gio`, `xdg-*`, `trash-put`, or shell. No private Qt
  APIs are used.
- `trashItems()` and `deleteItemsPermanently()` are untouched; this slice never
  calls either.

## 4. Failure behavior

| Condition | Result |
| --- | --- |
| No uid injected | `InvalidInput` everywhere; `selectTrashForDevice` returns `-2` |
| Empty/relative/NUL path | `InvalidInput` (no filesystem access) |
| Trash root or `files/`/`info/` missing | `Missing` |
| Any of them is a regular file/device | `NotDirectory` |
| Any of them is a symlink | `Symlink` (not followed) |
| `st_uid` differs from injected uid | `OwnershipMismatch` |
| `access(W_OK\|X_OK)` fails | `Unwritable` |
| `statvfs` reports `ST_RDONLY` | `ReadOnlyFilesystem` |
| Zero available bytes (`f_bavail`) | `VolumeFull` |
| `lstat`/`access` error | `IoError` with `errno` text |
| Mount point missing or not a directory | Candidate unavailable, mount diagnostics, no crash |
| `$topdir/.Trash` non-sticky, foreign-owned, a file, or a symlink | Ignored with a diagnostic; falls back to `.Trash-<uid>` |
| `.trashinfo` missing / directory / FIFO / symlink / oversized | `MissingFile` / `NotRegular` / `TooLarge` |
| `.trashinfo` malformed | `Malformed` with a specific reason (header, keys, escapes, date) |

Every result carries human-readable diagnostics that name the offending path,
which is what keeps a failure actionable in a future UI.

## 5. Tests

`linux/tests/trash_capability_test.cpp` → CTest target `desktop-trash`,
`QCoreApplication`, seven groups, no display:

1. **Home layout checks** — usable; missing; file-in-place root; file-in-place
   `files/`; symlinked root; symlinked `files/`; unwritable (created writable,
   then write bits dropped, restored so the fixture cleans up); ownership
   mismatch via an injected wrong uid (no `chown`; the sandbox forbids it);
   invalid input.
2. **Per-mount candidates** — plain `.Trash-<uid>`; sticky+owned
   `.Trash/<uid>`; non-sticky `.Trash`; foreign-owned `.Trash`; `.Trash` as a
   regular file; `.Trash` as a symlink; missing and file mount points; missing
   per-mount layout with home still available.
3. **`.trashinfo` parsing** — encode/decode round-trip (spaces, `%`, non-ASCII),
   CRLF+BOM, leap-year and calendar validation, `2023-02-29`, month 13, hour
   24, space separator, short date, empty file, missing header/keys, line without
   `=`, NUL, relative/root `Path=`, bad `%ZZ`/`%2`/`%00` escapes, duplicates
   (first-wins with diagnostics), unknown keys, direct helper contract.
4. **`.trashinfo` file reading** — valid round-trip, missing file, directory,
   symlink, FIFO (must not hang), oversized file, invalid paths.
5. **Input validation and diagnostics** — no uid, relative data root and mount
   point, empty input, diagnostics naming the path and mentioning Trash.
6. **Cross-device selection** — same-device home preference; unavailable home
   selecting the per-mount fallback; a real `/dev/shm` vs `/tmp` device check
   (skips gracefully if the sandbox exposes one device).
7. **No-write guarantee** — after detection, no `Trash`, `.Trash-<uid>`, or
   `.Trash` was created, and the injected directories are still empty
   (`.`, `..` excluded, hidden entries included).

`.trashinfo` fixtures are written by the test and only read by the module.
The module never writes, so the "round-trip" is test-write → module-read.

## 6. Verification

Environment: sandbox, Qt 6.5.3 built from the pinned `qtbase` tag
(`-no-icu`, static), recipe in `docs/OMARCHY-NAME-SORT-SLICE.md`.

```
cmake -S linux -B /tmp/trash-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
  -DZLIB_ROOT=/tmp/zlib-install -DLibArchive_ROOT=/tmp/libarchive-install
cmake --build /tmp/trash-build -j2          # no warnings, all targets
ctest --test-dir /tmp/trash-build --output-on-failure
```

| Check | Result |
| --- | --- |
| Build warnings (`-Wall -Wextra -Wpedantic`) | none |
| Native CTest | **14/15**, only the documented `-no-icu` `name-comparison` failure |
| `desktop-trash` (native) | PASS: 7 groups, 0 skips |
| ASan + UBSan + LSan (`/tmp/trash-asan`, `-fsanitize=address,undefined -fno-sanitize-recover=undefined`, `ASAN_OPTIONS=detect_leaks=1:check_initialization_order=1`, `UBSAN_OPTIONS=halt_on_error=1`) | PASS: 7 groups, 0 skips, no leaks, no UB reports, no warnings |
| ICU re-check (`linux/tools/icu-recheck.py`) | **15/15** green, `desktop-trash` PASS |
| `git diff <base> -- src/` | empty |
| `git diff <base> -- linux/src/main.cpp` | empty |

## 7. What remains unverified / out of scope

- No Omarchy, Hyprland, or Wayland runtime verification is claimed. Detection
  correctness is proven only against synthetic fixtures in the sandbox.
- Real-world Trash layouts on a live desktop (udisks2 mounts, gvfs, FUSE where
  `.Trash-$uid` creation is refused, network shares, `fsck`-less storage) are
  not exercised. The spec's "must be on the same filesystem and fsck-capable"
  constraint is represented only by device-id comparison and diagnostics; no
  fsck capability probing was added.
- `$topdir/.Trash` handling is detection-only: no directory is created, and no
  per-mount Trash is initialised.
- Trash browsing, empty/restore UI, automatic `.trashinfo` generation,
  portals, and any wiring into `linux/src/main.cpp` remain unimplemented.
- `trashItems()` still performs its own pre-validation; consolidating the two
  would be a later, separately-verified slice (it would change an existing
  operation path).

## 8. Assumptions recorded

- The caller supplies the already-resolved data root (e.g. `$XDG_DATA_HOME`), so
  the module reads no environment variables; `TrashDetectionInputs::mountPoints`
  is caller-ordered and candidate indices follow that order.
- Ownership comparison uses the injected uid; reporting
  `OwnershipMismatch` rather than aborting lets a future caller explain why a
  shared-volume Trash is unusable.
- Capacity probing uses the Trash directory itself when it exists and its
  nearest existing ancestor otherwise, so a missing layout can still report a
  read-only or full volume.
- "Usable" is a static property (layout, mode, owner, capacity); a successful
  probe is *not* proof that a real move will succeed, and the report never
  claims otherwise.
