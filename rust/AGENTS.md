# AGENTS.md — Rust port of Files

> Entry point for any AI agent (or human) picking up work on the C# → Rust port
> of Files. This file is a **router**: it tells you which file to read and which
> rules are non-negotiable. The ported code lives in `rust/`, the C# app in
> `src/` and is untouched by this workstream.

**Repository:** `files-community/Files` (fork under active port)
**Branch of record:** `arena/05142bff-files`
**Workstream started:** 2026-12-07

---

## 1. Read these, in order, before writing anything

| Order | File | What it gives you |
|-------|------|-------------------|
| 1 | [`docs/MEMORY.md`](docs/MEMORY.md) | 10-line state snapshot: what is done, in flight, next |
| 2 | [`ledgers/PORT_STATUS.tsv`](ledgers/PORT_STATUS.tsv) | the module registry — **the only source of truth for status** |
| 3 | [`ledgers/BUILD_LOG.md`](ledgers/BUILD_LOG.md) | chronological append-only log of every session ever run |
| 4 | [`ledgers/NEXT_AGENT.md`](ledgers/NEXT_AGENT.md) | handoff notes from the previous session |
| 4b | [`ledgers/NOTEBOOK.md`](ledgers/NOTEBOOK.md) | gotchas that already cost someone a session |
| 5 | [`ledgers/CHANGELOG.md`](ledgers/CHANGELOG.md) | user-visible changes, Unreleased section |
| 6 | [`ledgers/DECISIONS.md`](ledgers/DECISIONS.md) | architectural decisions; `open` items block work |
| 7 | [`docs/PLAYBOOK.md`](docs/PLAYBOOK.md) | how a module moves from todo to done (process) |
| 8 | [`docs/CONVERSION.md`](docs/CONVERSION.md) | layering, what ports cleanly, what needs design |

Do not start coding from memory or from this file alone — step 1 to 4 take two
minutes and prevent duplicated work.

---

## 2. Where things live

```
rust/
├── AGENTS.md                   ← you are here
├── README.md                   toolchain + sandbox constraints
├── docs/
│   ├── MEMORY.md               current state snapshot (regenerate: rustwork state check)
│   ├── PLAYBOOK.md             step-by-step process
│   ├── CONVERSION.md           C# → Rust guardrails per area
│   └── STATUS.md               human-facing summary
├── ledgers/                    ← durable memory between chats
│   ├── PORT_STATUS.tsv         module registry (claimed/done/todo/planned/deferred/retired)
│   ├── BUILD_LOG.md            append-only session log (newest first)
│   ├── HANDOFFS.md             archive of earlier handoffs
│   ├── CHANGELOG.md            keep-a-changelog format
│   ├── DECISIONS.md            ADR log; open decisions block modules
│   ├── NEXT_AGENT.md           handoff: next step, warnings, traps
│   ├── HANDOFFS.md             archive of every previous handoff
│   ├── DEPENDENCIES.md         crate/dependency provenance (git-only in sandbox)
│   ├── RETIRED.tsv             C# files removed after a Rust replacement lands
│   ├── NOTEBOOK.md             gotchas learned the hard way
│   └── sessions/               one file per session: S-00NN-<slug>.md
├── crates/
│   ├── files-core/             platform-neutral logic (no unsafe)
│   └── files-cli/              reference harness
└── scripts/
    ├── setup.sh, env.sh        toolchain
    ├── rustwork                the session CLI (new/claim/note/handoff/state)
    └── check-ledgers.sh        integrity checks for ledgers + status table
```

The C# sources of truth are named per module in `PORT_STATUS.tsv`. Never
port from memory: always read the C# file being replaced.

---

## 3. Non-negotiable rules

1. **One module per session.** Pick a `todo` row, `rustwork claim` it, finish
   it. Do not half-port two modules so one looks done.
2. **Claims are sacred.** If a module is `claimed` by another agent (see the
   `owner` column), don't touch it; if the claim is older than 24 h you may
   release it with `rustwork release <module> --stale` and say so in your
   session file.
3. **`files-core` stays platform-neutral**: no `std::os::windows`, no
   `unsafe`, no COM. Win32 belongs in `files-win32` (not created yet).
4. **Never delete or move a C# project.** Retirement is its own change, logged
   in `ledgers/RETIRED.tsv`, after the Rust module is `done`.
5. **Dependencies must be recorded** in `ledgers/DEPENDENCIES.md` before use.
   In this sandbox crates.io is blocked — use git dependencies (see README).
6. **Leave memory.** No session ends without: CHANGELOG entry, session file,
   ledger update, `rustwork handoff`. A chat that ends without these is a failed
   session even if the code works.
7. **Tests are ported, not imagined.** Each C# edge case gets a Rust test named
   after it; deviations are documented in the session file.
8. **Keep the C# build green.** `rust/` changes must not touch `Files.slnx`
   or C# sources.

---

## 4. The 60-second start

```bash
cd /home/user/Files
source rust/scripts/env.sh
rust/scripts/rustwork state                 # claims, next task, health
rust/scripts/rustwork new core.path --goal "Port PathNormalization"
#   -> prints: session id, files to read, ledger row, exact next step
cd rust && cargo test --workspace           # baseline must be green
```

Then follow `docs/PLAYBOOK.md` §3 (the port loop). When finished:

```bash
rust/scripts/rustwork done core.path --tests 9 --note "…short summary…"
rust/scripts/rustwork handoff "Next: core.patterns (regex via git dep)"
rust/scripts/check-ledgers.sh
```

---

## 5. Tools

| Command | Purpose |
|---------|---------|
| `rust/scripts/env.sh` | put `rustc`/`cargo` on PATH (source it) |
| `rust/scripts/setup.sh` | one-time toolchain install + linker config |
| `rust/scripts/rustwork` | session lifecycle: `state`, `fresh`, `claim`, `note`, `done`, `handoff`, `release`, `promote` |
| `rust/scripts/check-ledgers.sh` | validates TSV schema, session files, changelog headings |
| `cargo test --workspace` in `rust/` | the only definition of green |
| `cargo run -q -p files-cli -- <path>` | reference harness for listing/sorting behaviour |

`rustfmt`/`clippy` are unavailable in the sandbox toolchain; CI
(`.github/workflows/rust.yml`) enforces both, so write standard-style Rust.

---

## 6. Status vocabulary

| Phase | Meaning |
|-------|---------|
| `todo` | ready to claim; C# source identified |
| `blocked` | waiting on a decision (`blocked-by:D-000N`); promote when it closes |
| `claimed` | owned by a live session (see `owner`); only the owner may edit it |
| `done` | predicate met, tests passing, memory written |
| `planned` | sequenced but blocked on a dependency or decision |
| `deferred` | intentionally not this stage (e.g. UI) |
| `retired` | C# implementation removed, Rust is the only one |

---

## 7. When in doubt

- Unsure what to do next → `ledgers/NEXT_AGENT.md` and the first `todo` row.
- Unsure how a behaviour should work → the C# file, then
  `ledgers/DECISIONS.md`; if still unclear, record an open question and pick a
  different module.
- Unsure whether it is done → the predicate column and §4 of the playbook.
