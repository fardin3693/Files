# Module 3 — Details view Sort by Name slice

Status: **core implemented; Details view integration and Qt tests remain open.** No UI parity is claimed. Omarchy testing is deferred until after the full migration.

## Reference inspection

- `src/Files.App/Utils/Storage/Collection/SortingHelper.cs` sorts `ListedItem.Name` with `NaturalStringComparer.GetForProcessor()`. Default settings in `src/Files.App/Services/Settings/LayoutSettingsService.cs` are Name, ascending, directories not alongside files, and files-first disabled. Directories therefore precede files by default in both directions. The reference also has options for files-first or mixing directories and files; shortcuts and archives are treated as files for the grouping predicate.
- `src/Files.App/Helpers/NaturalStringComparer.cs` uses `CurrentCultureIgnoreCase`, comparing nonnumeric parts one UTF-16 code unit at a time. When both names have a last dot beyond position zero, it compares the stems naturally first, then compares the complete extensions using the culture comparison, not natural numeric comparison. Otherwise it compares the complete names naturally. A leading dot alone is not an extension separator; a later dot is.
- Consecutive Unicode decimal digits are compared by the length and ordinal value of the run after trimming ASCII zeroes; equal values with more leading ASCII zeroes come first (`033` before `33`). This does not convert digits from different scripts into numeric values. `-` and `_` are skipped at a position only when both sides have an ignorable separator there; each separator must be adjacent to letters or digits as specified in `IsIgnorableSeparator`.
- The LINQ ordering used by the reference is stable: names that compare equal keep their input order; there is no secondary name tie-break for Name sorting. Consequently differently cased names can compare equal, and their final order depends on the incoming list. Linux can have distinct case-sensitive names in one directory, so stable input order alone does not guarantee deterministic output across enumerations.
- `linux/src/main.cpp` currently assigns `SafeFileSystemModel` directly to the Details `QTableView` and uses its built-in sorting. A sort proxy around this model is a possible localized integration point, but navigation, rename, selection and trash all currently use source-model indexes. Any proxy integration must map indexes correctly and preserve non-name sort behavior; this remains unverified without Qt.

## Acceptance checklist (before implementation)

- [ ] Name ascending and descending use the agreed reference-derived comparison; numeric runs, leading zeroes, separator handling and the two-extension rule are covered by focused tests.
- [ ] Default grouping keeps directories before files in both directions; no unrelated sort modes or settings are migrated. Verify how the prototype handles symlinks separately from the Windows shortcut/archive classification.
- [ ] Mixed case and equivalent names follow an explicitly agreed deterministic Linux tie policy, without assuming filesystem names are case-insensitive.
- [ ] Dotfiles, punctuation, Unicode and long numeric runs have documented, tested behavior; culture-dependent expectations identify the culture and comparison backend rather than assuming Windows and Linux collations match.
- [ ] Comparator ordering properties and boundary cases are tested, and comparison is reusable independently of UI.
- [ ] Details name-column integration preserves navigation, selection, rename, trash and the other existing column sorts; verify using disposable fixtures only.
- [ ] Build and UI/runtime checks are reported honestly; Windows reference comparisons and Omarchy/Wayland checks remain pending where unavailable.

## Decisions recorded

- Use Qt's current-locale, case-insensitive collation as the closest approximation; document and test differences from Windows/.NET.
- Break ties between distinct names by exact, case-sensitive representation for deterministic Linux ordering, rather than preserving the reference's input order.

## Comparator consistency and decision

The reference's paired separator rule can violate the ordering properties required by Qt's sorting proxy and C++ sorting algorithms. For example, if the locale orders `-` before `_`, the rules yield `_` < `_a` (length), `_a` < `-b` (paired separators ignored, then `a` < `b`), and `-b` < `_` (punctuation comparison). If the locale orders `_` before `-`, swapping the two separator characters gives the same cycle. The exact-name tie-break does not fix these non-equal comparisons. Actual Qt locale behavior is unverified here, but the algorithm cannot safely assume punctuation always collates equal.

The user chose to prioritize reference comparisons with a deterministic cycle-resolving sort. The core seeds each directory/file group in exact UTF-16 order and applies a specified insertion procedure using the reference-derived pairwise comparison and exact-name ties. This is deterministic for a given set of distinct names, but contradictory pairwise results cannot all be satisfied. Descending reverses name and exact-tie comparisons, not directory grouping. Identical entries retain input order. The insertion algorithm is quadratic; performance is unverified and it is not yet integrated into a live filesystem view.

## Integration and verification status

A conventional `QSortFilterProxyModel::lessThan` cannot safely use the cyclic reference comparison: Qt requires a consistent ordering. Integrating a batch-resolved rank into the live, asynchronously changing filesystem model also needs correct source/proxy index mapping for navigation, rename and trash, plus updates when entries change. That is more than a safe localized comparison substitution, so the existing Details view has deliberately not been connected or otherwise changed. Its name sorting still uses Qt's existing model behavior.

- `g++ -std=c++17 -Wall -Wextra -Wpedantic -UNDEBUG linux/tests/deterministic_order_test.cpp -o /tmp/files-deterministic-order-test && /tmp/files-deterministic-order-test`: passed using pure in-memory data. Tests cover cyclic comparisons, all input permutations, both directions, directory grouping, empty input and identical keys.
- The same test passed with `-fsanitize=address,undefined`.
- Qt-dependent comparison tests and the prototype build cannot run here: CMake and Qt6 are unavailable. The tests are registered with CTest for a Qt-equipped environment; they have not been compiled or run here.
- Current-locale collation may differ from Windows/.NET. Qt's QString-based model also does not establish how arbitrary non-UTF-8 Linux filename bytes are represented or distinguished. That filesystem issue is deferred; the comparison core accepts QString values, not raw Linux filenames.
- The acceptance checklist remains open, including actual reference comparison, Details interaction, and Omarchy testing. No personal files were used.

Next bounded task: design and test a batch-rank integration for the Details view, preserving model index mapping and dynamic updates without changing other sort modes. Verify the Qt comparison tests and build first when a Qt toolchain is available.
