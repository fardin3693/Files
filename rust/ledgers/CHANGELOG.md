# Changelog — Rust port of Files

> Keep-a-changelog format, scoped to `rust/`. The C# app keeps its own release
> notes; this file records **what changed in the port** so the next agent (or a
> reviewer) can see the delta without reading diffs.
>
> Rules:
> - One line per module/behaviour change, prefixed with the type (`Added`,
>   `Changed`, `Fixed`, `Removed`, `Docs`).
> - Every entry lists the files it touched and the session id that made it.
> - On a session close, `rustwork done` moves entries from `Unreleased` to a
>   dated section grouped by session. Do not rewrite old sections.

## [Unreleased]

> Session `S-0002` (memory system) and `S-0001` (scaffold) are summarised below;
> per-module detail lives in `ledgers/sessions/`.

### Added
- `core.file_extensions` marked done (13 tests). Session `S-0004`.
- `files-core::file_extensions` — port of `FileExtensionHelpers`: all 32
  `Is*`/`Has*` predicates, 35 extension lists as consts (signable set, media
  lists, `Path.GetExtension` edge cases, directory guard from issue #17094),
  13 tests + 1 doctest.
  Files: `rust/crates/files-core/src/file_extensions.rs`,
  `rust/crates/files-core/src/lib.rs`. Session `S-0004`.
- Context hygiene: `docs/MEMORY-POLICY.md`, `ledgers/budgets.json`,
  `rustwork close` and `rustwork compact`. Session `S-0003`.
- Workspace: `files-core` + `files-cli`, toolchain setup scripts, linker config
  generator, ledger tooling (`scripts/rustwork`, `scripts/check-ledgers.sh`).
  Files: `rust/Cargo.toml`, `rust/scripts/*`. Session `S-0001`.
- `files-core::natural_sort` — port of `NaturalStringComparer` (extension-aware,
  numeric runs, leading zeros, separator rule), 8 tests.
  Files: `rust/crates/files-core/src/natural_sort.rs`. Session `S-0001`.
- `files-core::size_format` — port of `ToSizeString`/`ByteSize` binary and
  decimal units, 4 tests + 1 doctest.
  Files: `rust/crates/files-core/src/size_format.rs`. Session `S-0001`.
- `files-cli` — natural-sorted listing with optional sizes; smoke-tested.
  Files: `rust/crates/files-cli/src/main.rs`. Session `S-0001`.
- Agent memory system: `rust/AGENTS.md`, `docs/MEMORY.md`,
  `docs/PLAYBOOK.md`, `ledgers/*` (status, decisions, dependencies, notebook,
  handoff archive, retired, sessions), session CLI (`rustwork`) and ledger
  checker. Session `S-0002`.
- CI: `.github/workflows/rust.yml` (ledger check + Linux fmt/clippy/test,
  Windows MSVC build). Session `S-0002`.

### Changed
- `.gitignore` ignores `rust/target/` and `rust/.cargo/`; `.gitattributes`
  pins `*.rs`, `Cargo*.toml`, `*.sh` to LF. Session `S-0002`.

### Fixed
- `NaturalStringComparer` tests initially assumed separators were ignored
  everywhere; corrected to the C# rule (only when both sides have one at the
  same position). Session `S-0002`.
- Ledger tooling: session ids no longer truncate, notes resolve to the module's
  own session, parallel agents get distinct session numbers, and
  `blocked`/`planned` rows refuse claims until promoted. Session `S-0002`.

### Removed
- Nothing yet.

## [S-0001] - 2026-12-07 — Scaffold and first ports

See the Unreleased entries above; this section captures them at close time.
Toolchain: rustc/cargo 1.100.1 via PyPI `rustc-bin` (sandbox), rustup path
documented. `cargo test --workspace`: 12 unit tests + 2 doctests green.
