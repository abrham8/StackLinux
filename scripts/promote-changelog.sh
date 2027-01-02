#!/usr/bin/env bash
# Turn the CHANGELOG "Unreleased" section into a named release section.
#
# scripts/check-release.sh needs a section whose heading is exactly the release
# tag, for example "## v0.1.25-beta". Before a release the work sits under
# "## Unreleased". This script moves the heading in one step and opens a new,
# empty "## Unreleased" above it, so later work has somewhere to go.
#
# Usage:
#   bash scripts/promote-changelog.sh v0.1.25-beta
#   bash scripts/promote-changelog.sh v0.1.25-beta --dry-run
#
# Options:
#   --dry-run     show what would change, edit nothing
#   -h, --help    show this text
#
# Environment:
#   SL_CHANGELOG  path to the changelog (default: CHANGELOG.md at the repo root)
#
# It changes one heading line and adds two lines. It refuses a tag that is not
# vX.Y.Z-beta, a tag that already has a section, and a changelog with no
# "## Unreleased" heading.
#
# Exit code 0 when the changelog changed (or would change), 1 when nothing
# changed, 2 for a refused input.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
CHANGELOG="${SL_CHANGELOG:-$ROOT/CHANGELOG.md}"
DRY_RUN=0
TAG=""

usage() {
  sed -n '2,26p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

die_usage() {
  echo "promote-changelog: $1" >&2
  exit 2
}

while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) DRY_RUN=1 ;;
    -h|--help) usage; exit 0 ;;
    -*) die_usage "unknown option $1" ;;
    *)
      if [ -n "$TAG" ]; then
        die_usage "only one tag is allowed"
      fi
      TAG="$1"
      ;;
  esac
  shift
done

if [ -z "$TAG" ]; then
  die_usage "give a release tag, for example v0.1.25-beta"
fi

if ! printf '%s' "$TAG" | grep -Eq '^v[0-9]+\.[0-9]+\.[0-9]+-beta$'; then
  die_usage "tag $TAG is not shaped like v0.1.25-beta"
fi

if [ ! -f "$CHANGELOG" ]; then
  echo "promote-changelog: no changelog at $CHANGELOG" >&2
  exit 1
fi

if ! grep -qx '## Unreleased' "$CHANGELOG"; then
  echo "promote-changelog: $CHANGELOG has no \"## Unreleased\" heading" >&2
  exit 1
fi

if grep -qx "## $TAG" "$CHANGELOG"; then
  echo "promote-changelog: $CHANGELOG already has a section for $TAG" >&2
  exit 1
fi

if [ "$DRY_RUN" -eq 1 ]; then
  echo "promote-changelog dry run: would rename \"## Unreleased\" to \"## $TAG\" in $CHANGELOG"
  exit 0
fi

tmp="$(mktemp)"
# Add a new empty "## Unreleased" block above the promoted one, once.
awk -v tag="$TAG" '
  !done && $0 == "## Unreleased" {
    print "## Unreleased"
    print ""
    print "Nothing yet. Work for the next beta goes here."
    print ""
    print "## " tag
    done = 1
    next
  }
  { print }
' "$CHANGELOG" > "$tmp" || { rm -f "$tmp"; exit 1; }

if ! grep -qx "## $TAG" "$tmp"; then
  rm -f "$tmp"
  echo "promote-changelog: the edit did not land, $CHANGELOG is unchanged" >&2
  exit 1
fi

mv "$tmp" "$CHANGELOG"
echo "promote-changelog: $CHANGELOG now has \"## $TAG\" and a new \"## Unreleased\""
exit 0
