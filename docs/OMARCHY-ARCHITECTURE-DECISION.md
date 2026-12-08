# Omarchy migration — Architecture decision (Module 2)

> Status: **C++ + Qt6 selected; prototype now compiles and its core logic is tested headlessly. Desktop/Wayland acceptance remains open.**
> Branch at the time: `arena/17ddbf53-files` (from `main` @ `2c8215d`) — historical
> record; later slices use their own branches and the current `main`.
> Date: 2026-12-08
> Prerequisite: `docs/OMARCHY-BASELINE-INVENTORY.md` (Module 1)
> User decision: C++ + Qt6; Omarchy-only. User direction: Omarchy testing deferred until after the full migration.

This document compares implementation language, GUI/runtime, and layering against the baseline, records tradeoffs and the user's decision, and scopes the narrow architecture spike. Per `AGENTS.md` and `docs/OMARCHY-MIGRATION.md`, **no broad UI rewrite began before the decision**. The Windows reference app in `src/` remains intact.

---

## 1. Requirements derived from the baseline

The Linux implementation must preserve the existing UI/UX and feature set (see baseline inventory): same screens, hierarchy, layout, controls, visual style, navigation, keyboard behavior, settings, localization, and interaction states. Linux-required differences must be documented, justified, and kept as close as practical.

### 1.1 Fidelity requirements

- **Shell parity:** tab bar (Ctrl+1..9), navigation toolbar/omnibar (breadcrumbs + editable path + search), customizable toolbar, sidebar (7 sections), dual-pane with splitter, status bar, info/preview/shelf panes, status center, 5 home widgets.
- **Layouts:** Details (sortable/groupable, 16+ columns, column customization), Grid/Cards, Column/Columns (Miller), Adaptive. Virtualized scrolling for 10k+ items, thumbnails, icons.
- **Visual style:** Fluent/Mica-inspired surfaces, Light/Dark/HighContrast, accent colors, 2px thumbnail radius, Segoe UI Variable metrics — must be reproduced as close as practical on Linux (exact Mica/Fluent APIs do not exist).
- **Text shaping:** 49 locales, RTL (`ar`, `he-IL`), CJK, emoji, bidirectional omnibar/search, date/number formatting per locale, pluralization.
- **Accessibility:** keyboard-only operation, focus order (§3.5 baseline), visible focus, screen-reader labels (AT-SPI), high-contrast, reduced motion, 100%/150%/200% scaling.
- **Keyboard/focus:** 174 Actions with primary/secondary/tertiary hotkeys, customizable bindings, accelerators in menus/toolbars, focus stays in active pane, rename guard, type-ahead search.
- **Responsiveness:** async enumeration, cancellation, progress + cancel for copy/move/archive, thumbnail caching, file watching.
- **Theming:** system light/dark + app override, accent color, backdrop blur (Hyprland), font scaling.
- **Localization:** 1,552 `en-US` keys → gettext/JSON/ICU; Crowdin workflow preserved.
- **Wayland/Hyprland:** native Wayland (no XWayland), fractional scaling, drag-and-drop, clipboard, portals (file chooser, open-with, trash, thumbnails), IME, input methods.
- **Maintainability:** small independently reviewable modules (core behavior → filesystem → settings → integrations → presentation), platform integration isolated.
- **Packaging:** Arch/Omarchy package (`.pkg.tar.zst` or equivalent), clean install/launch/update/uninstall, desktop file, icon, MIME registration.
- **Testability:** unit tests for core rules, temp-fixture tests for filesystem, missing-service/failure tests for integrations, scripted UI workflows + parity gate.

### 1.2 Constraints

- Target is **Omarchy Linux only** (Arch base, Hyprland/Wayland). Other distros/DE/X11/architectures are not implied.
- Do not assume optional packages/services are installed. Detect portals, MIME handlers, thumbnailers, archive backends, cloud providers; define safe fallback/error behavior.
- Protect user data. File operations tested only on temporary fixtures, never personal files.
- Record why each dependency is needed, its license/source, maintenance, and build impact before adopting it.
- Keep the C# reference intact during migration. No module is done merely because it builds.

---

## 2. Options considered

| ID | Stack | Language + GUI/runtime |
|---|---|---|
| **A** | Rust + GTK4 / libadwaita | Rust (`gtk-rs`, `gtk4`, `adw`) — GNOME stack |
| **B** | Rust + Qt6 | Rust (`cxx-qt`, `PySide6` is Python; here Rust↔Qt6 via `cxx-qt`) |
| **C** | C++ + Qt6 | C++ (`Qt6`, `QFileSystemModel`, custom delegates) |
| **D** | C# + Avalonia | C# (`.NET 10`, `Avalonia` XAML, MVVM) |
| **E** | Python + PySide6 / GTK | Python (`PySide6` Qt or `PyGObject` GTK) |
| **F** | Rust + Iced / egui / Slint | Rust (retained/immediate/declarative custom) |
| **G** | Web UI (Tauri / Electron) | TypeScript/HTML/CSS (Tauri Rust backend or Electron Chromium) |

Options not carried forward as primary: Go + Fyne (smaller file-manager widget ecosystem, Wayland/AT-SPI maturity to validate), .NET + GtkSharp (thinner than Avalonia for XAML fidelity), Flutter (desktop file-manager widgets + accessibility + packaging need validation; could be revisited if user prefers).

---

## 3. Comparison

### 3.1 Summary table

| Criterion | A: Rust+GTK4 | B: Rust+Qt6 | C: C++ Qt6 | D: C#+Avalonia | E: Python Qt/GTK | F: Rust Iced/egui/Slint | G: Tauri/Electron |
|---|---|---|---|---|---|---|---|
| UI fidelity (Fluent look) | Medium — libadwaita styling fights Fluent; custom CSS needed | High — full custom painting/delegates | High — same as B | High — XAML closest to WinUI; custom styles | High (Qt) / Medium (GTK) | High — full custom, but all widgets hand-built | Highest for pixel match, but web rendering |
| File-manager widgets | Medium — `GtkListView`/`GtkColumnView` need custom models; no `QFileSystemModel` equiv. | High — `QFileSystemModel` + views | High — mature `QFileSystemModel` | Low-Med — `DataGrid`/`ListView` virtualization custom | High (Qt) / Med (GTK) | Low — all custom | Low — all custom (HTML) |
| Text shaping / i18n | High — Pango/HarfBuzz, gettext, RTL | High — QtText, ICU, gettext | High | High — .NET globalization, ICU | High | Med — must validate HarfBuzz/RTL/IME | High (browser) |
| Accessibility (AT-SPI) | High — native AT-SPI | High — Qt AT-SPI bridge | High | Med — Avalonia AT-SPI maturity to validate | High (Qt) / High (GTK) | Low-Med — must validate | Med — web AT, native gaps |
| Keyboard/focus | High — GTK focus model | High — Qt focus model | High | High — XAML focus model closest to WinUI | High | Med — custom focus nav | Med — web focus, native gaps |
| Responsiveness / perf | High — Rust + GTK virtualization | High — Rust + Qt | High — C++ + Qt | Med-High — .NET + Avalonia virtualization | Med — Python perf for 10k items + thumbnails | High — Rust, but custom virtualization | Med — web + native bridge overhead |
| Theming (Omarchy/Hyprland) | Med — libadwaita vs Omarchy theme conflict | High — Qt stylesheets + palette | High | High — XAML themes | High (Qt) | High — full custom | High — CSS, but native theme gaps |
| Wayland/Hyprland | High — native Wayland, portals | High — native Wayland, portals | High | Med-High — Avalonia Wayland backend; validate fractional scaling, DnD, clipboard | High | Med — Wayland backend varies (Iced/egui/Slint) | Med — Tauri/Electron Wayland gaps |
| Maintainability | High — Rust safety, but gtk-rs API churn | Med — Rust↔Qt FFI complexity | Med — C++ memory safety, build complexity | High — C# MVVM closest to current codebase; team skill transfer | Med — Python packaging/perf | Med — small ecosystems, API churn | Med — web + native split |
| Packaging (Arch) | High — Cargo + system GTK | Med — Cargo + Qt6 + cxx-qt build | Med — CMake + Qt6 | Med — .NET single-file + Avalonia native deps | Med — venv/system Python + PySide6 | High — Cargo, few deps | Med — Tauri bundler / Electron builder |
| Testability | High — `cargo test`, headless GTK | Med — Qt Test + Rust tests | Med — Qt Test + GTest | High — xUnit/NUnit, Avalonia headless | High — pytest, Qt Test | High — Rust tests, but UI test harness custom | Med — Playwright + Rust tests |
| Dependency risk | Low — GTK4 stable, gtk-rs maintained | Med — `cxx-qt` smaller, Qt6 stable | Low — Qt6 stable | Med — Avalonia active, Wayland backend newer | Low — PySide6 stable | Med-High — Iced/egui/Slint active but smaller | Med — Tauri/Electron active, native gaps |

### 3.2 Per-option notes

**A. Rust + GTK4 / libadwaita**
- Pros: native GNOME Wayland/portals/AT-SPI, Rust safety, good Arch packaging, Pango text shaping.
- Cons: libadwaita visual language conflicts with Fluent/Mica parity (headers, sidebars, cards); Details/Grid/Column views need custom `GtkListView`/`GtkColumnView` models; Omarchy/Hyprland theming vs libadwaita is a known friction point; Fluent icon system must be re-drawn as SVG/CSS.
- Best if: user prioritizes GNOME-native integration over pixel parity.

**B. Rust + Qt6 (`cxx-qt`)**
- Pros: Qt file-manager widgets (`QFileSystemModel`, `QListView`/`QTreeView`/`QTableView`, delegates) map well to Details/Grid/Column; full custom painting for Fluent look; Rust core safety; Qt Wayland/AT-SPI/IME mature.
- Cons: `cxx-qt` is less mature than C++ Qt; Rust↔Qt FFI + CMake/Cargo build complexity; Qt theming needs work to match Omarchy.
- Best if: user wants Rust safety + Qt widgets and accepts FFI cost.

**C. C++ + Qt6**
- Pros: most mature file-manager widget stack; `QFileSystemModel` watching/sorting/filtering built-in; custom delegates for thumbnails/tags/git columns; Qt Wayland/portals/AT-SPI/IME; Arch packaging straightforward.
- Cons: C++ memory safety + build complexity; largest rewrite risk for core logic (sorting, path handling, settings); team must maintain C++ (current codebase is C#).
- Best if: user prioritizes widget maturity and accepts C++ maintenance cost.

**D. C# + Avalonia**
- Pros: closest mental model to current C#/XAML/MVVM (bindings, styles, `CommunityToolkit.Mvvm` patterns transfer); XAML theming for Fluent parity; .NET globalization/ICU; single-language core + UI; testability high.
- Cons: Avalonia file-manager widgets (virtualized Details/Grid/Column, Miller columns) must be custom-built; Wayland backend (fractional scaling, DnD, clipboard, portals, AT-SPI) is newer than Qt/GTK and must be validated on Omarchy; performance for 10k items + thumbnails needs prototyping.
- Best if: user prioritizes UI fidelity + C# skill transfer and accepts widget-building + Wayland validation cost.

**E. Python + PySide6 / GTK**
- Pros: fastest prototyping; PySide6 gives Qt widgets; GTK gives GNOME stack; pytest/Qt Test.
- Cons: performance/startup for large directories + thumbnails; packaging (venv vs system Python, PySide6 wheels); long-term maintainability for a 1,200-file app; not recommended as the final stack unless user explicitly prefers Python.
- Best if: user wants a quick spike only, not the production stack.

**F. Rust + Iced / egui / Slint**
- Pros: full custom rendering for Fluent look; Rust safety; small binaries; Slint declarative UI is close to XAML.
- Cons: no file-manager widgets — Details/Grid/Column, virtualization, DnD, portals, thumbnails all hand-built; accessibility (AT-SPI), text shaping (HarfBuzz/RTL/IME), keyboard focus must be validated per toolkit; ecosystems smaller; highest widget-building cost.
- Best if: user prioritizes custom rendering over widget maturity and accepts validation cost.

**G. Web UI (Tauri / Electron)**
- Pros: fastest pixel match for Fluent look (HTML/CSS); large hiring pool; Tauri small binary vs Electron Chromium.
- Cons: native gaps — drag-and-drop, clipboard, portals, thumbnails, file watching, AT-SPI, IME, performance/memory; Electron heavy; Tauri Wayland gaps; not a native file-manager stack.
- Best if: user prioritizes visual speed over native integration (not recommended for a file manager).

---

## 4. Layering (applies to any chosen stack)

Keep platform integration isolated so presentation modules can be parity-checked slice by slice:

```
┌─────────────────────────────────────────────┐
│ Presentation (shell, views, controls)       │  ← parity gate per slice
├─────────────────────────────────────────────┤
│ Desktop integrations (MIME, trash, portals, │
│  thumbnails, previews, archives, cloud)     │  ← detect + fallback per service
├─────────────────────────────────────────────┤
│ Settings & persistence (JSON/SQLite,        │  ← atomic migration, no overwrite
│  export/import, folder prefs)               │
├─────────────────────────────────────────────┤
│ Filesystem foundation (paths, metadata,     │  ← temp-fixture tests only
│  permissions, symlinks, watching, ops)      │
├─────────────────────────────────────────────┤
│ Core behavior (sorting, grouping, filtering,│  ← unit tests vs reference
│  path rules, natural sort, date/size fmt)   │
└─────────────────────────────────────────────┘
```

- Core behavior must not carry Windows assumptions (drive roots, `\`, case-insensitivity, `System.*` properties) without evidence.
- Filesystem foundation defines Linux path/metadata/permission behavior, hidden files, mounts, enumeration, watching, safe operations.
- Settings migration is atomic where possible and must not overwrite user data without protection.
- Each desktop integration records optional dependencies, failure behavior, permissions, and parity status.

---

## 5. Desktop integration fallbacks (any stack)

| Integration | Detect | Fallback / error behavior |
|---|---|---|
| Portals (file chooser, open-with, trash) | `xdg-desktop-portal`, `gio` | Direct `gio`/`xdg-open` or in-app picker; error dialog if unavailable |
| MIME / open-with | `xdg-mime`, `gio mime`, `mimeapps.list` | Open with default app; "No handler" error with install hint |
| Thumbnails | `org.freedesktop.thumbnails.Thumbnailer1`, `~/.cache/thumbnails` | Icon-only + "Thumbnail unavailable" state; no crash |
| Archive backends | `7z`, `tar`, `unzip`, `libarchive` | Disable compress/decompress with reason; no silent failure |
| Trash | Qt trash API / `gio trash`, `$XDG_DATA_HOME/Trash` | No permanent-delete fallback by default; report failure and leave the item in place. Any permanent-delete action must be a separate, explicit opt-in with confirmation and documented recovery limits. |
| Previews (PDF/media/code) | `evince`/`okular`, `gstreamer`, `highlight` | Basic preview (text/icon) + "Preview not available" |
| Cloud / network / WSL | `gvfs`, mounts, `NetworkManager` | Hide section or "Unavailable" state; no hang |
| Git | `git` CLI or `libgit2` | Disable git columns/actions with reason |

---

## 6. Recommendation

**Recommended: C++ + Qt6 (Option C) for widget maturity, with C# + Avalonia (Option D) as the close second if C# skill transfer outweighs widget cost. Rust + Qt6 (Option B) if Rust safety is a hard requirement.**

Rationale:
- A file manager lives or dies by its file-area widgets (Details/Grid/Column virtualization, sorting/grouping, thumbnails, DnD, watching). Qt6 (`QFileSystemModel` + views/delegates) is the only option with a mature, production-proven widget stack today.
- Qt6 gives the best Wayland/Hyprland + AT-SPI + IME + fractional-scaling story on Arch/Omarchy, plus full custom painting for Fluent parity.
- C++ is the lowest-risk Qt binding; `cxx-qt` (B) adds FFI risk without removing Qt complexity.
- Avalonia (D) is attractive for XAML/C# transfer and Fluent theming, but its Wayland backend + file-manager widgets need a narrow prototype to de-risk before committing.

**User decision (2026-12-08): Option C, C++ + Qt6, selected.** The target scope is Omarchy/Arch + Hyprland/Wayland only; support for other distros, desktop environments, or X11 is not implied. This settles the stack and target scope, but does not claim that the prototype or any Linux behavior has passed its acceptance criteria. Omarchy testing remains deferred until after the full migration, per the user's instruction.

---

## 7. Narrow prototype plan (decision recorded)

The architecture spike implements **one** shell slice, not the full app:

- Window + tab bar + omnibar + sidebar (pinned only) + Details view (name/size/date/type) + status bar.
- 1,000-item temp fixture folder, sort by name/size/date, select/rename/delete (trash), light/dark, keyboard navigation.
- Success criteria: builds on Arch, runs on Wayland, 1k items scroll without jank, keyboard-only navigation works, AT-SPI labels present, parity screenshots vs Windows baseline recorded.
- Explicit non-goals for the prototype: Grid/Column views, archives, tags, git, previews, settings migration, cloud/WSL/network.

Prototype scaffold: `linux/` (C++17 + Qt Widgets 6.3+). It creates a disposable, 1,000-file `QTemporaryDir` fixture and restricts navigation, rename, and trash operations to that tree. See `linux/README.md` for build/run steps and safety limits.

**Update since this decision was written:** the scaffold has now been compiled and exercised. A local static Qt 6.5.3 was built from the pinned `qtbase` tag inside the sandbox, the prototype and all test targets build with no warnings, `ctest` runs headlessly, and the Details view was driven under `QT_QPA_PLATFORM=offscreen` against a disposable 1,002-entry tree. That is a build and code-path result only: there is still no display server, AT-SPI, Hyprland, Wayland session, or Omarchy package in the sandbox. The prototype success criteria below are therefore still **open** and are checked only after the full migration, per the user's direction.

Prototype acceptance remains open until the user's post-migration Omarchy test. If that test fails any criterion, reassess the Qt6 choice before release and document the gap; do not claim the spike passed based only on this scaffold.

---

## 8. Decision record

The user selected **C++ + Qt6 (Option C)** and confirmed **Omarchy-only scope** on 2026-12-08. Other distributions, desktop environments, and X11 are not included. Omarchy verification is deferred until after the full migration, per the user's earlier instruction.

The narrow prototype in §7 is scaffolded under `linux/` and now compiles and runs headlessly. This records the selected architecture and the spike's progress; it does **not** claim the prototype success criteria have passed. The sandbox has no Hyprland/Wayland session or display server, and the user will verify on Omarchy after the full migration.

---

## 9. Verification performed and limitations

- **Verified here:** baseline inventory inspection and counts; architecture tradeoff analysis; source/build configuration written for a bounded Qt6 Widgets prototype; `linux/README.md` documents scope, safety, and Omarchy test steps.
- **Environment here:** Debian 12 sandbox; Python 3.11.2, gcc/g++ available; **no** .NET SDK, Rust, CMake, Qt6 headers/libraries, ICU headers, `pkg-config`, Hyprland, or Wayland session in the base image.
- **Update:** CMake/Ninja were installed into a Python venv and Qt 6.5.3 was built from source, which allowed the prototype to be compiled and its core logic tested. See `docs/OMARCHY-NAME-SORT-SLICE.md` §"Reproducing the verification environment". These build artifacts live outside the repository and do not persist between sessions.
- **Not verified:** performance on Omarchy, keyboard behavior in a real session, AT-SPI, native Wayland use, Omarchy packaging, locale collation, real-filesystem behavior, or parity screenshots. Per user instruction, Omarchy verification is deferred until after the full migration. No claim of Linux parity or completion is made.
- **Acceptance status:** stack and scope decisions are recorded; prototype scaffold exists; prototype build/runtime acceptance is **open**. This is an architecture spike, not the completion of the full migration.

---

## 10. Changed files and next task

- Added: `docs/OMARCHY-BASELINE-INVENTORY.md`, `docs/OMARCHY-ARCHITECTURE-DECISION.md`, `linux/CMakeLists.txt`, `linux/src/main.cpp`, `linux/README.md` (and `linux/.gitignore`).
- `src/` remains untouched; the Windows reference is intact.
- Dependencies: no packages installed. Prototype declares Qt6 Widgets **6.3+** (for `QFile::moveToTrash`) and C++17; no optional shell service is required by the scaffold.
- Tests: at the time of this decision none could run (no Qt/CMake toolchain). They now run headlessly after a local Qt build — see `docs/OMARCHY-NAME-SORT-SLICE.md`. Omarchy tests are intentionally deferred. No personal files were accessed.
- UI/UX parity: only a narrow scaffold exists; full parity is not yet applicable or claimed.
- Known prototype differences/limits: fixture-only navigation; only three Details columns plus sort; no full toolbar, path history, XDG bookmarks, theme parity, settings, or action system; safe temporary fixture instead of the home directory.
- Next modular task: the name-sort slice and the sort-parity slice are both complete
  (`docs/OMARCHY-NAME-SORT-SLICE.md`, `docs/OMARCHY-SORT-PARITY-SLICE.md`, sort parity
  committed as `fa74f1f`). Next: review the sort-parity slice, then **Module 4, slice 1
  — filesystem foundation**, specified in `docs/OMARCHY-NEXT-AGENT-PROMPT.md`. Keep
  prototype acceptance open and test it on Omarchy after the full migration as
  requested.
