# Decisions log (ADR-lite)

> Append-only. Each decision is numbered, has a status (`accepted`, `open`,
> `rejected`, `superseded`), a date, and the session that raised it. An `open`
> decision blocks every module whose ledger row names it — see
> `PORT_STATUS.tsv` notes and `DEPENDENCIES.md`.
>
> Add a decision when you make a choice that a future agent could reverse by
> accident: a crate added, a behaviour deviated from C#, a layering rule bent.
> Link the module id and session id.

| ID | Status | Date | Title |
|----|--------|------|-------|
| D-0001 | accepted | 2026-12-07 | Port bottom-up into a separate `rust/` workspace |
| D-0002 | accepted | 2026-12-07 | Toolchain from PyPI `rustc-bin` in the sandbox |
| D-0003 | accepted | 2026-12-07 | `files-core` is platform-neutral, ordinal comparisons |
| D-0004 | accepted | 2026-12-07 | C# and Rust build independently; no solution edits |
| D-0005 | open | 2026-12-07 | First git dependency (expected: `regex`, then `serde`) |
| D-0006 | open | 2026-12-07 | Settings serialization format (JSON vs TOML) |
| D-0007 | open | 2026-12-07 | UI strategy and WinRT server replacement contract |
| D-0008 | accepted | 2026-12-07 | Context budgets are enforced, not advisory |

---

## D-0001 — Port bottom-up into a separate `rust/` workspace

- **Status:** accepted · 2026-12-07 · `S-0001` · modules: all
- **Context:** 151k lines of C#, 138 XAML views; a rewrite is not viable.
- **Decision:** New Cargo workspace in `rust/`, one module per C# file/cluster,
  starting from pure logic (`files-core`) before storage and UI. The app keeps
  building from C# during the whole port.
- **Consequences:** two toolchains in one repo; `rust/` is not in
  `Files.slnx`; retirement of C# code is a separate, logged change.

## D-0002 — Toolchain from PyPI `rustc-bin` in the sandbox

- **Status:** accepted · 2026-12-07 · `S-0001` · modules: infra
- **Context:** `static.rust-lang.org` (rustup) and `crates.io` are blocked in
  the Arena sandbox; pypi and github are reachable.
- **Decision:** `scripts/setup.sh` installs rustc/cargo 1.100.1 from the
  `rustc-bin` wheels when rustup is unreachable, writes a linker config
  (`link-self-contained=no`, `-fuse-ld=bfd`, plus `rustdocflags`), and offers
  `--rustup` for normal machines. CI uses the official rustup action.
- **Consequences:** no `rustfmt`/`clippy` locally; formatting is CI-enforced.
  Toolchain lives outside git; `env.sh` puts it on PATH.

## D-0003 — `files-core` is platform-neutral, ordinal comparisons

- **Status:** accepted · 2026-12-07 · `S-0001` · modules: `core.*`
- **Context:** C# relies on `StringComparison.CurrentCultureIgnoreCase`
  (`NaturalStringComparer`). Rust has no direct culture-aware equivalent
  without ICU data and a much larger dependency surface.
- **Decision:** `files-core` compares ordinally and takes `ignore_case`
  explicitly. Culture-aware ordering, if needed, is a UI-layer concern and a
  new module (`core.culture_sort`) with its own decision.
- **Consequences:** listing order may differ from the C# app for non-ASCII
  names. Documented in `natural_sort.rs`; test `separates_names_by_punctuation_or_digits`
  pins the difference.

## D-0004 — C# and Rust build independently

- **Status:** accepted · 2026-12-07 · `S-0002` · modules: all
- **Context:** parallel agents editing two build systems in one change creates
  unverifiable PRs.
- **Decision:** `rust/` changes never edit `Files.slnx` or C# sources. Removing
  a C# implementation requires the Rust module to be `done` first and is logged
  in `ledgers/RETIRED.tsv` (playbook §7).
- **Consequences:** temporary duplication during migration; both CI pipelines
  must stay green.

## D-0005 — First git dependency (expected: `regex`, then `serde`)

- **Status:** **open** · 2026-12-07 · `S-0002` · modules: `core.patterns`,
  `core.settings_model`
- **Question:** which crate version/tag do we pin, and do we vendor it?
  Candidate: `regex` at a git tag (e.g. `1.11.x`), then `serde` + a serializer.
- **Blocks:** `core.patterns` until recorded. Record the resolved tag and
  reason in `DEPENDENCIES.md` and close this decision.
- **Default if unanswered:** port `RegexHelpers` patterns with a small
  hand-written matcher only where trivial; do not add the crate ad hoc.

## D-0006 — Settings serialization format (JSON vs TOML)

- **Status:** **open** · 2026-12-07 · `S-0002` · modules: `core.settings_model`
- **Question:** the C# app persists settings as JSON; do we keep JSON for
  migration compatibility or use TOML for hand-editability?
- **Blocks:** `core.settings_model`.
- **Default if unanswered:** keep JSON for drop-in compatibility with existing
  profiles; revisit once the UI consumes settings.

## D-0007 — UI strategy and WinRT server replacement contract

- **Status:** **open** · 2026-12-07 · `S-0002` · modules: `ui.shell`,
  `server.ipc`
- **Question:** no mature Rust WinUI binding exists. Options: native window +
  XAML islands, egui/iced, or a web surface; `Files.App.Server` (out-of-process
  CsWinRT) has no Rust equivalent.
- **Blocks:** `ui.shell`, `server.ipc` (both `deferred` until this closes).
- **Default if unanswered:** keep porting headless modules; the UI stays C#.

## D-0008 — Context budgets are enforced, not advisory

- **Status:** accepted · 2026-12-07 · `S-0003` · modules: infra
- **Context:** each agent chat pays the full start-read cost; unbounded ledgers
  make later sessions slower and worse at prioritising.
- **Decision:** `ledgers/budgets.json` holds per-file budgets; `rustwork close`
  and `check-ledgers.sh` fail when exceeded; sessions fold into
  `<module>.BLOCK.md` at 3 files (`docs/MEMORY-POLICY.md`).
- **Consequences:** raising a budget requires editing the JSON *and* the policy
  table in one commit with a reason. CI runs `close --no-compact`, so a bloated
  hand-off breaks the build.
