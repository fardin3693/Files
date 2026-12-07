# Memory policy — what to keep, where, and when to delete it

> **Every session inherits a context budget. Every session must leave it smaller
> or better, never bloated.** This file is the contract; `rustwork close` and
> `check-ledgers.sh` enforce it; `docs/PLAYBOOK.md` §5 is the checklist.
>
> Rule of thumb: **read ≤ 3 k tokens to start, write ≤ 1 k tokens of net-new
> memory to finish, archive ≤ 1 k tokens per session.** If a session adds more,
> it must delete/merge at least as much.

---

## 1. Living files (always read, must stay small)

These are read at the start of every session. They have hard budgets and are
rewritten, not appended to.

| File | Budget | Contains | Never contains |
| ---- | ------ | -------- | -------------- |
| `ledgers/NEXT_AGENT.md` | ≤ 1.2 kB (~300 tok) | one next task, 3–5 traps, health | history, plans beyond the next step |
| `docs/MEMORY.md` | ≤ 2 kB (~500 tok) | counts, in-flight, blockers, pointers | session narratives |
| `rust/AGENTS.md` | ≤ 4 kB (~1 k tok) | router, rules, vocabulary | per-module state (that's the registry) |
| `docs/PLAYBOOK.md` | ≤ 6 kB (~1.5 k tok) | the process and done criteria | decisions (those are D-ids) |
| `ledgers/PORT_STATUS.tsv` | one row per module | module state + predicate | prose |
| `ledgers/NOTEBOOK.md` | ≤ 5 kB, or pruned to 3 kB | **live** traps only | fixed traps (→ HANDOFFS), history |
| `ledgers/DECISIONS.md` | ≤ 6 kB | accepted decisions (short), open ones (with options) | implementation detail already in code |

`rustwork close` fails if a living file is over budget; `rustwork compact` is
the fix.

## 2. Durable history (append-only, never read in full)

| File | Written by | Read how |
| ---- | ---------- | -------- |
| `ledgers/BUILD_LOG.md` | `rustwork done`/`handoff` | **tail only** (last 3 entries) |
| `ledgers/CHANGELOG.md` | `rustwork done` | Unreleased section only |
| `ledgers/DEPENDENCIES.md` | whoever adds a crate | current table only |
| `ledgers/RETIRED.tsv` | retirement sessions | grepped, never read whole |
| `ledgers/sessions/S-00NN-*.md` | one per session | on demand, for the session you are continuing |
| `ledgers/HANDOFFS.md` | `rustwork handoff` (auto) | search only, when a current file lost a warning |

## 3. The close-time cleanup ritual (mandatory, ~5 minutes)

Small constant cost per session versus unbounded context growth. Order matters:

1. **Promote, don't duplicate.** Anything in `NOTEBOOK.md` that is now fixed or
   obvious becomes a `CHANGELOG.md` *Fixed* line and is **deleted** from the
   notebook. Notebook entries have an owner session (`S-00NN`); stale ones go.
2. **Fold the handoff.** Rewrite `NEXT_AGENT.md` as one task + traps. The old one
   is archived automatically to `HANDOFFS.md` — never paste history into the new
   one.
3. **Merge sessions into blocks.** When 3 sessions exist for one module, write a
   `BLOCK.md` in that module's session folder summarising them and delete the
   three detailed files (their key facts must already be in the block). Blocks are
   what the next agent should prefer reading.
4. **Keep decisions short.** An accepted decision is the title, one-line
   context, one-line consequence. Rationale that matters operationally moves to
   `NOTEBOOK.md`.
5. **Trim the registry notes.** `PORT_STATUS.tsv` notes are ≤ 120 characters and
   say *what blocks or constrains this module*, not how it was implemented.
6. **Refresh the snapshot.** `rustwork state --refresh-memory`.
7. **Run the gate.** `rustwork close --next "<one task>"` — it measures budgets,
   archives, refreshes, and prints the context bill you are handing over.

## 4. What must never be deleted

- `BUILD_LOG.md` entries (append-only; corrections are new entries).
- `CHANGELOG.md` released sections (`[S-0001]`, …).
- `DECISIONS.md` accepted/rejected decisions (they are why the code looks so).
- `RETIRED.tsv` rows and `HANDOFFS.md` content.
- Session narratives that are not yet folded into a `BLOCK.md`.
- Any file another agent's live claim depends on (check `rustwork state`).

## 5. Retention by phase

| Phase | What is kept | What is deleted |
| ----- | ------------ | -------------- |
| `done` module | registry row, one session narrative or block, changelog line | working notes, superseded tests notes, notebook entries for fixed traps |
| `blocked` module | row + blocker id + one-line options | long option analysis once a decision is accepted |
| abandoned session | `BUILD_LOG.md` line + "what failed" in the session file | its `claimed` row (release it) |
| retired C# | `RETIRED.tsv` row + changed changelog entry | C# file, pointer comment after one release |

## 6. Budgets are checkable

`rustwork close` prints:

```text
Context handover
  NEXT_AGENT.md        1.1 kB  (budget 1.2)  ok
  MEMORY.md            1.8 kB  (budget 2.0)  ok
  AGENTS.md            3.9 kB  (budget 4.0)  ok
  NOTEBOOK.md          4.2 kB  (budget 5.0)  ok
  DECISIONS.md         5.4 kB  (budget 6.0)  ok
  read-to-start        ~2.9 k tokens          ok
```

`check-ledgers.sh` enforces the same numbers in CI, so the budget cannot drift
silently. If a file genuinely needs to grow, raise the budget in this file in its
own change — and say why.

## 7. Starting cheap

A new chat that only needs "what's next" reads three files (~1.5 k tokens):
`ledgers/NEXT_AGENT.md`, `docs/MEMORY.md`, and the first 20 lines of
`ledgers/BUILD_LOG.md`. Everything else is pulled **on demand** — the registry
row for the module being claimed, the C# source for the behaviour, the notebook
for the trap you just hit.
