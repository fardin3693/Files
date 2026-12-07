# S-0003 — 2026-12-07 — A00

> Session that made context growth self-limiting: budgets, a close gate, and a
> folding tool. The cleanup duty is now enforced, not advisory.

- **Agent:** A00
- **Module(s):** infra (no module closed)
- **C# source:** none
- **Branch:** `arena/05142bff-files`

## Goal

Make every session leave the memory smaller or better, and make it impossible to
end a session with a bloated context by accident.

## What I did

- **Added** `docs/MEMORY-POLICY.md`: living vs. durable files, per-file budgets,
  the 7-step close ritual, what must never be deleted, retention by phase.
- **Added** `ledgers/budgets.json` — the single source of truth both checkers read.
- **Added** `rustwork close` — archives the outgoing handoff, folds 3+ sessions
  into `<module>.BLOCK.md`, refreshes `MEMORY.md`, prints the context handover
  and **exits non-zero** when a living file or the read order is over budget.
- **Added** `rustwork compact <module>` — folds detailed session files into one
  short block, filtering template placeholders so blocks stay trustworthy.
- **Changed** `state` to report session bloat, and `claim` to warn when a module
  already has prior sessions.
- **Enforced** the budgets in `check-ledgers.sh` and added both checks to the
  Rust CI workflow.
- **Renamed** the measurement: `start (what's next)` ≈ 0.8 k tokens (3 files),
  `full orientation` ≈ 4.6 k tokens. Down from ~12 k before this session.
- **Deleted/merged** rather than added: `AGENTS.md` 6.9 → 3.7 kB,
  `PLAYBOOK.md` 7.2 → 5.9 kB (start sequence and done-checklist folded into the
  registry predicate and `AGENTS.md`), and the handoff generator lost ~60% of
  its boilerplate.

## Verification

```text
$ rustwork close            -> clean, budgets ok, exit 0
$ rustwork close            -> with NOTEBOOK.md padded to 11 kB: exit 1
$ check-ledgers.sh          -> 0 errors, budgets ok (same numbers as close)
$ cargo test --workspace    -> 12 unit tests + 2 doctests pass
```

Folding tested on a scratch copy: 3 core.path sessions -> `core.path.BLOCK.md`,
originals removed, only real notes kept.

## Deviations from C#

None — infrastructure only.

## Ledger updates

- `budgets.json` created; `MEMORY-POLICY.md` added; `README`, `STATUS`,
  `PLAYBOOK`, `AGENTS.md` rewritten shorter.
- `CHANGELOG.md`: Unreleased entries for the policy, gate and folding.
- `DECISIONS.md`: D-0008 (context budgets are enforced, never raised silently).

## Open questions / for the next agent

- If you legitimately need more room, raise the matching value in
  `budgets.json` **and** the `docs/MEMORY-POLICY.md` table in the same commit,
  with one line saying why. Silent budget creep defeats the system.
- `close --no-compact` is what CI runs (it must not rewrite sessions); run plain
  `close` locally so folding happens.

## Next step

Port `core.path` (unchanged from `NEXT_AGENT.md`).
