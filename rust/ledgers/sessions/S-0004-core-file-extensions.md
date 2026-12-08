# S-0004 — 2026-12-07 — A411

- **Agent:** A411
- **Module(s):** `core.file_extensions` (`claimed` → `done`)
- **C# source:** `src/Files.Shared/Helpers/FileExtensionHelpers.cs`
- **Branch:** `arena/05142bff-files`

## Goal

Port FileExtensionHelpers (all `Is*`/`Has*` predicates + extension lists).

## What I read

- The C# spec in full (399 lines): 32 `public static bool` members, three
  `IReadOnlyList` properties, the `_signableTypes` set, and the
  `IsBrowsableZipFile` `out`-param pattern.
- `dotnet/runtime` `System.IO.Path.GetExtension` (GitHub, main) to pin the
  extraction rules: scan from the end, stop at `/` or `\`, a terminal `.` yields
  empty, **no** `:` volume-separator check (so `"f.txt:stream"` → `".txt:stream"`).
  Modern .NET, not the .NET Framework version with `VolumeSeparatorChar`.
- `rust/docs/CONVERSION.md`: `string?` must become `Option<&str>`, no
  empty-string sentinels.
- Existing modules (`natural_sort`, `size_format`) for style; `rustfmt`
  `Configurations.md` + `overflow.rs`/`lists.rs` sources for hand-formatting
  rules (arrays >60 chars pack-fill at 100; call/macro args >60 go vertical;
  `fn_call_width`/`chain_width`=60, `array_width`=60, `max_width`=100).

## What I did

- Created `rust/crates/files-core/src/file_extensions.rs`; added
  `pub mod file_extensions;` + table row in `lib.rs`.
- Symbols: all 32 C# members → `has_extension` + 31 `is_*` snake_case fns
  (`IsPowerShellFile` → `is_powershell_file`, proper noun kept whole). Two
  C# default parameters became explicit args: `is_executable_file(.., exe_only)`,
  `is_signable_file(.., is_extension)`. `IsBrowsableZipFile` returns
  `Option<&'static str>` (the matched list pattern, like the C# `out`).
- 35 extension lists extracted **programmatically from the .cs** into consts
  (`PICTURE/VIDEO/AUDIO_EXTENSIONS` are `pub`, mirroring the C# properties;
  the duplicate `.xlsm` in `_signableTypes` is preserved). A cross-check script
  re-derives every list from the C# and diffs against the Rust — 0 mismatches.
- Helpers: `path_extension` (port of `Path.GetExtension`, Windows separators on
  every host), `is_blank` (`IsNullOrWhiteSpace`), `contains_ignore_case`
  (`Contains(..., OrdinalIgnoreCase)` for the browsable-zip scan).
- `has_extension` keeps the C# `Directory.Exists` guard (issue #17094) via
  `std::path::Path::is_dir` — tested with a real temp directory.
- Tests: 13 unit tests (one per predicate family + `has_extension` edge cases +
  const pins) covering all 32 predicates, plus 1 doctest.

## Verification

```text
$ cd rust && cargo test --workspace
running 25 tests   # 12 baseline + 13 new
test result: ok. 25 passed; 0 failed
running 3 doctests # 2 baseline + 1 new
test result: ok. 3 passed; 0 failed
```

- Baseline at start: green — `cargo test --workspace` 12 unit + 2 doctests.
- Comparison with C#: no runnable C# in the sandbox; the C# source is the
  oracle. `GetExtension` semantics were checked against dotnet/runtime source;
  lists diffed byte-for-byte by script (0 mismatches).
- One test typo found and fixed while running: `pack.MCWORK` → `pack.MCWORLD`
  (the C# list has `.mcworld`).

## Deviations from C#

| Behaviour | C# | Rust | Why |
|-----------|----|------|-----|
| Nullable input | `string?` | `Option<&str>` | CONVERSION.md guardrail; null and blank are both rejected at entry anyway |
| Variadic extensions | `params ReadOnlySpan<string>` | `&[&str]` | Rust has no `params` |
| Case folding | `OrdinalIgnoreCase` (Unicode simple fold) | ASCII folding (`eq_ignore_ascii_case` / `to_ascii_lowercase`) | every list entry is ASCII; differs only for exotic chars (e.g. U+212A KELVIN SIGN) that never occur in extensions |
| `Path.GetExtension` separators | Windows-only (`\`, `/`) | same rules on every host | the C# app is Windows-only; `files-core` must be deterministic and platform-neutral |
| Directory guard | `Directory.Exists` | `std::path::Path::is_dir` | std-only equivalent, same follow-symlink semantics |
| `IsBrowsableZipFile` out param | `out string? ext` | returns `Option<&'static str>` | idiomatic Rust; value is the matched list pattern, as in C# |
| Default parameters | `exeOnly = false`, `isExtension = false` | explicit `bool` args | Rust has no default parameter values |

None.

## Ledger updates

- `PORT_STATUS.tsv`: `core.file_extensions` → `done`, predicate
  `symbols:Is*,Has*;tests:13` (set by `rustwork done --tests 13`).
- `CHANGELOG.md`: Added entry for `files-core::file_extensions` (this session).
- `DECISIONS.md`: none.
- `DEPENDENCIES.md`: none — std-only, no new crates.

## Open questions / for the next agent

- Formatting was hand-checked against rustfmt's published width rules
  (`array_width` 60, `fn_call_width`/`chain_width` 60, `max_width` 100) because
  rustfmt is unavailable locally; if CI `cargo fmt --check` ever flags a line,
  it is a width nuance, not a behaviour issue.
- `path_extension` matches modern .NET (no `:` handling). If a future Windows
  caller needs alternate-data-stream awareness (`file.txt:stream`), that is a
  new decision, not a bug.

## Next step

`core.path` — port `src/Files.App/Helpers/PathNormalization.cs`
(`NormalizePath`, `GetPathRoot`, >=6 tests).

## Module brief (from PORT_STATUS.tsv)

- Module: `core.file_extensions`
- Crate: `files-core`
- C# source: `src/Files.Shared/Helpers/FileExtensionHelpers.cs`
- Predicate: `symbols:Is*,Has*;tests:>=10`
- Notes: 398 LOC of pure predicates; good first module
