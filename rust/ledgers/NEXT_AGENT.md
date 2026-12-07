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
