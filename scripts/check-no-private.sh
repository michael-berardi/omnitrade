#!/usr/bin/env bash
# Fails if anything private (signal packs, profiles, data, private source lists, decrypted packs)
# is tracked or staged in this public repo. Run before every commit/release.
set -euo pipefail
cd "$(git rev-parse --show-toplevel)"
bad=0
files=$(git ls-files --cached --others --exclude-standard)
while IFS= read -r f; do
  case "$f" in
    *.pqs|*.pqv|*.private.*|*sources.private*|data/prices/*|data/series/*|packs/*|vault/*|research/*)
      echo "private file in public tree: $f"; bad=1;;
  esac
done <<< "$files"
# Denylist of private identifiers lives OUTSIDE this repo (private signals repo).
deny="${OMNITRADE_DENYLIST:-$HOME/.config/omnitrade/denylist.txt}"
if [ -f "$deny" ]; then
  while IFS= read -r term; do
    [ -z "$term" ] && continue; [[ "$term" == \#* ]] && continue
    hits=$(git grep -I -l -i -w -F -- "$term" -- . ':!scripts/check-no-private.sh' 2>/dev/null || true)
    hits+=$(git ls-files --others --exclude-standard -z | xargs -0 grep -I -l -i -w -F -- "$term" 2>/dev/null || true)
    [ -n "$hits" ] && { echo "private term '$term' found in: $hits"; bad=1; }
  done < "$deny"
else
  echo "warning: no denylist at $deny (term scan skipped)"
fi
[ $bad -eq 0 ] && echo "OK: no private material" || { echo "FAIL"; exit 1; }
