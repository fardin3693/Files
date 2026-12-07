# Rust conversion workspace

This directory is the staging ground for porting Files from C#/WinUI 3 to Rust.
It is **not wired into `Files.slnx`**: the C# build is untouched and the two
toolchains stay independent until the Rust code is ready to replace something.

```
rust/
├── AGENTS.md               entry point for every agent/session
├── Cargo.toml              workspace manifest
├── crates/
│   ├── files-core/         platform-neutral logic (no Win32, no UI)
│   └── files-cli/          reference harness that exercises files-core
├── ledgers/                durable memory between chats
│   ├── PORT_STATUS.tsv     module registry (single source of truth)
│   ├── BUILD_LOG.md        append-only session log (newest first)
│   ├── CHANGELOG.md        keep-a-changelog for the port
│   ├── DECISIONS.md        ADR log; open decisions block modules
│   ├── NEXT_AGENT.md       handoff: the next single task
│   ├── DEPENDENCIES.md     crate provenance (git-only in the sandbox)
│   ├── NOTEBOOK.md         live gotchas only (fixed ones are pruned)
│   ├── HANDOFFS.md         archive of outgoing handoffs (auto)
│   ├── budgets.json        context budgets, single source of truth
│   ├── RETIRED.tsv         C# files removed after Rust replacement
│   └── sessions/           S-00NN-<slug>.md narratives + <module>.BLOCK.md
├── scripts/
│   ├── setup.sh            install toolchain, write config, build + test
│   ├── env.sh              put rustc/cargo on PATH in a shell
│   ├── rustwork            session CLI (state/claim/done/close/compact/handoff)
│   └── check-ledgers.sh    schema + budget gate (also in CI)
└── docs/
    ├── MEMORY.md           current-state snapshot
    ├── MEMORY-POLICY.md    what to keep, prune, and archive (budgets)
    ├── PLAYBOOK.md         how a module moves from todo to done
    ├── CONVERSION.md       C# → Rust guardrails and layering
    └── STATUS.md           human-facing summary
```

## Quick start

```bash
bash rust/scripts/setup.sh              # once per machine
source rust/scripts/env.sh              # every new shell

rust/scripts/rustwork state             # claims, counters, health, bloat
rust/scripts/rustwork fresh core.path   # brief + baseline for the next module
rust/scripts/rustwork close --next "…"  # end a session: archive + budget gate

cd rust && cargo test --workspace
cargo run -p files-cli -- --size ..     # natural-sorted listing with sizes
```

This workspace is worked by short-lived AI chat sessions. **Read
[`AGENTS.md`](AGENTS.md) before touching anything**; it explains the ledger
system that lets a new chat continue exactly where the last one stopped.

`source rust/scripts/env.sh` is only needed for interactive shells; it is safe
to `source` repeatedly.

## Toolchain

| Item    | Version                    |
| ------- | -------------------------- |
| rustc   | 1.100.1 (2026-11-25)       |
| cargo   | 1.100.1 (2026-11-05)       |
| host    | x86_64-unknown-linux-gnu   |

The workspace declares `rust-version = "1.85"`, so stable toolchains from 1.85
upwards build it.

### Why not rustup here?

The Arena sandbox can only reach `github.com`, `codeload.github.com`,
`api.github.com`, `registry.npmjs.org`, `pypi.org` and `files.pythonhosted.org`.
`static.rust-lang.org` (rustup's channel server) and `crates.io` are blocked, so:

- the toolchain is installed from the `rustc-bin` PyPI wheels (rustc, cargo,
  rustdoc and the `x86_64-unknown-linux-gnu` std), and
- **new crates must come from git**, for example
  `serde = { git = "https://github.com/serde-rs/serde", tag = "v1.0.228" }`.
  A plain `serde = "1"` will fail until crates.io is reachable.

`rustc-bin` ships without its self-contained linker, so `setup.sh` writes
`rust/.cargo/config.toml` with:

```toml
[target.'cfg(all(target_os = "linux", target_env = "gnu"))']
rustflags = ["-C", "link-self-contained=no", "-C", "link-arg=-fuse-ld=bfd"]
```

The system linker is GCC 12's `bfd` (there is no `ld.lld` in the sandbox).
`rustdocflags` is set separately because doctests ignore target `rustflags`.

On a machine with unrestricted network access, prefer the standard route:

```bash
bash rust/scripts/setup.sh --rustup
```

It installs stable via rustup with `rustfmt`. The PyPI route only provides
`rustc`, `cargo` and `rustdoc` - **no `rustfmt` or `clippy`** - so formatting
and linting are unavailable in the sandbox. Keep edits `rustfmt`-clean by hand
(4-space indent, standard style) and run `cargo fmt`/`cargo clippy` on a
developer machine before opening a PR that touches `rust/`.

## Windows target

The conversion's destination is a Windows app, so CI and dev machines should add
the Windows targets through rustup:

```bash
rustup target add x86_64-pc-windows-msvc aarch64-pc-windows-msvc
```

Cross-compiling from Linux additionally needs the MSYS2 linker
(`x86_64-w64-mingw32-gcc` for `*-gnu` targets); the sandbox image does not ship
it. Prefer building Windows targets on Windows.

## Conventions

- Every crate is `#![forbid(unsafe_code)]` at the crate root unless it hosts
  Win32 bindings; FFI belongs in dedicated crates (see `docs/CONVERSION.md`).
- Modules mirror the C# file they are ported from, and the doc comment records
  the C# path so reviewers can diff behaviour.
- Public items get doc comments; behaviour-changing edge cases get a test that
  names the C# behaviour being preserved.
- Keep the C# and Rust trees building independently. Never move a C# project out
  of `Files.slnx` in the same PR that adds its Rust replacement.

## CI

The C# workflows under `.github/workflows` build on `windows-2025-vs2026` and do
not touch `rust/`. When the port grows past the scaffold, add a Linux job that
runs `cargo test --workspace` and a Windows job that runs
`cargo build --target x86_64-pc-windows-msvc`.
