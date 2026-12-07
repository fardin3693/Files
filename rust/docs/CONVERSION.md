# C# → Rust conversion guardrails

The app is ~151k lines of C# across 1,235 files, plus 138 XAML views. A blind
rewrite is not viable; the port proceeds bottom-up, one service at a time, with
the C# implementation kept as the reference and the test oracle.

## Layering

| Layer            | Crate(s)                    | Contents                                                                 | Depends on |
| ---------------- | --------------------------- | ------------------------------------------------------------------------ | ---------- |
| Core logic       | `files-core`                | Sorting, size formatting, path rules, settings models, tag rules         | nothing    |
| Storage          | `files-storage` (next)      | Directory enumeration, watch, copy/move/delete, archives                 | `files-core` |
| Win32/COM        | `files-win32` (next)        | Shell APIs, known folders, elevated helpers, shortcuts                   | windows-rs |
| UI               | `files-app` (much later)    | WinUI replacement, view models                                            | all of the above |

Rules:

1. `files-core` stays platform-neutral: no `std::os::windows`, no `unsafe`, and
   paths arrive as `&Path`/`&str`, not as COM handles.
2. Every `unsafe` block lives in a Win32 crate and gets a `// SAFETY:` comment
   naming the invariant it relies on.
3. Crates that talk to Windows set `#![forbid(unsafe_op_in_unsafe_fn)]` and
   restrict `unsafe` to the module that wraps the FFI call.
4. No C# project is deleted until its Rust replacement is exercised by the app
   and covered by tests.

## What ports cleanly

These C# areas are pure logic and port roughly 1:1 with unit tests moved along:

| C# source                                             | Rust target                  | Status |
| ----------------------------------------------------- | ---------------------------- | ------ |
| `src/Files.App/Helpers/NaturalStringComparer.cs`      | `files-core::natural_sort`   | done   |
| `src/Files.App/Extensions/StringExtensions.cs`        | `files-core::size_format`    | done   |
| `Helpers/PathNormalization.cs`                        | `files-core::path`           | next   |
| `Helpers/RegexHelpers.cs`                             | `files-core::patterns`       | next   |
| `Data/Enums/*`                                        | plain `enum`s                | as consumed |

Things to watch when porting logic:

- **Culture.** `StringComparison.CurrentCultureIgnoreCase` has no direct Rust
  equivalent. The GUI sorts per user culture; `files-core` sorts ordinally and
  takes `ignore_case` explicitly. Do not paper over the difference - document it
  at the call site.
- **`long`/`ulong` sizes** become `u64`; `ByteSize` becomes `u128` in
  `size_format` to avoid overflow on EB values.
- **Nullable reference types** (`string?`) become `Option<&str>`; do not invent
  empty-string sentinels.

## What needs a design decision first

| Area                                     | Why it is hard                                                        |
| ---------------------------------------- | --------------------------------------------------------------------- |
| WinUI 3 UI (138 XAML files)              | No mature Rust WinUI binding; expect a native shell + web/egui hybrid |
| `Windows.Storage` / Shell COM            | `windows-rs` covers most of it; OLE drag-drop and preview handlers do not port 1:1 |
| `Files.App.Server` out-of-process WinRT  | Rust has no CsWinRT; an IPC contract has to be designed              |
| 7-Zip / archive interop (`7z.dll`)       | Native `7z` bindings via FFI, or the `sevenz-rust` crate               |
| Telemetering/AppLifecycle background tasks | Windows App SDK only; needs a Rust equivalent or a small C# island   |

## Testing strategy

- Ports keep their C# behaviour tests: write the Rust test from the C# test or
  from a recorded listing, not from intuition.
- `files-cli` exists so behaviour can be compared against the running C# app on
  the same folder (sorted listing, sizes) before a UI exists.
- Target `cargo test --workspace` green on Linux for `files-core`; Windows-only
  crates run their tests on Windows CI.

## Dependency policy

- Default to `std`. Add a crate only when it replaces a nontrivial slice of C#
  behaviour (e.g. `windows-rs` for Shell APIs).
- In this sandbox dependencies must be fetched from git because crates.io is
  blocked (see `README.md`). Record the exact git revision or tag.
- Keep the dependency set auditable: one `[workspace.dependencies]` entry per
  crate, no transitive surprise features.
