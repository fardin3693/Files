# <S-00NN> — <YYYY-MM-DD> — <agent>

> Copy this template with `rustwork new <module>` (it fills the header, the
> brief and the baseline). Fill every section before `rustwork done`; a session
> file is the *narrative* the next agent relies on. Facts, not status reports.

- **Agent:** <name/instance, e.g. A03>
- **Module(s):** `<module-id>` (`<phase before>` → `<phase after>`)
- **C# source:** `src/…`
- **Branch:** `arena/05142bff-files`

## Goal

One sentence: what this session set out to make true.

## What I read

- C# files and the behaviours they encode (list edge cases noticed).
- Existing Rust modules whose style was followed.

## What I did

- Files created/changed (paths).
- Symbols ported: `C#` → `rust_fn` one line each.
- Tests added, and which C# edge case each pins.

## Verification

```text
$ cargo test -p <crate>
… paste the tail of the output (test counts, pass/fail) …
```

- Baseline at start: <green/red, command>
- Comparison with the C# app (if any): <same folder, same input, observed diff>

## Deviations from C#

| Behaviour | C# | Rust | Why |
|-----------|----|------|-----|
| | | | |

> If none: write "None." — an empty table looks like an omission.

## Ledger updates

- `PORT_STATUS.tsv`: `<module>` → `<phase>`, predicate result.
- `CHANGELOG.md`: entry added (quote the heading).
- `DECISIONS.md`: new/updated decisions (ids) or "none".
- `DEPENDENCIES.md`: crates added (git tag + commit) or "none".

## Open questions / for the next agent

- <question or trap that would have saved this session an hour>

## Next step

The single next action, phrased as a command or one sentence.
