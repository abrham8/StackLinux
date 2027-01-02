#!/usr/bin/env bash
# Check that every relative link in the repo's Markdown points at a file that
# exists. That covers README.md, CHANGELOG.md, PROJECT_STATUS.md and every .md
# under docs/, at any depth. Links that start with http, https, mailto or #
# are skipped.
# Usage: bash scripts/check-docs-links.sh [repo-root]
set -uo pipefail

ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
cd "$ROOT"

# The beta tarball ships README.md but not docs/, so a missing docs/ means this
# is an incomplete copy of the repo and the links cannot be judged here.
if [ ! -f README.md ] || [ ! -d docs ]; then
  echo "SKIP: no README.md or docs/ here, the link check needs the repo"
  exit 0
fi

python3 - "$ROOT" <<'PY'
import os, re, sys

root = sys.argv[1]
SKIP_DIRS = {".git", "build", "dist", "node_modules", ".toolchain", "android"}
files = []
for base_dir, dirs, names in os.walk(root):
    dirs[:] = sorted(d for d in dirs if d not in SKIP_DIRS and not d.startswith("."))
    for name in sorted(names):
        if not name.endswith(".md"):
            continue
        rel = os.path.relpath(os.path.join(base_dir, name), root)
        files.append(rel)
files.sort()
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
