# Module 4, slice 3 — Filesystem foundation: watching & mounts/volumes

Status: **implemented and fixture-tested headlessly; not wired into the shell.**
Branch: `arena/998a59a2-files` (from `main` @ `c36be04`)
Date: 2026-12-08
Prerequisite reading: `AGENTS.md`, `docs/OMARCHY-MIGRATION.md`,
`docs/OMARCHY-ARCHITECTURE-DECISION.md` (§4 layering, §5 integration fallbacks),
`docs/OMARCHY-FS-FOUNDATION-SLICE.md` (D-1..D-6), 
`docs/OMARCHY-FS-OPERATIONS-SLICE.md` (D-1..D-6), `linux/README.md`.

---

## 0. Step 0 — review gate on Module 4 slice 2 (done first)

1. **Environment rebuilt from scratch** (`/tmp` does not persist across
   sessions): CMake + Ninja into `/tmp/toolsvenv`; pinned `qtbase` 6.5.3 from
   `codeload.github.com` configured `-static -no-icu` exactly per
   `docs/OMARCHY-NAME-SORT-SLICE.md` and installed to `/tmp/qtwidgets-install`;
   `PySide6-Essentials==6.5.3` extracted to `/tmp/pyside/extracted` for the ICU
   re-check.
2. **Unmodified-tree build + CTest and ICU re-check:** recorded in §5.1–§5.3
   below (they are the same run as the new targets, since CMake and
   `icu-recheck.py` both discover targets from `linux/CMakeLists.txt`).
3. **Code-vs-evidence audit of slice 2** (`file_operations.{h,cpp}`,
   `docs/OMARCHY-FS-OPERATIONS-SLICE.md`):
   - `src/` is untouched (`git diff c36be04 -- src/` empty).
   - `linux/src/main.cpp` is untouched (`git diff c36be04 -- linux/src/main.cpp`
     empty).
   - `fs-operations` is CTest-registered and headless (`QCoreApplication`,
     `QTemporaryDir`/`/dev/shm` fixtures, `XDG_DATA_HOME` redirected into a
     disposable directory so no real user Trash is touched).
   - Every item in §7 of the slice-2 doc ("Not verified") remains accurate: no
     desktop run, no `main.cpp` wiring, no real-user trash, no proxy/ACL/xattr
     semantics, no sparse-file or reflink preservation, no Windows-COM
     equivalence claims.
   - **One real defect found and fixed in this slice's own new code** during
     verification (not in slice 2): the first draft of `DirectoryWatcher`
     coalesced a *kind rank* per path, so `IN_CREATE` followed by `IN_MODIFY`
     inside one window reported only `Modified` — a monitor that trusted the
     delta would never learn the row exists. It is now a net-effect slot
     (D-5) that keeps `Created` **and** `Modified`. Two further defects surfaced
     the same way: `flush()` returned before releasing cookie-held move-outs
     when no other slot was pending, and batching could split a path's kind set
     across batches. All three are covered by the tests in B1/B2.
4. No defect was found in slice 1 or slice 2 code; `entry_metadata`,
   `directory_enumeration`, and `file_operations` are unchanged by this slice.

---

## 1. Scope and non-goals

Adds the last two headless pieces of `files-fs-foundation`:

- **`linux/src/fs/directory_watcher.{h,cpp}`** — one inotify instance
  (`inotify_init1(IN_NONBLOCK | IN_CLOEXEC)`), one `QSocketNotifier`, one
  single-shot `QTimer` coalescing window, and a `QObject` API that emits
  structured `WatchBatch`es: create / modify / attrib / delete, cookie-paired
  rename, move-in / move-out, watched-directory invalidation, and kernel queue
  overflow. Watches are non-recursive, per directory, and can be added and
  removed at any time without leaking a descriptor or a callback.
- **`linux/src/fs/mount_discovery.{h,cpp}`** — `/proc/self/mountinfo` parsing
  (optional-fields separator, octal unescaping, malformed-line tolerance),
  classification onto the reference's `DriveType` concepts, an explicit
  pseudo-filesystem / system-path filter table, bind-mount and btrfs-subvolume
  identity, and per-mount `statvfs(3)` capacity with structured errors.

**Explicitly out of scope** (unchanged from the prompt): any UI, sidebar
`Drives` widget, or `linux/src/main.cpp` wiring; D-Bus / udisks2 / GIO mount,
unmount, eject, format, or hotplug daemons; settings; MIME; thumbnails;
previews; archives; any `src/` change. Nothing in this slice mounts, unmounts,
or writes to a real volume.

---

## 2. What the reference does (the mapping)

### 2.1 Watching

| Reference | Behaviour | This layer |
|---|---|---|
| `ShellViewModel.WatchForWin32FolderChanges` | `FileSystemWatcher` with `NotifyFilter = LastWrite \| FileName \| DirectoryName`; `Created`/`Deleted`/`Renamed` all call `RefreshItems(null)` — the whole view is re-enumerated instead of applying deltas | `DirectoryWatcher` reports the deltas; `rescanRequired` exists precisely for the cases where a full re-enumeration (`directory_enumeration.h`) is the only sound answer, and the caller decides. The layer never mutates a model. |
| `ShellViewModel.WatchForLocationRestoration` | Watches the *parent* of a missing location for the folder coming back (`Created` + `Renamed`), then refreshes once and disposes the watcher | Same shape is expressible: add a watch on the parent, filter `batchReady` for the child's name, `removeWatch()` on the first hit. No dedicated API is added; the reference's "watch the parent" trick is a caller policy, not a kernel feature. |
| `ExpandableSidebarItemBase.subfolderWatcher` | `NotifyFilter = DirectoryName` only, `ResyncDebounce = 3 s`, "coalesces bursts (extract / clone / build) into a single enumeration"; teardown bumps a generation counter so an in-flight resync cannot touch a pruned tree | The coalescing window (default 250 ms for a Details view; a sidebar can pass 3000 ms) is the same mechanism. The generation-counter trick is replaced by `stop()` being final: no signal can arrive after `stop()` returns, and `batchReady` is delivered on the owning thread, so a caller cannot be re-entered after teardown. |
| `DirectoryChangeMonitor` (server) | `Error` handler turns `InternalBufferOverflowException` into one `WatcherChangeTypes.All` notification; `Configure()` walks to the nearest existing ancestor and watches it plus the target's parent | `IN_Q_OVERFLOW` → one `QueueOverflow` event + `rescanRequired`; a vanished watched directory → `WatchInvalidated` + `rescanRequired`. The "nearest existing ancestor" walk is caller behaviour built on `addWatch()`; it is not baked in. |
| `IWatcher` (`StartWatcher`/`StopWatcher`) | Reference-counted start/stop in the concrete watcher | `start()` is idempotent and `stop()` is final (D-3). A counted pair is where descriptor leaks come from when a caller throws between the calls. |
| `CatalogWatchers`, `RecycleBinWatcher` | Many long-lived directory watches created at startup and disposed together | Same shape: one `DirectoryWatcher` per owner, many `addWatch()`es, one `stop()` in the destructor. `watchCount()` and `watchedPaths()` make leaks visible in tests. |

Differences that are **Linux-required**, not cosmetic:

- **No recursive watches.** The reference passes `recursive: true` for the
  drive watcher. inotify recursion needs one descriptor per directory, and a
  home tree can exceed `fs.inotify.max_user_watches` (this sandbox: 65,536).
  This layer is non-recursive by construction, so the failure mode is
  "caller forgets a level", never "ENOSPC after 65,537 directories".
  `WatchErrorKind::WatchLimit` exists so the caller sees it if it happens
  anyway.
- **`IN_MOVED_FROM`/`IN_MOVED_TO` pairing is explicit.** Win32 delivers a
  single `Renamed`; inotify delivers two records joined by a cookie, and a
  move to an unwatched directory produces only the first. Handling that by
  asserting it cannot happen is how file managers lose files on screen, so the
  cookie is held for the whole coalescing window and released as `MovedOut`.
- **`IN_ATTRIB` is a first-class kind.** `chmod`, `chown`, and link-count
  changes are invisible to `NotifyFilters.LastWrite`/`FileName` but change what
  the Details view must paint (permissions, owner).

### 2.2 Mounts and volumes

| Reference | This layer |
|---|---|
| `DriveType` (`Fixed`, `Removable`, `Network`, `Ram`, `CDRom`, `FloppyDisk`, `Unknown`, `NoRootDirectory`, `VirtualDrive`, `CloudDrive`) | `DriveKind` (`Fixed`, `Removable`, `Network`, `RamDisk`, `CdRom`, `Virtual`, `Unknown`) + `MountCategory` (`BlockStorage`, `Network`, `Memory`, `Virtual`). `FloppyDisk`, `NoRootDirectory`, and `CloudDrive` have no Linux source in this module and are **not** invented; they belong to Module 6 (udisks2/GVfs). |
| `DriveInfo.GetDrives()` | `/proc/self/mountinfo` (not `QStorageInfo`: Qt's version deduplicates and hides the optional fields and the mount root this layer needs for identity). |
| `DriveCatalog.LoadAsync`: `IsReady` false ⇒ skip, *unless* `IsUnauthorizedDrive` (BitLocker) | A mount entry exists only while mounted, so a locked LUKS volume simply has no line. A volume that is mounted but whose capacity cannot be read is **kept** (`hideUnreadableCapacity` is opt-in), mirroring "unauthorized but still navigable". |
| Volume label from Win32 `GetVolumeInformation` | The `/dev/disk/by-label/<label>` source string when the mountinfo source is in that udev directory; otherwise the mount point's basename (`displayName()`). The device is never opened: a spun-down disk or a stale `by-label` symlink cannot block or fail discovery. This is the **weakest mapping in the slice** and is listed in §7. |
| `DriveItem.MaxSpace`/`FreeSpace`/`SpaceUsed`/`PercentageUsed`, `ShowDriveDetails = MaxSpace > 0` | `MountCapacity` (`totalBytes`, `freeBytes`, `availableBytes`, `blockSize`, inode counts, `readOnly`/`noSuid`/`noExec`/`noDev`) and `usedBytes()`/`usedFraction()`/`hasCapacity()`. `freeBytes` (includes root-reserved blocks) and `availableBytes` (what this user may write) are both exposed because the reference's `FreeSpace` is `GetDiskFreeSpaceEx`'s *available* value — the presentation slice must pick deliberately. |
| `DrivesViewModel.UpdateDrivesAsync`: merge by id, insert sorted, update in place, remove missing | `MountInfo::volumeId()` is the merge key: `majorMinor|root` for block mounts, `type|source|root` for network mounts. Two views of the same bytes collapse to one id, so the merge is stable across scans. |
| `WindowsDriveManager` hotplug (`SHCNE_DRIVEADD` …) via shell notifications | **Not in this slice.** `discoverMounts()` is a re-enumeration call. `/proc/self/mountinfo` cannot be watched meaningfully with inotify (it is a virtual file that always reports "modified"), and udisks2 is Module 6. The reference's `ServerDriveWatcher` is also just a "re-enumerate" wrapper, so the missing piece is only the trigger. |

---

## 3. Decisions recorded

- **D-3 — `start()` is idempotent, `stop()` is final, and a stopped watcher
  keeps its watch list.** `stop()` closes the inotify descriptor (releasing
  every kernel watch), drops any pending batch, and terminates the socket
  notifier and timer. It does **not** forget which paths were watched: a later
  `start()` re-applies them under the same watch ids, which is what a
  navigation or a suspend/resume needs, and it makes `stop()`/`start()` a safe
  pair around any operation that must not see its own writes. No signal is
  emitted after `stop()` returns.
- **D-4 — Cookie-paired renames, with a bounded wait.** A `IN_MOVED_FROM` is
  held until the coalescing window closes. A `IN_MOVED_TO` with the same
  cookie in the same watch becomes one `Renamed` carrying both names; a
  `IN_MOVED_TO` in a *different* watch becomes `MovedOut` + `MovedIn`; a held
  `IN_MOVED_FROM` with no partner becomes `MovedOut`. The window is the *only*
  bound: `IN_MOVE_SELF`/`IN_UNMOUNT`/`IN_IGNORED` and `stop()` also release
  held cookies, so nothing stays pinned past the watcher's life.
- **D-5 — Coalescing is a net effect, not a rank.** See the header comment:
  `Deleted` subsumes everything for the path, `Renamed` subsumes `Created`,
  `Created` subsumes `MovedIn`, `MovedOut` subsumes `Modified`, and the rest
  accumulate. This is the corrected form of the first draft, which used a
  single rank and therefore lost `Created` when a `Modified` followed inside
  the same window (a monitor that trusts deltas would then never insert the
  row). Verified by `testCreateModifyDelete` and the injected
  `create-then-delete` case.
- **D-6 — Overflow and invalidation are explicit, never inferred.**
  `IN_Q_OVERFLOW` produces exactly one `QueueOverflow` event per batch and
  `rescanRequired = true`; a vanished watched directory produces one
  `WatchInvalidated` event carrying the old path and `rescanRequired = true`,
  and the watch is removed from the writer's bookkeeping *and* the kernel's.
  `rescanRequired` is per-batch, not sticky: the next batch is clean, because
  the caller has already been told to re-enumerate. Neither flag is ever set
  for a partial-loss case that is still complete (a cap on the *batch* size
  defers events to the next flush instead, and never sets the flag).
- **D-7 — Watch ids are allocated by this layer, never by the kernel.** After
  `IN_IGNORED` Linux may reuse a descriptor number for an unrelated object, so
  handing `wd` to a caller would let it "remove" the wrong watch. `addWatch()`
  returns a monotonic id that is stable across `stop()`/`start()`; the kernel
  descriptor is exposed only through `kernelWatchDescriptor()` for the raw-event
  test hook.
- **D-8 — One watch per directory, idempotent.** `addWatch()` on an already
  watched path (including with a trailing slash, which normalizes) returns the
  existing id. The reference's `DirectoryChangeMonitor` likewise reconfigures
  rather than stacking.
- **D-9 — `mountinfo` is parsed with a field table, not a regex, and the
  separator is the first literal `-` field.** The optional-fields section is
  zero or more `tag[:value]` fields and its length varies with propagation
  flags, so the parser scans for the separator and validates the super-block
  section has a type and a source. A line that fails validation is counted in
  `malformedLineCount` and skipped — a damaged line never discards the rest of
  the table (the reference's `TryParse`-style tolerance extended to the whole
  document).
- **D-10 — Filtering is a positive table plus a path table, and the two are
  separate questions.** `isPseudoFilesystemType()` names pseudo/system
  filesystems; `isPseudoMountPoint()` names paths that are never drives
  (`/proc`, `/sys`, `/dev`, `/run`, container plumbing, snap loops,
  `/boot/efi`, the file bind mounts under `/etc`). A real filesystem mounted
  under a system path (a bind of ext4 into `/etc/ssl`) is classified `Virtual`
  and hidden, because it is plumbing — the opposite decision from listing it
  as a drive, which would put `/etc/ssl` in the sidebar. The full tables are in
  the implementation and every row is exercised in `testPseudoTablesAreExplicit`.
- **D-11 — Volume identity is `major:minor` + the mount's root inside the
  filesystem.** Duplicate bind mounts (same device, same root) collapse to one
  row; btrfs subvolumes and subtree binds (same device, different root) stay
  separate rows. This matches the reference, where one physical disk with two
  mounted volumes appears twice, and it makes `DrivesViewModel`-style merges
  stable. `deduplicateBindMounts = false` exposes the raw table for a
  properties dialog or a debug view.
- **D-12 — `/mnt` is not a removable-media location.** Arch and Omarchy mount
  internal extra disks under `/mnt` manually; udisks2 automounts removable
  media under `/run/media/<user>/<label>`. Treating `/mnt` as removable would
  offer an "eject" affordance for a fixed disk. `/media` and `/run/mount` are
  kept because other distributions (and systemd's own removable mounts) use
  them.
- **D-13 — Only `/dev/shm` is a user-facing ramdisk.** `/run` and its children
  are system plumbing even though they are `tmpfs`; `/dev/shm` is POSIX shared
  memory that a file manager can legitimately open. `includeRamDisks` controls
  it, `includePseudoFilesystems` overrides it.
- **D-14 — Capacity is queried per mount and never aborts the scan.** A
  failing `statvfs` becomes `MountCapacity::ErrorKind` (`NotFound`,
  `PermissionDenied`, `Stale`, `Io`, `OverUnavailable`) with the raw errno; the
  mount stays in the listing unless `hideUnreadableCapacity` is set. When
  `queryCapacity` is false the error is `NotQueried`, so a zero total is never
  presented as a measured empty volume.

---

## 4. API surface

Added to `files-fs-foundation` (`linux/src/fs/`):

**`directory_watcher.h`**

- `WatchErrorKind` (`None`, `NotFound`, `PermissionDenied`, `NotADirectory`,
  `WatchLimit`, `DescriptorLimit`, `OutOfMemory`, `InvalidHandle`, `Io`),
  `WatchError` (`kind`, `errnoValue`, `message`, `path`).
- `WatchEventKind` (`Created`, `Modified`, `AttributesChanged`, `Deleted`,
  `Renamed`, `MovedIn`, `MovedOut`, `WatchInvalidated`, `QueueOverflow`).
- `WatchEvent` (`kind`, `path`, `oldPath`, `name`, `oldName`, `isDirectory`,
  `fromWatchedDirectory`, `watchId`), `WatchBatch` (`events`,
  `rescanRequired`, `errors`).
- `DirectoryWatcher` (`QObject`): `Options` (`coalesceWindowMs`,
  `maxEventsPerBatch`, `reportCloseWrite`, `doNotFollowWatchTarget`,
  `excludeUnlinked`), `setOptions`, `options`, `start`, `stop`, `isRunning`,
  `addWatch`, `removeWatch` (id and path), `watchCount`, `watchedPaths`,
  `lastError`, `flush`, signal `batchReady`, plus the test hooks
  `injectRawEvent`, `injectOverflow`, `hasInotifyDescriptor`,
  `kernelWatchDescriptor`.
- `watchErrorKindFromEntryError(EntryError::Kind)`.

**`mount_discovery.h`**

- `DriveKind`, `MountCategory`, `MountCapacity`
  (+`MountCapacity::ErrorKind`, `usedBytes()`, `usedFraction()`,
  `hasCapacity()`), `MountError`, `MountInfo` (`mountId`, `parentId`,
  `majorMinor`, `root`, `mountPoint`, `mountOptions`, `optionalFields`,
  `filesystemType`, `mountSource`, `superOptions`, `driveKind`, `category`,
  `readOnly`, `isBindMount`, `isSubvolume`, `volumeLabel`, `deviceIdentity`,
  `capacity`, `lineNumber`, `volumeId()`, `displayName()`,
  `isRemovable()`/`isNetwork()`/`isRamDisk()`/`isVirtual()`), `MountListing`
  (`mounts`, `cause`, `parsedLineCount`, `malformedLineCount`),
  `MountDiscoveryOptions` (`includePseudoFilesystems`, `includeRamDisks`,
  `includeNetwork`, `queryCapacity`, `hideUnreadableCapacity`,
  `deduplicateBindMounts`).
- `parseMountInfoLine`, `parseMountInfo`, `classifyMount`, `filterMounts`,
  `discoverMounts`, `discoverMountsFromDocument`, `queryMountCapacity`,
  `isPseudoFilesystemType`, `isPseudoMountPoint`, `unescapeMountInfoField`.

---

## 5. Verification

### 5.1 Build

```bash
export PATH=/tmp/toolsvenv/bin:$PATH
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
```

Exit 0, **0 warnings** across `files-name-sort-core`, `files-fs-foundation`
(now six translation units), the prototype executable, and all **nine** test
executables under `-Wall -Wextra -Wpedantic`. The `files-fs-foundation` library
stays Qt Core–only: `directory_watcher.cpp` adds `<sys/inotify.h>`,
`QSocketNotifier`, and `QTimer`; `mount_discovery.cpp` adds
`<sys/statvfs.h>`, `<fcntl.h>`, and `unistd.h`. No new third-party dependency,
license, or build step; the static Qt recipe is unchanged.

### 5.2 Tests (CTest, headless static `-no-icu` Qt 6.5.3)

| Test | Result | Notes |
|---|---|---|---|
| `deterministic-order` | pass | unchanged |
| `fs-foundation` | pass | unchanged (1 documented `chown` skip) |
| `fs-operations` | pass | unchanged |
| **`fs-watcher`** | **pass** (2.2 s) | new; 16 test functions, 124 `check`/`checkEqual` assertions |
| **`fs-mounts`** | **pass** | new; 15 test functions, 172 `check`/`checkEqual` assertions |
| `name-comparison` | abort | documented `-no-icu` POSIX collation limitation, unchanged test |
| `name-order-proxy` | pass | unchanged |
| `sort-parity` | pass | unchanged |
| `sort-parity-view` | pass | unchanged (`QT_QPA_PLATFORM=offscreen`) |

`ctest`: **8/9 pass, 89%**, the single failure the documented `-no-icu`
`name-comparison` abort. `fs-watcher` reports `burst: 800 coalesced events for
400 files` (2 per file — `Created` + `Modified` — instead of one per `write(2)`).
`fs-foundation` keeps its one `chown` skip; `fs-mounts` reports no skips in this
sandbox (the chmod-based cases run because the process is non-root, UID 1001).

### 5.3 ICU-enabled Qt 6.5.3 re-check (`linux/tools/icu-recheck.py`)

`linux/tools/icu-recheck.py` discovered both new test targets from
`linux/CMakeLists.txt` with no script change:

| Binary | Result | Note |
|---|---|---|
| `deterministic-order-test` | exit 0 | |
| `fs-foundation-test` | exit 0 | 1 documented `chown` skip |
| `fs-operations-test` | exit 0 | |
| **`fs-watcher-test`** | **exit 0** | `PASS: directory watching (inotify, coalescing, recovery, teardown)` |
| **`fs-mounts-test`** | **exit 0** | `PASS: mount discovery (mountinfo parsing, classification, filter, statvfs)` |
| `name-comparison-test` | exit 0 | |
| `name-order-proxy-test` | exit 0 | |
| `sort-parity-test` | exit 0 | |
| `sort-parity-view-test` | exit 0 | |

Result: **9/9 green**.

### 5.4 AddressSanitizer + UndefinedBehaviorSanitizer check

Compiled `path_semantics.cpp`, `entry_metadata.cpp`, `directory_enumeration.cpp`,
`directory_watcher.cpp`, `mount_discovery.cpp`, `fs_watcher_test.cpp`,
`fs_mounts_test.cpp`, and the `moc` output with
`-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1 -Wall -Wextra
-Wpedantic` against Qt 6.5.3 Core and ran both suites with
`ASAN_OPTIONS=detect_leaks=1` → **both exit 0, 0 warnings, 0 ASan/UBSan/leak
reports**.

A separate descriptor-leak stress harness (not committed; it lives in `/tmp`)
ran 40 rounds of *start → 20 × `addWatch` → flush → 10 × `removeWatch` → stop →
start → stop → destroy* and asserted `/proc/self/fd` counts:
`fds before=10 after=10 delta=0` under ASan, i.e. no inotify descriptor, socket
notifier, or timer leaks across the full lifecycle (D-3).

---

## 6. Acceptance checklist results

- [x] **B1 — create / content-modify / delete / attrib / rename / move-in /
      move-out detected on `QTemporaryDir` fixtures.**
      - `testCreateModifyDelete`: file create, append (`Modified`), directory
        create (`isDirectory`), symlink create (the *link*, not its target),
        file delete, directory delete. The absolute event path is asserted, not
        just the name.
      - `testAttributesChanged`: `chmod` → `AttributesChanged`, and asserted
        **not** to also arrive as a content `Modified`.
      - `testRenameWithinDirectory`: one paired `Renamed` with both names and
        both absolute paths, and asserted **not** to also emit `Created` or
        `Deleted`; the same for a renamed directory.
      - `testMoveInAndOut`: `rename(2)` from an unwatched directory → `MovedIn`;
        to an unwatched directory → `MovedOut` after the window, and asserted
        not to be misreported as a same-directory rename.
      - `testMoveBetweenTwoWatchedDirectories`: `MovedOut` on the source watch
        **and** `MovedIn` on the destination watch for one cross-watch move.
- [x] **B2 — bursts, watched-directory deletion/move, missing/unreadable
      targets, overflow → `rescanRequired`, and clean teardown.**
      - `testBurstCoalescing`: 400 files created and then appended →
        **800 coalesced events** (`Created` + `Modified` per file, i.e. the net
        effect, not one per `write(2)`), no duplicate `(path, kind)` pair inside
        one batch, every file named, and a second watcher with
        `maxEventsPerBatch = 5` proves a burst splits into multiple batches that
        each obey the cap.
      - `testWatchedDirectoryDeleted`: deleting the watched directory →
        `WatchInvalidated` + `rescanRequired`, the watch removed from the
        watcher, and no double removal.
      - `testWatchedDirectoryMoved`: moving the watched directory →
        `WatchInvalidated` + `rescanRequired`, watch dropped, and **no events
        for the directory afterwards** (stale kernel records for a removed
        descriptor are dropped).
      - `testWatchAddErrors`: missing path → `NotFound`; regular file →
        `NotADirectory` (enforced by `IN_ONLYDIR`); empty path → `NotFound`
        (**not** the cwd, which `QFileInfo("")` would silently watch);
        `chmod 0000` parent → `PermissionDenied`; the
        `watchErrorKindFromEntryError()` bridge is total.
      - `testOverflowRescanRequired`: two injected `IN_Q_OVERFLOW`s inside one
        window → one `QueueOverflow` event, `rescanRequired` true, watching
        continues afterwards, and the flag is **not sticky**.
      - `testInjectedRawEventsDeterministic`: injected FROM+TO pair → one
        `Renamed` with both names; lone FROM → `MovedOut`; create-then-delete →
        one `Deleted` and no `Created`; an event for an unknown descriptor is
        dropped.
      - `testDrainErrorIsStructured`: a one-shot injected `read(2)` failure
        (`ENOMEM`) → structured `WatchError` (`OutOfMemory`, raw errno) on the
        batch + `rescanRequired`, then a healthy flush.
      - `testStopAndRestartLifecycle`: a watch recorded before `start()` is
        applied at start; no descriptor exists while stopped; **no events after
        `stop()`**; the watch list survives `stop()` and a restart re-applies it
        under the same id; `removeWatch` by path and by id; no events after
        removal.
      - `testDuplicateWatchIsIdempotent`, `testManyWatches` (16 watches, the
        right one fires, removed ones are silent), and
        `testDestructionWithoutStopIsSafe` (destructor without `stop()`).
      - Descriptor-leak stress (§5.4): `fds before=10 after=10 delta=0`.
- [x] **B3 — mountinfo parser + classifier + `statvfs` tested against synthetic
      fixtures.** `fs-mounts`, 15 test functions:
      - `testUnescapeMountInfoField`: `\040` space, `\011` tab, `\012`
        newline, `\134` backslash, generic octal (`\041` → `!`), a trailing
        lone backslash kept, a non-octal escape kept, an out-of-range octal
        digit kept.
      - `testParseOneLineAndOptionalFields`: three optional fields
        (`shared:3 master:2 propagate_from:1`) before `" - "`, an escaped space
        in both the mount point and the source, a non-`/` root, `rw` vs
        `errors=remount-ro` split into `mountOptions` / `superOptions`.
      - `testParseNoOptionalFields`: a line with zero optional fields.
      - `testMalformedLines`: empty, single word, no `" - "`, non-numeric ids,
        truncated super-block, relative mount point, empty filesystem type — all
        rejected, and a whole-document parse proves **one broken line does not
        abort the rest**.
      - `testClassification`: `ext4 /` → `Fixed`; `vfat` under
        `/run/media/<user>/USB Disk` → `Removable`; `exfat` with a `\134`
        escape → `Removable`; `btrfs subvol=/@home` → `isSubvolume`,
        **not** `isBindMount`; a `/mnt` disk → `Fixed` (D-12); `nfs4`/`cifs`/
        `fuse.sshfs` → `Network`; `/proc`, `/sys`, `/dev`, `/sys/fs/cgroup`,
        `/run`, a snap `squashfs` loop, container `overlay` plumbing, and
        `/boot/efi` all filtered; `/dev/shm` kept as `RamDisk`; a duplicate bind
        mount (same device **and** root) collapsed while a **subtree** bind
        (same device, different root) stays; a second view of `/dev/sdd1` at
        root `/` collapsed.
      - `testPseudoTablesAreExplicit`: 18 named pseudo filesystem types are
        pseudo and 13 real ones (incl. `nfs4`, `cifs`, `tmpfs`, `fuse.sshfs`)
        are not; `/proc/sys`, `/sys/kernel`, `/run/lock`, `/etc/hosts` are
        pseudo mount points; `/run/media/...`, `/home/...`, `/mnt/...`, `/` are
        not; the `/etc/hosts` rule is component-boundary exact
        (`/etc/hosts-backup` is not pseudo).
      - `testVolumeIdentityStable`: bind views share a `volumeId()`; a btrfs
        subvolume does not; the dedupe pass collapses only the bind view.
      - `testStatvfsOnTemporaryDirectory`: real `statvfs` values cross-checked
        against the raw call (total, available, read-only flag), fraction in
        `[0, 1]`.
      - `testStatvfsErrors`: missing path → `NotFound`; empty path →
        `NotFound`; a mount point under a `chmod 0000` **ancestor** →
        `PermissionDenied` with `EACCES` (a `0000` final component still answers,
        which is why the lock is on the parent).
      - `testPerMountErrorResilience`: a document mixing a real mount point with
        two nonexistent ones keeps all three mounts, reports `NotFound` on each
        failure, and `hideUnreadableCapacity` removes exactly the unreadable
        ones — one failed `statvfs` never aborts the scan.
      - `testOverlayAndUnknownFilesystems`: `overlay` on `/` → `Fixed`,
        `overlay` elsewhere → filtered; an unknown `fuse.*` under `/run`
        filtered; `/media` and `/run/media` → `Removable`; `fuseblk` (NTFS-3G)
        → `Removable` and **never hidden**.
      - `testAccessorsAndHelpers`: `displayName()` fallbacks (label → basename
        → `/`), `usedBytes()`, `usedFraction()`, and `hasCapacity()` refusing to
        claim capacity for an errored query.
      - `testLiveMountInfoSmoke`: **read-only** — live
        `/proc/self/mountinfo` parses with **0 malformed lines**, the root mount
        is present, every mount point is absolute and every entry has a
        filesystem type and `major:minor`, and including pseudo filesystems
        never returns fewer mounts.
- [x] **B4 — CTest-registered, headless, fixture-only, zero warnings, ICU
      re-check green.** §5.1–§5.4: 0 warnings, CTest 8/9 (only the documented
      `-no-icu` abort), `icu-recheck.py` 9/9, ASan/UBSan/leak-clean.
- [x] **B5 — Prototype builds and existing tests pass unchanged; reference
      behavior mapped with differences and unverified items stated.**
      `linux/src/main.cpp` and `src/` are byte-for-byte untouched
      (`git diff c36be04 -- src/ linux/src/main.cpp` empty);
      `files-linux-prototype` builds and links; all seven pre-existing test
      targets pass unchanged. The reference mapping is §2 and every difference
      and unverified item is §3 and §7.

---

## 7. Not verified (stated, not claimed)

- **No desktop, Hyprland, Wayland, or Omarchy execution** — deferred by user
  instruction until after the full migration.
- **Not wired into `linux/src/main.cpp`**, so no UI, sidebar `Drives` widget,
  live view refresh, or interactive workflow is claimed.
- **No real removable hardware, real LUKS/btrfs volume, or real network mount
  was tested.** Every mount fixture was a synthetic `mountinfo` string; the
  only live system access is a read-only `/proc/self/mountinfo` read and
  `statvfs` on disposable `QTemporaryDir` paths plus the sandbox root.
  Specifically unverified:
  - **`DriveType.Removable` is a heuristic, not a udev/udisks2 probe.** A USB
    stick mounted manually under `/mnt` will classify `Fixed`; a fixed disk
    automounted under `/run/media` will classify `Removable`. Only Module 6
    (udisks2 `IdType`/`Driver`/`Removable`) can fix that, and this slice
    deliberately adds no D-Bus dependency.
  - **Volume labels** are read only from a `/dev/disk/by-label/*` mountinfo
    source; a volume with a label but no such symlink (or a stale symlink)
    falls back to the mount point's basename. The reference reads the real Win32
    label. Reading a Linux label authoritatively needs the superblock or udev
    (`ID_FS_LABEL`), i.e. Module 6.
  - **FUSE / GVfs / portal mounts.** Unknown `fuse.*` types are kept and
    classified `Removable`; whether GVfs' `fuse.gvfsd-fuse` mount should be
    shown (and where its `cloud` drive type should come from) is a Module 6
    decision.
  - **Hotplug.** There is no drive-added/drive-removed signal in this slice.
    `discoverMounts()` must be called again by whatever owns the sidebar;
    udisks2/GIO events are Module 6.
  - **`/proc/self/mountinfo` inside a container** (this sandbox) exposes the
    container's mounts, not a desktop's; the parser is the same but the
    classification was never exercised against a real desktop's table.
  - **`statvfs` on a stale NFS handle (`ESTALE`) and on an unreadable mount
    point** were implemented and their errno mapping is unit-tested for the
    reachable cases, but no live NFS mount was available to produce a real
    `ESTALE`.
- **Watcher coverage gaps on real hardware:**
  - **A real kernel `IN_Q_OVERFLOW`** was not provoked (it needs > 16,384
    queued events); the handler was exercised with the kernel's own overflow
    record injected through `injectOverflow()`, which walks the identical code
    path. The reading-overflow semantics of `read(2)` (a short buffer that
    could split an event) are avoided by the 64 KiB buffer, not tested against
    a hostile kernel.
  - **`fs.inotify.max_user_watches` exhaustion (`ENOSPC`)** was not produced
    (it would need 65,536 watches in this sandbox); the `ENOSPC →
    WatchLimit` mapping is a table lookup and is unit-covered only through the
    classification function, not a live kernel refusal.
  - **Fanotify, inotify on NFS/SMB/FUSE** (where events can be missing
    entirely), and **network filesystem renames** are unverified. The layer's
    contract (`rescanRequired` on overflow) covers loss it *learns about*; a
    remote filesystem that silently drops events without an overflow cannot be
    detected here, which is one reason Module 6 needs a periodic-rescan policy.
  - **Watching a symlinked directory** (`doNotFollowWatchTarget`) was not
    exercised with a real symlinked watch target.
  - **Wayland/Hyprland idle/`SIGSTOP` behaviour** — a process that is stopped
    long enough can lose events even with a healthy descriptor; no test covers
    it.
- **`IN_CLOSE_WRITE` (`reportCloseWrite`) is off by default and not tested
  beyond the mask being requested.**
- **No locale/permission environment variation:** the sandbox runs as a single
  non-root user (UID 1001) with a `C.UTF-8` locale; permission-denied cases
  that need a *foreign* owner are skipped (the existing `chown` skip).

---

## 8. Files

- Added: `linux/src/fs/directory_watcher.{h,cpp}`,
  `linux/src/fs/mount_discovery.{h,cpp}`, `linux/tests/fs_watcher_test.cpp`,
  `linux/tests/fs_mounts_test.cpp`, `docs/OMARCHY-FS-WATCH-MOUNTS-SLICE.md`.
- Updated: `linux/CMakeLists.txt` (two new sources in `files-fs-foundation`;
  `fs-watcher` and `fs-mounts` CTest targets), `docs/OMARCHY-MIGRATION.md`,
  `linux/README.md`, `AGENTS.md` (watching/mounts invariants + 8/9 & 9/9
  baselines), `docs/OMARCHY-NEXT-AGENT-PROMPT.md`.
- Untouched: `src/`, `linux/src/main.cpp`, and every slice 1–2 source file
  (verified by `git diff c36be04`).

---

## 9. Next task

**Module 4, slice 4 — wiring `files-fs-foundation` into the prototype shell**
(`linux/src/main.cpp`): replace `QFileSystemModel` with a source model fed by
`listDirectory()` and point the **existing, already provider-based**
`NameOrderProxyModel` at it (no ordering rewrite); drive the Details view's live
updates from `DirectoryWatcher` batches (`rescanRequired` → re-enumerate); and
populate a sidebar `Drives` section from `discoverMounts()`. Still
fixture-sandboxed, still no Omarchy execution, and the existing parity gate
notes stay open. Full specification: `docs/OMARCHY-NEXT-AGENT-PROMPT.md`.
