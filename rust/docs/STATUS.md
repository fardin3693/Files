# Port status

> **This file is a human summary. The machine-readable truth is
> [`../ledgers/PORT_STATUS.tsv`](../ledgers/PORT_STATUS.tsv)** — see
> [`../docs/MEMORY.md`](../docs/MEMORY.md) for the live snapshot and
> [`../ledgers/NEXT_AGENT.md`](../ledgers/NEXT_AGENT.md) for the next task.
> Do not list per-module state here; it drifts.

## Where the port stands

The workspace, toolchain and the memory system that keeps agent chats
continuous are in place. Two pure-logic modules are ported and green; the next
step is path normalisation, followed by file-extension predicates and regex
helpers.

| Area | State |
| ---- | ----- |
| Toolchain (sandbox + rustup) | done — `scripts/setup.sh` |
| `files-core` (platform-neutral logic) | 2 modules ported, tests green |
| `files-cli` (reference harness) | done — natural-sorted listing |
| Agent memory (ledgers, sessions, handoff) | done — `rust/AGENTS.md` |
| Context hygiene (budgets, folding, close gate) | done — `docs/MEMORY-POLICY.md` |
| Storage / interop / archives / UI | not started (sequence in the registry) |

## How the port stays continuous

- `rust/AGENTS.md` — router every agent reads first.
- `rust/docs/PLAYBOOK.md` — the loop a module goes through, done criteria.
- `rust/ledgers/` — registry, build log, changelog, decisions, dependencies,
  notebook, retired list, per-session narratives.
- `rust/scripts/rustwork` — `state`, `fresh`, `claim`, `note`, `done`, `close`,
  `compact`, `handoff`.
- `rust/scripts/check-ledgers.sh` — schema + context-budget checks (run in CI).
- Cleanup duty per session: `docs/MEMORY-POLICY.md` (budgets in
  `ledgers/budgets.json`, enforced by `rustwork close`).

## Known constraints

- Sandbox network: `static.rust-lang.org` and `crates.io` blocked; toolchain
  from PyPI wheels, dependencies from git (`README.md`, `DEPENDENCIES.md`).
- `rustfmt`/`clippy` unavailable locally; CI enforces both.
- No Rust WinUI binding; UI work is deferred pending D-0007.
