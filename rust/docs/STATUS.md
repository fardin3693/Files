# Port status

Updated 2026-12-07.

## Done

- [x] Rust workspace (`rust/Cargo.toml`) with `files-core` and `files-cli`.
- [x] Toolchain installable in the sandbox: `rust/scripts/setup.sh`
      (PyPI `rustc-bin` wheels, linker config, smoke test) and `--rustup` for
      normal machines.
- [x] `files-core::natural_sort` - port of `NaturalStringComparer` with 8 tests.
- [x] `files-core::size_format` - port of `ToSizeString` with 4 tests.
- [x] `files-cli` - natural-sorted directory listing with sizes.
- [x] `cargo test --workspace` green: 12 unit tests, 2 doctests, CLI smoke test.

## Next

1. **`files-core::path`** - port `Helpers/PathNormalization.cs`
   (`NormalizePath`, `GetPathRoot`) and `Helpers/LocationHelpers.cs`. These are
   pure string rules and are on the critical path for storage.
2. **`files-core::patterns`** - port `Helpers/RegexHelpers.cs` and the wildcard
   matching used by search.
3. **`files-storage` crate** - start with read-only enumeration and watching
   (`notify` crate, fetched from git). Keep write operations in C# until the
   read path is proven in the app.
4. **Windows job** - extend CI with `cargo test --workspace` on Linux and
   `cargo build --target x86_64-pc-windows-msvc` on Windows.

## Decisions to make before the UI stage

- Shell UI: native Rust window + existing XAML islands, or a web-based surface?
- Out-of-process `Files.App.Server` replacement contract.
- Whether `rg`-style search moves to Rust first (self-contained, high value).
