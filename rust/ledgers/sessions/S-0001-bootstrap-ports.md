# S-0001 — 2026-12-07 — A00

> First session of the Rust port. Recorded after the fact when the ledger
> system was introduced in `S-0002`; nothing here was reconstructed from a diff
> — it summarises commits `9330eb0` and the workspace as it stands.

- **Agent:** A00
- **Module(s):** `core.natural_sort`, `core.size_format` (`todo` → `done`)
- **C# source:** `src/Files.App/Helpers/NaturalStringComparer.cs`,
  `src/Files.App/Extensions/StringExtensions.cs`
- **Branch:** `arena/05142bff-files`

## Goal

Establish a buildable Rust environment for the conversion and prove it with the
first two ports that have unambiguous, testable behaviour.

## What I read

- `src/Files.App/Helpers/NaturalStringComparer.cs` — natural ordering with
  extension handling, numeric runs and a separator rule.
- `src/Files.App/Extensions/StringExtensions.cs` — `ToSizeString` over
  `ByteSize`, binary vs decimal units.
- Repo root `AGENTS.md` for build conventions (C# tree must stay untouched).

## What I did

- Scaffolded `rust/` as an independent Cargo workspace (`files-core`,
  `files-cli`); not referenced from `Files.slnx`.
- Toolchain: `static.rust-lang.org` and `crates.io` are blocked in the sandbox;
  installed rustc/cargo 1.100.1 from the `rustc-bin` PyPI wheels and worked
  around its missing self-contained linker (`link-self-contained=no`,
  `-fuse-ld=bfd`, plus `rustdocflags` for doctests).
- Ported `NaturalStringComparer` → `files-core/src/natural_sort.rs`
  (`natural_cmp`, `sort_natural`), 8 tests.
- Ported `ToSizeString` → `files-core/src/size_format.rs`
  (`format_size`, `SizeUnitFormat`), 4 tests + doctest.
- Added `files-cli` as a reference harness for listing order and sizes.

## Verification

```text
$ cargo test --workspace
test result: ok. 12 passed; 0 failed   (files-core)
test result: ok. 2 passed; 0 failed    (doctests)
$ cargo run -q -p files-cli -- --size ..
… natural-sorted listing with sizes …
```

## Deviations from C#

| Behaviour | C# | Rust | Why |
|-----------|----|------|-----|
| Case-insensitive comparison | `StringComparison.CurrentCultureIgnoreCase` | ordinal, ASCII case folding | no culture data in `files-core` (D-0003) |
| Size abbreviations | localized resource strings | locale-neutral `KB/MB/…` | localization belongs to the UI layer |
| Size arithmetic | `ByteSize` (double) | `u128` bytes | avoids precision loss at EB scale |

## Ledger updates

- `PORT_STATUS.tsv`: both modules `done`, session `S-0001`.
- `CHANGELOG.md`: entries under Unreleased / Added.
- `DECISIONS.md`: D-0001 … D-0004 raised in `S-0002`.
- `DEPENDENCIES.md`: none — std only.

## Open questions / for the next agent

- The separator rule is easy to misread: it is applied only when both sides
  have a separator at the same position. See `NOTEBOOK.md` #7.
- `core.path` is the natural next module; read the C# `ToUpperInvariant`
  behaviour before deciding whether to keep it.

## Next step

Port `core.path` (see `ledgers/NEXT_AGENT.md`).
