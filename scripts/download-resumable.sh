#!/bin/bash
set -euo pipefail

if [ "$#" -ne 4 ]; then
  echo "usage: $0 URL DEST EXPECTED_SIZE SHA256   (EXPECTED_SIZE 0 = size unknown, checksum only)" >&2
  exit 2
fi

url="$1"
dest="$2"
expected_size="$3"
expected_sha256="$4"
mkdir -p "$(dirname "$dest")"

curl_args=(-fL --retry 5 --retry-delay 3)
if curl --help all 2>&1 | grep -q -- '--retry-all-errors'; then
  curl_args+=(--retry-all-errors)
fi

size_ok() {
  [ "$expected_size" -eq 0 ] || [ "$(stat -c '%s' "$dest")" -eq "$expected_size" ]
}

matches_expected() {
  [ -f "$dest" ] &&
    size_ok &&
    printf '%s  %s\n' "$expected_sha256" "$dest" | sha256sum -c - >/dev/null 2>&1
}

if matches_expected; then
  echo "Verified existing download: $dest"
  exit 0
fi

if [ -f "$dest" ] && [ "$expected_size" -ne 0 ] && [ "$(stat -c '%s' "$dest")" -eq "$expected_size" ]; then
  echo "Checksum mismatch; restarting $dest from zero." >&2
  rm -f "$dest"
fi

for attempt in 1 2; do
  if [ "$attempt" -eq 1 ] && [ -f "$dest" ] && [ "$expected_size" -ne 0 ] &&
    [ "$(stat -c '%s' "$dest")" -lt "$expected_size" ]; then
    curl "${curl_args[@]}" -C - -o "$dest" "$url"
  else
    curl "${curl_args[@]}" -o "$dest" "$url"
  fi

  if matches_expected; then
    echo "Verified download: $dest"
    exit 0
  fi

  if [ "$attempt" -eq 1 ]; then
    got_size="$(stat -c '%s' "$dest" 2>/dev/null || echo 0)"
    got_sha="$(sha256sum "$dest" 2>/dev/null | awk '{print $1}')"
    echo "Got size $got_size (expected $expected_size), sha256 $got_sha" >&2
    echo "Expected sha256 $expected_sha256" >&2
    echo "Downloaded file failed size or checksum verification; retrying from zero." >&2
    rm -f "$dest"
  fi
done

got_size="$(stat -c '%s' "$dest" 2>/dev/null || echo 0)"
got_sha="$(sha256sum "$dest" 2>/dev/null | awk '{print $1}')"
echo "Got size $got_size (expected $expected_size), sha256 $got_sha" >&2
echo "Expected sha256 $expected_sha256" >&2
echo "Download failed size or checksum verification after retry: $dest" >&2
exit 1
