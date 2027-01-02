#!/usr/bin/env bash
# Point the Flatpak manifest and the Snap recipe at a beta's .deb.
#
# A new beta changes the .deb file name and its SHA-256. README.md lists the
# new ones, and the Build check fails until the Flatpak manifest and the Snap
# recipe list them too. This script makes that edit in one step.
#
# Usage:
#   bash scripts/bump-package-pins.sh v0.1.25-beta
#   bash scripts/bump-package-pins.sh v0.1.25-beta --dry-run
#   bash scripts/bump-package-pins.sh v0.1.25-beta --asset FILE.deb
#
# Options:
#   --dry-run     show what would change, edit nothing, run no checks
#   --asset FILE  read the SHA-256 from a local .deb (no download)
#
# Environment:
#   SL_REPO       owner/name of the repo (default: abrham8/StackLinux)
#   GITHUB_TOKEN  token for the GitHub API (needed for a private repo)
#
# It changes these lines and nothing else:
#   packaging/flatpak/io.github.abrham8.StackLinux.yml  url, sha256
#   snap/snapcraft.yaml                                 version, source,
#                                                       source-checksum
# Then it runs scripts/test-flatpak.sh and scripts/test-snap.sh.
#
# Exit code 0 when every step passes, 1 when any step fails.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MANIFEST="$ROOT/packaging/flatpak/io.github.abrham8.StackLinux.yml"
SNAP="$ROOT/snap/snapcraft.yaml"
REPO="${SL_REPO:-abrham8/StackLinux}"
TAG=""
DRY_RUN=0
ASSET_FILE=""

while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) DRY_RUN=1 ;;
    --asset)
      shift
      ASSET_FILE="${1:-}"
      if [ -z "$ASSET_FILE" ]; then
        echo "bump-package-pins: --asset needs a file path" >&2
        exit 2
      fi
      ;;
    -h|--help)
      sed -n '2,31p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    -*)
      echo "bump-package-pins: unknown option $1" >&2
      exit 2
      ;;
    *)
      if [ -n "$TAG" ]; then
        echo "bump-package-pins: only one tag is allowed" >&2
        exit 2
      fi
      TAG="$1"
      ;;
  esac
  shift
done

if [ -z "$TAG" ]; then
  echo "usage: $0 vX.Y.Z-beta [--dry-run] [--asset FILE.deb]" >&2
  exit 2
fi

case "$TAG" in
  v*-beta) ;;
  *)
    echo "bump-package-pins: tag must look like v0.1.25-beta, got $TAG" >&2
    exit 2
    ;;
esac

VERSION="${TAG#v}"
DEB_NAME="StackLinux-${TAG}-amd64.deb"
DEB_URL="https://github.com/$REPO/releases/download/$TAG/$DEB_NAME"

for f in "$MANIFEST" "$SNAP"; do
  if [ ! -f "$f" ]; then
    echo "bump-package-pins: file not found: $f" >&2
    exit 1
  fi
done

SHA=""
if [ -n "$ASSET_FILE" ]; then
  if [ ! -f "$ASSET_FILE" ]; then
    echo "bump-package-pins: asset file not found: $ASSET_FILE" >&2
    exit 1
  fi
  SHA="$(sha256sum "$ASSET_FILE" | awk '{print $1}')"
else
  api="${GITHUB_API_URL:-https://api.github.com}/repos/$REPO/releases/tags/$TAG"
  hdr=()
  if [ -n "${GITHUB_TOKEN:-}" ]; then
    hdr=(-H "Authorization: Bearer $GITHUB_TOKEN")
  fi
  tmpdir="$(mktemp -d)"
  trap 'rm -rf "$tmpdir"' EXIT
  if ! curl -fsSL "${hdr[@]}" -H "Accept: application/vnd.github+json" "$api" -o "$tmpdir/release.json"; then
    echo "bump-package-pins: could not read release $TAG from GitHub" >&2
    exit 1
  fi
  info="$(python3 - "$tmpdir/release.json" "$DEB_NAME" <<'PY'
import json, sys
try:
    with open(sys.argv[1]) as f:
        rel = json.load(f)
except Exception as e:
    print("ERR\tcannot parse release JSON: %s" % e)
    sys.exit(0)
want = sys.argv[2]
for a in rel.get("assets", []):
    if a.get("name") == want:
        digest = a.get("digest") or ""
        if digest.startswith("sha256:"):
            digest = digest[len("sha256:"):]
        print("URL\t%s" % a.get("browser_download_url", ""))
        print("SHA\t%s" % digest)
        break
else:
    print("ERR\tno asset named %s in release %s" % (want, rel.get("tag_name", "?")))
PY
)"
  rel_url=""
  while IFS=$'\t' read -r key val; do
    case "$key" in
      ERR) echo "bump-package-pins: $val" >&2; exit 1 ;;
      URL) rel_url="$val" ;;
      SHA) SHA="$val" ;;
    esac
  done <<EOF
$info
EOF
  if [ -n "$rel_url" ] && [ "$rel_url" != "$DEB_URL" ]; then
    DEB_URL="$rel_url"
  fi
  if [ -z "$SHA" ]; then
    # Older releases have no digest field. Download the .deb and hash it.
    echo "bump-package-pins: no digest in the release, downloading $DEB_NAME"
    if ! curl -fsSL "$DEB_URL" -o "$tmpdir/$DEB_NAME"; then
      echo "bump-package-pins: could not download $DEB_URL" >&2
      exit 1
    fi
    SHA="$(sha256sum "$tmpdir/$DEB_NAME" | awk '{print $1}')"
  fi
fi

if ! printf '%s' "$SHA" | grep -Eq '^[0-9a-f]{64}$'; then
  echo "bump-package-pins: bad SHA-256: $SHA" >&2
  exit 1
fi

echo "tag:     $TAG"
echo "version: $VERSION"
echo "deb:     $DEB_URL"
echo "sha256:  $SHA"

python3 - "$MANIFEST" "$SNAP" "$TAG" "$VERSION" "$DEB_URL" "$SHA" "$DRY_RUN" <<'PY'
import re, sys

manifest, snap, tag, version, url, sha, dry = sys.argv[1:8]
dry = dry == "1"
changed = []


def sub_exact(path, label, pattern, repl, flags=0):
    with open(path) as f:
        text = f.read()
    new, n = re.subn(pattern, repl, text, flags=flags)
    if n == 0:
        sys.exit("bump-package-pins: could not find %s in %s" % (label, path))
    if new != text:
        changed.append("%s: %s" % (path.rsplit("/", 1)[-1], label))
        if not dry:
            with open(path, "w") as f:
                f.write(new)


# Flatpak manifest: url = the .deb line, sha256 = the line right after it.
sub_exact(
    manifest,
    "url",
    r"^([ \t]*url:[ \t]*)\S+\.deb[ \t]*$",
    lambda m: m.group(1) + url,
    flags=re.M,
)
sub_exact(
    manifest,
    "sha256",
    r"^([ \t]*sha256:[ \t]*)[0-9a-fA-F]{64}[ \t]*$",
    lambda m: m.group(1) + sha,
    flags=re.M,
)
# Header comment: "takes the files from the released vX.Y.Z-beta .deb".
sub_exact(
    manifest,
    "comment",
    r"(released )v[0-9.]+-beta( \.deb)",
    lambda m: m.group(1) + tag + m.group(2),
)

# Snap recipe: version, source, source-checksum (sha256/HEX form).
sub_exact(
    snap,
    "version",
    r"^version:[ \t]*'?[^'\n]+'?[ \t]*$",
    lambda m: "version: '%s'" % version,
    flags=re.M,
)
sub_exact(
    snap,
    "source",
    r"^([ \t]*source:[ \t]*)\S+\.deb[ \t]*$",
    lambda m: m.group(1) + url,
    flags=re.M,
)
sub_exact(
    snap,
    "source-checksum",
    r"^([ \t]*source-checksum:[ \t]*)sha256/[0-9a-fA-F]{64}[ \t]*$",
    lambda m: m.group(1) + "sha256/" + sha,
    flags=re.M,
)
sub_exact(
    snap,
    "comment",
    r"(released )v[0-9.]+-beta( \.deb)",
    lambda m: m.group(1) + tag + m.group(2),
)

if not changed:
    print("already up to date, nothing to change")
elif dry:
    print("would change:")
    for c in changed:
        print("  " + c)
else:
    print("changed:")
    for c in changed:
        print("  " + c)
PY
rc=$?
[ "$rc" -eq 0 ] || exit "$rc"

if [ "$DRY_RUN" -eq 1 ]; then
  echo
  echo "bump-package-pins dry run: no file changed"
  exit 0
fi

echo
FAIL=0
for t in test-flatpak.sh test-snap.sh; do
  if bash "$ROOT/scripts/$t"; then
    echo "PASS: $t"
  else
    echo "FAIL: $t" >&2
    FAIL=1
  fi
done
echo
if [ "$FAIL" -eq 0 ]; then
  echo "bump-package-pins: flatpak and snap recipes now point at $TAG"
else
  echo "bump-package-pins: a check failed, fix it before you commit" >&2
  exit 1
fi
