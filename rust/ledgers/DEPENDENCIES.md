# Dependencies and provenance

> Record every non-`std` dependency **before** it is used. In this sandbox
> `crates.io` is unreachable, so crates are pulled from git; the exact tag or
> commit must be listed here so a later agent can reproduce the build. Update
> this file in the same session that adds the dependency and reference the
> decision in `DECISIONS.md`.

## Current dependencies

| Crate | Version | Source | Vendored | Session | Decisions |
|-------|---------|--------|----------|---------|-----------|
| —     | —       | —      | —        | —       | —         |

`files-core` and `files-cli` use only `std` today. The workspace has **zero
external crates**, which is why `cargo test` runs offline.

## Sandbox network reality

| Host | Status | Consequence |
|------|--------|-------------|
| `github.com`, `codeload.github.com`, `api.github.com` | reachable | git dependencies work |
| `pypi.org`, `files.pythonhosted.org` | reachable | toolchain, Python tooling |
| `registry.npmjs.org` | reachable | JS tooling only |
| `static.rust-lang.org` | **blocked** | no rustup, no `rustup component add` |
| `crates.io`, `index.crates.io` | **blocked** | no `cargo add`, no version-only deps |

## How to add a crate (until crates.io is reachable)

```toml
# rust/crates/files-core/Cargo.toml
[dependencies]
regex = { git = "https://github.com/rust-lang/regex", tag = "1.11.1" }
```

Then:

1. `cargo build` — confirm it resolves from git and pins a commit in
   `Cargo.lock`.
2. Copy the resolved commit into the table above.
3. Add or update a decision in `DECISIONS.md` (D-0005 is the regex one).
4. Note the added crate in `CHANGELOG.md` (`Changed` or `Added`).

## Expected future dependencies

| Need | Candidate | When | Notes |
|------|-----------|------|-------|
| regex patterns (`core.patterns`) | `regex` | next | see D-0005 |
| settings serialization | `serde` + `serde_json`/`toml` | `core.settings_model` | see D-0006 |
| file watching (`storage.enumerate`) | `notify` | after `core.path` | platform watch backends |
| Win32/COM (`interop.win32`) | `windows` (windows-rs) | Windows stage | isolate `unsafe` |
| user-visible localisation | `fluent`/`rust-i18n` | UI stage | align with Crowdin flow |
| archives | `sevenz-rust` or FFI to `7z.dll` | archives stage | decide in D-0007 era |

## Toolchain provenance

- Local/sandbox: `rustc-bin` 1.100.1 wheels (pypi), see `README.md`.
- CI: `dtolnay/rust-toolchain@stable` (+ `rustfmt`, `clippy`).
- Host target: `x86_64-unknown-linux-gnu`; Windows target:
  `x86_64-pc-windows-msvc` (add via rustup on Windows machines).
