# AGENTS.md — Rust port of Files

> Router for any agent picking up the C# → Rust port. Ported code lives in
> `rust/`; the C# app in `src/` is untouched by this workstream.
> **Branch of record:** `arena/05142bff-files`.

## 1. Read these first (≈1.5 k tokens, then stop)

| # | File | Why |
|---|------|-----|
| 1 | [`ledgers/NEXT_AGENT.md`](ledgers/NEXT_AGENT.md) | the single next task + traps |
| 2 | [`docs/MEMORY.md`](docs/MEMORY.md) | counts, in-flight work, blockers |
| 3 | tail of [`ledgers/BUILD_LOG.md`](ledgers/BUILD_LOG.md) | last 3 sessions: what broke |

Open these **on demand**: `ledgers/PORT_STATUS.tsv` (registry — the only
source of truth for status), `ledgers/NOTEBOOK.md` (when you hit a trap),
`ledgers/DECISIONS.md` (when a module is blocked), the C# source named in the
registry row (the spec), and the session file or `*.BLOCK.md` for the module you
continue.

## 2. Non-negotiable rules

1. **One module per session.** Claim it: `rustwork claim <module>`. Only `todo`
   rows are claimable; `blocked`/`planned` need `rustwork promote` first.
2. **Claims are sacred.** Never edit a module another agent owns (see the
   `owner` column). Expired (24 h) claims: `rustwork release <module> --stale`.
3. **`files-core` stays platform-neutral** — no `std::os::windows`, no `unsafe`,
   no COM. Win32 belongs in a future `files-win32`.
4. **Never delete or move a C# project.** Retirement is its own logged change
   (`ledgers/RETIRED.tsv`) after the Rust module is `done`.
5. **Dependencies need a record** in `ledgers/DEPENDENCIES.md` first; crates.io
   is blocked in the sandbox, so use git tags (see `README.md`).
6. **Leave memory, and leave it lighter.** See §3.
7. **Port tests, not hopes.** Every C# edge case gets a Rust test; deviations go
   in the session file.
8. **Keep the C# build green.** `rust/` changes never touch `Files.slnx` or C#.

## 3. Closing a session (the only part people skip — don't)

```bash
rustwork close --next "<the single next task>"
```

It archives the old handoff, folds 3+ session files into a `*.BLOCK.md`,
refreshes `MEMORY.md`, and **fails if any living file is over budget**. The
budgets, retention rules and what must never be deleted are in
[`docs/MEMORY-POLICY.md`](docs/MEMORY-POLICY.md). Delete/merge at least as much
as you add; if a budget truly must grow, change the policy in its own commit.

A session ended without a `close` (or with it failing) is a failed session even
if the code works — the next chat pays the tokens.

## 4. The 60-second start

```bash
cd /home/user/Files && source rust/scripts/env.sh
rust/scripts/rustwork state              # claims, next task, health, baseline
rust/scripts/rustwork fresh core.path    # full brief for one module
cd rust && cargo test --workspace        # must be green before you touch code
```

## 5. Tools

| Command | Purpose |
|---------|---------|
| `rust/scripts/env.sh` | put `rustc`/`cargo` on PATH |
| `rust/scripts/setup.sh` | one-time toolchain + linker config |
| `rust/scripts/rustwork` | `state` `fresh` `claim` `promote` `release` `note` `done` `close` `compact` `handoff` |
| `rust/scripts/check-ledgers.sh` | schema + budget gate (also in CI) |
| `cargo test --workspace` in `rust/` | the only definition of green |

`rustfmt`/`clippy` are missing from the sandbox toolchain; CI runs both, so
write standard-style Rust by hand.

## 6. Status vocabulary

`todo` ready · `claimed` owned by a live session · `done` predicate met ·
`blocked` waiting on a decision (`blocked-by:D-000N`) · `planned` dependency not
finished · `deferred` not this stage · `retired` C# removed.

Process detail: [`docs/PLAYBOOK.md`](docs/PLAYBOOK.md) · Layering and porting
guardrails: [`docs/CONVERSION.md`](docs/CONVERSION.md).
