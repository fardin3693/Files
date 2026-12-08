# Module 3 (continued) — Sort parity for non-name columns and item classification

Status: **defined, not started.** This document is the brief for the next agent. It
records what the Windows reference actually does, what the prototype currently does,
and the decisions that must be made before code is written.

Prerequisite reading: `AGENTS.md`, `docs/OMARCHY-MIGRATION.md`,
`docs/OMARCHY-NAME-SORT-SLICE.md`, `linux/README.md`.

---

## 1. Why this slice exists

The name-sort slice deliberately migrated **only** the Name column, and left every
other column on Qt's built-in `QFileSystemModel::sort()`. That was the right call for
a bounded slice, but it leaves a documented parity gap, and the gap is larger than it
first appears.

The reference does not sort each column independently with a bare value comparison.
`src/Files.App/Utils/Storage/Collection/SortingHelper.cs`
(`OrderFileList`) applies, for **every** sort option:

1. a **directory-grouping key** first
   (`PrioritizeFilesOrFolders`), when directories are not sorted alongside files;
2. the **column value** second;
3. and, for *every column other than Name*, a **natural name tie-break** third
   (`ThenBy(OrderByNameFunc, naturalStringComparer)`).

Two consequences follow that the prototype does not reproduce:

- **Ties are ordered by name in the reference**, using the same
  `NaturalStringComparer` that Module 3 already ported. Qt has no such tie-break for
  Size, Type, or Date modified; equal values stay in source order.
- **The directory grouping key is not "is a directory".** It is
  `(PrimaryItemAttribute == File || IsShortcut || IsArchive) ^ sortFilesFirst`
  (`src/Files.App/Data/Items/ListedItem.cs`: `IsShortcut => this is IShortcutItem`,
  `IsArchive => this is ZipItem`). The nuance matters: a `.lnk`/`.url` shortcut and a
  `.zip` opened through the zip backend both group **with files**, even though the zip's
  `PrimaryItemAttribute` is `Folder`
  (`Win32StorageEnumerator.cs`: `PrimaryItemAttribute = StorageItemTypes.Folder, // Treat
  zip files as folders`). So "is a folder" and "groups with folders" are different
  questions in the reference.

The prototype's grouping predicate is currently `QFileSystemModel::isDir()`, which on
Linux reports a symlink-to-directory as a directory. **This is a real behavioral
difference, not a cosmetic one**, and it affects the Name column too, which is why this
slice covers classification as well as the remaining columns.

## 2. What the reference does, precisely

From `SortingHelper.cs` and `ListedItem.cs`:

- `SortOption` values: Name, DateModified, DateCreated, FileType, Size, SyncStatus,
  FileTag, Path, OriginalFolder, DateDeleted, Property.
- Prototype-relevant subset: **Name, Size, FileType, DateModified**. The other options
  belong to Recycle Bin, sync, tags, and git features that are out of prototype scope.
- Direction: `SortDirection.Ascending` / `Descending`. For non-name columns the
  descending form reverses the column value **and** the name tie-break; the directory
  grouping key is **not** reversed (it is `OrderBy`, never `OrderByDescending`).
- `sortDirectoriesAlongsideFiles` (default **false**) and `sortFilesFirst`
  (default **false**, i.e. directories first). Verified defaults in
  `src/Files.App/Services/Settings/LayoutSettingsService.cs`:
  `DefaultSortDirectoriesAlongsideFiles => Get(false)`,
  `DefaultSortFilesFirst => Get(false)`,
  `DefaultDirectorySortDirection => SortDirection.Ascending`. Both grouping options are
  user settings exposed through actions (`SortFilesAndFoldersTogetherAction`,
  `SortFilesFirstAction`); the prototype exposes neither, and this slice must not add
  settings UI. Hard-code the defaults behind one named constant that a later settings
  module can replace.
- Empty values are not specially ordered for these four columns. (`FileTag` and
  `Property` do order empties last; out of scope here.)
- The sort is LINQ `OrderBy`, which is **stable**. Equal records with equal names
  therefore keep input order; there is no further tie-break. Linux can have two
  distinct entries whose `Name` collates equal (case difference), so the same
  determinism argument that drove the name slice applies here.

## 3. What the prototype does now

- `linux/src/core/name_order_proxy_model.{h,cpp}` ranks **only** the name column, in
  batches, via `deterministicNameOrder`. Descending is encoded in the ranks because Qt
  always calls `lessThan` as an ascending comparison.
- For any other column, `NameOrderProxyModel::sort()` forwards to
  `QFileSystemModel::sort(column, order)` and mirrors source order
  (`QSortFilterProxyModel::sort(-1, ...)`).
- `QFileSystemModel`'s own sort has **no** name tie-break, and its directory grouping
  is `#ifndef Q_OS_MAC ... place directories before files` applied to both directions.
- Columns 0..3 are Name, Size, Type, Date modified. Sort values must come from
  `QFileSystemModel::fileInfo()` / `lastModified()`, **not** from `data()`, whose Size
  and Date cells are localized display strings. The reference likewise sorts by raw
  properties (`FileSizeBytes`, `ItemDateModifiedReal`) rather than display labels.

## 4. Decisions to make (recommended defaults)

State these explicitly in the new code and in this document's "Decisions recorded"
section once chosen. Recommendations, in the project's conservative spirit:

- **D1 — Scope:** migrate Size and Date modified (byte and timestamp sort keys).
  Treat Type as out of scope *unless* it can be done without introducing a new
  classification subsystem, because `ItemType` in the reference is a localized,
  extension-derived string ("PNG image"), not a mime type.
- **D2 — Grouping predicate:** keep directories first using a predicate named for the
  reference concept, not for Qt's. On Linux a symlink is classified by what the
  reference would show: symlinks to directories are ordinary directory entries, since
  the reference's shortcut concept covers `.lnk`/`.url` files, not POSIX symlinks.
  **Do not** silently map POSIX symlinks onto `IsShortcut`. Document the mapping and
  its limits; `.lnk`/`.url`-equivalent and archive-container entries are deferred to
  the archives/integrations module.
- **D3 — Tie-break:** apply the existing batch name ordering as the tie-break for the
  migrated columns, reusing `deterministicNameOrder` rather than inventing a second
  comparator. This keeps one ordering implementation and one set of documented
  semantics.
- **D4 — Reactivity:** extend the existing invalidation path. Non-name columns must
  re-rank when size or timestamp data changes, so `dataChanged` handling can no longer
  ignore non-name columns for the migrated ones.
- **D5 — Determinism:** between entries with equal column value *and* equal collating
  name, order by exact case-sensitive name, consistent with the name slice's decision
  rather than relying on filesystem enumeration order.

## 5. Acceptance checklist (write results into this file when done)

- [ ] B1. Size ascending and descending match the reference's byte-based ordering,
      with directories first in both directions.
- [ ] B2. Date modified ascending and descending match the reference's timestamp
      ordering, with directories first in both directions.
- [ ] B3. Ties on a migrated column are ordered by the ported natural name comparison,
      not by enumeration order, and are deterministic across permutations.
- [ ] B4. Descending reverses the column value and the name tie-break but **not** the
      directory grouping.
- [ ] B5. The classification predicate is documented, named for the reference concept,
      and its symlink behavior is tested and stated as a Linux difference where it
      differs from Windows.
- [ ] B6. The Name column's existing behavior and tests are unchanged; the migrated
      columns and Name share one ordering core.
- [ ] B7. Type column and unimplemented `SortOption`s keep their current behavior and
      are listed as remaining gaps.
- [ ] B8. Index mapping, selection, rename, and trash stay correct after each column
      sort, including when the sorted column has duplicate values.
- [ ] B9. Asynchronous updates (size/timestamp population after enumeration, external
      changes) re-rank the migrated columns without stale values being displayed in the
      wrong order.
- [ ] B10. Tests use in-memory models and disposable fixtures only; anything that
      cannot be verified is reported, not claimed.

## 6. Constraints and hazards

- **Do not** add settings UI, new columns, or new sort options. The slice covers
  behavior of the four existing columns only.
- **Do not** introduce a strict-weak-ordering violation. The name comparison is still
  cyclic; it may only be used inside the batch core.
- **Size keys differ.** The reference sorts Size by `FileSizeBytes`, which is a `long`
  (`ListedItem.cs`). Directories are **`FileSizeBytes = 0`**, not "unknown"
  (`Win32StorageEnumerator.cs` folder branch), and a folder's real size is filled in
  later only when the user asks for it, updating `FileSize`/`FileSizeBytes`. Qt instead
  returns an **empty string** for a directory's Size cell and a localized, unit-rounded
  string such as `4 KB` for files, so neither `data()` text nor `""` is a safe sort key.
  Take sizes from `QFileSystemModel::fileInfo(index).size()` (raw bytes) and decide
  explicitly whether directories sort as `0` like the reference. Do not let an empty
  display string silently become `0` by accident, and note in the code which choice was
  made.
- **Date keys differ.** The reference sorts by `ItemDateModifiedReal`, a
  `DateTimeOffset` (`ListedItem.cs`), not by the localized `ItemDateModified` label
  that is displayed. Qt's Date modified column returns a formatted string; sort from
  `QFileSystemModel::lastModified(index)` instead of the display text.
- **Type keys differ.** `ItemType` is a localized, extension-derived label ("PNG
  image", or `folderTypeTextLocalized` for folders). It is not a mime type and it
  changes with the UI language. Qt's Type column is likewise a display string. Sorting
  either of them is language-dependent, which is precisely why D1 recommends leaving
  Type alone in this slice.
- `QFileSystemModel` populates size and timestamps asynchronously. A sort performed
  before population must not leave a permanently wrong order.
- The existing proxy always asks Qt for an ascending comparison and encodes direction
  in ranks. Keep that invariant; do not "fix" it by passing `DescendingOrder` down.
- Any performance measurement in the sandbox is a smoke number on a locally built
  static Qt, not an Omarchy measurement. Label it as such.

## 7. Verification expectations

Follow the recipe in `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification
environment". Note that `/tmp` does not persist between sessions, so the Qt build and
test binaries must be recreated and the checks re-run; do not cite the earlier numbers
as if they covered new code.

Minimum bar before reporting completion:

- project configures and builds with `-Wall -Wextra -Wpedantic` and no warnings;
- `ctest` passes, with any collation-dependent failure attributed correctly
  (`-no-icu` Qt is an environment limitation) and re-checked against ICU-enabled Qt;
- the new ordering is exercised through a real `QFileSystemModel` under
  `QT_QPA_PLATFORM=offscreen` with a disposable temporary tree;
- honest statement of what remains unverified: desktop UI, Wayland, Omarchy packaging,
  locale collation, and real-filesystem behavior.
