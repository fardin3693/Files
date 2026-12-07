# Playbook — from zero to a merged, verified port

> Process-as-code for the Rust port of Files. If `docs/MEMORY.md` answers
> *where are we*, this file answers *how do I move a module forward*. Read both
> before touching code. Keep this file's rules durable; put state in the
> ledgers.

Agents work in **modules** (`rust/ledgers/PORT_STATUS.tsv`), never "the app".
One session moves **one or two modules**; a module is `done` only when its
acceptance predicate in the ledger is met and the session is logged.

---

## 0. Mandatory start sequence

Read order and baseline are in `rust/AGENTS.md` §1/§4 (~1.5 k tokens). Then, for
the module you claim, read its registry row, its C# source, and the existing
Rust module + tests before writing anything. A red `cargo test` gets fixed
before new work starts.

---

## 1. Claiming work (keeps parallel agents from colliding)

`rustwork claim <module>` appends `.claim-<agent>-<stamp>` to the module id,
sets `phase=claimed`, and opens a session draft. One module, one owner, until the
session closes or the claim expires (24 h; `rustwork state` flags stale ones).
Never edit another live claim's row — work on its dependency or take another
module.

---

## 2. Dependency order

`core.*` is independent of everything else; storage crates need `core.path`.
Honour the order in `PORT_STATUS.tsv`; if a ledger note says "requires X",
finish X first. Cross-cutting decisions are in `ledgers/DECISIONS.md` — a module
blocked by an open decision must not be started (e.g. `server.ipc` is blocked
by D-0007).

Only `todo` rows are claimable. When a dependency lands or a decision closes,
promote deliberately so nobody starts against a stale blocker:
`rustwork promote <module> [--decision-closed] [--unblock]`.

---

## 3. The port loop

1. **Read the C# implementation completely.** Note edge cases: culture,
   nullable inputs, exception paths, `unsafe` counterparts, resource strings.
2. **Write the Rust module** mirroring the C# file, with a doc comment naming
   the C# path. Keep `files-core` platform-neutral and free of `unsafe`.
3. **Port the behaviour tests**, not just happy paths. Name at least one test
   per C# edge case. Doctest the public surface.
4. Build and test locally:
   ```bash
   cd rust && cargo test -p <crate>
   cargo run -q -p files-cli -- <exercise-it>      # when it has a CLI surface
   ```
   In this sandbox `rustfmt`/`clippy` are unavailable — keep formatting
   standard by hand; CI enforces it.
5. **Compare against the C# app when possible** (same folder, same input) and
   paste the comparison into your session note. Behaviour that differs must be
   listed under *Deviations* with the reason.
6. **Update the ledger row** (`rustwork done <module>`), **append a CHANGELOG
   entry**, and **write the session file** (`rustwork note`).

---

## 4. Definition of done

All must be true: implementation has a doc comment naming the C# source; the
registry `predicate` is satisfied verbatim (symbols + test counts);
`cargo test -p <crate>` covers the ported edge cases; deviations documented in
the session file; a CHANGELOG line with files touched; the row is `phase=done`
with owner + session; `check-ledgers.sh` passes; no C# project moved in the same
change.

---

## 5. Writing the memory (the point of this system)

In order, then close:

1. **CHANGELOG** — one line per behaviour change, with files touched.
2. **Session file** — full narrative from `sessions/_TEMPLATE.md` (what was
   read, tried, passed, deviates, and what the next agent needs).
3. **Ledger** — row to `done` (`rustwork done <module> --tests N --note "…"`).
4. **Close** — `rustwork close --next "<one task>"`; it archives the handoff,
   folds old sessions, refreshes `MEMORY.md` and enforces budgets.

Facts, not encouragement. "`normalize_path` uppercases drive letters; C#
`GetFullPath` does not — intentional" is useful; "made good progress" is not.

### You are also the next agent's editor

Every session must leave the memory **smaller or better**, never just longer:

- **Fixed a notebook trap?** Delete it from `NOTEBOOK.md` and add the fact to
  `CHANGELOG.md` *Fixed*. The notebook is for *live* traps only.
- **Decision answered?** Collapse its options to one line in `DECISIONS.md` and
  `rustwork promote` the blocked modules.
- **Module finished?** Its detailed sessions become one `*.BLOCK.md`
  (`close` does this at 3 files). Do not let a module accumulate narratives.
- **Stale pointer?** If a file names something that no longer exists (renamed
  script, removed flag), fix it now — a wrong pointer costs the next chat more
  than a missing one.
- **Never delete**: build-log entries, released changelog sections, accepted
  decisions, retired rows, unfolded narratives.

Budgets and retention: [`MEMORY-POLICY.md`](MEMORY-POLICY.md). `close` fails if
you leave a living file over budget, so cleanup is enforced, not advisory.

---

## 6. Multi-agent etiquette

One owner per module (claims, not permission). Prefer small sessions that finish
one module over large ones that half-finish three. Stopping early is fine if you
leave the exact next command in the session file and release the claim. Touch
`rust/` only; the C# tree changes when a module is retired, in its own PR.

---

## 7. Retiring a C# module (when both implementations exist)

Only after the Rust implementation is exercised and `done`:

1. Add a `RETIRED` row to `ledgers/RETIRED.tsv` (old path, new path, session, PR).
2. Leave a one-line pointer comment in the C# file for one release, then delete
   it in a follow-up change that only removes code.
3. Update `PORT_STATUS.tsv` (`phase=retired`).

---

## 8. Escalating

Stop and ask a human when a behaviour needs Windows-only state (COM, registry,
locale), a dependency cannot be fetched, or an `open` decision blocks you.
Record the question in the session file and `NEXT_AGENT.md`, then take a
different module.
