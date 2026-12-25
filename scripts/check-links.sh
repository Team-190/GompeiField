#!/usr/bin/env bash
# Checks every relative Markdown link (and #anchor) in the repo.
# Usage: scripts/check-links.sh   (exit 1 if any link is broken)
set -euo pipefail
cd "$(dirname "$0")/.."

# GitHub's heading-anchor rules, close enough for our docs: lowercase, drop
# punctuation except '-' and '_', spaces to '-'.
slug() { printf '%s' "$1" | tr 'A-Z' 'a-z' | sed -E 's/[^a-z0-9 _-]//g; s/ /-/g'; }

broken=0
while IFS= read -r -d '' file; do
  dir=$(dirname "$file")
  # Skip fenced code blocks so example links in code aren't checked.
  links=$(awk '/^```/{fence=!fence; next} !fence' "$file" | grep -oE '\]\([^)]+\)' | sed -E 's/^\]\(//; s/\)$//' || true)
  while IFS= read -r link; do
    [[ -z "$link" || "$link" =~ ^(https?:|mailto:) ]] && continue
    path=${link%%#*}
    anchor=""
    [[ "$link" == *#* ]] && anchor=${link#*#}
    target="$file"
    [[ -n "$path" ]] && target="$dir/$path"
    if [[ ! -e "$target" ]]; then
      echo "broken link: $file -> $link"
      broken=1
      continue
    fi
    if [[ -n "$anchor" && -f "$target" ]]; then
      found=0
      while IFS= read -r heading; do
        if [[ "$(slug "$heading")" == "$anchor" ]]; then found=1; break; fi
      done < <(awk '/^```/{fence=!fence; next} !fence' "$target" | grep -E '^#+ ' | sed -E 's/^#+ //')
      if [[ $found == 0 ]]; then
        echo "broken anchor: $file -> $link"
        broken=1
      fi
    fi
  done <<< "$links"
done < <(find . -name '*.md' -not -path './build/*' -not -path './.git/*' -not -path '*/node_modules/*' -print0)

if [[ $broken == 0 ]]; then
  echo "check-links: all relative links ok"
fi
exit $broken
