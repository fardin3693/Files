#!/usr/bin/env bash
# Copyright (c) Files Community
# Licensed under the MIT License.
#
# Validates the port ledgers so a chat can trust them. Run before closing a
# session (rustwork done calls the same checks) and in CI.
#
# Usage: rust/scripts/check-ledgers.sh

set -uo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"
LEDGERS="$ROOT/ledgers"
errors=0
warnings=0

ok() { printf '  ok    %s\n' "$*"; }
warn() { printf '  warn  %s\n' "$*"; warnings=$((warnings + 1)); }
bad() { printf '  FAIL  %s\n' "$*"; errors=$((errors + 1)); }

echo "Checking ledgers in $LEDGERS"

# 1. Required files
for file in PORT_STATUS.tsv BUILD_LOG.md CHANGELOG.md DECISIONS.md NEXT_AGENT.md \
            DEPENDENCIES.md NOTEBOOK.md RETIRED.tsv HANDOFFS.md \
            sessions/_TEMPLATE.md; do
  if [[ -s "$LEDGERS/$file" ]]; then ok "$file"; else bad "$file missing or empty"; fi
done

# 2. Status table: header, column count, known phases, no duplicate modules
if [[ -f "$LEDGERS/PORT_STATUS.tsv" ]]; then
  header="$(head -n 1 "$LEDGERS/PORT_STATUS.tsv")"
  if [[ "$header" == "# module	crate	csharp	phase	owner	session	predicate	notes" ]]; then
    ok "PORT_STATUS.tsv header"
  else
    bad "PORT_STATUS.tsv header changed (tooling depends on it)"
  fi

  awk -F'\t' -v max=1000 '
    /^#/ || NF == 0 { next }
    {
      if (NF != 8) { printf "  FAIL  PORT_STATUS.tsv:%d has %d columns (want 8)\n", NR, NF; bad++ }
      phase[$4]++
      base = $1; sub(/\.claim-[A-Za-z0-9]+-[0-9]{8}T[0-9]{6}Z$/, "", base)
      if (base in seen) { printf "  FAIL  duplicate module %s (rows %s and %d)\n", base, seen[base], NR; bad++ }
      seen[base] = NR
      if ($4 == "done" && $6 == "-") { printf "  FAIL  %s done without a session id\n", base; bad++ }
      if ($4 == "claimed" && $1 !~ /\.claim-/) { printf "  FAIL  %s claimed without .claim- suffix\n", base; bad++ }
    }
    END {
      known["claimed"]; known["done"]; known["todo"]; known["planned"]; known["deferred"]; known["blocked"]; known["retired"]
      for (p in phase) if (!(p in known)) { printf "  FAIL  unknown phase %s\n", p; bad++ }
      done = phase["done"] + 0; total = 0
      for (p in phase) total += phase[p]
      printf "  ok    %d modules (%d done)\n", total, done
      exit bad > 0 ? 1 : 0
    }' "$LEDGERS/PORT_STATUS.tsv" || errors=$((errors + 1))
fi

# 3. Session files: id, date, module column present
if compgen -G "$LEDGERS/sessions/S-*.md" >/dev/null; then
  for session in "$LEDGERS"/sessions/S-*.md; do
    base="$(basename "$session")"
    if ! grep -q -- '- \*\*Module(s):\*\*' "$session"; then
      warn "$base has no Module(s) line"
    fi
  done
  ok "session files parse"
else
  warn "no session files yet (first session will create one)"
fi

# 3b. Blocked rows must name a decision or dependency
if [[ -f "$LEDGERS/PORT_STATUS.tsv" ]]; then
  if awk -F'\t' '
      /^#/ || NF == 0 { next }
      $4 == "blocked" && $8 !~ /blocked-by:/ {
        printf "  FAIL  %s is blocked but its notes do not say blocked-by:<id>\n", $1; bad++
      }
      END { exit bad > 0 ? 1 : 0 }' "$LEDGERS/PORT_STATUS.tsv"; then
    ok "blocked rows name their blocker"
  else
    errors=$((errors + 1))
  fi
fi

# 4. CHANGELOG structure
if [[ -f "$LEDGERS/CHANGELOG.md" ]]; then
  if grep -q '^## \[Unreleased\]' "$LEDGERS/CHANGELOG.md"; then
    ok "CHANGELOG has [Unreleased]"
  else
    bad "CHANGELOG.md lost its [Unreleased] heading"
  fi
fi

# 5. Every done module is mentioned in CHANGELOG (approximate, by basename)
if [[ -f "$LEDGERS/PORT_STATUS.tsv" && -f "$LEDGERS/CHANGELOG.md" ]]; then
  while IFS=$'\t' read -r module crate csharp phase owner session predicate notes; do
    [[ "$phase" == "done" ]] || continue
    base="${module%%.claim-*}"
    if ! grep -q -- "${base#core.}\|${base#storage.}\|$base" "$LEDGERS/CHANGELOG.md"; then
      warn "done module $base has no CHANGELOG mention"
    fi
  done < <(grep -v '^#' "$LEDGERS/PORT_STATUS.tsv")

  # 6. Docs that must still be referenced from AGENTS.md
  for doc in docs/MEMORY.md docs/PLAYBOOK.md ledgers/PORT_STATUS.tsv ledgers/NEXT_AGENT.md; do
    if grep -q "$doc" "$ROOT/AGENTS.md"; then ok "AGENTS.md -> $doc"; else bad "AGENTS.md no longer references $doc"; fi
  done
fi

# 7. Rust workspace sanity: no external deps without a record
lock="$ROOT/Cargo.lock"
dep_doc="$LEDGERS/DEPENDENCIES.md"
if [[ -f "$lock" ]]; then
  external="$(grep -c 'source = "registry+' "$lock" || true)"
  if [[ "$external" -gt 0 ]] && ! grep -q "registry+" "$dep_doc"; then
    warn "$external crates.io dependencies in Cargo.lock but none recorded in DEPENDENCIES.md"
  else
    ok "dependency ledger consistent"
  fi
fi

echo
if [[ "$errors" -gt 0 ]]; then
  printf 'Ledgers INVALID: %d error(s), %d warning(s)\n' "$errors" "$warnings"
  exit 1
fi
printf 'Ledgers valid: 0 errors, %d warning(s)\n' "$warnings"
