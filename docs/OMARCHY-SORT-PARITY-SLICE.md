# Module 3 (continued) — Sort parity for non-name columns and item classification

Status: **complete** (commit `fa74f1f`), reviewed and accepted in the step-0 gate
recorded in `docs/OMARCHY-FS-FOUNDATION-SLICE.md` §0. Sections 1–4 are the brief as
written before implementation; §4's "Decisions recorded" block and §5–§7 report the
results. Nothing here is still open except the gaps listed in B7.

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

## 3. What the prototype does now (after this slice)

- `linux/src/core/name_order_proxy_model.{h,cpp}` ranks **every implemented column**
  in batches through `deterministicNameOrder` (`linux/src/core/deterministic_order.h`),
  with direction encoded in the ranks because Qt always calls `lessThan` as an
  ascending comparison. Descending for a migrated column reverses the rank keys and
  the name tie-break, never the directory grouping.
- **Name** ranks by `NameComparison` as before. **Size** ranks by
  `QFileSystemModel::fileInfo(index).size()` (raw bytes; directories key as `0`,
  matching the reference's `FileSizeBytes = 0` for folders). **Date modified** ranks
  by `QFileSystemModel::lastModified(index)` timestamps. Column ties fall through to
  the shared natural name ordering, so there is exactly one ordering implementation.
- **Type** (column 2) and any unknown column keep the previous behavior: forward to
  `QFileSystemModel::sort(column, order)` and mirror the source order
  (`sort(-1, ...)`), because the reference's `ItemType` is a localized,
  extension-derived label. These remain listed gaps (B7).
- `dataChanged` re-ranks when it touches column 0 or the active key column;
  `handleNamesChanged()` recomputes ranks after rename. New/removed rows are
  re-derived through `invalidateRowsFilter()` + `ensureKeyRanks()`.
- The grouping predicate lives in `linux/src/core/item_classification.h` as
  `prioritizeFilesOrFolders()` with the two hard-coded defaults
  `kSortDirectoriesAlongsideFiles = false` and `kSortFilesFirst = false`
  (directories first, ascending — see D2 and the decisions record below).
- The prototype wires this into `linux/src/main.cpp` (SafeFileSystemModel →
  NameOrderProxyModel → QTableView), with sort keys registered via
  `setSortKeyProviders`. No settings UI was added.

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

### Decisions recorded

All five recommendations above were adopted as written, with these concrete
specifications now embodied in the code:

- **D1:** Size and Date modified are migrated; Type is not. Gaps are recorded in B7.
- **D2:** the predicate is `prioritizeFilesOrFolders(isDirectoryEntry)` in
  `linux/src/core/item_classification.h`, named for the reference's
  `PrioritizeFilesOrFolders`. Defaults are hard-coded beside it as
  `kSortDirectoriesAlongsideFiles = false` and `kSortFilesFirst = false`, so the
  effective grouping is directories-first in both directions. **Linux mapping:**
  `QFileSystemModel::isDir()` drives the predicate — a symlink to a directory is a
  directory entry, a symlink to a file is a file entry (tested). POSIX symlinks are
  **not** mapped onto `IsShortcut`; the reference's `IsShortcut` is Windows' reparse
  marker (`ShortcutItem : ListedItem, IShortcutItem`) plus `.lnk`/`.url` launcher
  files, and its archives branch reports zip containers as `PrimaryItemAttribute =
  Folder` even though they are files. Those Windows-only classifications stay with
  the archives/integrations module.
- **D3:** the tie-break is the same `deterministicNameOrder` call the Name column
  uses, with `NameComparison` supplied by the proxy's name provider — one ordering
  implementation, one set of semantics (tested: migrated-column ties match the Name
  column's ranking exactly, `testMigratedColumnsShareTheNameOrderingCore`).
- **D4:** `dataChanged` invalidates key ranks when `column == 0` **or**
  `column == activeSortColumn`; renames go through `handleNamesChanged()` (already
  connected to `QFileSystemModel::fileRenamed` in `main.cpp`).
- **D5:** after collating-name equality, ranks fall back to a case-sensitive exact
  name comparison (`m_compareExact`), never to enumeration order.
- **Defaults:** one named location (`item_classification.h`), values
  `false`/`false`/ascending. Descending reverses column value and name tie-break
  only; the grouping predicate is evaluated identically in both directions.

## 5. Acceptance checklist (write results into this file when done)

- [x] B1. Size ascending and descending match the reference's byte-based ordering,
      with directories first in both directions. Evidence: `sort-parity-test`
      (`testSizeAscendingAndDescending`, `testDirectorySizeKeyIsZeroLikeTheReference`,
      and the shared oracle `expectedFixtureOrder` in `linux/tests/sort_fixture.h`,
      which encodes grouping-never-reversed + column-value-reversed + exact-name
      tie-break), plus the live-model e2e (`testFileSystemModelColumnOrderEndToEnd`)
      under `QT_QPA_PLATFORM=offscreen`.
- [x] B2. Date modified ascending and descending match the reference's timestamp
      ordering, with directories first in both directions. Evidence:
      `testDateModifiedAscendingAndDescending` (distinct mtimes set with
      `QFile::setFileTime`, sizes varied independently to prove timestamps drive the
      order) and the e2e date sections.
- [x] B3. Ties on a migrated column are ordered by the ported natural name comparison,
      not by enumeration order, and are deterministic across permutations.
      Evidence: `testColumnTiesUseNaturalNameOrder` (equal sizes, tie order equals the
      Name column's order under ascending **and** descending),
      `testMigratedColumnsShareTheNameOrderingCore` (shuffled insertion order produces
      identical ranking), and the e2e rename case (`big.txt` → `aaa.txt` re-ranks in
      its new Size position).
- [x] B4. Descending reverses the column value and the name tie-break but **not** the
      directory grouping. Evidence: `testGroupingPredicateMatchesTheReferenceConcept`
      asserts the predicate is direction-independent, and the oracle/tests never
      reverse group order; e2e descending sections keep `DirA` before `DirB` while
      reversing file order.
- [x] B5. The classification predicate is documented, named for the reference concept,
      and its symlink behavior is tested and stated as a Linux difference where it
      differs from Windows. Evidence: `item_classification.h` header comment (Windows
      mapping table incl. `IsShortcut`, archives-as-`Folder`), `testFileSystemModel
      ClassifiesEntriesLikeTheDocumentedMapping` (symlink-to-dir groups with
      directories, symlink-to-file and a broken symlink group with files — the broken
      link is absent from `QFileSystemModel`'s listing, itself verified), and the
      decisions record above.
- [x] B6. The Name column's existing behavior and tests are unchanged; the migrated
      columns and Name share one ordering core. Evidence: `name-order-proxy-test` and
      `deterministic-order-test` untouched and green; `testMigratedColumnsShareThe
      NameOrderingCore` proves shared-core equivalence; `name_order_proxy_model.cpp`
      still routes Name through the same `deterministicNameOrder` call.
- [x] B7. Type column and unimplemented `SortOption`s keep their current behavior and
      are listed as remaining gaps. Evidence: `testTypeColumnKeepsSourceOrder` and
      `testIndexMappingSelectionAndRenameAfterMigratedSort` (Type still mirrors
      `QFileSystemModel::sort(2, ...)`; unimplemented keys fall back to base
      `lessThan` + base sort). **At the original slice checkpoint**, gaps were:
      (a) Type ordering is QFileSystemModel's locale-dependent label order, not the
      reference's `ItemType` semantics — deliberately out of scope per D1;
      (b) the `SortOptions` value/settings surface and grouping inputs had not been
      added; Module 5 slice 3 now supplies `SortOptionsSnapshot`, supported sort-key
      selection, folder/file priority inputs, and hidden-item switches, but no Settings
      UI or shell settings load. Group-by presentation remains unimplemented; see the
      2026-12-09 addendum below; (c) Windows-only classifications (`.lnk`/`.url`
      launchers, archive containers, reparse-point shortcuts) are not mapped and
      belong to the archives/integrations module.
- [x] B8. Index mapping, selection, rename, and trash stay correct after each column
      sort, including when the sorted column has duplicate values. Evidence:
      `testIndexMappingSelectionAndRenameAfterMigratedSort` (proxy/source mapping,
      `mapToSource` round-trip, selection preserved across Size sorts with duplicate
      sizes, rename while sorted) and the view test's `selectionModel()` mapping
      across Size/Date sorts. **Trash:** not applicable to the model layer —
      `NameOrderProxyModel` has no trash path (prototype has no trash); no claim made.
- [x] B9. Asynchronous updates (size/timestamp population after enumeration, external
      changes) re-rank the migrated columns without stale values being displayed in
      the wrong order. Evidence: `testKeyChangesReRankMigratedColumns`
      (`dataChanged` on the active key column re-ranks; unrelated columns do not),
      the e2e external-file case (a file created *after* the sort lands in its sorted
      position once the model reports it), and the e2e rename re-rank.
- [x] B10. Tests use in-memory models and disposable fixtures only; anything that
      cannot be verified is reported, not claimed. Evidence: all tests use
      `FakeEntryModel` or a `QTemporaryDir` created and deleted per test
      (`sort_fixture.h`); no persistent paths, no real user data. Unverified items
      are listed in §7 below and are not claimed.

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
- **Never hold a plain proxy `QModelIndex` across model events.**
  `QFileSystemModel` self-sorts asynchronously (its defaults are `sortColumn = 0`,
  ascending; `setRootPath` and newly arrived files queue a `forceSort`), and every
  source `layoutAboutToBeChanged`/`layoutChanged` makes
  `QSortFilterProxyModel::_q_sourceLayoutChanged` delete **all** of its index
  mappings — a captured proxy index then dangles (its `internalPointer` points at a
  freed mapping) and the next `rowCount()`/`data()` call segfaults. Use a
  `QPersistentModelIndex` (what `QAbstractItemViewPrivate::root` does) or re-derive
  the index from the source. The e2e test hit exactly this and is the regression
  guard for it.
- **`QFile::setFileTime` is silently ineffective on buffered writes.** Writing with
  `QFile` and calling `setFileTime` without `flush()` first lets the close-path reset
  mtime to "now", so fixture timestamps collapse and every date assertion becomes
  order-dependent luck. `sort_fixture.h` flushes before `setFileTime`; keep that
  order in any new fixture.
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

### Verification results (2026-12-08)

Environment A — static Qt 6.5.3 built from `qtbase-6.5.3` with `-no-icu` (recipe in
`docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment";
`/tmp` does not persist, so everything below was rebuilt and re-run for this slice):

- configure + build: **no warnings** under `-Wall -Wextra -Wpedantic`;
- `ctest --test-dir /tmp/proto-build --output-on-failure`:
  - `deterministic-order` **pass**
  - `name-order-proxy` **pass**
  - `sort-parity` **pass** (11 cases, including the live `QFileSystemModel` e2e)
  - `sort-parity-view` **pass** (`QT_QPA_PLATFORM=offscreen`, header-driven
    `sortByColumn` through a real `QTableView`)
  - `name-comparison` **aborts** — `Case insensitive sorting unsupported in the posix
    collation implementation` (`cmp("A","a") == 0` fails). This is the documented
    `-no-icu` environment limitation from the name slice, not a regression: the test
    is unchanged from the previous commit.

Environment B — ICU-enabled Qt 6.5.3 runtime from the `PySide6-Essentials==6.5.3`
wheel (`libicu*.so.56` present), test sources re-linked against it with the same
6.5.3 headers (moc from the static build). Because the sandbox has no GUI system
libraries, `libEGL.so.1`/`libGL.so.1`/`libxkbcommon.so.0`/`libdbus-1.so.3` were
satisfied with symbol-complete no-op stub `.so` files; those code paths are never
reached by these tests (no GL/X11 session, offscreen platform only). Results —
**all five pass**:

- `deterministic-order` exit 0
- `name-comparison` exit 0 (the ICU re-check of the environment-limited test above)
- `name-order-proxy` exit 0
- `sort-parity` exit 0
- `sort-parity-view` exit 0 (offscreen plugin from the wheel)

Still unverified and **not claimed**: the desktop (non-offscreen) UI, Wayland
behavior, Omarchy packaging, non-UTF-8/real user locales beyond the `C`/`C.UTF-8`
locale exercised here (numeric-run collation warnings appear under the posix
fallback but the collation-independent assertions hold in both environments), and
performance on real user-scale directories. Windows classification mappings
(`.lnk`/`.url`, archives, reparse points) are documented from reference source, not
executed — there is no Windows environment in the sandbox.

---

## Addendum — Module 5, slice 3 input boundary (2026-12-09)

`docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md` implements the typed settings-side
value boundary that the original B7 note marked as blocked. This does **not**
make the sort UI/settings store part of the prototype shell:

- `SortOptionsSnapshot` carries sort/group enums, property IDs, directions,
  folder/file priority toggles, and separate `ShowDotFiles` and
  `ShowHiddenItems` values.
- `NameOrderProxyModel::setSortOptionsSnapshot()` maps only the already
  supported `Name`, `Size`, and `DateModified` sort keys and direction. It
  passes `SortFilesFirst` and `SortDirectoriesAlongsideFiles` into the existing
  grouping predicate. Unknown, Type, property, and other option values remain
  represented but are not remapped to a different sort key; Group-by sections
  are still not rendered.
- `FsEntryModel` exposes an explicit-hidden role populated by a supplied path
  set. It does not infer `.hidden` files or filter rows. The proxy applies the
  presentation filter from the two independent hidden flags; the filesystem
  enumeration layer continues to list all entries.
- The seven-group `settings-adapters` CTest covers supported sort mappings,
  grouping inputs, visible-row filtering, changes to explicit-hidden paths,
  and dotfile-versus-marker distinctions with disposable fixtures. Settings
  are not loaded or applied by `linux/src/main.cpp`, and no Settings UI was
  introduced.

Type ordering and Windows shortcut/archive classification remain open. Desktop,
Wayland, Omarchy, XDG marker discovery, and full Group-by presentation remain
unverified or unimplemented as documented in the Module 5 slice report.
