# Module 5, slice 1 — Settings and persistence inventory / Linux contract

Status: **source-inspected contract; Module 5 slices 1–4 implemented**. This
inventory is the Module 5 slice 1 specification; the Qt Core store, preference
adapters, and bounded archive/import/recovery boundary are documented in
`docs/OMARCHY-SETTINGS-STORE-SLICE.md`,
`docs/OMARCHY-SETTINGS-ADAPTERS-SLICE.md`, and
`docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`. Omarchy/Hyprland/Wayland behavior
remains unverified and is deferred by the user's standing instruction.
Date: 2026-12-08 (implementation status refreshed 2026-12-09). Active migration
target: C++17 + Qt 6 Widgets, Omarchy only.

This document records the source-verified Windows behavior and the Linux
storage/schema contract; it distinguishes observed reference behavior from the
proposed Linux mapping. It is not evidence of Settings UI or shell wiring.

---

## 0. Step 0 — review gate on Module 4, slice 4 (done before inventory work)

### 0.1 Clean-tree verification baseline

Rebuilt the pinned static, `-no-icu` Qt 6.5.3 toolchain from the prescribed
recipe. The Qt install completed at `/tmp/qtwidgets-install`; the Release
prototype configured and built at `/tmp/proto-build`.

| Check | Result | Evidence / qualification |
|---|---|---|
| Release configure + build (`-Wall -Wextra -Wpedantic`) | **PASS** | `cmake --build /tmp/proto-build -j2`; all libraries, prototype, and 10 test executables built. No compiler `warning:` lines in the build log (`/tmp/proto-release-build.log`). |
| Static `-no-icu` CTest | **9/10 PASS** | `ctest --test-dir /tmp/proto-build --output-on-failure`; the only failure is the expected `name-comparison` POSIX collation abort (`A`/`a` case-insensitive comparison unsupported without ICU). The other nine targets pass, including `fs-wiring`. |
| ICU-enabled re-check | **10/10 PASS** | `python3 linux/tools/icu-recheck.py` with extracted `PySide6-Essentials==6.5.3`. `fs-foundation-test` reports its existing sandbox `chown` skip; the target exits successfully. |
| Qt static install | **PASS** | `Qt6WidgetsConfig.cmake` and the static offscreen platform plugin exist under `/tmp/qtwidgets-install`. |

The upstream Qt configure emitted the CMake policy / unused-CUPS warnings noted
while building Qt; the *repository Release build* above had zero compiler
warnings. No sanitizer build was rerun because this slice makes no C++ changes;
there is no new C++ to qualify. The preceding slice's sanitizer record remains
in `docs/OMARCHY-FS-WIRING-SLICE.md` and is not represented as a fresh run here.

### 0.2 Module 4, slice 4 audit

| Audit item | Result |
|---|---|
| `src/` unchanged from the active branch base (`342bb6211abe8219aa2640aee8d45e315aec241b`) | **PASS** — `git diff <base> -- src/` is empty. |
| `QFileSystemModel` completely removed from `linux/src/main.cpp` | **PASS** — no references found. The shell uses `FsEntryModel` + `NameOrderProxyModel`. |
| `fs-wiring` is headless/offscreen and registered with CTest | **PASS** — CTest target exists in `linux/CMakeLists.txt`, sets `QT_QPA_PLATFORM=offscreen`, and links the static offscreen plugin where needed. Test fixtures are disposable `QTemporaryDir` trees; the live mount read is read-only. |
| Module 3 code/tests untouched | **PASS** — the required name/order/sort source and test paths have no diff from the base. |
| Slice 4 §6 “Not verified” list | **ACCURATE** — no Omarchy/Wayland run; shell stays inside its disposable fixture; no hotplug/mount/eject; root-path enumeration is synchronous; Type ordering and settings-driven sort/hidden-file behavior remain gaps. |
| Defects found that require a prior-slice fix | **NONE** — no code changes or new regression tests were needed. |

### 0.3 Commands

```bash
cmake -S linux -B /tmp/proto-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install
cmake --build /tmp/proto-build -j2
ctest --test-dir /tmp/proto-build --output-on-failure
python3 linux/tools/icu-recheck.py
```

---

## 1. Inventory scope and reading rules

Inspected all 11 files in `src/Files.App/Services/Settings/`, all settings
contracts in `src/Files.App/Data/Contracts/I*SettingsService.cs`, the settings
serialization/database stack, the layout-preferences implementation, action
keybindings, file-tag definitions and records, import/export, pinned/recent
state, themes/backgrounds, and `ApplicationData.LocalSettings` call sites.

There are **180 typed settings properties** across the ten property-bearing
services. `UserSettingsService` is the JSON root/context and contributes no
setting key. `IUserSettingsService`'s seven service accessors and the empty
`IBaseSettingsService` contract are not persisted keys. The 180 count excludes
retired single-click migration keys and non-JSON platform/session state listed
in §3.

The last column uses these applicability markers:

- **P — preserve:** same user-visible preference or app behavior on Linux.
- **A — adapt:** retain the value but map it to Linux paths, file semantics,
  toolkit, or optional desktop capability as described in §4.
- **N — Windows-only / no direct Omarchy equivalent:** preserve the imported
  data as opaque/legacy data; do not execute, delete, or reinterpret it as a
  different Linux feature without an explicit adapter.

`Consumer` names the reference UI/runtime path that reads the key. A setting
page may be the only current consumer (or the key may be currently dormant); do
not infer that a stored preference is already wired into the Linux prototype.

### 1.1 Root files and key encoding

- `UserSettingsService` owns `user_settings.json`; `GeneralSettingsService`,
  `FoldersSettingsService`, `AppearanceSettingsService`,
  `InfoPaneSettingsService`, `LayoutSettingsService`, `AppSettingsService`,
  `ApplicationSettingsService`, `ActionsSettingsService`, and
  `DevToolsSettingsService` all register the same `ISettingsSharingContext`.
  DI registration in `AppLifecycleHelper` passes the root context to every one
  of those nine children. These tables cover the public settings properties of
  the matching contracts `IGeneralSettingsService`, `IFoldersSettingsService`,
  `IAppearanceSettingsService`, `IInfoPaneSettingsService`,
  `ILayoutSettingsService`, `IAppSettingsService`,
  `IApplicationSettingsService`, `IActionsSettingsService`, and
  `IDevToolsSettingsService`; `IUserSettingsService` is the aggregator.
- `FileTagsSettingsService` implements `IFileTagsSettingsService` and has its
  own `filetags.json` store. It is not in the shared user-settings object.
- The Windows reference resolves these JSON files under
  `ApplicationData.Current.LocalFolder.Path/settings/`: `user_settings.json`
  and `filetags.json`. `LayoutPreferencesDatabase` and
  `FileTagRegistryStore` are separate Registry stores (see §3.1–3.2).
- `BaseJsonSettings.Get/Set` use `CallerMemberName`, so the JSON key is the
  property name (PascalCase) unless an explicit key is passed. The two
  `BackgroundSettings` keys are explicitly passed but currently have the same
  strings as their properties: `CloseToBackground` and `ShowSystemTrayIcon`.
- JSON is a flat object of key/value pairs. `System.Text.Json` source-generated
  metadata is used; enums are numeric JSON values (no string-enum converter is
  configured). Nullable collections default to `null`, and non-null values
  serialize with the normal JSON object/array/scalar representation.
- Unknown keys are held as `JsonElement` by the database and are included in
  `UserSettingsService.ExportSettings()` unless they are one of the six
  explicitly removed session/history keys. A reader for an unknown key is not
  required to understand its value in order to preserve it.

### 1.2 Observed Windows read/write behavior (reference only)

This section records the current implementation, not a requirement to copy its
platform-specific mechanisms to Linux:

- `DefaultJsonSettingsSerializer` uses source-generated `JsonTypeInfo` metadata.
  `IJsonSettingsDatabase` exposes typed get/set, remove, flush, import, and
  export; `ISettingsSharingContext` lets the nine child services share the
  root database and change notifications.
- `ServerSettingsDatabase` keeps a cache and unknown JSON values. When a
  missing key is read with a default, it queues that default and schedules an
  asynchronous default write after two seconds. User edits are queued and
  merged with the disk object under a shared write lease; the writer retains
  pending changes after a failed write and reports the failure.
- `SettingsStore` writes a unique sibling `<path>.<guid>.tmp`, serializes
  indented UTF-8 JSON, calls `Flush(true)` on the file stream, then replaces the
  destination with `File.Move(temp, path, true)`. `FileWriteLease.Acquire(path)`
  opens `path + ".lock"` exclusively (`FileShare.None`), retrying every 20 ms
  for up to 5 seconds. This is Windows reference behavior; no POSIX directory
  `fsync` guarantee is inferred from it.
- Reads reuse cached values while timestamp/length match. A JSON parse failure
  logs a warning and returns a copy of the cached fallback (or an empty object
  if no cache exists); the reference does not preserve a timestamped corrupt
  backup. `user_settings.json` and `filetags.json` have no observed explicit
  schema-version field.

---

## 2. Complete service-by-service key catalog

### 2.1 `ActionsSettingsService` — 1 key

| JSON key / C# property | C# type; JSON shape | Exact default | Consumer; Linux mapping |
|---|---|---|---|
| `ActionsV2` | `List<ActionWithParameterItem>?`; array of objects `{ CommandCode: string, KeyBinding: string, CommandParameter: string }` | `null` means use the built-in `CommandManager` defaults | `ActionsViewModel` / Actions settings; `CommandManager`. **A** — preserve every unknown command and raw binding; translate known bindings to Qt sequences only through a loss-aware adapter. A stored empty `KeyBinding` is a sentinel that suppresses a default shortcut, not an empty/default preference. |

`ActionWithParameterItem` constructor defaults `CommandParameter` to `""` and
its JSON names are explicitly `CommandCode`, `CommandParameter`, `KeyBinding`.
The list can represent multiple bindings for one command. The raw labels are
Windows/Files hotkey syntax and must not be fed to Qt without translation.

### 2.2 `AppSettingsService` — 3 keys

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `ShowStatusCenterTeachingTip` | `bool` | `true` | `NavigationToolbar.xaml.cs`; teaching-tip dismissal. **P** |
| `ShowBackgroundRunningNotification` | `bool` | `true` | `App.xaml.cs`; notification when the process remains in the background. **A** — keep the preference; only present notification UI when Linux background mode is available. |
| `RestoreTabsOnStartup` | `bool` | `false` | `App.xaml.cs`, `AppLifecycleHelper`, `MainPageViewModel`; crash/session restoration. **P** |

### 2.3 `AppearanceSettingsService` — 25 keys

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `SidebarWidth` | `double` | Missing-key fallback is `clamp(255, Constants.UI.MinimumSidebarWidth=180, 500)` = **255** logical pixels. Setter stores the supplied value without a clamp. | `MainPage.xaml(.cs)`, sidebar layout. **A** — keep as logical Qt units; clamp only the rendered width and retain the stored value. |
| `IsSidebarOpen` | `bool` | `true` | `SidebarViewModel`, `ToggleSidebarAction`. **P** |
| `AppThemeMode` | `string` | `"Default"`; runtime parses `ElementTheme` names `Default`, `Light`, `Dark` | `AppThemeModeService`, `App.xaml`, Appearance settings. **P** — map Default to the Linux/system palette, Light/Dark directly. |
| `AppThemeBackgroundColor` | `string` | `"#00000000"` (transparent) | `AppThemeResourcesHelper`, `AppResourcesService`, Appearance settings. **P** |
| `AppThemeAddressBarBackgroundColor` | `string` | `""` (inherit/default) | Theme resources, address bar. **P** |
| `AppThemeToolbarBackgroundColor` | `string` | `""` (inherit/default) | Theme resources, toolbar. **P** |
| `AppThemeSidebarBackgroundColor` | `string` | `""` (inherit/default) | Theme resources, sidebar. **P** |
| `AppThemeFileAreaBackgroundColor` | `string` | `""` (inherit/default) | Theme resources, file area. **P** |
| `AppThemeFileAreaSecondaryBackgroundColor` | `string` | `""` (inherit/default) | Theme resources, inactive/secondary file area. **P** |
| `AppThemeInfoPaneBackgroundColor` | `string` | `""` (inherit/default) | Theme resources, Info pane. **P** |
| `AppThemeFontFamily` | `string` | `Constants.Appearance.StandardFont`: `"Segoe UI Variable"` on Windows 11+; `"Segoe UI"` on Windows 10 | `AppThemeResourcesHelper`, Appearance settings. **A** — retain the family name; resolve to an installed Linux font and report/fallback at render time rather than rewriting the preference. |
| `AppThemeBackdropMaterial` | `BackdropMaterialType` (numeric enum) | `MicaAlt` = 2 | `AppSystemBackdrop`, Appearance settings. **A** — store the request; use the closest compositor-supported translucent/solid treatment and never claim Windows Mica parity. |
| `AppThemeBackgroundImageSource` | `string` | `""` | `AppearanceViewModel`, `MainPageViewModel`, `SetAsAppBackgroundAction`. **A** — current Windows value is an absolute file path; Linux should copy selected assets into the app data directory and store a portable app URI/reference. Never silently rewrite an imported Windows path that cannot be resolved. |
| `AppThemeBackgroundImageFit` | `Stretch` (numeric enum) | `UniformToFill` = 3 | Appearance settings, `MainPage.xaml`. **P** |
| `AppThemeBackgroundImageOpacity` | `float` | `1f` | Appearance settings, `MainPageViewModel`. **P** |
| `AppThemeBackgroundImageVerticalAlignment` | `VerticalAlignment` | `Center` = 1 | Appearance settings, `MainPage.xaml`. **P** |
| `AppThemeBackgroundImageHorizontalAlignment` | `HorizontalAlignment` | `Center` = 1 | Appearance settings, `MainPage.xaml`. **P** |
| `ShowToolbar` | `bool` | `true` | `AppearanceViewModel`, `MainPageViewModel`, `ToggleToolbarAction`. **P** |
| `ShowStatusBar` | `bool` | `true` | Appearance settings, `BaseShellPage`. **P** |
| `StatusBarItemCountFormat` | `StatusBarItemCountFormat` (numeric enum) | `Total` = 0 | Appearance settings, `BaseShellPage`. **P** |
| `ShowTabActions` | `bool` | `true` | Appearance settings, TabBar. **P** |
| `ShowShelfPaneToggleButton` | `bool` | `false` | Appearance settings, `NavigationToolbarViewModel`; reference control is shown only in Dev environment. **P** — keep the value even if the future Linux UI does not expose the Dev-only affordance. |
| `StatusCenterVisibility` | `StatusCenterVisibility` (numeric enum) | `Always` = 0 | Appearance settings, `NavigationToolbarViewModel` / status center. **P** |
| `CustomToolbarItems` | `Dictionary<string, List<ToolbarItemSettingsEntry>>?`; object of context → entry arrays | `null` (built-in toolbar defaults) | `ToolbarCustomizationViewModel`, `ToolbarSections`, `Toolbar.xaml`. **A** — preserve command IDs and unknown entries; map known IDs to Linux commands. |
| `LastKnownToolbarDefaults` | `Dictionary<string, List<string>>?`; object of context → command-ID arrays | `null` | `ToolbarSections`; injects new defaults for existing custom layouts. **A** — retain as version-migration metadata; do not discard unknown command IDs. |

`ToolbarItemSettingsEntry` JSON fields are `CommandCode` (nullable string),
`CommandGroup` (nullable string), `ShowIcon` (bool, default `true`), and
`ShowLabel` (bool, default `false`). Null command fields are omitted on write.
Built-in theme presets live in code; this service has no separate custom-theme
file database. The selected background image is stored as a path string; it is
not copied into the Windows settings ZIP.

### 2.4 `ApplicationSettingsService` — 4 keys

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `HasClickedReviewPrompt` | `bool` | `false` | `MainPageViewModel`; review prompt. **P** |
| `HasClickedSponsorPrompt` | `bool` | `false` | `MainPageViewModel`; sponsor prompt. **P** |
| `ShowRunningAsAdminPrompt` | `bool` | `true` | `MainPage.xaml.cs`; Windows elevated/admin prompt. **A** — may become a Linux root/privileged-operation warning; do not assume the Windows prompt is equivalent to `sudo`. |
| `ShowDataStreamsAreHiddenPrompt` | `bool` | `true` | `CreateAlternateDataStreamAction`; explains NTFS alternate data streams. **N** — preserve the key, but ADS education/action is not applicable on Omarchy. |

### 2.5 `DevToolsSettingsService` — 3 keys

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `OpenInIDEOption` | `OpenInIDEOption` (numeric enum) | `GitRepos` = 0 | `DevToolsViewModel`, directory properties, Open-in-IDE actions. **P** |
| `IDEPath` | `string` | `"code"` if `SoftwareHelpers.IsVSCodeInstalled()`, else `""` | `DevToolsViewModel`, `OpenInIDEAction`, `OpenRepoInIDEAction`. **A** — Linux executable/desktop command, not a Windows path or PowerShell expression. |
| `IDEName` | `string` | localized `Visual Studio Code` when detected, else `""` | Same DevTools UI/actions. **A** — presentation label remains editable; executable resolution is Linux-specific. |

### 2.6 `FileTagsSettingsService` — 1 key

| JSON key / property | Type / JSON shape | Exact default | Consumer; mapping |
|---|---|---|---|
| `FileTagList` | `IList<TagViewModel>`; stored as an array under this key | Four definitions: `Home` / `#0072BD` / `f7e0e137-2eb5-4fa4-a50d-ddd65df17c34`; `Work` / `#D95319` / `c84a8131-c4de-47d9-9440-26e859d14b3d`; `Photos` / `#EDB120` / `d4b8d4bd-ceaf-4e58-ac61-a185fcf96c5d`; `Important` / `#77AC30` / `79376daf-c44a-4fe4-aa3b-8b30baea453e` | `FileTagsService`, `FileTagsManager`, file-tag menus/widgets. **A** — preserve stable tag UIDs; migrate definitions and associations to the Linux stores in §5. |

`TagViewModel` JSON field names are exactly `TagName` (name), `ColorString`
(color), and `Uid`. The getter normalizes colors through `ColorHelpers.FromHex`
and `ToString()`. `ExportSettings()` produces an object containing the single
`FileTagList` key; an invalid/missing import falls back to the built-in list.

### 2.7 `FoldersSettingsService` — 19 keys

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `ShowHiddenItems` | `bool` | `false` | `ToggleShowHiddenItemsAction`, `LocationItem`, enumerators/search. **A** — Linux hidden-marker semantics are specified in §4. |
| `ShowProtectedSystemFiles` | `bool` | `false` | `LocationItem`, Windows storage enumerator/search. **N** — Windows `System` file attribute has no generic POSIX bit; never infer “system” from a Linux path prefix. |
| `AreAlternateStreamsVisible` | `bool` | `false` | Windows enumerator, filesystem helpers, ADS action. **N** — NTFS alternate data streams are unavailable. |
| `ShowDotFiles` | `bool` | `true` | `ToggleDotFilesSettingAction`, `LocationItem`, `UniversalStorageEnumerator`. **A** — independently controls basenames beginning with `.` on Linux. This is the key explicitly blocking Module 3 hidden-entry visibility wiring. |
| `OpenFilesWithSingleClick` | `SingleClickOpenMode` | `OnlyForTouch` = 1 | Folders settings; Details/Grid/Column layout activation. **P** |
| `OpenFoldersWithSingleClick` | `SingleClickOpenMode` | `OnlyForTouch` = 1 | Folders settings; Details/Grid layout activation. **P** |
| `OpenFoldersInColumnsViewWithSingleClick` | `SingleClickOpenMode` | `Always` = 3 | Folders settings; Column layout activation. **P** — keep even though Column View is not in the current shell prototype. |
| `OpenFoldersInNewTab` | `bool` | `false` | Folders settings, `NavigationHelpers`. **P** |
| `ScrollToPreviousFolderWhenNavigatingUp` | `bool` | `true` | Folders settings, `BaseShellPage`. **P** |
| `CalculateFolderSizes` | `bool` | `false` | `UserSizeProvider`, storage enumerators. **P** |
| `ShowFileExtensions` | `bool` | `true` | `ToggleShowFileExtensionsAction`, listed items, recent files. **P** |
| `ShowThumbnails` | `bool` | `true` | `ShellViewModel`, Folders settings. **P** — thumbnail availability is a later integration capability. |
| `DeleteConfirmationPolicy` | `DeleteConfirmationPolicies` (numeric `byte` enum) | `Always` = 0 | Delete/recycle-bin/shelf actions. **P** — applies to the separate Trash vs permanent-delete operations. |
| `SelectFilesOnHover` | `bool` | `false` | `ShellViewModel`, `BaseLayoutPage`. **P** |
| `DoubleClickToGoUp` | `bool` | `true` | Folders settings; Details/Column layout. **P** |
| `ShowFileExtensionWarning` | `bool` | `true` | Folders settings, `FilesystemHelpers` rename path. **P** |
| `ShowCheckboxesWhenSelectingItems` | `bool` | `true` | `ShellViewModel`, Details layout. **P** |
| `SizeUnitFormat` | `SizeUnitTypes` (numeric enum) | `BinaryUnits` = 0 | `StringExtensions`, `ShellViewModel`, Folders settings. **P** |
| `FolderAliases` | `List<FolderAliasItem>?`; array `{ Name, Path }` | If absent/null, six localized lowercase aliases for Desktop, Documents, Downloads, Pictures, Music, Videos using `Windows.Storage.UserDataPaths.GetDefault()` | `FolderAliasHelpers`, omnibar/navigation and Folder Aliases settings. **A** — default paths come from XDG user directories; imported Windows paths remain opaque until explicitly mapped. |

`FolderAliasItem` serializes `Name` and `Path` strings. On the Windows source,
`FoldersSettingsService` performs a one-time migration from two old keys:

| Legacy JSON key | Legacy type / values | Source migration |
|---|---|---|
| `OpenItemsWithOneClick` | `bool` | `true` → `OpenFilesWithSingleClick=Always`; `false` → `Never`; then remove the old key. |
| `OpenFoldersWithOneClick` | `int`: `0=OnlyInColumnsView`, `1=Always`, `2=Never` | `0` → normal folders `Never`, Columns View `Always`; `1` → both `Always`; `2` → both `Never`; then remove the old key. Other integers are also removed by the current switch-without-default. |

These are migration inputs, not part of the 180 active-key count. A Linux
importer must recognize them before treating them as opaque unknown keys.

### 2.8 `GeneralSettingsService` — 71 keys

#### Startup, session, path and history state

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `OpenSpecificPageOnStartup` | `bool` | `false` | `GeneralViewModel`, `MainPageViewModel`. **P** |
| `OpenSpecificPageOnStartupPath` | `string` | `""` | Declared in service/interface, but no other reference consumer was found in `src/Files.App`; retain and flag as dormant. **P** |
| `ContinueLastSessionOnStartUp` | `bool` | `true` | `GeneralViewModel`, `App.xaml`, `MainPageViewModel`. **P** |
| `OpenNewTabOnStartup` | `bool` | `false` | `GeneralViewModel` / startup selection. **P** |
| `OpenTabInExistingInstance` | `bool` | `true` | General settings and `Program.cs` single-instance activation. **A** — same behavior via Linux single-instance activation; current Windows code mirrors the key in `ApplicationData.LocalSettings` for the early process decision (§3.5). |
| `TabsOnStartupList` | `List<string>?` | `null` | General settings, `MainPageViewModel`; startup paths. **A** — paths need Linux path parsing; do not rewrite `C:\...` silently. |
| `LastSessionTabList` | `List<string>?` | `null` | `AppLifecycleHelper.SaveSessionTabs`, `MainPageViewModel`. **A** — serialized navigation parameters contain paths; Linux session restore must validate paths. Excluded from Windows ZIP export. |
| `LastSessionSelectedTabIndex` | `int` | `-1` | `AppLifecycleHelper`, `MainPageViewModel`. **P** — excluded from Windows ZIP export. |
| `LastCrashedTabList` | `List<string>?` | `null` | `AppLifecycleHelper` crash-recovery loop guard. **A** — session-only; excluded from Windows ZIP export. |
| `PathHistoryList` | `List<string>?` | `null` | `NavigationToolbarViewModel`. **A** — Linux paths; excluded from Windows ZIP export. |
| `PreviousSearchQueriesList` | `List<string>?` | `null` | `NavigationToolbarViewModel`. **P** — history/privacy setting; excluded from Windows ZIP export. |
| `PreviousArchiveExtractionLocations` | `List<string>?` | `null` | Decompress action/dialog. **A** — Linux paths; excluded from Windows ZIP export. |
| `DateTimeFormat` | `DateTimeFormats` (numeric enum) | `Application` = 0 | General settings, date-time formatter and shell. **A** — Application uses app preference; System uses Linux locale/time zone; Universal uses UTC. |

The six rows explicitly called “excluded” are precisely the six keys removed by
`UserSettingsService.ExportSettings()`: `LastSessionTabList`,
`LastSessionSelectedTabIndex`, `LastCrashedTabList`, `PathHistoryList`,
`PreviousSearchQueriesList`, and `PreviousArchiveExtractionLocations`.
`TabsOnStartupList`, `OpenSpecificPageOnStartupPath`, and `UserId` are **not**
removed by that method.

#### Tabs, Home widgets, and sidebar state

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `AlwaysOpenDualPaneInNewTab` | `bool` | `false` | `GeneralViewModel`, `MainWindow`, `ShellPanesPage`. **P** |
| `AlwaysSwitchToNewlyOpenedTab` | `bool` | `false` | `GeneralViewModel`, `NavigationHelpers`. **P** |
| `ReverseTabScrollDirection` | `bool` | `false` | `GeneralViewModel`, TabBar. **P** |
| `ShowQuickAccessWidget` | `bool` | `true` | Home settings, `WidgetsHelpers`, `HomeViewModel`, Quick Access widget. **A** — Linux favorites source is specified in §3.3. |
| `ShowRecentFilesWidget` | `bool` | `true` | Home settings, `HomeViewModel`, recent-files widget. **A** — Linux recent-items provider is a desktop-integration dependency. |
| `ShowDrivesWidget` | `bool` | `true` | Home settings, `HomeViewModel`, Drives widget. **P** |
| `ShowNetworkLocationsWidget` | `bool` | `true` | Home settings, `HomeViewModel`, Network Locations widget. **A** — only when a Linux provider is present. |
| `ShowFileTagsWidget` | `bool` | `false` | Home settings, `HomeViewModel`, File Tags widget. **P** |
| `FoldersWidgetExpanded` | `bool` | `true` | `HomeViewModel`; Home folders widget expansion. **P** |
| `RecentFilesWidgetExpanded` | `bool` | `true` | `HomeViewModel`; recent widget expansion. **P** |
| `DrivesWidgetExpanded` | `bool` | `true` | `HomeViewModel`; drives widget expansion. **P** |
| `NetworkLocationsWidgetExpanded` | `bool` | `false` | `HomeViewModel`; network widget expansion. **P** |
| `FileTagsWidgetExpanded` | `bool` | `true` | `HomeViewModel`; tags widget expansion. **P** |
| `ShowPinnedSection` | `bool` | `true` | `SidebarViewModel`, `PinnedFoldersManager`, context-menu factory. **A** — controls Linux favorites visibility. |
| `ShowLibrarySection` | `bool` | `false` | `SidebarViewModel`, `MainPage.xaml`. **A** — XDG user directories / locations, not Windows `.library-ms`. |
| `ShowDrivesSection` | `bool` | `true` | `SidebarViewModel`, `MainPage.xaml`; Linux mount discovery. **P** |
| `ShowCloudDrivesSection` | `bool` | `true` | `AppLifecycleHelper`, `SidebarViewModel`; Windows cloud-provider detector. **A** — only detected Linux/GVfs providers. |
| `ShowNetworkSection` | `bool` | `true` | `SidebarViewModel`, `MainPage.xaml`. **A** — Linux network mounts/provider. |
| `ShowWslSection` | `bool` | `true` | `AppLifecycleHelper`, `SidebarViewModel`. **N** — WSL is Windows-only; preserve preference for round-trip. |
| `ShowFileTagsSection` | `bool` | `true` | `AppLifecycleHelper`, `SidebarViewModel`. **P** |
| `IsPinnedSectionExpanded` | `bool` | `true` | `SidebarViewModel.TabExpansion`. **P** |
| `IsLibrarySectionExpanded` | `bool` | `false` | Same. **P** |
| `IsDriveSectionExpanded` | `bool` | `true` | Same. **P** |
| `IsCloudDriveSectionExpanded` | `bool` | `true` | Same. **P** |
| `IsNetworkSectionExpanded` | `bool` | `false` | Same. **P** |
| `IsWslSectionExpanded` | `bool` | `false` | Same. **N** — retain but no WSL section on Omarchy. |
| `IsFileTagsSectionExpanded` | `bool` | `false` | Same. **P** |

#### Context-menu visibility and service preferences

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `ShowPinToSideBar` | `bool` | `true` | Context-menu factory, General settings, Home widgets. **A** — Linux “favorite/pin” action writes the app's ordered favorites list. |
| `ShowPinToStart` | `bool` | `true` | Context-menu factory, General settings. **N** — Windows Start-menu pin operation; do not turn it into a launcher pin silently. |
| `ShowEditTagsMenu` | `bool` | `true` | General settings, `BaseLayoutPage`. **P** |
| `ShowCompressionOptions` | `bool` | `true` | Context-menu factory, General settings. **P** — actual archive backend is Module 6. |
| `ShowFlattenOptions` | `bool` | `false` | Flatten action, Advanced/General settings. **P** |
| `ShowSendToMenu` | `bool` | `true` | Context-menu and shell-menu factories. **A** — preserve the menu preference; destination providers are Linux-specific. |
| `ShowOpenInNewTab` | `bool` | `true` | Context-menu factory, sidebar/widgets. **P** |
| `ShowOpenInNewWindow` | `bool` | `true` | Same. **P** |
| `ShowOpenInNewPane` | `bool` | `true` | Context-menu, navigation toolbar, sidebar/widgets. **P** |
| `ShowOpenTerminal` | `bool` | `true` | Context-menu, sidebar/widgets, General settings. **A** — invoke a configured/detected Linux terminal safely, not Windows Terminal. |
| `ShowCopyPath` | `bool` | `true` | Context-menu factory, General settings. **P** — Linux absolute path/URI and clipboard. |
| `ShowCreateFolderWithSelection` | `bool` | `true` | Context-menu factory, General settings. **P** |
| `ShowCreateAlternateDataStream` | `bool` | `false` | Context-menu, General settings, ADS action. **N** — no NTFS ADS. |
| `ShowCreateShortcut` | `bool` | `true` | Context-menu, General settings. **A** — if retained as an action, implement an explicit Linux link operation; never create or claim to create a Windows `.lnk`. |
| `CloseToBackground` | `bool` | `BackgroundSettings.CloseToBackgroundDefault = !IsDevEnvironment()`. `AppEnvironmentName` is replaced at release; the repository placeholder starts `cd_`, so the source/dev fallback is **false**, non-dev release default is **true**. | `App.xaml`, Advanced settings, background monitor. **A** — Linux close/background behavior depends on process policy and available tray/session integration. |
| `EnableNaturalLanguageSearch` | `bool` | `true` | `ShellViewModel`, `NavigationToolbarViewModel`, Folders settings. **P** |
| `ShowSystemTrayIcon` | `bool` | `true` | Advanced settings, `BackgroundSettingsMonitor`. **A** — show only with supported tray/status-notifier integration; retain preference when unavailable. |
| `ConflictsResolveOption` | `FileNameConflictResolveOptionType` (numeric `uint` enum) | `GenerateNewName` = 0 | `FileSystemDialogViewModel`. **P** — map choices to Linux `ConflictPolicy`; never make a value of `ReplaceExisting` implicit or weaken Module 4's no-silent-overwrite default. |
| `ArchiveFormatsOption` | `ArchiveFormats` (numeric enum) | `Zip` = 0 | `CreateArchiveDialog`. **P** — backend capability is Module 6; retain unsupported selections. |
| `ArchiveCompressionLevelsOption` | `ArchiveCompressionLevels` (numeric enum) | `Normal` = 2 | Same. **P** |
| `ArchiveSplittingSizesOption` | `ArchiveSplittingSizes` (numeric enum) | `None` = 0 | Same. **P** |
| `ArchiveDictionarySizesOption` | `ArchiveDictionarySizes` (numeric enum) | `Auto` = 0 | Same. **P** |
| `ArchiveWordSizesOption` | `ArchiveWordSizes` (numeric enum) | `Auto` = 0 | Same. **P** |
| `ShowHashesDictionary` | `Dictionary<string, bool>?` | `null` | `HashesViewModel`, hash properties. **P** |
| `UserId` | `string` | On first read, generate and persist `Guid.NewGuid().ToString()`; subsequent reads return stored GUID. | `AppLifecycleHelper`, Sentry logger, About settings. **P** — preserve imported identity; do not silently rotate it during settings migration. |
| `ShellPaneArrangementOption` | `ShellPaneArrangement` (numeric enum) | `Vertical` = 2 | Dual-pane action, General settings, `ShellPanesPage`. **P** |
| `ShowShelfPane` | `bool` | `false` | Shelf toggle action, MainPage. **P** |
| `ShowFilterHeader` | `bool` | `false` | Filter-header action, `ShellViewModel`, Modern shell. **P** |
| `EnableThumbnailCache` | `bool` | `true` | Advanced settings; thumbnail cache. **P** — cache implementation is later work. |
| `EnableSmoothScrolling` | `bool` | `true` | General settings, `AppResourcesService`. **P** |
| `ThumbnailCacheSizeLimit` | `double` (MB) | `512d` MB | Advanced settings, thumbnail cache. **P** |

### 2.9 `InfoPaneSettingsService` — 5 keys

| JSON key / property | Type | Exact default / normalization | Consumer; mapping |
|---|---|---|---|
| `IsInfoPaneEnabled` | `bool` | `false` | `InfoPaneViewModel`, `MainPage`. **P** |
| `HorizontalSizePx` | `double` | `300d`; getter and setter clamp to at least `100d` | `MainPage.xaml.cs` pane row definition. **A** — treat as logical Qt units. |
| `VerticalSizePx` | `double` | `250d`; getter and setter clamp to at least `100d` | `MainPage.xaml.cs` pane column definition. **A** — treat as logical Qt units. |
| `MediaVolume` | `double` | `1d`; getter and setter clamp to `[0,1]` | `MediaPreview`. **P** |
| `SelectedTab` | `InfoPaneTabs` (numeric enum) | `Details` = 0 | Info-pane actions/view. **P** |

### 2.10 `LayoutSettingsService` — 48 keys

These are global defaults. Per-folder overrides are separate records in §3.2.
The Layout settings page, `LayoutPreferencesItem` / `LayoutPreferencesManager`,
`ColumnsViewModel`, `DetailsLayoutPage`, and `LayoutSizeKindHelper` consume these
keys. **This is the settings group that unblocks Module 3 `SortOptions`,
grouping, and folder grouping toggles.**

| JSON key / property | Type | Exact default | Consumer; mapping |
|---|---|---|---|
| `SyncFolderPreferencesAcrossDirectories` | `bool` | `false` | Layout settings, `LayoutPreferencesManager`, `ShellViewModel`. **P** |
| `DefaultLayoutMode` | `FolderLayoutModes` (numeric enum) | `Adaptive` = 5 | Layout settings, layout manager. **P** |
| `DefaultSortOption` | `SortOption` (numeric enum) | `Name` = 0 | Layout settings, `LayoutPreferencesItem`, sort helper. **P** — direct Module 3 `SortOptions` input. |
| `DefaultSortColumnId` | `string` | `""` | Layout settings / custom-property sort. **A** — Windows property IDs need a Linux property-ID adapter. |
| `DefaultDirectorySortDirection` | `SortDirection` (numeric enum) | `Ascending` = 0 | Layout settings, `LayoutPreferencesItem`, sort helper. **P** |
| `DefaultSortDirectoriesAlongsideFiles` | `bool` | `false` | Layout settings, `LayoutPreferencesManager`, sort grouping. **P** — Module 3 grouping input. |
| `DefaultSortFilesFirst` | `bool` | `false` | Same. **P** — Module 3 grouping input. |
| `DefaultGroupOption` | `GroupOption` (numeric enum) | `None` = 0 | Layout settings, `LayoutPreferencesItem`, `GroupingHelper`. **P** — direct Module 3 grouping input. |
| `DefaultGroupColumnId` | `string` | `""` | Layout settings / custom-property grouping. **A** — map property IDs only when a Linux provider exists. |
| `DefaultDirectoryGroupDirection` | `SortDirection` (numeric enum) | `Ascending` = 0 | Layout settings, `LayoutPreferencesItem`, grouping. **P** |
| `DefaultGroupByDateUnit` | `GroupByDateUnit` (numeric enum) | `Year` = 0 | Layout settings, `LayoutPreferencesItem`, grouping. **P** |
| `GitStatusColumnWidth` | `double` | `80d`; setter writes only while `ShowGitStatusColumn` is true | Details columns / Layout settings. **P** — Git provider is later integration. |
| `GitLastCommitDateColumnWidth` | `double` | `140d`; setter guarded by `ShowGitLastCommitDateColumn` | Same. **P** |
| `GitLastCommitMessageColumnWidth` | `double` | `140d`; setter guarded by `ShowGitLastCommitMessageColumn` | Same. **P** |
| `GitCommitAuthorColumnWidth` | `double` | `140d`; setter guarded by `ShowGitCommitAuthorColumn` | Same. **P** |
| `GitLastCommitShaColumnWidth` | `double` | `80d`; setter guarded by `ShowGitLastCommitShaColumn` | Same. **P** |
| `TagColumnWidth` | `double` | `140d`; setter guarded by `ShowFileTagColumn` | Same. **P** |
| `NameColumnWidth` | `double` | `240d`; setter unguarded | Same. **P** |
| `ColumnOrder` | `List<string>?` | `null` | `ColumnsViewModel`, Layout settings, details layout. **A** — keep identifiers and map only known Windows column IDs. |
| `DefaultPropertyColumns` | `List<string>?` | `null`; entries may be `id` or `id|width` using invariant-culture width | Layout settings, `LayoutPreferencesItem`, Details columns. **A** — `System.*` shell-property IDs are not Linux metadata IDs; preserve unmapped values. |
| `DateModifiedColumnWidth` | `double` | `200d`; setter guarded by `ShowDateColumn` | Details columns. **P** |
| `TypeColumnWidth` | `double` | `140d`; setter guarded by `ShowTypeColumn` | Details columns. **P** |
| `DateCreatedColumnWidth` | `double` | `200d`; setter guarded by `ShowDateCreatedColumn` | Details columns. **A** — creation/birth time availability varies by filesystem. |
| `SizeColumnWidth` | `double` | `100d`; setter guarded by `ShowSizeColumn` | Details columns. **P** |
| `DateDeletedColumnWidth` | `double` | `200d`; setter guarded by `ShowDateDeletedColumn` | Recycle-bin/Details columns. **A** — use freedesktop Trash metadata if exposed. |
| `PathColumnWidth` | `double` | `200d`; setter guarded by `ShowPathColumn` | Details columns. **P** |
| `OriginalPathColumnWidth` | `double` | `200d`; setter guarded by `ShowOriginalPathColumn` | Recycle-bin/Details columns. **A** — Trash metadata. |
| `SyncStatusColumnWidth` | `double` | `50d`; setter guarded by `ShowSyncStatusColumn` | Cloud/sync Details column. **A** — only when a Linux provider reports sync state. |
| `ShowDateColumn` | `bool` | `true` | Layout settings, `LayoutPreferencesItem`, Details layout. **P** |
| `ShowDateCreatedColumn` | `bool` | `false` | Same. **A** — optional Linux birth-time column. |
| `ShowTypeColumn` | `bool` | `true` | Same; Module 6 MIME/archive classification supplies type. **P** |
| `ShowSizeColumn` | `bool` | `true` | Same. **P** |
| `ShowGitStatusColumn` | `bool` | `false` | Details columns, Git status feature. **P** — provider later. |
| `ShowGitLastCommitDateColumn` | `bool` | `false` | Details columns, Git provider. **P** |
| `ShowGitLastCommitMessageColumn` | `bool` | `false` | Same. **P** |
| `ShowGitCommitAuthorColumn` | `bool` | `false` | Same. **P** |
| `ShowGitLastCommitShaColumn` | `bool` | `false` | Same. **P** |
| `ShowFileTagColumn` | `bool` | `true` | Details columns, file tags. **P** |
| `ShowDateDeletedColumn` | `bool` | `true` | Recycle-bin Details. **A** — available only for Trash entries with deletion metadata. |
| `ShowPathColumn` | `bool` | `true` | Details columns/search. **P** |
| `ShowOriginalPathColumn` | `bool` | `true` | Trash Details. **A** — freedesktop Trash metadata. |
| `ShowSyncStatusColumn` | `bool` | `true` | Cloud/sync Details. **A** — only when supported. |
| `AutoSizeColumnsInDetailsLayout` | `bool` | `false` | Layout settings, `DetailsLayoutPage`. **P** |
| `DetailsViewSize` | `DetailsViewSizeKind` (numeric enum) | `Small` = 2 | Layout actions, `LayoutSizeKindHelper`. **P** |
| `ListViewSize` | `ListViewSizeKind` (numeric enum) | `Small` = 2 | Same. **P** |
| `CardsViewSize` | `CardsViewSizeKind` (numeric enum) | `Small` = 1 | Same. **P** |
| `GridViewSize` | `GridViewSizeKind` (numeric enum) | `Large` = 8 | Same. **P** |
| `ColumnsViewSize` | `ColumnsViewSizeKind` (numeric enum) | `Small` = 2 | Same; preserve even before Columns View is implemented. **P** |

### 2.11 Enum domains and serialized numeric values

All enum-typed JSON values are integers. Preserve unknown integer values rather
than coercing them to zero. The service defaults above use these source domains:

| Enum | Values (name = integer) |
|---|---|
| `DateTimeFormats` | `Application=0`, `System=1`, `Universal=2` |
| `SingleClickOpenMode` | `Never=0`, `OnlyForTouch=1`, `OnlyForMouse=2`, `Always=3` |
| `SizeUnitTypes` | `BinaryUnits=0`, `DecimalUnits=1` |
| `OpenInIDEOption` | `GitRepos=0`, `AllLocations=1` |
| `BackdropMaterialType` | `Solid=0`, `Mica=1`, `MicaAlt=2`, `Acrylic=3`, `ThinAcrylic=4` |
| `StatusCenterVisibility` | `Always=0`, `DuringOngoingFileOperations=1` |
| `StatusBarItemCountFormat` | `Total=0`, `FilesAndFolders=1` |
| `InfoPaneTabs` | `Details=0`, `Preview=1` |
| `FolderLayoutModes` | `DetailsView=0`, `ListView=1`, `CardsView=2`, `ColumnView=3`, `GridView=4`, `Adaptive=5` |
| `SortOption` | `Name=0`, `DateModified=1`, `DateCreated=2`, `Size=3`, `FileType=4`, `SyncStatus=5`, `FileTag=6`, `OriginalFolder=7`, `DateDeleted=8`, `Path=9`, `Property=10` |
| `SortDirection` | `Ascending=0`, `Descending=1` |
| `GroupOption` | `None=0`, `Name=1`, `DateModified=2`, `DateCreated=3`, `Size=4`, `FileType=5`, `SyncStatus=6`, `FileTag=7`, `OriginalFolder=8`, `DateDeleted=9`, `FolderPath=10`, `Property=11` |
| `GroupByDateUnit` | `Year=0`, `Month=1`, `Day=2` |
| `DetailsViewSizeKind`, `ListViewSizeKind`, `ColumnsViewSizeKind` | `Compact=1`, `Small=2`, `Medium=3`, `Large=4`, `ExtraLarge=5` |
| `CardsViewSizeKind` | `Small=1`, `Medium=2`, `Large=3`, `ExtraLarge=4` |
| `GridViewSizeKind` | `Small=1`, `Medium=2`, `Three=3`, `Four=4`, `Five=5`, `Six=6`, `Seven=7`, `Large=8`, `Nine=9`, `Ten=10`, `Eleven=11`, `ExtraLarge=12` |
| `DeleteConfirmationPolicies` (`byte`) | `Always=0`, `PermanentOnly=1`, `Never=2` |
| `FileNameConflictResolveOptionType` (`uint`) | `GenerateNewName=0`, `ReplaceExisting=1`, `Skip=2`, `None=4` |
| `ArchiveFormats` | `Zip=0`, `SevenZip=1`, `Tar=2`, `GZip=3` |
| `ArchiveCompressionLevels` | `Ultra=0`, `High=1`, `Normal=2`, `Low=3`, `Fast=4`, `None=5` |
| `ArchiveSplittingSizes` | `None=0`, `Mo10=1`, `Mo100=2`, `Mo1024=3`, `Mo2048=4`, `Mo5120=5`, `Fat4092=6`, `Cd650=7`, `Cd700=8`, `Dvd4480=9`, `Dvd8128=10`, `Bd23040=11` |
| `ArchiveDictionarySizes` | `Auto=0`, `Kb64=1`, `Kb256=2`, `Mb1=3`, `Mb2=4`, `Mb4=5`, `Mb8=6`, `Mb16=7`, `Mb32=8`, `Mb64=9`, `Mb128=10`, `Mb256=11`, `Mb512=12`, `Mb1024=13` |
| `ArchiveWordSizes` | `Auto=0`, `Fb8=1`, `Fb16=2`, `Fb32=3`, `Fb64=4`, `Fb128=5`, `Fb256=6`, `Fb273=7` |
| `ShellPaneArrangement` | `None=0`, `Horizontal=1`, `Vertical=2` |
| WinUI `Stretch` | `None=0`, `Fill=1`, `Uniform=2`, `UniformToFill=3` |
| WinUI `VerticalAlignment` / `HorizontalAlignment` | Vertical: `Top=0`, `Center=1`, `Bottom=2`, `Stretch=3`; Horizontal: `Left=0`, `Center=1`, `Right=2`, `Stretch=3` |
| `ElementTheme` names in `AppThemeMode` | String values `Default`, `Light`, `Dark` (not a JSON enum number in this service). |

---

## 3. Additional persisted state outside the service-key catalog

### 3.1 Per-folder `LayoutPreferencesItem` and Windows Registry store

`LayoutPreferencesItem` is a per-folder record, not a top-level setting key. Its
serialized properties are:

- `ColumnsViewModel` — an object whose persisted `Columns` property is a string
  array of `columnId|width|visible` entries and whose persisted `ColumnOrder`
  property is a string array. Computed/accessor properties such as
  `OrderedColumns`, `PropertyColumnIds`, `AllColumnIds`, and `LayoutVersion`
  are `[JsonIgnore]`. Legacy per-column object fields are accepted by
  JSON-annotated setters.
- `SortDirectoriesAlongsideFiles` (`bool`), `SortFilesFirst` (`bool`),
  `IsAdaptiveLayoutOverridden` (`bool`), `LayoutMode` (`FolderLayoutModes`),
  `DirectorySortOption` (`SortOption`), `DirectorySortPropertyId` (`string`),
  `DirectorySortDirection` (`SortDirection`),
  `DirectoryGroupDirection` (`SortDirection`),
  `DirectoryGroupOption` (`GroupOption`), `DirectoryGroupPropertyId` (`string`),
  and `DirectoryGroupByDateUnit` (`GroupByDateUnit`).

The item constructor seeds its layout/sort/group/column values from
`LayoutSettingsService`; the exact initial values are:

| Per-folder field | Constructor value |
|---|---|
| `LayoutMode` | `DetailsView` when global `DefaultLayoutMode=Adaptive`; otherwise the global `DefaultLayoutMode`. |
| `IsAdaptiveLayoutOverridden` | `false` when the global mode is `Adaptive`; otherwise `true`. |
| `DirectorySortOption`, `DirectorySortPropertyId`, `DirectorySortDirection` | `DefaultSortOption` (`Name`), `DefaultSortColumnId` (`""`), and `DefaultDirectorySortDirection` (`Ascending`). |
| `DirectoryGroupOption`, `DirectoryGroupPropertyId`, `DirectoryGroupDirection`, `DirectoryGroupByDateUnit` | `DefaultGroupOption` (`None`), `DefaultGroupColumnId` (`""`), `DefaultDirectoryGroupDirection` (`Ascending`), and `DefaultGroupByDateUnit` (`Year`). |
| `SortDirectoriesAlongsideFiles`, `SortFilesFirst` | `DefaultSortDirectoriesAlongsideFiles` (`false`) and `DefaultSortFilesFirst` (`false`). |
| `ColumnsViewModel` | Built-in `DetailsLayoutColumnDefinitions` then the global visibility/width settings. Icon and Name are visible; global defaults show Date modified, Type, Size, Tag, Date deleted, Path, Original path, and Sync status; Date created and all Git columns are hidden. Built-in default widths are Icon 24, Name 240, Git Status 80, Git date/message/author 140 each, Git SHA 80, Tag 140, Path/OriginalPath/DateDeleted/DateModified/DateCreated 200 each, Type 140, Size 100, Status 50 logical-reference pixels. Optional property columns start at 150 unless `DefaultPropertyColumns` supplies an `id|width`. |

`ColumnsViewModel.Columns` serializes every built-in non-Icon column's
`id|width|visible` even when hidden; property columns are materialized only
when visible. Its `ColumnOrder` defaults to an empty string array. Legacy
pre-`Columns` JSON setters accept `IconColumn`, `NameColumn`, `GitStatusColumn`,
`GitLastCommitDateColumn`, `GitLastCommitMessageColumn`, `GitCommitAuthorColumn`,
`GitLastCommitShaColumn`, `TagColumn`, `PathColumn`, `OriginalPathColumn`,
`DateDeletedColumn`, `DateModifiedColumn`, `DateCreatedColumn`, `ItemTypeColumn`,
`SizeColumn`, and `StatusColumn`; the current writer emits `Columns` and
`ColumnOrder` instead. Global width setters (except `NameColumnWidth`) write
only while their corresponding global Show-column setting is enabled; the
per-folder `Columns` array still stores built-in widths when hidden.

Per-folder **view size is not in `LayoutPreferencesItem`**; the five view-size
values are global keys in `LayoutSettingsService`.

Windows persistence and lookup observed in `LayoutPreferencesDatabase.cs` and
`LayoutPreferencesManager.cs`:

1. Registry root is
   `HKCU\Software\Files Community\<Package.Current.Id.Name>\v1\LayoutPreferences`.
2. Each entry stores `FilePath`, optional `Frn` (64-bit file reference number),
   and `LayoutPreferencesManager` (the `LayoutPreferencesItem`). It indexes the
   same record by path and, when available, by `FRN/<number>`.
3. Lookup checks path first, then FRN. A path hit refreshes its FRN; an FRN hit
   refreshes its path. The path is the fallback when no FRN is available.
4. When `SyncFolderPreferencesAcrossDirectories` is enabled, per-folder
   database entries are bypassed and global preferences seed the folder.
   Otherwise a stored folder item wins; absent entries fall back to defaults.
   Downloads default to `GroupOption.DateCreated`, descending, by year;
   Windows Libraries default to `GroupOption.FolderPath`; ordinary folders use
   global defaults / adaptive layout rules. The Recycle Bin disallows Column
   View and falls back to Details.
5. A saved preference equal to the constructed defaults is not inserted.
6. Export serializes path-indexed items to a JSON array; FRN index keys are
   skipped so records are not duplicated. Import deletes the existing Registry
   subtree before writing the imported array; the reference shows no rollback.
7. A legacy NTFS ADS named `:files_layoutmode` contains a JSON
   `LayoutPreferencesItem`. The source reads it only after the normal database
   lookup; it copies the item to the Registry database and deletes the ADS only
   if the database save succeeds.

This store is not SQLite despite its settings-archive entry name
`user_settings.db`.

### 3.2 File tags: definitions, per-file association, and ADS

There are three different tag stores in the Windows reference:

1. **Definitions:** `filetags.json`, key `FileTagList`, `TagViewModel[]` with
   explicit fields `TagName`, `ColorString`, `Uid`.
2. **Per-file index:** `FileTagsDatabase` delegates to `FileTagRegistryStore` at
   `HKCU\Software\Files Community\<PackageId>\v1\FileTags`. Each
   `TaggedFile` is `{ Frn: ulong?, FilePath: string, Tags: string[] }`. The
   Registry store indexes by path and optional `FRN/<number>`, checks path
   first then FRN, refreshes the other identity when found, and exports a JSON
   array of these records. Import replaces the Registry subtree.
3. **Per-file NTFS stream:** `FileTagsHelper.ReadFileTag/WriteFileTagAsync`
   accesses `<filePath>:files`; the stream is a comma-separated list of tag
   UIDs and is deleted when the tag array becomes empty. The helper restores the
   file's modified time after writing the stream. This is independent of the
   Registry database; `filetags.db` in the settings ZIP is the JSON export of
   the registry index, not the ADS stream contents.

File tag definitions, the path/FRN index, and ADS values have separate failure
and migration behavior. Never infer that a successful tag-list import migrated
every file's tag metadata.

### 3.3 Pins, libraries, recent items, and Jump Lists

- `PinnedFoldersManager.PinnedFolders` is an in-memory list populated from the
  Windows Quick Access / Explorer Home API (`System.Home.IsPinned`); the source
  of truth is the Windows shell, not `user_settings.json` or a Files-owned
  serialized list. `ShowPinnedSection`, `IsPinnedSectionExpanded`, and
  `ShowPinToSideBar` are app preferences, distinct from the pin list.
- Windows Libraries are shell objects (`.library-ms`/Shell library APIs), not
  the app's persisted settings. The Linux equivalent should be XDG user
  directories and app-owned favorites, not an attempted Registry import.
- `WindowsRecentItemsService` calls `SHAddToRecentDocs`; server
  `LocationCatalog` reads Windows shell recent files/folders. The displayed
  recent collections are in memory/cache (source cache window is five minutes,
  list cap 20), not the settings JSON.
- `JumpListCatalog` reads/writes Windows taskbar Jump Lists with pinned and
  recent groups. This is Windows shell state, not a key in the settings files.
  Linux recent-documents / desktop-menu support is an optional Module 6
  integration; it is not an app-private Jump List database.

### 3.4 Themes and background assets

`AppearanceSettingsService` persists color strings, theme name, font name,
backdrop enum, image path, fit/opacity/alignment, toolbar customizations. Built-
in theme resources are declared in `AppThemeResourceFactory`; no separate
user-theme database or theme archive was found. `AppearanceViewModel` stores the
selected source file path, while `MainPageViewModel` opens that path as an image.
The current ZIP export includes the path string in `user_settings.json` but does
not include/copy the image file. A Linux archive should bundle only assets that
the user has explicitly selected as app theme assets, with a size limit and
safe archive-path validation.

### 3.5 Other `ApplicationData.LocalSettings` values

These values are outside the JSON service keys and are not in the settings ZIP.

| LocalSettings container/key | Type / observed default | Source use | Linux treatment |
|---|---|---|---|
| `OpenTabInExistingInstance` (root value) | `bool`, early-launch fallback `true` | `Program.Main` reads before normal settings services start; `GeneralViewModel` mirrors writes | **A** — one Linux source of truth must drive single-instance activation and the settings UI; avoid two divergent copies. |
| `LastLaunchCwd` (root value) | `string`, falls back to process `Environment.CurrentDirectory`; consumed value is removed | `Program.Main` writes it and `ConsumeLaunchCwd()` reads/removes it | Transient launch handoff, not user preference; use argv/IPC in Linux. |
| `FilesTabViewItemDropHandled` (root value) | `bool`; written during a tab drag/drop and removed after handling | `TabBar.xaml.cs`, `ShellPanesPage.xaml.cs` | Transient drag state; do not migrate to durable settings. |
| `ActiveSessionTimeSeconds` (root value) | `double`, missing value treated as `0d` | `ActiveSessionTracker` increments on deactivation, reports to Sentry, then removes | Telemetry/session metric; separate from preferences and settings export. |
| `ActiveSessionStretchCount` (root value) | `int`, missing value treated as `0` | Same tracker; reported and removed with active time | Telemetry/session metric; separate from preferences and export. |
| `Files/MainWindowPlacementData` | Base64 `string` containing a binary monitor list and Win32 `WINDOWPLACEMENT`; written only because `MainWindow` sets `PersistPlacement=true` | `WindowEx` saves on close, restores on first show only when the monitor layout still matches; reads legacy `WinUIEx/WindowPersistance_FilesMainWindow`, then writes the `Files` container and removes the old container | Store Qt main-window geometry/maximized state in a separate `window_state.json` using logical coordinates and safe-screen clamping. Do not import Windows monitor coordinates or the opaque binary blob; this state is not part of the current settings ZIP. |

### 3.6 Settings archive observed in `AdvancedViewModel`

Windows ZIP export/import handles exactly these four entries:

| ZIP entry | Current content | Current operation |
|---|---|---|
| `user_settings.json` | Flat `user_settings.json` object, except the six session/history keys removed by `UserSettingsService.ExportSettings()` | User settings import replaces the settings database through `ImportSettings`. |
| `filetags.json` | `FileTagList` tag definitions | Imported through `FileTagsSettingsService`. |
| `filetags.db` | UTF-8 JSON array exported by `FileTagsDatabase.Export()` (`TaggedFile` path/FRN/tag-ID rows) | Imported into the per-file tag Registry store. It is not SQLite. |
| `user_settings.db` | UTF-8 JSON array exported by `LayoutPreferencesDatabase.Export()` | Imported into the per-folder layout Registry store. It is not SQLite. |

Import calls these stores sequentially. The source catches and reports a later
failure but shows no cross-file transaction or rollback; earlier stores may
already have changed. It does not package user files, ADS, a background image,
Quick Access pins, recent-items shell state, or Jump Lists.

---

## 4. Windows-to-Linux applicability and path/hidden-data mapping

### 4.1 Explicit Linux mappings

- **`ShowDotFiles` vs `ShowHiddenItems`:** keep them separate. `ShowDotFiles`
  controls names beginning with `.` (default `true`, matching the source's
  separate “dot files” preference). `ShowHiddenItems` controls entries marked
  hidden by an explicit Linux hidden marker (for example, a containing
  directory's `.hidden` list or an app/provider hidden flag) and defaults to
  `false`. It does **not** hide dot-prefixed names, infer Windows `Hidden` or
  `System` bits, or use Unix read-only permissions as hidden state. Hidden
  toggles belong above `src/fs/`, whose invariant is to enumerate dotfiles and
  never filter entries.
- **`ShowProtectedSystemFiles`:** there is no generic POSIX equivalent of the
  Windows `System` attribute. Keep this value for round-trip and do not hide
  `/etc`, `/usr`, or other paths by guessed prefix. Any future protected-file
  UI must use an explicit provider policy and capability checks.
- **`AreAlternateStreamsVisible` / `ShowCreateAlternateDataStream`:** NTFS ADS
  names such as `:files` have no direct Linux equivalent. New Linux code must
  not parse `:` as a stream delimiter or attempt to synthesize NTFS streams.
  The Linux file-tag migration is a separate storage decision (§5).
- **Per-folder identity:** replace Windows `(FilePath, FRN)` with an exact,
  case-sensitive normalized absolute Linux path plus optional `(st_dev, st_ino)`
  identity. Store both `lastKnownPath` and the identity. Use the identity to
  follow an observed same-filesystem rename only when identity is verified; use
  the exact path when identity is unavailable or stale. Never case-fold Linux
  paths, conflate different mounts, or apply a stale inode to a new file. For
  portable archives, path is the fallback; do not invent `C:\` → `/run/media/...`
  mappings.
- **Per-file tags:** keep stable tag UIDs. Prefer a Linux `user.*` xattr for
  tags to travel with a file where the filesystem supports user xattrs; keep a
  per-user JSON index fallback under XDG data keyed by exact path plus
  `(st_dev, st_ino)` when xattrs are unavailable. Treat inode identity as
  filesystem-local and potentially reusable; validate before reattaching a
  record. Preserve Windows path/FRN rows as dormant import data when there is
  no safe path mapping, and never delete NTFS ADS from an archive import.
- **Folder aliases:** resolve Desktop/Documents/Downloads/Pictures/Music/Videos
  from XDG user directories with a deterministic home-directory fallback. Keep
  alias display names separate from path identity. No Windows Known Folder
  path is guessed or rewritten.
- **Startup and recent session paths:** Linux path values remain case-sensitive
  POSIX paths. Windows drive paths and shell navigation IDs are retained as
  unknown/legacy values and reported as unresolved; don't silently convert
  separators or drive letters.
- **Pins and libraries:** the application should own a stable ordered favorites
  list on Linux. Do not attempt to recreate Windows Quick Access or `.library-ms`
  Registry/Shell state. XDG user directories can populate the analogous
  built-in locations, and app favorites are stored separately.
- **Open in existing instance:** the UI preference remains portable, but its
  implementation becomes the Linux single-instance/IPC activation path. Early
  command-line activation must consult the same typed setting store, not a
  second stale mirror.
- **`CloseToBackground` / `ShowSystemTrayIcon`:** preserve values but honor the
  Linux session's actual tray/status-notifier capabilities and process policy.
  An unavailable tray must not make a hidden process unreachable; never claim
  that Wayland tray behavior was verified in this slice.
- **Window material, font, image paths:** store the original appearance request;
  map Mica/Acrylic to an available Linux rendering option (solid fallback is
  valid), use installed Linux font families, and resolve/copy chosen background
  assets through XDG data. Unsupported values stay saved and produce a
  structured diagnostic rather than being reset.
- **Linux-only external integrations:** cloud/network locations, archive
  backends, terminal launching, Trash metadata, Git columns, thumbnails, and
  recent documents have provider/capability dependencies. Keep preferences and
  unknown values, but expose an action only when its Linux provider supports it.
  This slice does not implement those providers.

### 4.2 Windows-only / not-applicable ledger

The following are not Linux settings databases and must not be emulated through
Registry APIs: Windows Registry roots, Explorer Home/Quick Access pins,
`.library-ms`, WSL distro discovery, Windows Start-menu pinning, Windows Jump
Lists, Windows recent-docs shell namespace, Store update state, Win32 context
menu/shell extensions, default-file-manager Registry switches, `.lnk` metadata,
NTFS ADS, WinUI Mica/Acrylic, and Windows Shell `System.*` property IDs. Their
related preference keys are marked **A** or **N** in §2. Retain unknown/legacy
JSON members on import/export. An N/A value is dormant data, not a deletion
instruction. The Windows “set as default file manager” probe in
`AdvancedViewModel` is a computed Registry state, not a JSON settings key; any
Linux equivalent must use an explicit, user-consented XDG `inode/directory`
association through supported desktop mechanisms. Likewise, a considered
symlink, launcher favorite, or recent-document provider needs its own Linux
semantics and Module 6/7 acceptance tests.

---

## 5. Linux storage, atomicity, schema, recovery, and archive contract

This was the proposed implementation contract when the inventory was written.
It is now implemented through Module 5 slices 2–4 in the linked slice reports,
but has **not** been tested against real user directories or an Omarchy session.
The headless archive importer requires startup recovery before stores are read;
the prototype shell does not call it. Selected theme-asset installation remains
outside the JSON persistence importer.

### 5.1 Injectable roots and exact layout

Introduce a value type (for example, `SettingsRoots`) injected into every store.
Production defaults resolve absolute XDG locations; tests/prototype must pass
explicit disposable roots and must not fall through to the real home directory.

- Config root: absolute `$XDG_CONFIG_HOME`, or `$HOME/.config` when unset.
- Data root: absolute `$XDG_DATA_HOME`, or `$HOME/.local/share` when unset.
- Cache root: absolute `$XDG_CACHE_HOME`, or `$HOME/.cache` when unset.
- A set-but-relative XDG variable is invalid: return a structured path
  diagnostic and fail closed rather than writing relative to the process CWD.
- The constructor override takes explicit config/data/cache roots and bypasses
  all XDG/home lookup. `linux/src/main.cpp` and every test that constructs a
  settings store must pass a `QTemporaryDir`-backed override. Never add tests
  that inspect or write the real home/config/data directories.

Exact application layout:

```text
${XDG_CONFIG_HOME}/files/
  user_settings.json             # the 9 shared-context services
  filetags.json                  # tag definitions (FileTagList)
  layout_preferences.json        # per-folder layout records
  window_state.json              # main-window geometry/state; not settings-export data
  backups/                       # corrupt/pre-migration/pre-import copies
  transactions/                  # durable multi-file import journal/staging

${XDG_DATA_HOME}/files/
  file_tags.json                 # fallback per-file tag index (xattr unavailable)
  pinned_folders.json            # ordered app-owned favorites
  backgrounds/<sha256>.<ext>     # copied user-selected background assets
  themes/<theme-id>/theme.json   # future user-authored theme bundle/assets

${XDG_CACHE_HOME}/files/
  thumbnails/                    # rebuildable cache only; not settings/export
```

Native JSON names keep the historical `user_settings.json` and `filetags.json`
where useful. The historical archive member `user_settings.db` remains a ZIP
compatibility name only; Linux's native layout store is JSON, not SQLite. All
paths above are relative to the injected roots when overridden.

Application subdirectories should be created with owner-only permissions
(`0700`) and settings/data files with `0600`, respecting the process umask and
not following symlinks in store-controlled paths. No cache or log should be
placed in the config directory.

### 5.2 Native JSON and schema versions

- `user_settings.json` is a flat object for compatibility with the C# reference.
  Add a reserved top-level integer `"$schemaVersion": 1`; all settings remain
  top-level property-name keys. `$schemaVersion` is not a service property.
- `filetags.json` uses the same `"$schemaVersion"` convention plus
  `FileTagList`.
- `layout_preferences.json` is an object with `$schemaVersion` and an `entries`
  array. Each entry carries `lastKnownPath`, optional device/inode identity,
  and the serialized preference item.
- `file_tags.json` is an object with `$schemaVersion` and fallback per-file
  association records (path, optional validated identity, stable tag UIDs).
  `pinned_folders.json` is an object with `$schemaVersion` and an ordered array
  of path entries. `window_state.json` is separately versioned and stores Qt
  logical geometry plus the last normal/maximized state; validate/clamp the
  restored rectangle against current screens instead of carrying over Win32
  monitor IDs or device-pixel coordinates.
- Missing `$schemaVersion` means legacy version 0 (the existing flat user JSON
  or the corresponding existing JSON array). Upgrade by an idempotent,
  explicit migration. Keep every unknown top-level member and unknown record
  field unchanged. Do not silently coerce an unknown enum integer to zero.
- If a store declares a schema version newer than the implementation supports,
  refuse writes/migration and preserve the file unchanged; do not downgrade it.
  A malformed/negative version is a recoverable schema error, not an implicit
  version-0 file.
- Defaults are supplied at read time. Do not eagerly write every default on
  first launch. A default is written only as part of an explicit setting change
  or an explicit, backed-up migration.

### 5.3 Atomic write and process coordination

For every JSON replacement:

1. Acquire a per-store process lock (e.g. `QLockFile` with a bounded timeout) so
   read/modify/write cannot lose concurrent settings updates.
2. Create a unique sibling temporary file in the same directory with
   exclusive-create/no-follow flags and mode `0600`.
3. Serialize UTF-8 JSON, loop until all bytes are written, call `fsync(fd)`, and
   close the file. On any failure, remove only the temporary file and leave the
   current file untouched.
4. Atomically `rename(2)` the sibling temporary file over the destination.
5. `fsync` the containing directory so the rename is durable.
6. Re-read/merge under the lock before writing; preserve unknown members and
   other keys not being changed. Retain pending changes on write failure and
   return a structured error; don't report a failed write as success.

Per-file rename is atomic; a four-member settings archive is not automatically
a single POSIX transaction. Import must validate and stage all members first,
write a durable journal in `transactions/`, retain pre-import backups, commit
members under ordered locks, then remove the journal only after directory
`fsync`s. On next launch, recover an interrupted transaction by deterministic
roll-forward or rollback from its journal/backups; never expose a half-import as
successful.

### 5.4 Corrupt JSON and recoverable migration

- Malformed JSON, a non-object root for an object store, or an invalid schema
  version produces a structured diagnostic containing store path, parse/schema
  category and offset when available, backup path (if created), and recovery
  action. A future but valid version is handled by §5.2's read-only rule, not
  downgraded as corruption.
- Preserve the exact corrupt bytes as a unique timestamped backup such as
  `backups/user_settings.json.corrupt-YYYYMMDDTHHMMSSZ-<pid>.bak`; `fsync` the
  backup and its directory. If the backup cannot be written, keep the store
  read-only rather than overwriting the only copy.
- Continue with in-memory defaults so the UI may start, but do not silently
  replace the corrupt store during startup. A later explicit user edit or
  migration may write a new valid file only after the backup is confirmed.
- Before schema migration, create a timestamped `pre-vN` backup; migrations are
  idempotent, keyed by version, and never remove unknown values. Legacy
  `OpenItemsWithOneClick` / `OpenFoldersWithOneClick` are translated using
  §2.7's exact mapping before retiring those keys.
- A typed-value mismatch returns the consumer's default and a diagnostic while
  retaining the original raw JSON token until the user changes/repairs that key.

### 5.5 Import/export archive boundary

Use a ZIP with a versioned `manifest.json` (archive format/version, app version,
member names, byte lengths and hashes). Continue to recognize the four Windows
member names for compatibility:

- `user_settings.json` → shared user settings, excluding the same six
  session/history keys by default;
- `filetags.json` → definitions;
- `filetags.db` → UTF-8 JSON `TaggedFile` array / Linux tag association import
  data, not a SQLite database;
- `user_settings.db` → UTF-8 JSON layout-preference array, not SQLite.

Linux export may add `pinned_folders.json` and selected theme asset members
under a namespaced archive directory. Include only app-selected theme assets,
not arbitrary file contents, XDG recents, telemetry/session metrics, caches, or
unrelated user data. Manifest/path validation must reject absolute paths,
`..`, duplicate names, symlinks, oversized entries, hash mismatches, and
unrecognized executables before extraction.

Import parses and validates every member before changing any store. Default
import merges keys/records present in the archive and retains existing unknown
keys/records that the archive does not mention. An explicit replace operation
may replace a named store only after a recoverable pre-import backup and a clear
user action. Unknown incoming JSON members are kept as opaque values. A Windows
path, Shell ID, FRN, or ADS reference that has no safe Linux mapping is retained
as dormant import data and surfaced in diagnostics; no path translation is
guessed. The archive contains settings/metadata, not file bytes or NTFS streams.

---

## 6. Slice plan after this inventory

**Current status (2026-12-09):** slices 2–4 have implementation reports;
Module 5 persistence is implemented. Slice 4 adds a bounded ZIP reader/writer
and durable roll-forward transaction. Native CTest is 12/13 due solely to the
static no-ICU collation limitation; the ICU re-check is 13/13 and the affected
settings tests pass ASan/UBSan/LSan. See
`docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md` for the full verification record and
open limitations.

| Slice | Bounded implementation | Exit criteria |
|---|---|---|
| **2 — Qt Core settings store** | Add injected XDG/root paths; flat typed JSON object with version metadata and unknown-value preservation; defaults for the common property types; per-store locking; temp + `fsync` + descriptor-relative rename + directory `fsync`; corrupt-file backups/diagnostics; schema-v0 handling; headless tests using only `QTemporaryDir`. No Settings UI. | Unit tests cover absent/default reads, bool/int/uint/double/string/list/object/null, unknown key/value round-trip, typed mismatch preservation, concurrent/failed writes, atomic replacement, corrupt backup/read-only behavior, root override, and v0→v1 idempotence. At the original slice-2 checkpoint, the baseline was 9/10 native and 10/10 ICU; see the slice reports for current results. |
| **3 — preference adapters** | Implement per-folder layout store and migration rules, file-tag definitions + xattr/fallback association store, ordered favorites, and action keybinding/toolbar adapters. Add a typed `SortOptions` snapshot and hidden-item policy boundary for `FsEntryModel` / `NameOrderProxyModel`, without adding Settings UI. | Fixture-only tests for path/identity fallback and rename, unknown preference preservation, tag definition/association round-trip, xattr unavailable fallback, hidden-dot/explicit-marker distinction, keybinding sentinels, column/order migration, and defaults. |
| **4 — migration/archive hardening (implemented; Module 5 persistence slice complete)** | Windows JSON/ZIP reader, legacy one-click/layout/tag import adapters, manifest and safe archive parser, staged multi-file transaction/recovery, export rules and asset references. Keep any cross-platform user-visible import/export UI in Module 7. | Synthetic fixture coverage validates unknown-data preservation, corrupt/partial-import refusal and recovery, and malicious path rejection. Verification evidence and remaining limitations are in `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`. |

Slice boundaries may be refined only with a written reason and without expanding
into Module 6 desktop services or Module 7 settings pages.

---

## 7. Verification and limitations

- The inventory-creation baseline is historical and remains in §0. Slices 2–3
  verification is recorded in their reports; slice-4 current-session build,
  CTest, ICU, and sanitizer evidence is in
  `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`.
- Linux settings code now exists in `linux/src/settings/`; tests use only
  injected roots, synthetic environments/hooks, and disposable fixtures. No
  real `$HOME`, `XDG_CONFIG_HOME`, or `XDG_DATA_HOME` path was read or modified.
- The Windows reference sources and interfaces remain the behavioral
  specification; observations above are scoped to the inspected code and are
  not claims about runtime behavior on Omarchy.
- No Wayland/Hyprland/Omarchy execution, settings UI/shell preference wiring,
  real target filesystem xattr behavior, optional cloud/network provider, or
  real Windows archive corpus was exercised. Slice-4 recovery remains a headless
  API, not shell wiring; selected theme-asset installation remains open. Modules
  6/7 remain.

---

## 8. Source map

- Settings and contracts: `src/Files.App/Services/Settings/*.cs`,
  `src/Files.App/Data/Contracts/I*SettingsService.cs`, and
  `src/Files.App/Helpers/Application/AppLifecycleHelper.cs` DI registration.
- JSON stack: `src/Files.App/Utils/Serialization/BaseJsonSettings.cs`,
  `BaseObservableJsonSettings.cs`, `Implementation/DefaultJsonSettingsSerializer.cs`,
  `Implementation/ServerSettingsDatabase.cs`,
  `src/Files.App.Server/Settings/SettingsStore.cs`,
  `src/Files.App.Server/FileWriteLease.cs`,
  `src/Files.App.Server/Settings/SettingsValueCodec.cs`,
  `src/Files.App.Server/Services/SettingsService.cs`, and
  `src/Files.Shared/Models/BackgroundSettings.cs`.
- Per-folder preferences: `src/Files.App/Helpers/Layout/LayoutPreferencesItem.cs`,
  `LayoutPreferencesDatabaseItem.cs`, `LayoutPreferencesDatabase.cs`,
  `LayoutPreferencesDatabaseManager.cs`, `LayoutPreferencesManager.cs`,
  `src/Files.App/Services/Settings/LayoutSettingsService.cs`, and
  `src/Files.App/Data/Models/ColumnsViewModel.cs`.
- Tags and actions: `src/Files.App/Services/Settings/FileTagsSettingsService.cs`,
  `src/Files.App/Utils/FileTags/FileTagsDatabase.cs`,
  `src/Files.App/Utils/FileTags/FileTagsHelper.cs`,
  `src/Files.Storage/Windows/Tags/FileTagRegistryStore.cs`,
  `src/Files.Storage/Windows/Tags/TaggedFile.cs`,
  `src/Files.App/Data/Models/TagViewModel.cs`,
  `src/Files.App/Data/Items/ActionWithParameterItem.cs`, and
  `src/Files.App/Data/Commands/Manager/CommandManager.cs`.
- Other persisted state and archive: `src/Files.App/Data/Models/PinnedFoldersManager.cs`,
  `src/Files.App/Services/Windows/WindowsRecentItemsService.cs`,
  `src/Files.App.Server/Catalogs/{LocationCatalog,JumpListCatalog}.cs`,
  `src/Files.App/Helpers/Application/ActiveSessionTracker.cs`,
  `src/Files.App/Data/Items/WindowEx.cs`, `src/Files.App/MainWindow.xaml.cs`,
  `src/Files.App/Program.cs`, `src/Files.App/UserControls/TabBar/TabBar.xaml.cs`,
  `src/Files.App/ViewModels/Settings/AppearanceViewModel.cs`, and
  `src/Files.App/ViewModels/Settings/AdvancedViewModel.cs`.

---

## 9. Next bounded task

> **Status update (2026-12-09):** Module 5 slices 1–4 have implementation
> reports. Slice 4 format, threat, transaction, and verification details are in
> `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`.

Prepare the next Module 6 desktop-integration slice using architecture decision
§5 and its fallback rules. Before consuming persisted settings in the prototype
shell, wire a startup call to `recoverSettingsArchiveTransactions()` in a
separately bounded shell-integration slice. Selected theme-asset installation
and Settings UI remain open. Do not modify `src/`; use only injected disposable
roots in tests.
