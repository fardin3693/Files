# Build log — append-only, newest first

> One block per session, written by `rustwork done` (or by hand when a session
> stops early — never delete an entry, append a correction instead). Each block
> answers: *what did this session do, what state did it leave, what broke*.
> The detailed narrative lives in `ledgers/sessions/<id>-<slug>.md`.
>
> Format:
> ```
> ## <session> — <YYYY-MM-DD> — <agent>
> **Modules:** `<id>` (<phase-after>)
> **Goal:** one line
> **Did:** what changed, files, test counts
> **State:** green/red + the exact command that proves it
> **Broke / reverted:** anything that failed, and why
> **Next:** the single next step
> ```

---

## S-0002 — 2026-12-07 — A00
**Module:** infra (no module closed)
**Did:** Added the agent memory system (`AGENTS.md`, MEMORY/PLAYBOOK, ledgers,
`rustwork` CLI, ledger checker), fixed the separator tests against the C#
source, marked blocked modules, added `.github/workflows/rust.yml`, updated
`.gitignore`/`.gitattributes` and the root `AGENTS.md` pointer.
See `sessions/S-0002-agent-memory-system.md`.
**State:** green — `cargo test --workspace` 12+2; ledgers 0 errors; tooling
exercised on a scratch copy (claim/note/done/handoff, conflict, stale takeover).
**Next:** `core.path`

## S-0001 — 2026-12-07 — A00
**Module:** `core.natural_sort`, `core.size_format` (done)
**Did:** Scaffolded the Cargo workspace, installed the sandbox toolchain,
ported natural sort (8 tests) and size formatting (4 tests + doctest), added
`files-cli`. Commit `9330eb0`. See `sessions/S-0001-bootstrap-ports.md`.
**State:** green — `cargo test --workspace` 12 tests + 2 doctests.
**Next:** durable memory for agent handoffs (done in S-0002)
