#!/usr/bin/env bash
# Check that the beta download in README.md matches the GitHub release.
#
# It reads the newest release (or the tag you give), compares the asset's
# size and SHA-256 with the real file, and checks that README.md names the
# right tag, asset and SHA-256.
#
# Usage:
#   bash scripts/check-release.sh              # newest release
#   bash scripts/check-release.sh v0.1.7-beta  # one tag
#   bash scripts/check-release.sh --dry-run    # README checks only, no network
#   bash scripts/check-release.sh --asset FILE # use a local file, no download
#   bash scripts/check-release.sh --json       # print one JSON report (for scripts)
#
# Environment:
#   SL_REPO      owner/name of the repo (default: abrham8/StackLinux)
#   GITHUB_TOKEN token for the GitHub API (needed for a private repo)
#
# Exit code 0 when every check passes, 1 when any check fails.

set -u

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
README="$ROOT/README.md"
CHANGELOG="$ROOT/CHANGELOG.md"
REPO="${SL_REPO:-abrham8/StackLinux}"
TAG=""
DRY_RUN=0
JSON=0
ASSET_FILE=""

while [ $# -gt 0 ]; do
  case "$1" in
    --dry-run) DRY_RUN=1 ;;
    --json) JSON=1 ;;
    --asset)
      shift
      ASSET_FILE="${1:-}"
      if [ -z "$ASSET_FILE" ]; then
        echo "check-release: --asset needs a file path" >&2
        exit 2
      fi
      ;;
    -h|--help)
      sed -n '2,20p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
      exit 0
      ;;
    -*)
      echo "check-release: unknown option $1" >&2
      exit 2
      ;;
    *)
      if [ -n "$TAG" ]; then
        echo "check-release: only one tag is allowed" >&2
        exit 2
      fi
      TAG="$1"
      ;;
  esac
  shift
done

PASS=0
FAIL=0
RESULTS="$(mktemp)"
trap 'rm -f "$RESULTS"' EXIT
pass() {
  PASS=$((PASS + 1))
  printf 'PASS\t%s\n' "$1" >> "$RESULTS"
  [ "$JSON" -eq 1 ] || echo "PASS: $1"
}
fail() {
  FAIL=$((FAIL + 1))
  printf 'FAIL\t%s\n' "$1" >> "$RESULTS"
  [ "$JSON" -eq 1 ] || echo "FAIL: $1"
}
# Print the report in the chosen form and exit. Human output is the old one.
finish() {
  if [ "$JSON" -eq 1 ]; then
    python3 - "$RESULTS" "$PASS" "$FAIL" "$DRY_RUN" "$TAG" "${readme_tag:-}" "${rel_tag:-}" <<'PY'
import json, sys
path, npass, nfail, dry, tag, readme_tag, rel_tag = sys.argv[1:8]
checks = []
try:
    with open(path, encoding="utf-8") as f:
        for line in f:
            line = line.rstrip("\n")
            if "\t" not in line:
                continue
            status, text = line.split("\t", 1)
            checks.append({"status": status, "text": text})
except OSError:
    pass
counts = {"pass": int(npass), "fail": int(nfail)}
verdict = "release matches README" if counts["fail"] == 0 else "%d check(s) failed" % counts["fail"]
doc = {
    "dry_run": dry == "1",
    "tag": tag or readme_tag,
    "release_tag": rel_tag,
    "readme_tag": readme_tag,
    "checks": checks,
    "counts": counts,
    "verdict": verdict,
}
print(json.dumps(doc, indent=2))
PY
  else
    if [ "${1:-}" = "dry run" ]; then
      echo
      echo "check-release dry run: $PASS passed, $FAIL failed"
    else
      echo
      echo "check-release: $PASS passed, $FAIL failed"
    fi
  fi
  [ "$FAIL" -eq 0 ] || exit 1
  exit 0
}

if [ ! -f "$README" ]; then
  fail "README.md not found at $README"
  finish
fi

# Pull the download facts out of the README.
readme_tag="$(grep -o 'releases/tag/[A-Za-z0-9._-]*' "$README" | head -n 1 | sed 's#.*/##')"
readme_asset="$(grep -o 'stacklinux-beta-[0-9]*\.tar\.gz' "$README" | head -n 1)"
readme_sha="$(grep -o 'SHA-256: `[0-9a-fA-F]\{64\}`' "$README" | head -n 1 | sed 's/.*`\(.*\)`/\1/')"
# A release can carry more than one file (the AppImage and the tarball), so the
# README lists more than one SHA-256. Accept the one that belongs to the asset.
readme_shas="$(grep -o 'SHA-256: `[0-9a-fA-F]\{64\}`' "$README" | sed 's/.*`\(.*\)`/\1/')"

readme_has_sha() {
  local want="${1,,}"
  [ -n "$want" ] || return 1
  local line
  while IFS= read -r line; do
    [ "${line,,}" = "$want" ] && return 0
  done <<< "$readme_shas"
  return 1
}
readme_version="$(grep -o 'StackLinux beta [0-9][0-9A-Za-z._-]*' "$README" | head -n 1 | awk '{print $3}')"

if [ -n "$readme_tag" ]; then
  pass "README names a release tag ($readme_tag)"
else
  fail "README has no release tag link"
fi
if [ -n "$readme_asset" ]; then
  pass "README names a beta tarball ($readme_asset)"
else
  fail "README has no beta tarball name"
fi
if [ -n "$readme_sha" ]; then
  pass "README lists a SHA-256 ($readme_sha)"
else
  fail "README has no SHA-256 line"
fi
if [ -n "$readme_version" ] && [ -n "$readme_tag" ]; then
  if [ "$readme_tag" = "v${readme_version}-beta" ]; then
    pass "README version $readme_version matches tag $readme_tag"
  else
    fail "README version $readme_version does not match tag $readme_tag"
  fi
fi
if [ -n "$readme_tag" ]; then
  if [ ! -f "$CHANGELOG" ]; then
    fail "CHANGELOG.md not found at $CHANGELOG"
  elif grep -q "^## $readme_tag\$" "$CHANGELOG"; then
    pass "CHANGELOG.md has a section for $readme_tag"
  else
    fail "CHANGELOG.md has no section for $readme_tag"
  fi
fi
if [ "$DRY_RUN" -eq 1 ]; then
  finish "dry run"
fi

# Ask the GitHub API about the release.
api="${GITHUB_API_URL:-https://api.github.com}/repos/$REPO/releases"
if [ -n "$TAG" ]; then
  url="$api/tags/$TAG"
else
  # Not /releases/latest: GitHub skips prereleases there, and every beta is one.
  url="$api?per_page=10"
fi
hdr=()
if [ -n "${GITHUB_TOKEN:-}" ]; then
  hdr=(-H "Authorization: Bearer $GITHUB_TOKEN")
fi
tmpdir="$(mktemp -d)"
trap 'rm -rf "$tmpdir" "$RESULTS"' EXIT

if ! curl -fsSL "${hdr[@]}" -H "Accept: application/vnd.github+json" "$url" -o "$tmpdir/release.json"; then
  fail "could not read release info from $url"
  finish
fi

api_info="$(python3 - "$tmpdir/release.json" <<'PY'
import json, sys
try:
    with open(sys.argv[1]) as f:
        data = json.load(f)
except Exception as e:
    print("ERR\tcannot parse release JSON: %s" % e)
    sys.exit(0)
rels = data if isinstance(data, list) else [data]
rel = None
for r in rels:
    if r.get("draft"):
        continue
    if any(a.get("name", "").startswith("stacklinux-beta-") for a in r.get("assets", [])):
        rel = r
        break
if rel is None:
    print("ERR\tno published release with a stacklinux-beta asset")
    sys.exit(0)
tag = rel.get("tag_name", "")
assets = [a for a in rel.get("assets", []) if a.get("name", "").startswith("stacklinux-beta-")]
a = assets[0]
print("TAG\t%s" % tag)
print("NAME\t%s" % a.get("name", ""))
print("SIZE\t%s" % a.get("size", ""))
digest = a.get("digest") or ""
if digest.startswith("sha256:"):
    digest = digest[len("sha256:"):]
print("DIGEST\t%s" % digest)
print("URL\t%s" % a.get("browser_download_url", ""))
for a in rel.get("assets", []):
    print("ASSET\t%s" % a.get("name", ""))
PY
)"

rel_tag=""; rel_name=""; rel_size=""; rel_digest=""; rel_url=""
rel_assets=()
while IFS=$'\t' read -r key val; do
  case "$key" in
    ERR) fail "$val" ;;
    TAG) rel_tag="$val" ;;
    NAME) rel_name="$val" ;;
    SIZE) rel_size="$val" ;;
    DIGEST) rel_digest="$val" ;;
    URL) rel_url="$val" ;;
    ASSET) rel_assets+=("$val") ;;
  esac
done <<EOF
$api_info
EOF

if [ -n "$rel_tag" ]; then
  pass "release found: $rel_tag"
else
  FAIL=$((FAIL + 1))
  finish
fi

if [ -n "$rel_name" ]; then
  pass "release asset is $rel_name ($rel_size bytes)"
else
  fail "release has no beta asset"
fi

if [ -n "$readme_tag" ] && [ "$readme_tag" = "$rel_tag" ]; then
  pass "README points at the release tag $rel_tag"
else
  fail "README tag $readme_tag does not match release $rel_tag"
fi
if [ -n "$readme_asset" ] && [ "$readme_asset" = "$rel_name" ]; then
  pass "README asset name matches the release asset"
else
  fail "README asset $readme_asset does not match release asset $rel_name"
fi
# Every file a beta release must carry. The release page links all of them, so
# a lost upload or a renamed file shows up here, not on the download page later.
check_asset() {
  local pattern="$1" label="$2" name="" found=""
  for name in "${rel_assets[@]}"; do
    # shellcheck disable=SC2053
    if [[ "$name" == $pattern ]]; then
      found="$name"
      break
    fi
  done
  if [ -z "$found" ]; then
    fail "release has no $label"
  elif grep -Fq "$found" "$README"; then
    pass "release carries the $label ($found), and README names it"
  else
    fail "README does not name the $label $found"
  fi
}
check_asset '*.AppImage' 'AppImage'
check_asset '*-amd64.deb' '.deb package'
check_asset '*-1.x86_64.rpm' '.rpm package'
check_asset 'PKGBUILD' 'Arch build file'
check_asset 'stacklinux-v*-x86_64.tar.gz' 'Arch source tarball'

if readme_has_sha "$rel_digest"; then
  pass "README SHA-256 matches the release digest"
elif [ -z "$rel_digest" ]; then
  fail "release has no SHA-256 digest to compare with"
else
  fail "README SHA-256 $readme_sha does not match release digest $rel_digest"
fi

# Check the real file: size and SHA-256.
if [ -n "$ASSET_FILE" ]; then
  if [ ! -f "$ASSET_FILE" ]; then
    fail "asset file not found: $ASSET_FILE"
  else
    got_file="$ASSET_FILE"
  fi
elif [ -n "$rel_url" ]; then
  if curl -fsSL "$rel_url" -o "$tmpdir/asset.tar.gz"; then
    got_file="$tmpdir/asset.tar.gz"
  else
    fail "could not download $rel_url"
  fi
fi

if [ -n "${got_file:-}" ]; then
  got_size="$(wc -c < "$got_file" | tr -d ' ')"
  got_sha="$(sha256sum "$got_file" | awk '{print $1}')"
  if [ -n "$rel_size" ] && [ "$got_size" = "$rel_size" ]; then
    pass "downloaded asset size matches ($got_size bytes)"
  else
    fail "downloaded asset size $got_size does not match release size $rel_size"
  fi
  if [ -n "$rel_digest" ] && [ "$got_sha" = "${rel_digest,,}" ]; then
    pass "downloaded asset SHA-256 matches the release digest"
  elif [ -z "$rel_digest" ]; then
    fail "release has no SHA-256 digest to compare with"
  else
    fail "downloaded asset SHA-256 $got_sha does not match release digest $rel_digest"
  fi
  if readme_has_sha "$got_sha"; then
    pass "downloaded asset SHA-256 matches README"
  else
    fail "downloaded asset SHA-256 $got_sha does not match README SHA-256"
  fi
fi

finish
