# Module 6, slice 3 — thumbnail capability detection

## Step 0 and previous-slice audit

2026-12-09: branch `arena/7c5c662a-files`, clean at base
`d487912b257c0483e8664808f5655c9b296a1dd3`; no PR for this branch. PR #18
was merged into that base. Before any repository edit, the fixture-safe native
baseline was **10/11**, the known no-ICU `name-comparison` failure; the ICU
re-check was **11/11** with one existing `chown` skip. Four unsafe legacy
fixtures were excluded in each; these are not full-suite results.

- MIME: `mime_open_with.cpp` probes only supplied tool roots and reads supplied
  association files and desktop roots, never executes an `Exec`. Caps and
  `O_NOFOLLOW` on the final file, diagnostics and fixture tests match much of
  the prior report. **Concrete security blocker for future consumers:**
  `readDesktopEntry()` checks `realpath` containment only when the *final*
  entry is a symlink. An intermediate component of a slash-containing ID can
  be a symlink outside the desktop root; `lstat` sees the outside regular
  file, and the file is read. A disposable `QTemporaryDir` reproduction with
  `root/sub -> outside` and `sub/evil.desktop` returned `Found`. The existing
  fixture tests cover final symlinks but not this intermediate escape. Do not
  use this resolver as a containment/security boundary or wire it to a
  launcher until fixed and race-tested. The report's broad containment claim is
  therefore not established. Additionally, injected association filenames are
  not validated as absolute; callers must not treat arbitrary inputs as safe.
  This slice does not change MIME behavior.
- Trash: descriptor-relative root walks and fixed child names reject symlinks;
  metadata reads are nonblocking, no-follow, regular/single-link and capped at
  64 KiB. Injected device/storage facts are advisory and `.trashinfo` is display
  data, not restore authorization. Tests cover missing, wrong-owner, unsafe
  mode, shared sticky bit, symlinks, malformed info and storage facts. The
  implementation opens every ancestor `O_RDONLY`, so a search-only ancestor
  may be conservatively rejected; `Available` still requires write access and
  is not an operation guarantee. Its permission-denial test silently skips
  when euid is root (rather than printing a skip); this run was non-root. No
  new Trash blocker for this slice was identified. Settings archive recovery
  remains unwired and untouched.

## Reference and standard mapping

`ShellViewModel.ApplyCachedThumbnailOrPreloadedIconAsync` attempts a cached
thumbnail for image files at layout size >=48 when `ShowThumbnails` is true,
then uses a preloaded icon. `LoadThumbnailAsync` chooses icon-only for disabled
thumbnails or sizes below 48, tries the cache and an icon, then may request a
non-cached thumbnail asynchronously. `FileThumbnailHelper` scales by DPI,
snaps to Windows shell sizes and delegates to the icon server; special font
handling exists. `FoldersSettingsService.ShowThumbnails` defaults to true.
Details, Grid/Cards and Column views have different icon/thumbnail roles (see
the inventory). This slice does not implement those behaviors or the setting.

The [freedesktop Thumbnail Managing Standard](https://specifications.freedesktop.org/thumbnail/latest-single/)
§4 specifies `$XDG_CACHE_HOME/thumbnails` with `normal`, `large`, `x-large`,
`xx-large`, and `fail`; the four nominal bounding sizes are 128, 256, 512 and
1024 pixels. §6 uses MD5 of the canonical URI for the PNG filename, not a
hash of file content. §5/7 require checking `Thumb::URI` and `Thumb::MTime`
for global entries (and `Thumb::Size` when present); decoding and validation
are essential before treating a candidate as usable. §8 puts failure records
in application-specific subdirectories of `fail`, not the success buckets.
§6.1 specifies restrictive cache permissions and checking source readability;
this detector neither certifies spec compliance nor reads the source. Shared
repositories (§10), URI construction, cache lookup, image decoding, metadata
checks, generation and failure records are deferred. The published page labels
itself 0.8.0 but its history and layout include the 0.9.0 size additions.

## Boundary and security

`thumbnail_capability.{h,cpp}` accepts an explicit absolute cache-home root
(not `thumbnails` itself) and a caller-supplied tri-state service observation.
No environment, service, D-Bus, provider, process, portal, package or image
bytes are touched. Invalid enum values reduce to unknown with a validity flag;
the other observations are echoed, not independently verified. Each location
has `NotChecked`, `Missing`, `Present`, or `Unavailable`, independent
read/search/write effective-process access results (`Yes`/`No`/`Unknown`), and
structured path, detail and errno diagnostics. Missing parents leave children
`NotChecked`, not falsely missing. Read/search and write are separate; combine
read and search when considering access to a directory. No write probe occurs.
One bad bucket does not suppress the others. The item status is always
`Unknown` and the structured fallback is icon-only/thumbnail-unverified; it
is not proof that a thumbnail, service or provider is absent. `fail` is a
separate location and never contributes a success claim.

Clean absolute roots (4096 characters/encoded bytes, 255 bytes per component,
no NUL/traversal/repeated separators, lossless filename encoding) are walked
from `/` using `fstatat` and `openat(O_PATH|O_DIRECTORY|O_NOFOLLOW)`. This
requires access to path ancestors, not enumeration of them; no other child
names are inspected. Descriptor-relative fixed children reject symlinks,
including dangling links. Errors are mapped to missing, non-directory,
permission, symlink or I/O; access errors other than definite permission denial
stay unknown. Only the five fixed buckets are inspected; no cache directory is
listed and no individual file, image or failure record is opened. Paths and
claims are untrusted; a caller must inject an appropriate root and must not
use this snapshot as authorization. A rename, mount or permission change can
race inspection, and `fstatat` followed by `openat` is not an atomic snapshot;
`O_NOFOLLOW` blocks a raced symlink but a raced directory replacement or mount
can change the observed object. Future file lookup must revalidate independently
using suitable descriptors and limits. Access checks can be affected by ACLs,
privileges, quotas, read-only mounts or later changes. No production UID/owner
or cache confidentiality guarantee is made here.

No new dependency: Qt Core is already project-selected and maintained under
Qt's existing LGPL/commercial terms; Linux/POSIX descriptor and access APIs
are public OS APIs. There is no extra source, package, license, or build
requirement; `O_PATH` is Linux-specific and appropriate to the target. A
thumbnail service client or image library is not justified for detection alone.
This is headless, unwired, and does not implement presentation.

## Verification (2026-12-09)

All tests used disposable `/tmp/files-test-env` HOME and XDG roots and each
filesystem case used `QTemporaryDir`; no real cache, Trash, mount, personal
file, desktop session, Omarchy, Hyprland or Wayland was consulted. Static Qt
6.5.3 (`-no-icu`), zlib 1.3.1 and libarchive 3.8.11 were built under `/tmp`
from pinned codeload tags using the recipe in `OMARCHY-NAME-SORT-SLICE.md`.
CMake 3.31.6, Ninja 1.11.1.4 and the PySide6 Essentials 6.5.3 wheel were
fetched from PyPI and **unpacked directly**, not installed with a package
manager. The full project built with `-Wall -Wextra -Wpedantic`, no project
warnings. Qt and the wheel are not sanitizer-instrumented.

| Check | Before editing | After |
|---|---|---|
| Native filtered CTest | 10/11; `name-comparison` fails under no-ICU | 11/12, same failure |
| ICU filtered re-check | 11/11, one existing chown skip | 12/12, one existing chown skip |
| `desktop-thumbnail` | not present | pass, 0 skips; actual non-root read/write/search denials tested |
| New test ASan + UBSan + LSan | n/a | pass, 0 skips, leak detection enabled, no reports; project code instrumented, static Qt not instrumented |

The four excluded targets are `fs-operations`, `fs-mounts`, `fs-wiring` (live
mounts or `/dev/shm`) and `fs-watcher` (fixed non-fixture path); this is not a
full-suite pass. Tests cover all service claims and invalid enum; absent and
non-directory roots/buckets, missing `thumbnails`, each bucket, readable but
unwritable root/bucket, search denial, symlinked/dangling and intermediate
components, malformed, overlong, relative and traversal paths, diagnostic
detail, fail records, and a fake PNG. Snapshot checks verify fixture files and
directory metadata unchanged. Unexpected I/O failures are mapped but were not
fault-injected. The root-mode cases explicitly print skips on privileged runs.

Exact commands after preparing the disposable toolchain (the same commands
were run on pristine source before editing with `/tmp/baseline-icu` instead):

```sh
export PATH=/tmp/files-tools/cmake/data/bin:/tmp/files-tools/ninja-1.11.1.4.data/scripts:$PATH
export HOME=/tmp/files-test-env/home XDG_CONFIG_HOME=/tmp/files-test-env/config
export XDG_DATA_HOME=/tmp/files-test-env/data XDG_CACHE_HOME=/tmp/files-test-env/cache
export XDG_RUNTIME_DIR=/tmp/files-test-env/runtime LC_ALL=C.UTF-8 QT_QPA_PLATFORM=offscreen
cmake -S linux -B /tmp/proto-build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install'
cmake --build /tmp/proto-build -j4
ctest --test-dir /tmp/proto-build --output-on-failure \
  -E '^(fs-operations|fs-mounts|fs-wiring|fs-watcher)$'
# /tmp/icu-safe.py is a copy of linux/tools/icu-recheck.py with REPO set to
# /home/user/Files and these four *-test target names filtered before -k.
python3 /tmp/icu-safe.py --qt /tmp/qtwidgets-install \
  --wheel /tmp/pyside/extracted/PySide6/Qt/lib --out /tmp/thumbnail-icu-final \
  --libarchive-prefix /tmp/libarchive-install --zlib-prefix /tmp/zlib-install
cmake -S linux -B /tmp/thumbnail-asan -G Ninja -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install' \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/thumbnail-asan --target desktop-thumbnail-test -j3
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 /tmp/thumbnail-asan/desktop-thumbnail-test
```

The MIME escape reproduction compiled `/tmp/mime-audit.cpp` with the 6.5.3
headers and ICU wheel QtCore against the unchanged `mime_open_with.cpp`; its
only files and symlink were in a `QTemporaryDir`. It printed
`intermediate symlink escape returned Found=1`. Desktop interoperability,
Omarchy/Wayland, Windows screenshots and thumbnail generation remain unverified.
