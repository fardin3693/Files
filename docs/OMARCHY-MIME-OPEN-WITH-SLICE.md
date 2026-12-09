# Omarchy — Module 6, slice 1: MIME/open-with capability detection

> Status: implemented and verified in this sandbox (see the verification table
> below). No handler is launched, no portal is called, and no desktop
> configuration is read on a real machine anywhere in this slice. No slice
> document or commit message claims desktop parity.
>
> Module/slice: Module 6 (Desktop integrations), slice 1. This is the first
> Module 6 slice. Modules 1–5 slice 4 were already implemented.

## Step 0 audit

- Confirmed the current branch is `arena/3e92bc44-files` (branched from
  `main` @ `71c393f`), the working tree was clean, and no existing PR for the
  branch exists. `git diff 71c393f -- src/` is empty. `linux/src/main.cpp` is
  unchanged by this slice.
- Re-read `AGENTS.md`, `docs/OMARCHY-NEXT-AGENT-PROMPT.md`,
  `docs/OMARCHY-MIGRATION.md`, `docs/OMARCHY-ARCHITECTURE-DECISION.md` §5,
  `docs/OMARCHY-BASELINE-INVENTORY.md`, `docs/OMARCHY-NAME-SORT-SLICE.md`
  (Qt 6.5.3 toolchain recipe), and `docs/OMARCHY-SETTINGS-ARCHIVE-SLICE.md`
  (dependency/build/test conventions).
- The Qt 6.5.3 static toolchain was recreated in `/tmp` (it does not persist
  between sessions): `toolsvenv` with CMake 4.5.1 + Ninja, pinned `qtbase`
  v6.5.3 static `-no-icu` build, zlib 1.3.1, libarchive 3.8.11, PySide6 6.5.3
  wheel for the ICU re-check. All project checks below were re-run in this
  session; no prior-session output is cited.
- `linux/src/main.cpp`, `src/`, and the reference application are unchanged.
  The new boundary is headless; the shell does not call it.

## Reference audit (what the Windows app does)

Windows has no MIME system; the reference resolves a default handler
implicitly when it opens an item:

- `NavigationHelpers.OpenSelectedItemsAsync` / `OpenPath` (src/Files.App,
  helper at `src/Files.App/Helpers/Navigation/NavigationHelpers.cs`) route
  files to `OpenFile`, which calls `Launcher.LaunchFileAsync` (WinRT) and
  falls back to `Win32Helper.InvokeWin32ComponentAsync` (ShellExecute). A
  failure of the launcher when the app picker was explicitly requested falls
  back to the `openas` shell verb (`ContextMenu.InvokeVerb("openas", path)`).
- The app picker entry point is `OpenItemWithApplicationPickerAction`, which
  opens `LauncherOptions { DisplayApplicationPicker = true }`; success means
  "some application was chosen", never a validated handler.
- The only explicit association query in the reference is not generic open-with
  at all: `src/Files.App/Utils/Shell/FileAssociationHelpers.cs` uses
  `AssocQueryString(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_PROGID|ASSOCSTR_APPID,
  ".<ext>")` to detect whether Microsoft Photos is the default for an image
  extension (used to route to `ms-photos:viewer?fileName=...`). It does not
  enumerate or validate handlers generically.
- The Details view's **Type** column is `System.ItemTypeText` (localized, e.g.
  `ShellFolderExtensions.cs`, `DetailsLayoutColumnIds.ItemType`). Folder rows
  use the localized folder display type; files use a localized extension-derived
  label. There is no structured MIME equivalent in the reference; this slice
  does not attempt one (Type ordering remains Module 3/Module 6 work and
  requires this module's later slices).
- Folders are navigated in-process; files are handed to the shell. There is no
  "which handler would open this" query anywhere in the reference except the
  Photos check above, and nothing in the reference blocks on an availability
  probe before calling `LaunchFileAsync`.

Linux equivalent (narrowed by Module 2 and architecture decision §5): the
freedesktop open-with machinery — `xdg-mime`/`gio` tools,
`mimeapps.list` association files, and `.desktop` handler entries. This slice
implements **detection and reporting only**. Launching handlers, portal
integration (`org.freedesktop.portal.OpenURI`), and wiring any of this into
the prototype shell are explicitly out of scope.

## What this slice adds

`linux/src/integrations/mime_open_with.{h,cpp}` (`files-desktop-integrations`,
Qt Core + POSIX only, no new dependencies):

1. **Tool probing** — `probeDesktopTools(executableSearchPaths)` searches the
   *caller-injected* absolute directories (the caller's PATH equivalent; tests
   inject `QTemporaryDir` fixtures) for `xdg-mime` and `gio`. It never invokes
   either command. A candidate must be a regular file (symlinks followed for
   the check, dangling ones rejected), carry at least one execute bit, and
   pass `access(X_OK)` for this process. First search root wins, matching PATH
   precedence. Relative/empty roots are skipped with diagnostics. A missing
   tool set produces an advisory `installHint`; nothing is installed.
2. **Association resolution** — `resolveDefaultHandler(mimeType, roots)`
   reads only the caller-injected synthetic `mimeapps.list` files (in
   precedence order) and desktop-entry roots:
   - `[Default Applications]` wins over `[Added Associations]`; candidates are
     tried in list order. The first readable file providing a default for the
     type wins (documented precedence rule).
   - If every default candidate fails validation, resolution falls back to the
     `[Added Associations]` list with `[Removed Associations]` filtered out
     (per MIME type). An explicitly empty default list also falls through.
   - A `[Removed Associations]` mention alone is not a handler.
   - `Hidden=true` entries are treated as uninstalled; `Type` other than
     `Application` is rejected; missing/empty `Name` is rejected; duplicate
     keys and duplicate associations are first-wins with diagnostics; malformed
     lines are skipped with diagnostics and never abort parsing.
3. **Structured results** — `MimeOpenWithResult::kind` distinguishes
   `InvalidMimeType`, `NoAssociationFiles` (none injected or none readable),
   `UnknownMimeType` (valid type absent from Default/Added everywhere),
   `MissingHandler` (associations exist but no candidate validates), and
   `Resolved`. `Resolved` carries the validated desktop-entry record
   (id, absolute path, Name, raw `Exec`/`TryExec`/`Icon`, `NoDisplay`,
   source association file). Failures carry an advisory `installHint` and a
   `diagnostics` list with per-file and per-candidate detail.
   `DesktopEntryInfo::exec` is carried raw and is **never** expanded or
   executed by this module; field codes (`%f`, `%U`, ...) are not expanded
   anywhere; `TryExec` is recorded raw and deliberately *not* validated this
   slice.
4. **Trust/security boundary** — MIME types are validated against the RFC
   2045 `tchar` grammar (single `/`, ≤255 bytes, lowercased). Desktop file
   ids are validated against a strict component grammar
   (`[A-Za-z0-9._-]` components, no `.`/`..`, no leading slash, no backslash,
   no control bytes, `.desktop` suffix, ≤512 bytes total / ≤255 per component),
   which makes lexical path traversal impossible; a **symlinked** desktop entry
   must additionally `realpath()` into the same root or it is rejected
   (`DesktopEntryReadKind::EscapedRoot`). `mimeapps.list` files are capped at
   4 MiB, desktop entries at 512 KiB, association candidate lists at 64 entries,
   stored fields at 1024 bytes; files are opened `O_RDONLY|O_NOFOLLOW|
   O_CLOEXEC|O_NONBLOCK` and re-checked with `fstat` after open. No environment
   variable, home directory, XDG directory, or host configuration is consulted
   anywhere in the module.

## Design and dependency evaluation

- **Dependencies: none.** Qt Core (already required) plus POSIX `lstat`,
  `stat`, `access`, `realpath`, `open`, `fstat`, `read`. No libmagic, no
  shared-mime-info database parsing, no GIO/GLib, no new CMake requirement.
  Rejected for this slice: linking `gio` (would pull GLib and the temptation to
  exec it), bundling a MIME database (stale; distribution-owned data), and
  calling `xdg-mime` (explicitly required not to run).
- **License/build impact:** unchanged — the project is MIT-licensed and this
  adds no third-party code.
- **Failure behavior:** every input failure maps to a structured result, never
  a crash and never a partially-valid output: invalid type → `InvalidMimeType`;
  all configuration unreadable/absent → `NoAssociationFiles` with I/O
  diagnostics; type absent everywhere → `UnknownMimeType`; associations
  present but unresolvable → `MissingHandler` with per-candidate diagnostics;
  unreadable/oversized/unparseable desktop entries are skipped per candidate
  with diagnostics. A resolution that partially succeeds records both the good
  outcome and the diagnostics accumulated along the way.
- **Settings:** nothing is persisted, nothing is read from Module 5 stores.
  Theme assets, portals, trash, thumbnails, archives, gvfs, git columns, and
  the status center are all untouched.
- **What this enables later:** Module 6 open-with launcher/UI and the Type
  column ordering (both need a validated handler record, which `Resolved`
  provides), plus future detection slices (portals, thumbnailers, archive
  backends) that will follow the same injected-roots pattern.

## Verification

Environment: Debian 12 sandbox; no Hyprland/Wayland/display server; static
Qt 6.5.3 (`-no-icu`) rebuilt from the pinned `qtbase` tag during this session;
ICU-enabled re-check against the PySide6 6.5.3 wheel runtime. Commands
(reproducible; all roots are under `/tmp`):

```bash
export PATH=/tmp/toolsvenv/bin:$PATH
cmake -S linux -B /tmp/module6-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
  -DZLIB_ROOT=/tmp/zlib-install -DLibArchive_ROOT=/tmp/libarchive-install
cmake --build /tmp/module6-build -j2
ctest --test-dir /tmp/module6-build --output-on-failure
python3 linux/tools/icu-recheck.py --qt /tmp/qtwidgets-install \
  --wheel /tmp/pyside/extracted/PySide6/Qt/lib --out /tmp/module6-icu \
  --libarchive-prefix /tmp/libarchive-install --zlib-prefix /tmp/zlib-install
cmake -S linux -B /tmp/module6-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH=/tmp/qtwidgets-install \
  -DZLIB_ROOT=/tmp/zlib-install -DLibArchive_ROOT=/tmp/libarchive-install \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/module6-asan --target desktop-mime-test -j2
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  /tmp/module6-asan/desktop-mime-test
```

| Check | Result |
|---|---|
| Prescribed Qt Release build with full warning set | **PASS** — configure and full project build completed with Qt 6.5.3 static `-no-icu`; the new `files-desktop-integrations` library and `desktop-mime-test` compile with `-Wall -Wextra -Wpedantic` and **zero warnings**. |
| Native CTest | **13/14 passed** — only `name-comparison` failed, the documented static `-no-icu` collation limitation; `desktop-mime` passed. This is not a full-suite pass. |
| ICU-enabled re-check | **14/14 passed** — same Qt 6.5.3 headers against the ICU-enabled PySide6 6.5.3 runtime; one existing filesystem test reported its expected sandbox `chown` skip. |
| ASan + UBSan + LSan: desktop-mime | **PASS** — 6 groups, 0 failures, 0 skips, `ASAN_OPTIONS=detect_leaks=1:halt_on_error=1`, UBSan halt-on-error. |
| `git diff 71c393f -- src/`; `linux/src/main.cpp` unchanged | **PASS** — `src/` diff empty; `linux/src/main.cpp` unchanged. |
| Omarchy, Hyprland, Wayland, real XDG roots | Not run / outside sandbox verification |

Test groups in `desktop-mime-test` (6 groups): MIME type validation; desktop
file id validation; tool probing (available/missing/non-executable/directory/
dangling symlink/symlinked/precedence/relative-and-missing roots); desktop
entry reading (valid fields, `Type`/`Name`/`Hidden` rejection, path traversal,
in-root vs escaping symlinks, sub-directory ids, size cap, CRLF/BOM, value
unescaping, `[Desktop Action]` isolation, raw `TryExec`); default-handler
resolution (precedence across files, duplicate keys, invalid/missing/hidden
default candidates, `[Added]` fallback with `[Removed]` filtering, explicit
empty default lists, malformed lines, unknown vs missing vs no-configuration
kinds, case-insensitive keys); and the structured-result contract (advisory
hints present only on failure, inert text).

## Remaining limitations and unverified items

- **Nothing here is verified on Omarchy, Hyprland, or a Wayland session.** No
  display server exists in this sandbox. Desktop integration that depends on a
  live session (portals, the actual launch of a resolved handler, DBus, desktop
  presence) is unimplemented and untested here.
- The resolver reads **synthetic, caller-injected** configuration only. It has
  never read a real `mimeapps.list` from a real XDG directory, and its behavior
  against a full distro configuration (many overlaying directories, `defaults.list`
  legacy files, system `/usr/share/applications` precedence chains) is
  unverified by design for this slice.
- `TryExec` is recorded but not validated against the injected search paths;
  an entry whose `TryExec` binary is absent will still resolve. Deferred to the
  launcher slice, which must re-validate before executing anything.
- Values stored from desktop entries (`Name`, `Exec`, `Icon`) are size-capped
  but otherwise unescaped raw strings; nothing localizes them
  (`Name[<lang>]`), filters by `OnlyShowIn`/`NotShowIn`, `MimeType=` lists, or
  `Desktop Action`s, and nothing expands field codes.
- The MIME grammar check accepts `..` as a subtype (valid RFC 2045 token);
  such a type is harmless as a map key and never becomes a path component.
- mimeapps.list precedence is implemented as first-file-wins per key for
  Default and Added, with `[Removed Associations]` unioned per MIME type.
  The full freedesktop cache (shared-mime-info database, `applications-merged`,
  `mime-info`, desktop-specific `<desktop>-mimeapps.list` overlays) is not
  reproduced; this is a deliberate bounded subset, not the spec engine.
- No fuzzing, no malformed-UTF-8 adversarial corpus beyond the fixture cases,
  no race-condition testing on `realpath`/`stat` TOCTOU windows (the fstat
  re-check narrows but does not close them), and no attempt to detect
  handler loops.
- The `desktop-mime` CTest target is headless (`QCoreApplication`) and uses
  only disposable `QTemporaryDir` fixtures; no test touches real user files,
  mounts, trash, XDG roots, or the host `PATH`.

## Remaining work this slice unblocks / does not do

Unblocks: Module 6 launcher/open-with wiring, Type-column ordering once a
launcher/type-label slice exists, and later detect/fallback slices (portals,
thumbnailers, archive backends) following the same injection pattern.

Not done (explicitly out of scope): handler execution, app-picker UI, portals,
MIME installation, `mimeapps.list` writing, shell wiring in `linux/src/main.cpp`,
Module 7 presentation, and any Omarchy/Wayland runtime claim.
