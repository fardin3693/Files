# Next agent — handoff

> New chat: read this, `docs/MEMORY.md`, and the tail of `ledgers/BUILD_LOG.md`
> (~1.5 k tokens) — that is enough to continue. Rewritten by `rustwork close`.

**Last session:** `S-0004` (2026-12-07) · agent `unknown`

## Do this next

core.path — port src/Files.App/Helpers/PathNormalization.cs (NormalizePath + GetPathRoot, >=6 tests; decide ToUpperInvariant). core.patterns/core.settings_model stay blocked (D-0005/D-0006).

## Traps

`ledgers/NOTEBOOK.md` holds the sandbox/linker/crates.io gotchas. `core.*` is
platform-neutral (`D-0003`); dependencies need a `DEPENDENCIES.md` row. If you
stop early: session file + BUILD_LOG line, `rustwork release <module>`, then
`rustwork close --next "<what's left>"`. Never leave a silent claim.

## Health at handoff

- ok
