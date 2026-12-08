# Handoff history

> Every `NEXT_AGENT.md` is archived here before it is rewritten, so
> detail a later session dropped is never lost. Append-only, newest first.

---

# Next agent — handoff

> New chat: read this, `docs/MEMORY.md`, and the tail of `ledgers/BUILD_LOG.md`
> (~1.5 k tokens) — that is enough to continue. Rewritten by `rustwork close`.

**Last session:** `S-0004` (2026-12-07) · agent `unknown`

## Do this next

Nothing claimed. Review `PORT_STATUS.tsv` and DECISIONS.md, then claim the first todo row (previous session `S-0004`).

## Traps

`ledgers/NOTEBOOK.md` holds the sandbox/linker/crates.io gotchas. `core.*` is
platform-neutral (`D-0003`); dependencies need a `DEPENDENCIES.md` row. If you
stop early: session file + BUILD_LOG line, `rustwork release <module>`, then
`rustwork close --next "<what's left>"`. Never leave a silent claim.

## Health at handoff

- ok

---

# Next agent — handoff

> New chat: read this, `docs/MEMORY.md`, and the tail of `ledgers/BUILD_LOG.md`
> (~1.5 k tokens) — that is enough to continue. Rewritten by `rustwork close`.

**Last session:** `S-0003` (2026-12-07) · agent `A00`

## Do this next

Port core.path (PathNormalization.cs): NormalizePath + GetPathRoot, >=6 tests; decide ToUpperInvariant. core.patterns/core.settings_model stay blocked (D-0005/D-0006).

## Traps

`ledgers/NOTEBOOK.md` holds the sandbox/linker/crates.io gotchas. `core.*` is
platform-neutral (`D-0003`); dependencies need a `DEPENDENCIES.md` row. If you
stop early: session file + BUILD_LOG line, `rustwork release <module>`, then
`rustwork close --next "<what's left>"`. Never leave a silent claim.

## Health at handoff

- ok

---

# Next agent — handoff

> New chat: read this, `docs/MEMORY.md`, and the tail of `ledgers/BUILD_LOG.md`
> (~1.5 k tokens) — that is enough to continue. Rewritten by `rustwork close`.

**Last session:** `S-0002` (2026-12-07) · agent `unknown`

## Do this next

Port core.path (PathNormalization.cs): NormalizePath + GetPathRoot, >=6 tests; decide ToUpperInvariant. core.patterns/core.settings_model stay blocked (D-0005/D-0006).

## Traps

`ledgers/NOTEBOOK.md` holds the sandbox/linker/crates.io gotchas. `core.*` is
platform-neutral (`D-0003`); dependencies need a `DEPENDENCIES.md` row. If you
stop early: session file + BUILD_LOG line, `rustwork release <module>`, then
`rustwork close --next "<what's left>"`. Never leave a silent claim.

## Health at handoff

- ok

---

# Next agent — handoff

> Rewritten by `rustwork handoff` at 2026-12-07. One task, the facts to start it,
> the traps. If you are a new chat: read `docs/MEMORY.md`, then this, then the
> top of `ledgers/BUILD_LOG.md` — that is enough to continue.

**Last session:** `S-0002` (2026-12-07) · agent `A00`
**State:** run `rust/scripts/rustwork state` for claims; CI is authoritative.

## Do this next

Claim and port core.path (src/Files.App/Helpers/PathNormalization.cs): NormalizePath + GetPathRoot, >=6 tests; decide the ToUpperInvariant question (NOTEBOOK #3). core.patterns and core.settings_model stay blocked on D-0005/D-0006.

## Facts and traps

Read `ledgers/NOTEBOOK.md` before debugging anything; the sandbox linker and
crates.io gotchas are all there. `core.*` work stays platform-neutral (`D-0003`);
dependencies need a `DEPENDENCIES.md` row and a decision.

## Health at handoff

- ok - ledgers consistent

## If something goes wrong

Record it in the session file and `ledgers/BUILD_LOG.md`, set the module back
to `todo` (`rustwork release <module>`), and run `rustwork handoff "<what's left>"`
before stopping. Never leave a silent claim.
