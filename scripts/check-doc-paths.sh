#!/usr/bin/env bash
# Check that every repo path written in the project documents points at a file
# that exists. The link check covers Markdown links; this check covers plain
# paths in text and in backticks, such as `scripts/install.sh` or
# packaging/flatpak/io.github.abrham8.StackLinux.yml. A command in the README
# that names a script that is gone is a broken instruction.
# Usage: bash scripts/check-doc-paths.sh [repo-root]
set -uo pipefail

ROOT="$(cd "${1:-$(dirname "$0")/..}" && pwd)"
cd "$ROOT"

# The beta tarball ships README.md but not docs/, packaging/ or snap/, so a
# missing docs/ means this is an incomplete copy of the repo.
if [ ! -f README.md ] || [ ! -d docs ]; then
  echo "SKIP: no README.md or docs/ here, the path check needs the repo"
  exit 0
fi

python3 - "$ROOT" <<'PY'
import glob, os, re, sys

root = sys.argv[1]
files = ["README.md", "CHANGELOG.md", "PROJECT_STATUS.md"]
files += sorted(glob.glob(os.path.join("docs", "*.md")))
files = [f for f in files if os.path.isfile(f)]

# Only the file trees a document can point at with confidence. Prose such as
# "daemon/ffmpeg CPU time" is not a path, so other folders are not matched.
# A path must start a word and may not sit inside a URL or another path.
path_re = re.compile(r"(?<![\w./:-])((?:scripts|packaging|snap|docs)/[A-Za-z0-9._/-]+)")
trim = "`'\".,:;)]}>"

bad = []
count = 0
for rel in files:
    text = open(rel, encoding="utf-8", errors="replace").read()
    for found in path_re.findall(text):
        path = found.rstrip(trim)
        if not path or path.endswith("/"):
            continue
        # A path with a placeholder such as <name> is an example, not a file.
        if "<" in path or ">" in path:
            continue
        count += 1
        if not os.path.exists(path):
            bad.append(f"{rel}: {path} does not exist")

for line in bad:
    print("FAIL:", line)
if bad:
    print(f"check-doc-paths: {len(bad)} missing of {count} repo paths")
    sys.exit(1)
print(f"check-doc-paths: all {count} repo paths point at files")
PY
