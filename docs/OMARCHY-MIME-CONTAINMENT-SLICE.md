# Omarchy — Module 6, slice 4: MIME desktop-entry root containment hardening

> Status: implemented and verified in this sandbox (see the verification
> table below). This slice changes no public API signature, launches
> nothing, installs nothing, and wires nothing into the shell. No slice
> document or commit message claims desktop parity.
>
> Module/slice: Module 6 (Desktop integrations), slice 4. It follows slice 3
> (`docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md`), whose Step 0 audit found
> this defect. Modules 1–3 of Module 6 and all earlier modules are unchanged.

## Step 0 audit and reproduction

- 2026-12-09: branch `arena/6a59fc77-files`, clean working tree, base
  `1ce00c12cba2ed91ba9e9263a7f88fc2013d458e` (the merge of PR #19). No PR
  existed for this branch at the start; one is opened with this slice.
  `git diff 1ce00c1 -- src/ linux/src/main.cpp` was empty before and after
  the edit. No pre-existing user work was present or overwritten.
- Read before editing: `AGENTS.md`, `docs/OMARCHY-NEXT-AGENT-PROMPT.md`,
  `docs/OMARCHY-MIGRATION.md`, `docs/OMARCHY-ARCHITECTURE-DECISION.md` §4–§5,
  `linux/README.md`, `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md` (implementation
  contract), the Step 0 audit in `docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md`,
  and `linux/src/integrations/mime_open_with.{h,cpp}` +
  `linux/tests/mime_open_with_test.cpp` in full.
- **Defect reproduction (fixture-only, before any edit).** A small program
  (`/tmp/mime-audit.cpp`, kept outside the repository) links the unchanged
  `mime_open_with.cpp` against the static Qt 6.5.3 headers and creates only
  `QTemporaryDir` fixtures: a valid entry at `outsideDir/evil.desktop`, an
  injected root `desktopRoot` whose component `sub` is a symlink to
  `outsideDir`, then `readDesktopEntry("sub/evil.desktop", {desktopRoot})`.
  Verbatim output:

  ```
  intermediate symlink escape returned Found=1
  kind=0 diagnostic=
  ```

  The final file was `lstat`-checked and `O_NOFOLLOW`-opened, but every
  *intermediate* component of the id was followed, so a caller-injected
  "root" was not a containment boundary. This is the exact transcript
  recorded in `docs/OMARCHY-THUMBNAIL-CAPABILITY-SLICE.md`.
- **Baseline before editing** (disposable `/tmp/files-test-env` HOME/XDG
  roots, `QT_QPA_PLATFORM=offscreen`, four legacy targets excluded):
  full project build zero warnings; native filtered CTest **11/12** with only
  the known static no-ICU `name-comparison` failure; ICU re-check **12/12**
  with one existing `fs-foundation` `chown` skip. Both match the historical
  reference in `AGENTS.md`.

## Reference and specification audit (the slash-ID question)

The handoff required checking the reference and the specification before
deciding whether slash-containing desktop file IDs may resolve at all:

- The Windows reference has no MIME system: it resolves handlers implicitly
  at open time (see `docs/OMARCHY-MIME-OPEN-WITH-SLICE.md`) and contains no
  rule that would forbid subdirectories of an applications directory.
- The [Desktop Entry Specification §File naming](https://specifications.freedesktop.org/desktop-entry/latest/file-naming.html)
  explicitly contemplates files inside subdirectories — its own example is
  `/usr/share/applications/foo/bar.desktop` — and its ambiguity sentence
  ("If both `foo-bar.desktop` and `foo/bar.desktop` exist, it is undefined
  which is selected") shows slash-form references exist in the ecosystem.
  The Desktop Menu Specification likewise requires subdirectories to be
  scanned recursively.

**Decision: subdirectory IDs stay supported.** This slice rejects
*symlinked* components, not subdirectories: a real directory chain under the
root (`kde/org.kde.dolphin.desktop`) still resolves — pinned by the existing
test `4i` and by new group-7 cases. Nothing here rejects an id merely
because it contains `/`.

## What this slice adds

Only `linux/src/integrations/mime_open_with.{h,cpp}` and
`linux/tests/mime_open_with_test.cpp` change. `readDesktopEntry()` now fails
closed for **every** component of a slash-separated desktop file id:

1. **Grammar first, filesystem second.** The existing strict id grammar is
   unchanged and still runs before any syscall; it now also caps the
   component count (`kMaxDesktopFileIdComponents` = 64, reported as
   `DesktopIdError::TooLong`). NULs were already rejected as invalid
   characters; `.`/`..`, empty components, absolute ids and over-long ids
   are rejected with `DesktopEntryReadKind::Malformed` exactly as before.
   Injected roots are additionally screened: relative/empty roots are
   skipped silently (unchanged), roots containing a NUL byte are skipped
   with a diagnostic, and roots whose encoded path exceeds
   `kMaxDesktopEntryRootBytes` (4096) are skipped with a diagnostic.
2. **One mechanism: descriptor-relative `O_NOFOLLOW` walking.** The root is
   opened `O_PATH|O_DIRECTORY|O_CLOEXEC` (the root path is trusted caller
   input — wherever it resolves *is* the boundary). Each directory component
   of the id is opened relative to the previous descriptor with
   `O_PATH|O_DIRECTORY|O_NOFOLLOW` and re-checked with `fstat` (`S_ISDIR`).
   A symlinked component fails closed: on this kernel
   (`6.1.158+`) that combination returns `ENOTDIR`, so the walker
   disambiguates with `fstatat(..., AT_SYMLINK_NOFOLLOW)` — an `S_ISLNK`
   result is a containment violation, anything else is a mere non-directory;
   kernels that instead return `ELOOP` or an `O_PATH` descriptor for the
   symlink itself (checked via `fstat`) are handled by the same code path.
   The leaf is classified with `fstatat(..., AT_SYMLINK_NOFOLLOW)`, then
   opened `O_RDONLY|O_NOFOLLOW|O_CLOEXEC|O_NONBLOCK` and re-checked with
   `fstat`: regular file, size cap (enforced again during the bounded read,
   because a file may grow), and `st_nlink == 1` (fail closed; a hardlinked
   entry is treated as not installed). `realpath` is no longer the primary
   check — it remains only to answer "does this *final* symlink resolve
   inside the root?", after which the resolved target path is walked
   descriptor-relative exactly like the id itself, so the realpath result is
   never opened directly.
3. **Independent probing, unchanged ordering.** Every injected root is
   probed independently: an inaccessible root, a missing root, a rejected
   root, or an anomaly note never stops the scan and never suppresses
   another root. The first root that holds a parseable entry still decides
   the result (`Found`/`Hidden`/`Malformed`), preserving first-wins
   ordering; if no root holds the entry, a recorded containment rejection
   reports `EscapedRoot`, otherwise `NotFound`.
4. **Diagnostics.** The aggregate strings are unchanged
   (`"desktop entry '%1' not found in the injected roots"`,
   `"'%1' resolves outside root '%2' (rejected)"`, the parse-level
   messages), so every existing assertion still holds. Per-root anomaly
   notes (permission denials, non-regular leaves, size limit, hardlinks,
   NUL/overlong roots) are additive lines in `diagnostics`; a rejection is
   never demoted to a note and a note never fabricates a rejection.

New group 7 in `desktop-mime-test` (7 groups total now) covers: the Step-0
reproduction (single and nested intermediate symlinks), an in-root
intermediate symlink (rejected — components must be real directories),
final escaping and in-root symlinks, dangling final and dangling
intermediate links, `..`/absolute/empty-component/NUL/65-component ids, a
fifo leaf, a directory leaf, an oversize leaf, a hardlinked leaf, an
unreadable directory (mode `000`; prints a skip when `euid == 0` — this run
was non-root, so the denial was actually exercised), a NUL-containing root
skipped while the next root resolves, a trailing-slash root, multiple roots
with a hostile first and a valid second, and an assertion that fixture file
metadata (`dev`/`ino`/`mode`/`size`/`mtime`/`ctime`) is unchanged by every
read. Races are *designed for* (see limits), not proven by tests.

## API and compatibility decisions

- **No signature changes.** `readDesktopEntry()`, `validateDesktopFileId()`,
  all enums, `MimeOpenWithResult`, and `resolveDefaultHandler()` keep their
  exact shapes. No enumerator was added or removed.
- **`EscapedRoot` broadened in documentation only:** it now also covers a
  symlinked *intermediate* component (previously it meant only "final
  symlink resolved outside the root"). The header comment says so. This was
  required for security; no other vocabulary changed.
- **Behavior changes (intentional, documented):**
  - an intermediate symlink — inside the root or not — is now rejected
    (`EscapedRoot`) where it previously resolved if the final file was a
    regular file inside the root;
  - a leaf with `st_nlink != 1` is now rejected as not installed;
  - new anomaly notes appear in `diagnostics` for cases that were silently
    skipped before (fifo/directory/oversize/hardlinked leaf, permission
    denial, bad roots). No existing test asserts the absence of notes.
- **Preserved exactly:** bounded reads (512 KiB entries, 4 MiB
  `mimeapps.list`, 512-byte ids, 255-byte components), first-wins ordering,
  `Hidden=true`, `[Removed Associations]` filtering, raw inert
  `Exec`/`TryExec` values (never expanded, never executed), the
  `Malformed`/`Hidden` parse-level immediate returns, and relative-root
  skipping. Groups 1–6 of the existing test file are byte-identical except
  for the file's header comment; group 7 and its `main()` registration are
  pure additions.

## Design and dependency evaluation

- **Dependencies: none new.** Qt Core (already required) plus POSIX
  `openat`, `fstatat`, `fstat`, `realpath`, `read` — the same public OS
  APIs already used by `settings_store.cpp`, `trash_capability.cpp`, and
  `thumbnail_capability.cpp`. No libmagic, no GIO/GLib, no new CMake
  requirement; `linux/CMakeLists.txt` is unchanged. `O_PATH` is
  Linux-specific — acceptable and explicit for the Omarchy-only target.
- **License/build impact:** unchanged — MIT project, no third-party code
  added.
- **Why not `realpath` alone:** realpath validates a path at one instant
  and then hands back a string that must be opened by path, re-opening the
  exact symlink-swap window this slice closes. The chosen design keeps
  realpath only as a containment *predicate* for a final symlink and never
  opens its result directly — the target path goes through the same
  descriptor walk. One mechanism, applied twice, instead of two mechanisms.
- **Kernel-semantics check:** a standalone C probe (no Qt) against the
  sandbox kernel recorded the exact `O_PATH|O_DIRECTORY|O_NOFOLLOW` /
  `O_PATH|O_NOFOLLOW` / `O_RDONLY|O_NOFOLLOW` outcomes for symlink,
  dangling-symlink, regular, directory and missing components; the walker's
  errno mapping was written from those results rather than from memory.

## Verification (2026-12-09)

Environment: Debian 12 sandbox, kernel `6.1.158+`, non-root (`uid=1001`), no
Hyprland/Wayland/display server. The `/tmp` toolchain from the handoff's
recipe was rebuilt from scratch this session (it does not persist): CMake
4.5.1 and Ninja 1.13.2 downloaded as wheels and **unpacked** (never
`pip install`ed), static Qt 6.5.3 (`-no-icu`) from the pinned `qtbase` tag,
zlib 1.3.1, libarchive 3.8.11, and the PySide6-Essentials 6.5.3 wheel
downloaded and extracted for the ICU re-check. No system package was
installed. Every run used disposable
`HOME=/tmp/files-test-env/home` and `XDG_*_HOME` fixtures and
`QT_QPA_PLATFORM=offscreen`; nothing real was read or written.

Exact commands (baseline runs used the same commands against pristine
source with `/tmp/baseline-build` / `/tmp/baseline-icu`):

```sh
export PATH=/tmp/tools/cmake/data/bin:/tmp/tools/ninja-1.13.2.data/scripts:$PATH
export HOME=/tmp/files-test-env/home XDG_CONFIG_HOME=/tmp/files-test-env/config \
  XDG_DATA_HOME=/tmp/files-test-env/data XDG_CACHE_HOME=/tmp/files-test-env/cache \
  XDG_RUNTIME_DIR=/tmp/files-test-env/runtime LC_ALL=C.UTF-8 QT_QPA_PLATFORM=offscreen
cmake -S linux -B /tmp/baseline-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install' \
  -DZLIB_ROOT=/tmp/zlib-install -DLibArchive_ROOT=/tmp/libarchive-install
cmake --build /tmp/baseline-build -j2
ctest --test-dir /tmp/baseline-build --output-on-failure \
  -E '^(fs-operations|fs-mounts|fs-wiring|fs-watcher)$'
# /tmp/icu-safe.py is a copy of linux/tools/icu-recheck.py with REPO pinned
# to /home/user/Files and the four *-test target names filtered out.
python3 /tmp/icu-safe.py --qt /tmp/qtwidgets-install \
  --wheel /tmp/pyside/extracted/PySide6/Qt/lib --out /tmp/after-icu \
  --libarchive-prefix /tmp/libarchive-install --zlib-prefix /tmp/zlib-install
cmake -S linux -B /tmp/containment-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install' \
  -DZLIB_ROOT=/tmp/zlib-install -DLibArchive_ROOT=/tmp/libarchive-install \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/containment-asan --target desktop-mime-test -j2
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 \
  /tmp/containment-asan/desktop-mime-test
```

| Check | Before editing | After |
|---|---|---|
| Reproduction (`/tmp/mime-audit`) | `Found=1` (defect present) | `Found=0`, `EscapedRoot` with `path component 'sub' is a symlink (rejected)` |
| Full Release build, `-Wall -Wextra -Wpedantic` | 16 test executables, 0 warnings | 0 warnings; `files-desktop-integrations` and `desktop-mime-test` compile clean |
| Native filtered CTest | 11/12; `name-comparison` fails under static no-ICU | **11/12**, same single known failure; `desktop-mime` passes |
| ICU filtered re-check | 12/12, one existing `chown` skip | **12/12**, one existing `chown` skip |
| `desktop-mime-test` groups | 6 groups, pass | **7 groups, PASS — 0 failures, 0 skips** (non-root, so the mode-denial case ran) |
| ASan + UBSan + LSan (`desktop-mime-test`) | n/a | **PASS**, 0 failures, 0 skips, `detect_leaks=1`, UBSan halt-on-error, no reports |
| `git diff --check` | clean | clean |
| `git diff 1ce00c1 -- src/ linux/src/main.cpp` | empty | empty |

Instrumentation scope: the sanitizer flags apply to the project's own
sources; the static Qt 6.5.3 libraries are **not** instrumented (same
limitation as every prior slice). The four excluded targets
(`fs-operations`, `fs-mounts`, `fs-wiring`, `fs-watcher`) touch `/dev/shm`,
live mounts, or a fixed non-fixture path; this is not a full-suite pass.

## Security limits (read before consuming this API)

- **Residual TOCTOU — honestly stated:** `O_NOFOLLOW` on every `openat`
  prevents symlink swaps at each step, and descriptor-relative walking
  pins the root inode for the duration of one probe. It does **not** stop a
  privileged process from replacing a directory with a different real
  directory between the `realpath` predicate and the walk, or between the
  `fstatat` classification and the leaf `open`. The result therefore proves
  "a regular, single-linked, size-capped file was read through a symlink-free
  component chain under the injected root at probe time" — nothing more.
  **Consumers must revalidate at use time**; this result is detection data,
  never an authorization token, and it must not be used as one.
- `O_PATH` is Linux-specific (accepted for Omarchy; not portable to other
  OSes by design).
- The root path itself is followed as given: symlinks *in the root path*
  (not under it) define the boundary. The root is caller-trusted input, the
  same boundary style as `SettingsRoots`.
- `st_nlink == 1` and the intermediate-symlink rejection are fail-closed
  choices that can, in principle, reject a legitimate but unusual distro
  layout (hardlinked or symlinked entries under `applications/`). No real
  `/usr/share/applications` tree has been inspected; see assumptions.
- Mode-based denials (the unreadable-directory case) were exercised as a
  non-root user in this run; the test prints a skip under `euid == 0`
  instead of claiming an untested denial.
- No fuzzing and no adversarial race testing were performed; races are
  *designed for* via the walk, not proven.

## Assumptions recorded

- Real desktop entries are regular files with a single hard link and real
  directory parents; hardlinked/symlinked entries are rare enough that
  failing closed is the right default. Unverified against a distro tree.
- The component-count cap (64), id cap (512 bytes), component cap (255
  bytes) and root cap (4096 bytes) are generous relative to real XDG roots.
- `realpath` prefix comparison uses the byte-exact resolved root plus `/`,
  matching the slice-1 semantics (including rejecting a final symlink that
  resolves to the root directory itself).
- The kernel's `O_PATH|O_DIRECTORY|O_NOFOLLOW` behavior was measured on
  this sandbox's `6.1.158+`; other kernels are handled by the errno +
  `fstatat` disambiguation but were not measured.

## Remaining limitations and unverified items

- **Nothing here is verified on Omarchy, Hyprland, or a Wayland session.**
  No display server exists in this sandbox; real XDG application roots,
  real `mimeapps.list` overlays, and real distro `applications/` layouts
  have never been read (by design — injected roots only).
- The resolver still reads synthetic, caller-injected configuration only.
  Its behavior against a full distro chain (system `/usr/share/applications`
  precedence, `defaults.list`, `applications-merged`) remains unverified,
  unchanged from slice 1.
- `TryExec` is still recorded raw and unvalidated; field codes are still
  never expanded; no handler is ever launched. The MIME boundary is still
  unwired from `linux/src/main.cpp` and must not be wired to a launcher
  without the revalidation noted above.
- The `mimeapps.list` read path (`stat` + `readFileCapped`) is unchanged:
  injected association *file paths* are still not containment-checked
  against a root (they are caller-supplied file paths, not ids) — flagged
  in the slice-3 audit and deliberately out of scope here.
- AT-SPI, screenshots, packaging, and the deferred Omarchy clean-room test
  are untouched by this slice.

## What this slice enables / does not do

Enables: later Module 6 consumers of `readDesktopEntry()` — open-with
launcher wiring, Type-column labels — to treat desktop-entry resolution as a
containment-checked boundary (still subject to use-time revalidation).

Not done (explicitly out of scope): handler execution, app-picker UI,
portals, thumbnail generation, Trash operations, presentation work,
shell wiring in `linux/src/main.cpp`, `src/` changes, release/packaging,
and any Omarchy/Wayland runtime claim.
