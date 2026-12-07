# S-0002 — 2026-12-07 — A00

> Session that turned the port from "a workspace" into "a workstream other
> chats can continue unattended". No module was ported; infrastructure only.

- **Agent:** A00
- **Module(s):** infra (no ledger row)
- **C# source:** none
- **Branch:** `arena/05142bff-files`

## Goal

Make the port survive chat resets and parallel agents by adding durable memory:
a status registry, a handoff file, session logs, decisions, and tooling that
writes them.

## What I read

- Root `AGENTS.md` (conventions, CRLF rule for C# files).
- Existing `rust/` docs written in `S-0001`.
- `NaturalStringComparer.cs` again, to verify the ported test expectations
  against the C# source rather than against my memory of it.

## What I did

- **Created** `rust/AGENTS.md` (router for agents), `rust/docs/MEMORY.md`
  (snapshot), `rust/docs/PLAYBOOK.md` (process), and the ledger set:
  `PORT_STATUS.tsv`, `BUILD_LOG.md`, `CHANGELOG.md`, `DECISIONS.md`,
  `NEXT_AGENT.md`, `DEPENDENCIES.md`, `NOTEBOOK.md`, `RETIRED.tsv`,
  `sessions/_TEMPLATE.md`.
- **Created** `rust/scripts/rustwork` (Python, stdlib only): `state`, `fresh`,
  `claim`, `release`, `note`, `done`, `handoff`. Claims become part of the
  module id (`<module>.claim-<agent>-<stamp>`), which is how parallel agents
  detect ownership without a lock server.
- **Created** `rust/scripts/check-ledgers.sh` (header/columns/phases/duplicate/
  stale-claim/session/changelog/dependency checks) for sessions and CI.
- **Fixed** the mis-modelled separator tests in `natural_sort.rs` found while
  re-reading the C#: separators are skipped only when both sides have one at
  the same position; a space (0x20) sorts before `-` ordinally, unlike the
  culture-aware C# comparer.
- **Changed** `.gitignore` (`rust/target/`, `rust/.cargo/`, session state) and
  `.gitattributes` (LF for `*.rs`, `Cargo*.toml`, `*.sh`).
- **Added** `.github/workflows/rust.yml`: Linux fmt + clippy + test, Windows
  MSVC build, path-filtered to `rust/**` so the C# CI is unaffected.
- **Marked** `core.patterns` and `core.settings_model` `blocked` with
  `blocked-by:` ids (D-0005, D-0006); `rustwork claim` now refuses them.

## Verification

```text
$ python3 -m py_compile scripts/rustwork          # ok
$ bash -n scripts/check-ledgers.sh                # ok
$ scripts/check-ledgers.sh
Ledgers valid: 0 errors, 0 warning(s)
$ cargo test --workspace
test result: ok. 12 passed; 0 failed
test result: ok. 2 passed; 0 failed   (doctests)
```

Command paths exercised on a scratch copy of `rust/` (not committed): claim →
note → done → handoff, a second agent's rejected claim, stale (25 h) takeover,
release, `fresh` on a claimed module, and `state --test`.

## Deviations from C#

None — no behaviour ported this session (the test fix restores C# behaviour).

## Ledger updates

- `PORT_STATUS.tsv`: `core.patterns` → `blocked` (D-0005),
  `core.settings_model` → `blocked` (D-0006); blocked rows carry `blocked-by:`.
- `CHANGELOG.md`: Unreleased entries for the memory system and CI.
- `DECISIONS.md`: raised D-0005, D-0006, D-0007 as `open`.
- `DEPENDENCIES.md`: recorded the sandbox network matrix; still zero crates.
- `NEXT_AGENT.md`: points at `core.path` with the `ToUpperInvariant` warning.

## Open questions / for the next agent

- D-0005 (which `regex` git tag) and D-0006 (JSON vs TOML settings) need a human
  decision. Do not unblock those rows without closing the decision first.
- `rustwork done` writes a generic handoff unless `--next` is given; put the
  real next step in every close.

## Next step

Port `core.path` (`src/Files.App/Helpers/PathNormalization.cs`).
