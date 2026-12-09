# Module 3 — Details view Sort by Name slice

Status: **complete** (name ordering); the non-name columns were finished by the
follow-up sort-parity slice (`docs/OMARCHY-SORT-PARITY-SLICE.md`). Core behavior is
verified in a Qt 6.5.3 build. Desktop UI, Wayland, and Omarchy checks remain open.
No UI parity is claimed. Omarchy testing is deferred until after the full migration.

## Reference inspection

- `src/Files.App/Utils/Storage/Collection/SortingHelper.cs` sorts `ListedItem.Name` with `NaturalStringComparer.GetForProcessor()`. Default settings in `src/Files.App/Services/Settings/LayoutSettingsService.cs` are Name, ascending, directories not alongside files, and files-first disabled. Directories therefore precede files by default in both directions. The reference also has options for files-first or mixing directories and files; shortcuts and archives are treated as files for the grouping predicate.
- `src/Files.App/Helpers/NaturalStringComparer.cs` uses `CurrentCultureIgnoreCase`, comparing nonnumeric parts one UTF-16 code unit at a time. When both names have a last dot beyond position zero, it compares the stems naturally first, then compares the complete extensions using the culture comparison, not natural numeric comparison. Otherwise it compares the complete names naturally. A leading dot alone is not an extension separator; a later dot is.
- Consecutive Unicode decimal digits are compared by the length and ordinal value of the run after trimming ASCII zeroes; equal values with more leading ASCII zeroes come first (`033` before `33`). This does not convert digits from different scripts into numeric values. `-` and `_` are skipped at a position only when both sides have an ignorable separator there; each separator must be adjacent to letters or digits as specified in `IsIgnorableSeparator`.
- The LINQ ordering used by the reference is stable: names that compare equal keep their input order; there is no secondary name tie-break for Name sorting. Consequently differently cased names can compare equal, and their final order depends on the incoming list. Linux can have distinct case-sensitive names in one directory, so stable input order alone does not guarantee deterministic output across enumerations.
- `linux/src/main.cpp` currently assigns `SafeFileSystemModel` directly to the Details `QTableView` and uses its built-in sorting. A sort proxy around this model is a possible localized integration point, but navigation, rename, selection and trash all currently use source-model indexes. Any proxy integration must map indexes correctly and preserve non-name sort behavior; this remains unverified without Qt.

## Acceptance checklist (before implementation)

The slice-level checklist for this integration is recorded in its own section
below ("Integration slice acceptance checklist"), written before coding and kept
as-is; its results are reported separately in "Acceptance checklist results".

## Decisions recorded

- Use Qt's current-locale, case-insensitive collation as the closest approximation; document and test differences from Windows/.NET.
- Break ties between distinct names by exact, case-sensitive representation for deterministic Linux ordering, rather than preserving the reference's input order.

## Comparator consistency and decision

The reference's paired separator rule can violate the ordering properties required by Qt's sorting proxy and C++ sorting algorithms. For example, if the locale orders `-` before `_`, the rules yield `_` < `_a` (length), `_a` < `-b` (paired separators ignored, then `a` < `b`), and `-b` < `_` (punctuation comparison). If the locale orders `_` before `-`, swapping the two separator characters gives the same cycle. The exact-name tie-break does not fix these non-equal comparisons. Actual Qt locale behavior is unverified here, but the algorithm cannot safely assume punctuation always collates equal.

The user chose to prioritize reference comparisons with a deterministic cycle-resolving sort. The core seeds each directory/file group in exact UTF-16 order and applies a specified insertion procedure using the reference-derived pairwise comparison and exact-name ties. This is deterministic for a given set of distinct names, but contradictory pairwise results cannot all be satisfied. Descending reverses name and exact-tie comparisons, not directory grouping. Identical entries retain input order. The insertion algorithm is quadratic. It is now integrated into the prototype Details view (see "Integration (this slice)"); the cost at realistic directory sizes is measured only as a smoke check, not as a budget.

## Integration slice acceptance checklist (written before coding)

Scope: connect the existing `deterministicNameOrder` core to the Details view's
Name column only. No other column, setting, or sort mode moves in this slice.

- [ ] A1. Name sorting is produced by `deterministicNameOrder` over one
  directory's entries, never by handing `NameComparison` to
  `std::sort`/`lessThan`. The Name column order in the view equals the core's
  order for the same names, in both directions.
- [ ] A2. Directories precede files in both ascending and descending order, and
  descending reverses only names within each group.
- [ ] A3. Collation and tie-break behavior match recorded decisions: Qt
  current-locale case-insensitive collation, natural numeric runs, paired
  `-`/`_` skipping, two-extension rule, and exact case-sensitive tie-break for
  distinct names.
- [ ] A4. The ordering is deterministic for a given set of names regardless of
  the order the filesystem reports them in, including case-only duplicates.
- [ ] A5. Size, Type, and Date modified columns keep their previous Qt
  `QFileSystemModel` behavior with no reference-derived comparison applied.
- [ ] A6. Navigation, selection, rename, and trash operate on the correct item
  after sorting, including after rows are inserted or removed while sorted.
- [ ] A7. Asynchronous changes (delayed directory load, inserts, removals,
  renames, external file changes) keep the visible order consistent without a
  stale rank being shown or used for mapping.
- [ ] A8. Empty directories, a single entry, names differing only by case, and
  names where the reference comparison is cyclic do not crash, hang, or
  produce order-dependent output.
- [ ] A9. Focused tests cover ordering, model updates, index mapping, and the
  edge cases above, using only temporary fixtures.
- [ ] A10. Whatever cannot be run in this environment (Widgets UI, Wayland,
  performance at 1,000+ entries) is reported as unverified rather than claimed.

## Integration (this slice)

`linux/src/core/name_order_proxy_model.{h,cpp}` adds `NameOrderProxyModel`, a
`QSortFilterProxyModel` subclass that never orders two names itself:

- `buildLevel()` ranks one directory level in a single batch by calling the
  existing `deterministicNameOrder` core, then stores `rank -> source row` and
  `source row -> rank`. `lessThan()` only compares those stored ranks, so the
  cyclic `NameComparison` is never given to `std::sort` or to Qt.
- Qt always calls `lessThan()` as an *ascending* comparison and encodes
  descending by swapping arguments (verified in Qt 6.5 `qsortfilterproxymodel.cpp`,
  `QSortFilterProxyModelGreaterThan`). The proxy therefore always asks Qt to
  sort the name column ascending and bakes the requested direction into the
  ranks. `requestedSortOrder()` reports what the user asked for.
- Directories stay first in both directions because the core applies the
  grouping and only reverses names.
- Ranks are cached per level, built lazily the first time the view shows a
  level. Inserts, removals, moves, `dataChanged` on the name column, layout
  changes, and model resets invalidate the cache and re-sort in one batch.
  `dataChanged` on other columns is ignored because it cannot change a name.
- `QFileSystemModel`'s rename path emits only `fileRenamed` (no `dataChanged`)
  and its own `sort()` returns early when column and order are unchanged, so the
  view connects `fileRenamed` to `handleNamesChanged()`. Otherwise a renamed
  item would keep its old rank.
- The root level is cached separately from child levels. An invalidated
  `QPersistentModelIndex` compares equal to the root index, so a deleted
  directory's cached key could otherwise answer for the root.
- Other columns are not migrated. `sort()` forwards them to the source model
  exactly as before, and the proxy mirrors source order.

`linux/src/main.cpp` puts the proxy between `SafeFileSystemModel` and the
`QTableView`, and routes every view-facing index through `toSource()` /
`toProxy()` so navigation, selection, rename, and trash always act on the item
the user sees.

## Verification performed (this slice)

Environment: a static Qt 6.5.3 built from the pinned `qtbase` tag inside the
sandbox (`-static -no-icu`, Widgets enabled), plus the ICU-enabled Qt 6.5.3
runtime from the PySide6 6.5.3 wheel for collation-dependent checks. Ubuntu
locales are unavailable (`locale -a` lists only C/C.utf8/POSIX).

- `cmake -S linux -B <build> && cmake --build <build>`: the prototype, the
  `files-name-sort-core` library, and the test executables that existed then build with
  `-Wall -Wextra -Wpedantic` and **no warnings**.
- `ctest`: `deterministic-order` passes, `name-order-proxy` passes.
  `name-comparison` **aborts** in the `-no-icu` build only, at
  `cmp("A", "a") == 0`, because Qt's POSIX collation reports "Case insensitive
  sorting unsupported". Rebuilt against the ICU-enabled 6.5.3 core, both
  `name-comparison` and `name-order-proxy` exit 0. Omarchy ships Qt with ICU, so
  the ICU result is the representative one; the no-ICU failure is an
  environment limitation, not a code defect.
- Live `QFileSystemModel` + `QTableView` run (`QT_QPA_PLATFORM=offscreen`,
  disposable `QTemporaryDir` with 1,002 entries): directories first ascending,
  directories still first descending, `mapToSource` round-trips to the same
  path, a rename moved the item to its new sorted position, and an externally
  created file appeared in the correct position. Sorting 1,002 entries took
  ~70-105 ms on first sort in a debug-ish static build; **this is a smoke
  measurement, not a performance claim**, and the 1,000-item scrolling and
  interactivity criteria remain untested.
- The same proxy built as a shared library against the ICU runtime ordered
  1,003 entries correctly, including case-insensitive collation.
- Navigation was exercised the way `ShellPane::navigateTo` does it: entering a
  folder from the view and entering an **empty** folder both produced a valid
  proxy root, zero rows for the empty folder, and a correct absolute path from
  the `toSource(rootIndex)` lookup used by `currentPath()`.
- The proxy test also passes under `-fsanitize=address,undefined` (linked
  against the ICU runtime) with no sanitizer reports.

### Reproducing the verification environment

The sandbox base image has no Qt6 or CMake, and `/tmp` does not survive between
sessions. The checks above were produced with a local Qt build; recreate it
before re-running anything, then repeat the verification rather than assuming the
results still hold.

```bash
# 1. CMake + Ninja into a venv (do not touch system Python)
python3 -m venv /tmp/toolsvenv
/tmp/toolsvenv/bin/pip install cmake ninja
export PATH=/tmp/toolsvenv/bin:$PATH

# 2. Qt 6.5.3 source from the pinned tag
curl -sL -o /tmp/qtbase-6.5.3.tar.gz \
  https://codeload.github.com/qt/qtbase/tar.gz/refs/tags/v6.5.3
mkdir -p /tmp/qtsrc && tar -xzf /tmp/qtbase-6.5.3.tar.gz -C /tmp/qtsrc --strip-components=1

# 3. Static Qt with Widgets, no ICU (fast; collation-dependent tests will fail)
cd /tmp/qtsrc && ./configure -prefix /tmp/qtwidgets-install \
  -opensource -confirm-license -release -static -nomake examples -nomake tests \
  -no-icu -no-openssl -no-dbus -no-cups -no-feature-sql -no-feature-network \
  -no-feature-testlib -no-feature-concurrent -no-feature-printsupport \
  -no-feature-opengl -no-feature-vulkan -no-feature-xcb -no-feature-egl -no-pch
cmake --build . --parallel 2 && cmake --install .

# 4. ZIP dependency for Module 5, slice 4 (no system libarchive/zlib in this sandbox)
curl -sL -o /tmp/zlib-1.3.1.tar.gz \
  https://codeload.github.com/madler/zlib/tar.gz/refs/tags/v1.3.1
mkdir -p /tmp/zlib-src
tar -xzf /tmp/zlib-1.3.1.tar.gz -C /tmp/zlib-src --strip-components=1
cmake -S /tmp/zlib-src -B /tmp/zlib-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/tmp/zlib-install -DBUILD_SHARED_LIBS=OFF
cmake --build /tmp/zlib-build --parallel 2 && cmake --install /tmp/zlib-build
curl -sL -o /tmp/libarchive-3.8.11.tar.gz \
  https://codeload.github.com/libarchive/libarchive/tar.gz/refs/tags/v3.8.11
mkdir -p /tmp/libarchive-src
tar -xzf /tmp/libarchive-3.8.11.tar.gz -C /tmp/libarchive-src --strip-components=1
cmake -S /tmp/libarchive-src -B /tmp/libarchive-build \
  -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_INSTALL_PREFIX=/tmp/libarchive-install -DBUILD_SHARED_LIBS=OFF \
  -DZLIB_ROOT=/tmp/zlib-install -DZLIB_LIBRARY=/tmp/zlib-install/lib/libz.a \
  -DZLIB_INCLUDE_DIR=/tmp/zlib-install/include -DENABLE_TEST=OFF \
  -DENABLE_LIBXML2=OFF -DENABLE_EXPAT=OFF -DENABLE_OPENSSL=OFF \
  -DENABLE_LZ4=OFF -DENABLE_LZO=OFF -DENABLE_ZSTD=OFF -DENABLE_BZip2=OFF \
  -DENABLE_CNG=OFF -DENABLE_MBEDTLS=OFF -DENABLE_NETTLE=OFF \
  -DENABLE_LIBB2=OFF -DENABLE_ACL=OFF -DENABLE_XATTR=OFF
cmake --build /tmp/libarchive-build --parallel 2 && cmake --install /tmp/libarchive-build

# 5. Project build + tests
cmake -S /home/user/Files/linux -B /tmp/proto-build \
  -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install'
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure
```

Notes that cost time to rediscover:

- `-no-feature-wayland-client` is not a valid feature name in this tag; omit it.
- A static build needs the platform plugin linked explicitly for headless runs:
  `Q_IMPORT_PLUGIN(QOffscreenIntegrationPlugin)` plus
  `plugins/platforms/libqoffscreen.a`, and Widgets' generated resource objects
  (`Widgets_resources_*/qrc_*.cpp.o`) or `qInitResources_qstyle` is unresolved.
- `QT_QPA_PLATFORM=offscreen` then runs the real `QTableView`/`QFileSystemModel`
  code paths with a disposable `QTemporaryDir`.
- For collation-dependent checks, link the same 6.5.3 headers against the
  ICU-enabled runtime shipped inside the PySide6 6.5.3 wheel
  (`pip download PySide6-Essentials==6.5.3`, extract
  `PySide6/Qt/lib/libQt6*.so.6` plus `libicu*.so.56`). Headers and runtime are
  both 6.5.3, so this is ABI-consistent for the checks used here.

### Not verified

- No human-visible UI check: no display server, no AT-SPI, no Hyprland, no
  Wayland session in the sandbox. Qt's `offscreen` platform was used only to
  exercise widget/model code paths.
- No Omarchy/Arch package build (`pacman` toolchain absent); the `-no-icu`
  result above is a sandbox artifact that should not recur on Arch.
- Keyboard paths (F2, Delete, Alt+Up, Ctrl+L/T/W), trash behavior, and the
  confirm dialogs were not exercised end to end.
- Collation differences between Windows/.NET and Qt on Omarchy remain
  unmeasured. The sandbox used root/`C` locale collation, so non-ASCII ordering
  on a real Omarchy install is unverified.
- Non-UTF-8 Linux filename bytes are still not addressed; the comparison core
  accepts `QString`, and Qt's model already decides how to represent such names.

## Acceptance checklist results

- [x] A1. Name order equals the core's batch order in both directions;
  `lessThan()` compares stored ranks only. Covered by
  `name-order-proxy-test` (`testMatchesCoreOrdering`,
  `testDirectoriesFirstBothDirections`).
- [x] A2. Directories precede files ascending and descending; only names
  reverse. Covered.
- [x] A3. Collation/tie-break behavior unchanged: the proxy passes the same
  `NameComparison` and exact-name tie-break into the core. Numeric runs, leading
  zeroes, extensions, and separator pairing remain covered by
  `name-comparison-test` (passing under ICU).
- [x] A4. Ordering is permutation-independent; case-only duplicates resolve by
  exact name. Covered by the rotation and case-duplicate tests.
- [x] A5. Other columns still use the source model's own sorting; covered by
  `testNonNameColumnsAreNotMigrated`, and confirmed by forwarding `sort()`.
- [x] A6. Index mapping, selection, rename, and trash targets verified with
  proxy-to-source round-trips; `testIndexMappingAfterSort`,
  `testInsertRemoveAndRename`, and the live 1,002-entry run.
- [x] A7. Asynchronous changes re-rank: inserts, removals, renames, layout
  changes, resets, and external file creation were all exercised.
- [x] A8. Empty directory, single entry, case-only duplicates, and separator
  names with a possibly non-transitive comparison are covered.
- [x] A9. Focused tests use only an in-memory model and a disposable temporary
  directory; no personal files are read.
- [ ] A10. Partially met: build/test/runtime results are reported honestly, but
  desktop UI, Wayland, Omarchy packaging, and 1,000-item interactivity remain
  unverified.

## Remaining differences and assumptions

- Descending order is encoded in the ranks rather than by asking Qt to compare
  in reverse. That keeps `lessThan()` a strict weak ordering, but it means
  `sortOrder()` on this proxy always reports `Qt::AscendingOrder` for the name
  column; use `requestedSortOrder()`.
- Every structural change re-ranks the visible level in one batch (quadratic in
  `deterministicNameOrder`). A burst of filesystem events therefore causes
  repeated re-ranking; no performance budget has been measured.
- Symlinks, shortcuts, and archives are classified by `QFileSystemModel::isDir`
  only. The Windows reference groups an item with files when
  `PrimaryItemAttribute == File || IsShortcut || IsArchive` (`SortingHelper.cs`
  `PrioritizeFilesOrFolders`, `ListedItem.cs`), so a `.lnk`/`.url` shortcut to a
  directory and an opened archive are grouped with files, not with directories. A
  POSIX symlink to a directory is **not** the reference's "shortcut" concept, so
  treating it as a directory is defensible — but it is a difference that must be
  stated, not assumed. This affects the Name column too, so it is carried into
  `docs/OMARCHY-SORT-PARITY-SLICE.md` rather than left as a footnote here.
- The reference applies a natural name tie-break to **every non-name column**
  (`ThenBy(OrderByNameFunc, naturalStringComparer)`), and groups directories first
  for those columns as well. The prototype's Size/Type/Date columns still used
  `QFileSystemModel::sort()` with no tie-break. That work landed in the
  **sort-parity slice** (`docs/OMARCHY-SORT-PARITY-SLICE.md`): Size and Date modified
  now rank through the same batch core with byte/timestamp keys and the natural name
  tie-break; Type deliberately stays on `QFileSystemModel::sort()` as a documented
  gap.
- The `-no-icu` collation gap means a Qt build without ICU cannot honor the
  case-insensitive decision. Arch's `qt6-base` links ICU, so this is expected to
  be a sandbox-only limitation, but it was not confirmed on Omarchy.

The next bounded task — **Module 3 (continued) — sort parity for the non-name
columns and item classification** (`docs/OMARCHY-SORT-PARITY-SLICE.md`) — has been
implemented; that document now carries the recorded decisions, the B1–B10 checklist
results, and the verification matrix (including the ICU re-check). Its remaining
gaps (Type semantics, `SortOptions`, Windows-only classifications) are listed there.

Deferred to the post-migration Omarchy bundle (not a code task): build with the
distro Qt, launch on Hyprland/Wayland, exercise F2, Delete, Alt+Up and the four
column sorts in a real session, and record locale collation differences.
