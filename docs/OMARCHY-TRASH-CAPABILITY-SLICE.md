# Module 6, slice 2 — freedesktop Trash capability detection

## Audit and scope

The Windows inventory (`OMARCHY-BASELINE-INVENTORY.md`, Delete and Recycle Bin
rows) describes Delete, Recycle Bin, restore, empty, and undo. The reference
`DeleteItemAction` invokes the shared delete action rather than exposing a
Linux storage contract. None of those interactive workflows are implemented
by this slice. Architecture decision §5 requires a failure, not automatic
permanent deletion, when Trash is unavailable. Module 4's existing
`canEstablishFreedesktopTrash()` checks candidate directories before Qt's
`QFile::moveToTrash` to avoid Qt 6.5's empty-location/current-directory bug,
checks for EXDEV, and is unchanged. This new API does not call or replace it.
Its stricter inspection is advisory, not a guarantee that Qt will use or accept
the same candidate.

The normative reference is [freedesktop Trash Specification 1.0](https://specifications.freedesktop.org/trash/1.0/),
§§5–6. For same-device items it recommends home `$XDG_DATA_HOME/Trash`;
for other devices it checks non-symlink sticky `$topdir/.Trash/$uid` before
`$topdir/.Trash-$uid`. Only after both fail may an implementation choose
home as a cross-device fallback or refuse. The handoff's `.Trash-$uid`/`.Trash`
shorthand is not the spec's ordering; this report uses the actual spec order.
The spec does **not** require fsck support; that requested diagnostic is
informational, never a reason to assert non-conformance. It also does not
require an existing Trash to have the restrictive modes enforced here.

## Boundary and behavior

`linux/src/integrations/trash_capability.{h,cpp}` is a Qt Core/POSIX-only,
read-only API with no new dependency, external process, environment lookup,
mount discovery, shell wiring, or mutation. Callers inject an absolute data
root, uid, item and top-directory strings, device relationship, and tri-state
read-only/full/fsck facts. No claim is made that those untrusted facts are
true; the caller must obtain them safely in a future integration. The module
does not even stat the source. Bad or incomplete facts receive diagnostics;
read-only/full/device results are reported per item, not inferred from a
successful directory check. `Available` means the existing *layout* passed
inspection only, **not** that trashing a specific item will succeed. Source
permissions, quotas, free inodes, ACLs, mount changes, collision reservation,
backend behavior, and concurrent changes can still prevent an operation.

Each existing user Trash root and `files`/`info` subdirectory must be a real
directory, owned by the supplied uid, not group/world writable, and accessible
for read/write/search to the effective process. This conservative hardening may
reject layouts the specification or an existing backend accepts. Shared
`.Trash` itself need not belong to the user: the spec requires that it is not a
symlink and has the sticky bit (the administrator-only sticky-check exception
is intentionally not supported); its uid child is subject to the stricter
checks above. Missing roots can be reported as creation candidates when the
existing parent is accessible; this is a hint, not a creation attempt or a
promise. Missing `files`/`info` makes a root unavailable. Per-mount candidates
are inspected only for different/unknown device relationships, in shared-then-
private order; both results are reported so a future caller can decide. The
module never creates missing paths or falls back to deletion.

`readTrashInfo` reads an explicitly named companion `info/<name>.trashinfo`,
never an item or an entire directory. The contract is `files/<name>` paired
with `info/<name>.trashinfo`, exact `[Trash Info]` header, unique `Path` and
`DeletionDate`, URL-percent-encoded path bytes, and local
`YYYY-MM-DDThh:mm:ss` time. The fixture test writes and reads the companion;
the service never writes metadata or checks pairing existence. It returns raw
decoded bytes for display, **not** an authorized restore path. It rejects
malformed encoding, embedded NUL, decoded relative `..`, duplicate keys,
invalid dates, non-regular files, multiple hard links, symlinks, and content
above 64 KiB. This is a deliberately conservative validator, not a full
desktop-entry parser or a restore implementation; raw non-UTF-8 original path
bytes are retained, but `QString` stored filenames cannot represent every
possible Unix filename.

Clean absolute injected roots are walked using directory descriptors and
`openat` with `O_NOFOLLOW`, and fixed child names prevent lexical escape.
Components, metadata names, errors and content are untrusted. Symlinked root
components and symlinked metadata are refused, rather than followed.
Descriptors reduce path races but cannot freeze an attacker-controlled tree or
mount topology: results are snapshots, not authorization or a substitute for
atomic descriptor-relative mutation and revalidation by a future writer.
Filesystem lookup and ACLs can fail; errno and useful per-location diagnostics
are returned. No user content is executed. As with the existing Qt stack,
Qt Core is provided by the project and maintained/licensed under the existing
Qt 6 choice; public Qt and Linux/POSIX APIs only, no private APIs or additional
package/build dependency. Runtime behavior and packaging on Omarchy are not
verified.

## Verification

See the final verification results below. Tests are synthetic or in disposable
`QTemporaryDir` roots; no real HOME, XDG, Trash, mount, or user file is
consulted by this slice's tests. Existing full-suite tests that query live
mountinfo/root mounts or use `/dev/shm` are not run under this task's stricter
no-real-mount guardrail. The watcher test is also excluded because it probes
a fixed non-fixture `/tmp` path. No Hyprland, Wayland, portal, desktop, or Omarchy
runtime was executed; no UX or Trash interoperability parity is claimed.

### Results (2026-12-09)

- Step 0: branch `arena/6600dff9-files`, clean working tree at base
  `0e7005683be876271fd5a29c95da13adf924c3a6`; no existing PR for the branch.
  The prior slice is already in this base (PR #16 merged). Recreated the
  documented Qt 6.5.3 static no-ICU, zlib 1.3.1 and libarchive 3.8.11
  toolchain in `/tmp`. Baseline tests were run from a pristine `git archive`
  of HEAD after implementation began, not before editing; this is a timing
  deviation, not a claim that the prescribed pre-edit gate ran in order.
- Release builds of pristine and updated sources completed with the project's
  `-Wall -Wextra -Wpedantic`: **no project compiler warnings**.
- Native CTest, filtered to the safe targets: pristine **9/10** and updated
  **10/11** passed. The only failure in each was the expected `name-comparison`
  abort with static `-no-icu`; this is **not a full-suite pass**. Four tests in
  each build were excluded as described above. The new `desktop-trash` passed.
- ICU-enabled PySide6 6.5.3 runtime re-check: pristine **10/10**, updated
  **11/11** passed, with the same four targets excluded. The foundation test
  reported one pre-existing chown skip. The helper script was copied to `/tmp`
  and adjusted only for the archived source root and exclusion list; these
  counts are not a full-suite result.
- New C++ `desktop-trash` rebuilt and passed **ASan + UBSan + LSan**,
  `detect_leaks=1`, halt-on-error, zero sanitizer reports. The prebuilt static
  Qt itself was not instrumented. An initial sanitizer run failed the newly
  added foreign-group test because the test and library were compiled across a
  concurrent source edit; after forcing a fresh library rebuild, it passed.
- `git diff --check` passed; `git diff 0e7005683be876271fd5a29c95da13adf924c3a6 -- src/ linux/src/main.cpp` was empty.

Representative commands (all HOME/XDG values set to disposable directories
under `/tmp/files-test-env`; `LC_ALL=C.UTF-8`):

```sh
cmake -S linux -B /tmp/baseline-build -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install'
cmake --build /tmp/baseline-build -j4
ctest --test-dir /tmp/baseline-build --output-on-failure \
  -E '^(fs-operations|fs-mounts|fs-wiring|fs-watcher)$'
python3 /tmp/icu-safe-current.py --qt /tmp/qtwidgets-install \
  --wheel /tmp/pyside/extracted/PySide6/Qt/lib --out /tmp/slice-icu \
  --libarchive-prefix /tmp/libarchive-install --zlib-prefix /tmp/zlib-install
cmake -S linux -B /tmp/trash-asan -DCMAKE_BUILD_TYPE=Debug \
  -DCMAKE_PREFIX_PATH='/tmp/qtwidgets-install;/tmp/libarchive-install;/tmp/zlib-install' \
  -DCMAKE_CXX_FLAGS='-fsanitize=address,undefined -fno-omit-frame-pointer -g -O1' \
  -DCMAKE_EXE_LINKER_FLAGS='-fsanitize=address,undefined'
cmake --build /tmp/trash-asan --target desktop-trash-test -j2
ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 \
  UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1 /tmp/trash-asan/desktop-trash-test
```

The full 14/15-target native suites and ICU re-checks were deliberately not
run: the handoff's fixture-only constraints override the old suite's live mount
smoke tests and non-fixture path. Revalidation on Omarchy remains future work.
