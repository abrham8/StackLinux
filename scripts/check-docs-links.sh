#!/usr/bin/env bash
# Check that every relative link in README.md and docs/*.md points at a file
# that exists. Links that start with http, https, mailto or # are skipped.
# Usage: bash scripts/check-docs-links.sh [repo-root]
set -uo pipefail

ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
cd "$ROOT"

if [ ! -f README.md ] || [ ! -d docs ]; then
  echo "SKIP: no README.md or docs/ here, the link check needs the repo"
  exit 0
fi

python3 - "$ROOT" <<'PY'
import os, re, sys

root = sys.argv[1]
files = ["README.md"] + sorted(
    os.path.join("docs", f) for f in os.listdir(os.path.join(root, "docs"))
    if f.endswith(".md")
)
link_re = re.compile(r"\[[^\]]*\]\(([^)]+)\)")
bad = []
count = 0
for rel in files:
    path = os.path.join(root, rel)
    if not os.path.isfile(path):
        continue
    base = os.path.dirname(path)
    text = open(path, encoding="utf-8", errors="replace").read()
    for target in link_re.findall(text):
        target = target.strip()
        if target.startswith("<") and target.endswith(">"):
            target = target[1:-1]
        target = target.split(" ")[0]
        if target.startswith(("http://", "https://", "mailto:", "#")):
            continue
        clean = target.split("#")[0].split("?")[0]
        if not clean:
            continue
        count += 1
        if not os.path.exists(os.path.join(base, clean)):
            bad.append(f"{rel}: [{target}] does not exist")

for line in bad:
    print("FAIL:", line)
if bad:
    print(f"check-docs-links: {len(bad)} broken of {count} relative links")
    sys.exit(1)
print(f"check-docs-links: all {count} relative links point at files")
PY
