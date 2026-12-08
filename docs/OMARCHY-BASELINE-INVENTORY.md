# Omarchy migration — Baseline inventory (Module 1)

> Status: **Module 1 inventory completed as documentation only. A separate narrow Module 2 prototype now exists under `linux/`; `src/` remains unchanged.**
> Branch: `arena/17ddbf53-files` (from `main` @ `2c8215d`)
> Date: 2026-12-08
> Reference app: Windows/.NET WinUI 3 in `src/` (source of truth for behavior and UI/UX)
> Target: Omarchy Linux (Arch base, Hyprland/Wayland). Verification on Omarchy deferred per user instruction: *"Implement first I will test it on omarchy after the full migration."*

This document is the Module 1 baseline required by `docs/OMARCHY-MIGRATION.md`. It catalogs what must be preserved. It does **not** redesign, simplify, or alter the Windows app.

---

## 1. Method and scope

- Inspected `src/` structure, XAML views, ViewModels, Actions, Services, Data contracts, Strings, Styles, Assets, project files, and tests.
- Counts and file lists below were taken from the working tree on the branch above. No generated `bin/`/`obj/` output was read.
- Reference screenshots at a known window size / scale / theme / locale are **not yet captured** — the sandbox has no Windows runtime, no .NET SDK, no Hyprland, and no Wayland session (see §12). Appearance and interaction steps below are recorded from XAML/code so screenshots can be taken later on Windows and compared after each Linux slice.
- Out of scope for this module: any Linux code, any UI change, any settings/data migration, any dependency adoption.

### 1.1 Reference stack (as found)

| Item | Value |
|---|---|
| App | Files (desktop file manager) |
| Language / framework | C# (`LangVersion=preview`), .NET 10 (`net10.0-windows10.0.26100.0`, min `10.0.19041.0`) |
| UI | WinUI 3 via `Microsoft.WindowsAppSDK` 2.7.0, `UseWinUI=true`, NativeAOT/trimming enabled |
| SDK | `global.json`: .NET `10.0.403` (`rollForward: latestMajor`), Microsoft.Testing.Platform |
| Platforms | `x86; x64; arm64` (`win-x86; win-x64; win-arm64`) |
| Packaging | MSIX (`EnableMsixTooling`, `Package.appxmanifest`), sideload + Store update services |
| Scale | 138 XAML files, 1,213 C# files, 174 Actions, 49 locales, 1,552 `en-US` resource keys |
| Tests | `tests/Files.App.UITests` (WinUI test harness pages), `tests/Files.InteractionTests` (Appium/Axe) |

Key project files: `src/Files.App/Files.App.csproj`, `Directory.Build.props`, `Directory.Packages.props`, `src/Files.App/Package.appxmanifest`, `src/Files.App/app.manifest`.

---

## 2. Screens (views)

### 2.1 Shell

| Screen | Files | Notes |
|---|---|---|
| `MainWindow` | `src/Files.App/MainWindow.xaml(.cs)` | `WindowEx` host; caption buttons, window state, jump list, activation |
| `SplashScreenPage` | `src/Files.App/Views/SplashScreenPage.xaml(.cs)` | Startup splash |
| `MainPage` | `src/Files.App/Views/MainPage.xaml(.cs)` | Root: `TabBar` + `NavigationToolbar` + `Toolbar` + `Sidebar` + `ShellPanesPage` + `StatusBar` + `InfoPane` + `ShelfPane` + `StatusCenter`. Ctrl+1..9 tab accelerators. Sidebar context menu toggles pinned/library/drives/cloud/network/WSL/tags sections |
| `ShellPanesPage` | `src/Files.App/Views/ShellPanesPage.xaml(.cs)` | Single/dual-pane host (`RootGrid`, `TabDropOverlay`). `TabFocusNavigation=Once` prevents auto focus-switch to next pane |
| `HomePage` | `src/Files.App/Views/HomePage.xaml(.cs)` | Widgets: Quick Access, Recent Files, Drives, Network Locations, File Tags (expandable `Expander`s) |
| `ReleaseNotesPage` | `src/Files.App/Views/ReleaseNotesPage.xaml(.cs)` | Release notes |

### 2.2 Layouts and shells

| Layout | Files |
|---|---|
| Details | `src/Files.App/Views/Layouts/DetailsLayoutPage.xaml(.cs)`, `DetailsLayoutRowPanel.cs` |
| Grid | `src/Files.App/Views/Layouts/GridLayoutPage.xaml(.cs)` |
| Column (single) | `src/Files.App/Views/Layouts/ColumnLayoutPage.xaml(.cs)` |
| Columns (Miller) | `src/Files.App/Views/Layouts/ColumnsLayoutPage.xaml(.cs)` |
| Base | `BaseLayoutPage.cs`, `BaseGroupableLayoutPage.cs`, `IBaseLayoutPage.cs` |
| Modern shell | `src/Files.App/Views/Shells/ModernShellPage.xaml(.cs)`, `BaseShellPage.cs` |
| Column shell | `src/Files.App/Views/Shells/ColumnShellPage.xaml(.cs)` |

`FolderLayoutModes` (`src/Files.App/Data/Enums/FolderLayoutModes.cs`): `DetailsView=0, ListView=1, CardsView=2, ColumnView=3, GridView=4, Adaptive=5`. List/Cards are size variants of Details/Grid (`DetailsViewSizeKind`, `ListViewSizeKind`, `CardsViewSizeKind`, `GridViewSizeKind`, `ColumnsViewSizeKind`).

### 2.3 Settings (12 pages)

`src/Files.App/Views/Settings/`: `SettingsPage`, `GeneralPage`, `AppearancePage`, `LayoutPage`, `LayoutPropertyPickerPage`, `FoldersPage`, `TagsPage`, `ActionsPage`, `AdvancedPage`, `AboutPage`, `DevToolsPage`, `ColumnCustomizationPage`, `ToolbarCustomizationPage` (+ `ColumnCustomizationWindow.cs`, `ToolbarCustomizationDialog.cs`). ViewModels in `src/Files.App/ViewModels/Settings/`. Settings search indexer: `SettingsSearchIndexer.cs`.

### 2.4 Properties (11 pages)

`src/Files.App/Views/Properties/`: `MainPropertiesPage`, `GeneralPage`, `DetailsPage`, `CustomizationPage`, `CompatibilityPage`, `SecurityPage`, `SecurityAdvancedPage`, `ShortcutPage`, `LibraryPage`, `HashesPage`, `SignaturesPage`. ViewModels in `src/Files.App/ViewModels/Properties/`. Property definitions: `src/Files.App/Assets/Resources/PropertiesInformation.json` (Windows canonical names, e.g. `System.ItemNameDisplay`, `System.DateModified`).

### 2.5 Dialogs (16)

`src/Files.App/Dialogs/`: `AddItemDialog`, `BulkRenameDialog`, `CreateArchiveDialog`, `CreateShortcutDialog`, `DecompressArchiveDialog`, `FilesystemOperationDialog`, `FolderAliasEditorDialog`, `KeyBindingEditorDialog`, `AddBranchDialog`, `CloneRepoDialog`, `CompressSkippedItemsDialog`, `CredentialDialog`, `DynamicDialog`, `ElevateConfirmDialog`, `FileTooLargeDialog`, `GitHubLoginDialog`. ViewModels in `src/Files.App/ViewModels/Dialogs/`.

### 2.6 Reusable controls

- `src/Files.App.Controls/`: `AdaptiveGridView`, `BladeView`, `BreadcrumbBar`, `GridSplitter`, `Omnibar`, `SamplePanel`, `Sidebar/SidebarView`, `Storage/StorageBar`, `Storage/StorageRing`, `ThemedIcon` (+ `Themes/Generic.xaml`), `Toolbar`.
- `src/Files.App/UserControls/`: `NavigationToolbar`, `Toolbar`, `TabBar/TabBar`, `StatusBar`, `Pane/InfoPane`, `Pane/ShelfPane`, `StatusCenter/StatusCenter`, `Widgets/*` (5 widgets), `FilePreviews/*` (12 previews), `KeyboardShortcut/*`, `Menus/*`, `FileIcon`, `FolderEmptyIndicator`, `LocationUnavailableIndicator`, `DataGridHeader`.

---

## 3. Controls, layout, and interaction reference

### 3.1 Main chrome (top to bottom)

1. **Tab bar** (`TabBar.xaml`): tab list, new-tab button, tab context menu (New tab, Duplicate, Move to new window, Close left/right/others, Reopen closed), Ctrl+1..9 accelerators, reverse-scroll setting.
2. **Navigation toolbar** (`NavigationToolbar.xaml`, 48px high): back/forward/up/home buttons, omnibar (breadcrumb + editable path, suggestions, search), Listary integration hidden text boxes (`CurrentPathGet`/`CurrentPathSet`), natural-language search icon gradient.
3. **Toolbar** (`Toolbar.xaml`): context `CommandBar` (layout, sort, group, view size, customize), customizable items (`CustomToolbarItems`), layout radio toggles (76×72), overflow, keyboard accelerator text.
4. **Body**: sidebar (left) + shell pane(s) (center) + optional info/preview pane (right) + optional shelf pane (bottom). Dual-pane split via `GridSplitter` (4px, transparent, `ResizeBehavior=BasedOnAlignment`). Sidebar width 180–500 (`Constants.UI.MinimumSidebarWidth/MaximumSidebarWidth`); multi-pane threshold 750px.
5. **Status bar** (`StatusBar.xaml`, min 32px): item/selection counts (`StatusBarItemCountFormat`), folder info, Open-in-IDE buttons, segmented controls.

### 3.2 Sidebar sections

Pinned folders, Libraries, Drives, Cloud drives, Network, WSL, File Tags — each show/hide + expanded state persisted (`IGeneralSettingsService`). Context menu toggles sections. Sidebar item types: `SidebarLibraryItem`, `DriveItem`, `WslDistroItem`, `FileTagItem`, `FolderAliasItem`, etc.

### 3.3 File area

- **Details**: sortable/groupable columns. Built-in IDs (`DetailsLayoutColumnIds`): `Icon`, `System.ItemNameDisplay`, `Files.Git.*` (5), `Files.Tags`, `System.ItemPathDisplay`, `System.Recycle.*` (2), `System.DateModified`, `System.DateCreated`, `System.ItemTypeText`, `System.Size`, `System.StorageProviderUIStatus`. Plus Windows property columns from `PropertiesInformation.json`. Column widths, order, auto-size persisted (`ILayoutSettingsService`).
- **Grid/Cards**: thumbnail corner radius 2 (`App.xaml`), icon sizes 16/32/48/256 (`Constants.ShellIconSizes`).
- **Column/Columns**: Miller columns, preview pane integration.
- **Selection**: single/multi, `SelectAll`/`ClearSelection`/`InvertSelection`/`ToggleSelect`, rubber-band, drag-and-drop (hover-to-open 1300ms, hover-to-expand 500ms).
- **Rename**: click-started rename with 150ms double-click guard (`Constants.UI.RenameDoubleClickGuardDurationMs`).

### 3.4 Panes

- **Info pane** (`InfoPane.xaml`): tabs (`InfoPaneTabs`), properties summary, tags, git status.
- **Preview pane** (`PreviewPaneStates`, 12 preview VMs): Basic, Text (10,000-char limit), Code (ColorCode), Image, Media, PDF (10-page limit), HTML, Markdown, RichText, Archive, Folder, Shell, Shortcut. Unknown-extension text fallback limit 500,000 bytes (`Constants.PreviewPane`).
- **Shelf pane** (`ShelfPane.xaml`): staging area for copy/cut/delete from shelf.
- **Status center** (`StatusCenter.xaml`): background operations, progress, cancel, error states (`StatusCenterVisibility`, `StatusCenterItemKind`).

### 3.5 Focus order and accessibility (to verify by screenshot + keyboard walk)

- `MainPage` → `TabBar` → `NavigationToolbar` (back/forward/up/home → omnibar) → `Toolbar` → `Sidebar` → `ShellPane` → `StatusBar` → `InfoPane`/`ShelfPane`.
- `ShellPanesPage.RootGrid.TabFocusNavigation=Once` (no auto focus steal between panes).
- `HighContrastAdjustment=None` on `MainPage`; `HighContrast` theme dictionaries for sidebar empty art, tab headers, brushes.
- Automation IDs present on omnibar path boxes, expander toggles, tab items; `Axe.Windows` in interaction tests.
- Keyboard accelerators: Ctrl+1..9 tabs, plus 174 Actions each with `HotKey`/`SecondHotKey`/`ThirdHotKey`/`MediaHotKey` (customizable via `ActionsV2` + `KeyBindingEditorDialog`).

### 3.6 Interaction steps (reference — Linux must reproduce)

| Flow | Steps (Windows) | Expected result |
|---|---|---|
| Navigate | Click sidebar item / type path in omnibar / Alt+←→ / Alt+↑ / Home | Pane navigates, history updates, breadcrumbs refresh |
| New tab | Ctrl+T / TabBar + / context menu | New tab opens (Home or last path), focus moves per `AlwaysSwitchToNewlyOpenedTab` |
| Split pane | Ctrl+Shift+… / `SplitPaneHorizontally/Vertically`, `ToggleDualPane` | Second pane appears, focus stays in active pane |
| Layout switch | Toolbar layout radio / `LayoutAction` | Same selection + scroll preserved where possible, column widths persist |
| Sort/group | Toolbar / `SortAction` / `GroupAction` | Sort/group applies, direction + `SortFilesFirst`/`SortFoldersFirst` honored |
| Copy/cut/paste | Ctrl+C/X/V, drag-drop, shelf | Clipboard + shelf update, conflict dialog on collision, undo available |
| Delete | Delete key / context menu | Recycle Bin (or permanent per setting), undo restores |
| Rename | F2 / slow double-click | Inline editor, 150ms guard, invalid-name error state |
| Search | Ctrl+F / omnibar search mode | Search results view, `PreviousSearchQueriesList` updated, natural-language filter if enabled |
| Command palette | Ctrl+Shift+P / `OpenCommandPaletteAction` | Action list with labels/descriptions/hotkeys, Enter executes |
| Properties | Alt+Enter / `OpenPropertiesAction` | `MainPropertiesPage` with General/Details/Customization/Compatibility/Security/Shortcut/Library/Hashes/Signatures |
| Settings | Ctrl+, / `OpenSettingsAction` | `SettingsPage` with 12 sections, search filters pages |
| Preview | Space / `TogglePreviewPaneAction` | Preview pane shows type-appropriate preview or empty/error state |

---

## 4. Features and workflows

### 4.1 Navigation and session

Tabs (new/duplicate/close left/right/others/reopen/close all), windows (new window, move tab to window), panes (horizontal/vertical, focus other, arrange), back/forward/up/home, path history, session restore (`ContinueLastSessionOnStartUp`, `LastSessionTabList`, `LastSessionSelectedTabIndex`, `LastCrashedTabList`), `OpenTabInExistingInstance`, `AlwaysOpenDualPaneInNewTab`, `ReverseTabScrollDirection`.

### 4.2 File operations

Copy/cut/paste (incl. paste-as-shortcut, paste-to-selection), delete (recycle/permanent), empty/restore recycle bin, rename, bulk rename, create file/folder (incl. from selection), flatten folder, copy path (with/without quotes), open item/file location, format drive, alternate data streams, shortcuts (`.lnk`), undo/redo, conflict resolution (`FileNameConflictResolveOptionType`, `ConflictsResolveOption`), file-too-large dialog, filesystem operation dialog with progress.

### 4.3 Display

Layouts (Details/List/Cards/Grid/Column/Columns/Adaptive), sort (11 options: Name, DateModified, DateCreated, Size, FileType, SyncStatus, FileTag, OriginalFolder, DateDeleted, Path, Property), group (12 options incl. None, FolderPath), sort directories alongside / files first / folders first, column customization (show/hide/width/order), auto-fit columns, show hidden/dot files, show file extensions, single-click open mode, view sizes per layout.

### 4.4 Search, omnibar, command palette

Omnibar path mode + search mode, suggestions (`NavigationBarSuggestionItem`, `OmnibarPathModeSuggestionModel`), search box events (`SearchBoxTextChanged`, `SearchBoxQuerySubmitted`), natural-language search, previous queries, command palette (all 174 Actions with `Label`/`Description`/`ExtendedLabel`/`Glyph`/`AccessKey`/`HotKey`).

### 4.5 Archives

Compress (zip/7z, levels, dictionary/word/split sizes), decompress (here/smart/to child folder), skipped-items dialog, previous extraction locations, `SevenZipSharp` + `SharpZipLib` + bundled `7z*.dll`.

### 4.6 Tags, git, previews, properties

- **File tags**: tag manager, tag columns, sort/group by tag, tag widget, `FileTagsDatabase` (SQLite via `Microsoft.Data.Sqlite.Core`).
- **Git**: clone/fetch/pull/push/sync/init, branch dialog, GitHub login, status columns (status/date/message/author/SHA), `LibGit2Sharp`.
- **Previews**: 12 types (see §3.4) + external preview popup providers (PowerToys Peek, QuickLook, SeerPro).
- **Properties**: 11 pages (see §2.4), hashes, signatures, security ACLs, compatibility, customization, library, shortcut target.

### 4.7 Home widgets

Quick Access, Recent Files, Drives (with low-space 90% threshold), Network Locations, File Tags — each show/hide + expanded persisted.

### 4.8 Settings and customization

12 settings pages, toolbar customization (`CustomToolbarItems`, `LastKnownToolbarDefaults`), column customization, folder aliases, actions/hotkey customization (`ActionsV2`), appearance (theme, accent, backdrop, background image), folders, tags, advanced, dev tools, about. Export/import settings (session keys excluded: `LastSessionTabList`, `LastSessionSelectedTabIndex`, `LastCrashedTabList`, `PathHistoryList`, `PreviousSearchQueriesList`, `PreviousArchiveExtractionLocations`).

### 4.9 Desktop integrations (Windows-only today)

MIME/open-with, shell context menu, shell icons/thumbnails, trash (Recycle Bin), jump list, start menu pinning, recent items, wallpaper, INI, security, compatibility, cloud sync status, WSL distros, network places, drives/removable devices, FTP (`FluentFTP`), UDF (`DiscUtils.Udf`), storage sense, terminal (Windows Terminal/PowerShell), IDE open, share, run-as-admin/another-user, install font/certificate/INF driver, set-as wallpaper/lockscreen/slideshow/app-background, play-all, edit-in-Notepad, classic properties, log file.

---

## 5. Actions inventory (174)

`src/Files.App/Actions/` — `IAction` contract: `Label`, `Description`, `ExtendedLabel`, `Glyph` (`RichGlyph`), `AccessKey`, `HotKey`/`SecondHotKey`/`ThirdHotKey`/`MediaHotKey`, `AutomationId`, `IsExecutable`, `IsAccessibleGlobally`, `Category` (`ActionCategory`). `BaseUIAction` gates on `UIHelpers.CanShowDialog`.

| Category | Count | Examples |
|---|---|---|
| `Navigation` | 30 | NewTab, CloseSelectedTab, SplitPaneHorizontally/Vertically, NavigateBack/Forward/Up/Home, ReopenClosedTab |
| `FileSystem` | 27 | CopyItem, CutItem, PasteItem, DeleteItem, RenameAction, CreateFolder/File, EmptyRecycleBin, FormatDrive |
| `Content/Archives` | 9 | CompressIntoZip/SevenZip, DecompressArchiveHere/Smart/ToChildFolder |
| `Content/*` | 25 | SetAsWallpaper, RotateLeft/Right, InstallFont/Certificate, RunAsAdmin, ShareItem, RemoveTags, PlayAll |
| `Display` | 8 | LayoutAction, SortAction, GroupAction, AutoFitColumns, CustomizeColumns |
| `Global` | 14 | Undo/Redo, SearchAction, EditPathAction, ToggleAppTheme, ToggleFullScreen, OpenHelp |
| `Open` | 16 | OpenProperties, OpenSettings, OpenTerminal, OpenInIDE, OpenCommandPalette, OpenStorageSense |
| `Show` | 10 | ToggleSidebar/Toolbar/InfoPane/PreviewPane/ShelfPane, ToggleDotFiles, ToggleShowHiddenItems |
| `Git` | 6 | GitClone/Fetch/Pull/Push/Sync/Init |
| `Shelf` | 3 | Copy/Cut/DeleteItemFromShelf |
| `Sidebar` | 3 | Pin/UnpinFolderToSidebar, CopyItemFromSidebar |
| `Start` | 2 | PinToStart, UnpinFromStart |

Full list: `find src/Files.App/Actions -name '*.cs' | sort` (see Appendix A).

---

## 6. Settings, defaults, and data formats

### 6.1 Settings services

`src/Files.App/Services/Settings/` + contracts in `src/Files.App/Data/Contracts/`:

| Service | Contract | Scope |
|---|---|---|
| `UserSettingsService` | `IUserSettingsService` | Aggregator; JSON via `ServerSettingsDatabase` |
| `GeneralSettingsService` | `IGeneralSettingsService` | Startup, tabs/session, widgets, sidebar sections, context-menu visibility, conflict/archive defaults |
| `AppearanceSettingsService` | `IAppearanceSettingsService` | Theme, accent (`AppThemeResourcesFactory`), backdrop, background image, toolbar/statusbar/tab-actions/shelf/status-center visibility, custom toolbar |
| `LayoutSettingsService` | `ILayoutSettingsService` | Default layout/sort/group, column visibility/widths/order, view sizes, sync folder prefs |
| `FoldersSettingsService` | `IFoldersSettingsService` | Per-folder layout/sort/group prefs, aliases |
| `ApplicationSettingsService` | `IApplicationSettingsService` | App behavior |
| `AppSettingsService` | `IAppSettingsService` | Teaching tips, background notification, restore tabs |
| `ActionsSettingsService` | `IActionsSettingsService` | `ActionsV2` hotkey overrides |
| `FileTagsSettingsService` | `IFileTagsSettingsService` | Tags |
| `InfoPaneSettingsService` | `IInfoPaneSettingsService` | Info pane tabs |
| `DevToolsSettingsService` | `IDevToolsSettingsService` | Dev tools |

All settings are `INotifyPropertyChanged` observable, JSON-serialized with source-generated contexts (`UserSettingsJsonSerializationContext`), with `ExportSettings`/`ImportSettings` (session keys excluded, see §4.8).

### 6.2 Storage files

`Constants.LocalSettings`: `settings/user_settings.json`, `settings/filetags.json`, `settings/user_settings.db`, `settings/filetags.db` (SQLite). Folder prefs, toolbar items (`ToolbarItemSettingsEntry`), folder aliases (`FolderAliasItem`), actions (`ActionWithParameterItem`).

### 6.3 Defaults (examples — full defaults live in `*SettingsService.cs` `Get(default)` calls)

- `ShowStatusCenterTeachingTip=true`, `ShowBackgroundRunningNotification=true`, `RestoreTabsOnStartup=false`
- Layout: `DefaultLayoutMode`, `DefaultSortOption=Name`, `DefaultDirectorySortDirection`, `DefaultGroupOption=None`, column visibility flags, view sizes
- Appearance: theme `System`/`Light`/`Dark`, accent colors (16+ in `AppThemeResourcesFactory`), backdrop material, background image opacity/alignment
- General: `OpenSpecificPageOnStartup=false`, `ContinueLastSessionOnStartUp`, `OpenNewTabOnStartup`, `AlwaysSwitchToNewlyOpenedTab`, `CloseToBackground`, `ShowSystemTrayIcon`, `EnableNaturalLanguageSearch`

**Linux implication:** defaults must be re-validated, not carried blindly — e.g. Windows drive roots, `Shell:` paths, `SystemDrive`, `TEMP`, `UserDataPaths`, and canonical property names have no Linux equivalent (see §9).

---

## 7. Themes, appearance, and localization

### 7.1 Themes

- `App.xaml` theme dictionaries: `Light`, `Dark`, `HighContrast` — brushes `App.Theme.BackgroundBrush` (transparent), `AddressBar/Toolbar/Sidebar/FileArea/InfoPane` backgrounds, tab header backgrounds, `FillColorAttention` (`#0070CB` light / `#50C0FF` dark).
- Mica backdrop (`BackdropMaterialType`), `LayerOnMicaBaseAltFillColorDefault`, `CardBackgroundFillColor*`, `SubtleFillColor*`.
- Accent colors: 16+ presets in `AppThemeResourcesFactory` (YellowGold `#FFB900`, OrangeBright `#F7630C`, BrickRed `#D13438`, Blue `#0078D7`, etc., with `#32` alpha backgrounds).
- Font: `Segoe UI Variable` (Win11+) / `Segoe UI` (Win10) via `Constants.Appearance.StandardFont`; `ContentControlThemeFontFamily` for menus.
- Icons: `ThemedIcon` system (`Icons.Action/Common/Favorite/Git/Misc16/New/Open/Panel/Properties/Dialog/Settings*`), `PathIcons.xaml`, `FluentIcons`, `RichGlyph` per Action.
- Corner radii: `GridViewThumbnailCornerRadius=2`, `DetailsLayoutThumbnailCornerRadius=2`, `OverlayCornerRadius` for flyouts, `ControlCornerRadius` for expanders.

### 7.2 Localization

- 49 locales in `src/Files.App/Strings/` (`af` … `zh-Hant`), `en-US` source with 1,552 keys in `Resources.resw` (4,963 lines).
- `DefaultLanguage=en-US`; `AppxDefaultResourceQualifiers` lists all locales; Crowdin (`crowdin.yml`); `ResourceString` markup extension; `AppLocalizationService`/`AppResourcesService`.
- Date/time formats: `DateTimeFormats` enum + `DateTimeFormatter` services (`System`/`Application`/`Universal`/`User`).

**Linux implication:** `.resw` → gettext/JSON/ICU migration must preserve keys, pluralization (`MessageFormat`), RTL (`ar`, `he-IL`), and date/number formatting. No string redesign.

---

## 8. Dependencies (Windows today — do not carry over without evidence)

### 8.1 NuGet (from `Directory.Packages.props` + `Files.App.csproj`)

`ByteSize`, `ColorCode.WinUI`, `CommunityToolkit.*` (Mvvm, WinUI Controls/Behaviors/Converters/Extensions/Helpers/Triggers, Labs Markdown/DependencyPropertyGenerator), `DiscUtils.Udf`, `FluentFTP`, `LibGit2Sharp`, `MessageFormat`, `Microsoft.Extensions.*`, `Microsoft.WindowsAppSDK` (+ ML/Widgets/AI), `Microsoft.Graphics.Win2D`, `Microsoft.Xaml.Behaviors.WinUI.Managed`, `Sentry`, `SevenZipSharp`, `SharpZipLib`, `System.Drawing.Common`, `TagLibSharp`, `UTF.Unknown`, `Microsoft.Windows.CsWinRT/CppWinRT/CsWin32`, `PolySharp`, `System.IO.Hashing`, `Microsoft.Data.Sqlite.Core`, `OwlCore.Storage`, `SQLitePCLRaw.provider.winsqlite3`, `Appium.WebDriver`, `Axe.Windows`, `MSTest.TestFramework/TestAdapter`, `Microsoft.Testing.Extensions.TrxReport`.

### 8.2 Windows platform surface (297 files reference Windows APIs)

`Windows.Storage` (`UserDataPaths`, `IStorageItem`), `Windows.ApplicationModel` (`Package.Current`), WinRT, P/Invoke (`ADVAPI32`, `KERNEL32`, `USER32`, `OLE32`, `CRYPT32`, `CFGMGR32`, `MPR`, `GDI32`, `Microsoft.WindowsAppRuntime.Bootstrap`), COM (`Files.App.Server` out-of-process COM server, `Files.App.Launcher`, `Files.App.OpenDialog`, `Files.App.SaveDialog`), shell (`Shell32`, `imageres.dll` icon indexes), `Windows.Storage` file pickers, jump list, start menu, wallpaper, INI, security ACLs, compatibility, cloud sync, WSL, network places, drives, `7z*.dll`.

**Linux implication:** every item in §8.2 needs a Linux equivalent or an explicit "not supported / fallback" decision (see `docs/OMARCHY-ARCHITECTURE-DECISION.md` §5). Do not assume optional Omarchy packages/services are installed; detect portals, MIME handlers, thumbnailers, archive backends.

---

## 9. Windows-specific behavior that must not be carried blindly

| Windows assumption | Linux question |
|---|---|
| Drive roots (`C:`, `SystemDrive`), `Shell:` paths, `::{GUID}` places | XDG dirs, `/`, mounts, `gio`/`xdg-user-dir` equivalents |
| Case-insensitive paths, `\` separators, ADS (`:`), `.lnk`, `.reg`, `.inf` | Case-sensitive ext4, `/` separators, symlinks, `.desktop`, no ADS/`.lnk` |
| Recycle Bin (`Shell:RecycleBinFolder`) | Trash spec (`$XDG_DATA_HOME/Trash`, `gio trash`) |
| Canonical property names (`System.*`) | `xattr`, `GFileInfo`, `statx`, thumbnailer metadata |
| `Segoe UI Variable`, Mica, Fluent | Fontconfig, Hyprland/Omarchy theming, no Mica |
| PowerShell, Windows Terminal, Notepad, Storage Sense, classic properties | `xterm`/terminal emulator, `xdg-open`, no equivalents — document as out-of-scope or fallback |
| WSL distros, network places, cloud drives (OneDrive etc.) | Mounts, `gvfs`, NetworkManager — separate modules |
| Jump list, start menu, system tray, background running | Hyprland/Omarchy equivalents or explicit non-goals |
| Sorting/grouping by `System.*` + recycle-bin/cloud/library properties | Re-validate against Linux metadata; keep only portable sorts |

---

## 10. Reference appearance and interaction capture plan (parity gate)

Before any Linux presentation slice, capture on Windows at a fixed baseline:

- Window size: 1280×800 (and 800×600 minimum), scale 100% + 150%, theme Light + Dark, locale `en-US` + one RTL (`ar`) + one CJK (`ja-JP`).
- States: normal, empty folder, loading (large folder), error (access denied / offline network), permission (read-only file), selection (0/1/many), rename editing, conflict dialog, search results, preview pane (each of 12 types), properties (each of 11 pages), settings (each of 12 pages), dual-pane, dark + high-contrast.
- For each: screenshot + focus order + keyboard path + expected result (see §3.6).

**Current status:** plan recorded; screenshots **pending** (no Windows runtime in sandbox). Linux slices must repeat the same scenarios and report every difference — no "native look and feel" hand-waving.

---

## 11. Bounded acceptance checklist — Baseline inventory (Module 1)

- [x] Screens, controls, features, workflows, shortcuts, settings/defaults, themes, localization, data formats, and Windows dependencies cataloged (this doc).
- [x] Reference appearance/interaction steps recorded from XAML/code (§3, §10); Windows UI unchanged.
- [x] At Module 1 completion: no Linux code or dependency adoption; Windows UI unchanged; no `src/` changes. The later Module 2 prototype is isolated under `linux/`.
- [ ] Reference screenshots captured at known size/scale/theme/locale — **pending Windows run** (documented as unverified, not claimed).
- [ ] Parity/acceptance checklist for future feature modules (normal/empty/loading/error/permission/edge) — template in §11.1; per-module checklists to be written before each module.

### 11.1 Template for future feature modules (to instantiate per module)

- Normal: happy-path steps + expected result.
- Empty: empty folder / no selection / no results / no tags.
- Loading: large folder (10k+ items), slow network, thumbnail generation.
- Error: access denied, offline, invalid name, conflict, archive corrupt, preview unsupported.
- Permission: read-only, locked file, elevated operation.
- Edge: very long names, Unicode/RTL/emoji, symlinks, hidden files, case-collision, mount/unmount during browse.
- Keyboard/mouse/focus, resizing/scaling, theme, localization, settings persistence, data safety.

---

## 12. Verification performed and limitations

- **Verified here:** file-structure inspection, XAML/code reads, counts (`138 XAML, 1,213 C#, 174 Actions, 49 locales, 1,552 en-US keys`), settings contracts, dependency lists. Commands: `find`, `grep`, `head` on the branch above.
- **Environment here:** Debian 12 sandbox, Python 3.11.2, gcc/g++; **no** .NET SDK, Rust, CMake, Qt6 headers/libraries, `pkg-config`, Hyprland, or Wayland session (`WAYLAND_DISPLAY` empty, `XDG_SESSION_TYPE` empty).
- **Not verified:** Windows screenshots, runtime behavior, Omarchy/Hyprland behavior, or the later Qt prototype. Per user instruction, Omarchy verification is deferred until after the full migration. Nothing in this doc claims Omarchy parity.
- **Current migration status:** out of scope for this document (it is a Module 1 record). See `docs/OMARCHY-MIGRATION.md` for the live stage table, and `linux/README.md` for what the prototype currently does and does not verify. As of this file's last review: Modules 1–2 done, Module 3 substantially done, Module 4 slice 1 done — with no desktop/Wayland/Omarchy verification anywhere, per the user's instruction.
- **Next modular task:** Module 3 (core behavior: port pure rules with tests against reference behavior), with prototype acceptance to be checked on Omarchy after the full migration.

---

## Appendix A — Key file lists (traceability)

- Views: `find src/Files.App/Views -name '*.xaml' | sort` (34 pages: shell + 4 layouts + 2 shells + 11 properties + 12 settings + home + release notes + splash).
- ViewModels: `find src/Files.App/ViewModels -name '*.cs' | sort` (dialogs, home, layouts, properties, settings, shell, user controls, previews, widgets).
- Actions: `find src/Files.App/Actions -name '*.cs' | sort` (174 files, see §5).
- Services: `src/Files.App/Services/{App,DateTimeFormatter,Git,PreviewPopupProviders,Settings,SizeProvider,Storage,Windows}` (60 files).
- Data: `src/Files.App/Data/{Contracts,Enums,EventArguments,Factories,Items,Messages,Models,Parameters,TemplateSelectors}`.
- Strings: `src/Files.App/Strings/*/Resources.resw` (49 locales).
- Styles: `src/Files.App/Styles/*.xaml` (11 files).
- Tests: `tests/Files.App.UITests`, `tests/Files.InteractionTests`.
