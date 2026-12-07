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

Run these in order. Do not skip; several are cheap and catch everything.

| # | Read / run | Why |
|---|------------|-----|
| 1 | `rust/AGENTS.md` | entry router, hard rules |
| 2 | `rust/docs/MEMORY.md` | project state snapshot (10 lines) |
| 3 | `rust/ledgers/PORT_STATUS.tsv` | pick a module that is `todo` and whose notes allow it |
| 4 | opening of `rust/ledgers/BUILD_LOG.md` | the last 3 entries: what was tried, what broke |
| 5 | `rust/ledgers/CHANGELOG.md` (Unreleased) | what is in flight from other agents |
| 6 | `rust/ledgers/NEXT_AGENT.md` | handoff from the previous session |
| 7 | the C# source named in the ledger row | the port's spec and test oracle |
| 8 | the existing Rust module + tests | match its style before adding |

Also run and record the baseline:

```bash
source rust/scripts/env.sh
cd rust && cargo test --workspace && cargo run -q -p files-cli -- --help >/dev/null
```

If the baseline is red, **stop porting** and fix or bundle it in
(`rustwork state red`) before doing anything else.

---

## 1. Claiming work (keeps parallel agents from colliding)

```bash
rustwork claim core.file_extensions
```

This renames the module (e.g. `core.file_extensions` → `core.file_extensions.claim-A00-20261207T161500Z`),
writes `phase=claimed`, and opens a session draft `S-00NN`. One module has one
owner until its session is closed or expired (24 h). To find abandoned claims:

```bash
rustwork state                 # lists claims with age; stale > 24 h are flagged
```

Never edit a line owned by another live claim. If a dependency blocks you, work
on the *dependency* first or take a different module — see §2.

---

## 2. Dependency order

`core.*` is independent of everything else; storage crates need `core.path`.
Honour the order in `PORT_STATUS.tsv`; if a ledger note says "requires X",
finish X first. Cross-cutting decisions are in `ledgers/DECISIONS.md` — a module
blocked by an open decision must not be started (e.g. `server.ipc` is blocked
by D-0007).

Rows move through `planned`/`blocked` → `todo` → `claimed` → `done`. Only `todo`
rows are claimable. When the dependency lands or the decision closes, promote
the row — this is a deliberate act so nobody starts a module whose blocker
still exists:

```bash
rustwork promote core.patterns --decision-closed --unblock   # after D-0005
rustwork promote storage.enumerate --unblock                 # after core.path
rustwork promote <module>                                    # planned -> todo
```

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

A module may be marked `done` only when all are true:

- [ ] Rust implementation merged on the branch with a doc comment naming the C# source.
- [ ] `cargo test -p <crate>` includes the ported edge-case tests and passes.
- [ ] The ledger `predicate` is satisfied verbatim (symbols and test counts are checked).
- [ ] Deviations documented (culture, precision, API differences) in the session file.
- [ ] `CHANGELOG.md` has an Unreleased entry with files touched.
- [ ] `PORT_STATUS.tsv` row has `phase=done`, owner, session id, predicate result.
- [ ] `file-health.sh` passes (`rust/scripts/check-ledgers.sh` too).
- [ ] No C# project was moved out of `Files.slnx` in the same change.

---

## 5. Writing the memory (the point of this system)

Every session **must** leave, in this order:

1. **CHANGELOG entry** — `[Unreleased] / <type>: <module> — <one-line behaviour>` plus a *Files* list. This is what a human skims.
2. **Session file** — `rust/ledgers/sessions/S-00NN-<slug>.md` from the template. The full narrative: what was read, what was tried, what passed, what differs, what the next agent should know. Written for someone with zero context.
3. **Ledger update** — status row, decisions log, and `docs/MEMORY.md` snapshot (regenerated by `rustwork state`).
4. **Handoff** — `rustwork handoff` archives the old `NEXT_AGENT.md` into
   `ledgers/HANDOFFS.md` and writes the new single next step.

Write facts, not encouragement. "`normalize_path` uppercases drive letters; C#
`GetFullPath` does not — intentional, matches Explorer sort order" is useful;
"made good progress" is not.

---

## 6. Multi-agent etiquette

- Exactly one live session may own a module; use claims, don't ask permission.
- Prefer small sessions. A session that owns one finished module beats one that
  half-finished three.
- If you must stop mid-module, record the exact next command in the session
  file and `DEPENDENCIES.md`; never leave a module `claimed` silently.
- Conflicts: `rustwork` refuses a claim on a module owned by another agent;
  take the next `todo` row instead of force-releasing (releasing is the
  owner's job, or an expired claim's).
- Touch `rust/` and `.github/workflows/rust.yml` only. The C# tree changes only
  when a module is retired, in its own PR.

---

## 7. Retiring a C# module (when both implementations exist)

Only after the Rust implementation is exercised and `done`:

1. Add a `RETIRED` row to `ledgers/RETIRED.tsv` (old path, new path, session, PR).
2. Leave a one-line pointer comment in the C# file for one release, then delete
   it in a follow-up change that only removes code.
3. Update `PORT_STATUS.tsv` (`phase=retired`).

---

## 8. Escalating

Escalate to a human (and stop) when:

- a C# behaviour cannot be reproduced without Windows-only state (COM, registry,
  locale) and the ledger predicate assumes it;
- a module needs a dependency that cannot be fetched in the sandbox;
- a decision in `DECISIONS.md` is marked `open` and blocks the module.

Record the question in the session file under *Open questions* and in
`NEXT_AGENT.md`; continue with a different module.
