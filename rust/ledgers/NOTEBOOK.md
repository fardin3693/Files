# Notebook — things learned the hard way

> Small, concrete gotchas that cost a session. One entry each: symptom → cause →
> fix. Add when you lose time; never delete (strike through when obsolete).
> This file saves the most time of any ledger; keep entries short.

## Sandbox and build

1. **`error: the self-contained linker was requested`** — the PyPI `rustc-bin`
   toolchain defaults to a self-contained link step but does not ship the
   linker. Fix: `rust/.cargo/config.toml` with
   `-C link-self-contained=no -C link-arg=-fuse-ld=bfd` (written by
   `scripts/setup.sh`). There is no `ld.lld` and no `-gnu` mingw cross linker in
   the image.
2. **Doctests fail with the same linker error while `cargo build` passes** —
   doctests are driven by rustdoc and ignore target `rustflags`. Set
   `[build] rustdocflags` as `setup.sh` does.
3. **`cargo add <crate>` fails with a network error** — `crates.io` is blocked.
   Add a `git = "https://github.com/…", tag = "…"` dependency instead; check
   `git ls-remote` first.
4. **`cargo fmt` / `cargo clippy`: "no such command"** — the PyPI toolchain has
   only rustc/cargo/rustdoc. CI enforces both; format by hand locally.
5. **Do not edit CRLF files with a tool that rewrites line endings** — C# files
   are CRLF in this repo (see `AGENTS.md` at the repo root). Rust files are
   pinned to LF by `.gitattributes`.

## Porting behaviour

6. **Culture is not ordinal.** `NaturalStringComparer` uses
   `CurrentCultureIgnoreCase`; our port is ordinal (`D-0003`). Spaces and
   punctuation sort differently (`"Chapter 3"` < `"chapter-1"` ordinally,
   opposite under some cultures). Tests pin this deliberately — don't "fix" it
   without a decision.
7. **Separator rule in `NaturalStringComparer`** — `-`/`_` are skipped only
   when *both* sides have one at the same position, not generally. An early
   test assumed otherwise and failed.
8. **Extension compared last** — names compare without their extension; the
   extension only breaks ties. `a.bin` sorts before `a.txt`, but `a` (no
   extension) compares against `a.bin` by plain bytes.
9. **`ToSizeString` depends on a setting** (`SizeUnitFormat`): binary units
   (1024) are the default, decimal (1000) optional. Our `format_size` takes the
   format explicitly; the CLI uses the default. Abbreviations are
   locale-neutral — localization is a UI concern.
10. **C# `ToUpperInvariant` on paths** — Files normalises paths to upper case
    for identity comparison. Rust should not silently do that; decide per
    module and record it.

## Ledger hygiene

11. **`PORT_STATUS.tsv` is tab-separated; eight columns, header starts with
    `#`.** `rustwork` appends `.claim-<agent>-<timestamp>` to the module name
    while claimed — that suffix is how parallel agents detect ownership.
12. **A session without a session file is invisible to the next agent.** Even
    a failed session gets `S-00NN-*.md` with *what was tried* and *why it
    failed*.
13. **Regenerate, don't hand-edit, the status snapshot.** `rustwork state`
    rewrites the counts in `docs/MEMORY.md`; hand-written narrative sections
    stay put.
