#!/bin/bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

SOURCE="$TMP/source.bin"
DEST="$TMP/download.bin"
CURL_LOG="$TMP/curl.log"
REAL_CURL="$(command -v curl)"

dd if=/dev/urandom of="$SOURCE" bs=1024 count=64 status=none
size="$(stat -c '%s' "$SOURCE")"
sha256="$(sha256sum "$SOURCE" | cut -d ' ' -f 1)"
head -c "$((size / 3))" "$SOURCE" > "$DEST"

mkdir "$TMP/bin"
cat > "$TMP/bin/curl" <<EOF
#!/bin/bash
printf '%s\n' "\$*" >> "$CURL_LOG"
if [[ -n "\${CORRUPT_MARKER:-}" && ! -e "\$CORRUPT_MARKER" && "\$*" != *"--help"* ]]; then
  "$REAL_CURL" "\$@"
  output=""
  while [ "\$#" -gt 0 ]; do
    if [ "\$1" = "-o" ]; then
      output="\$2"
      break
    fi
    shift
  done
  printf x | dd of="\$output" bs=1 seek=0 conv=notrunc status=none
  touch "\$CORRUPT_MARKER"
  exit 0
fi
exec "$REAL_CURL" "\$@"
EOF
chmod +x "$TMP/bin/curl"

PATH="$TMP/bin:$PATH" bash "$ROOT/scripts/download-resumable.sh" \
  "file://$SOURCE" "$DEST" "$size" "$sha256"
grep -q -- '-C -' "$CURL_LOG"
cmp -s "$SOURCE" "$DEST"
echo "PASS: interrupted download resumed and verified"

RETRY_DEST="$TMP/retry.bin"
CORRUPT_MARKER="$TMP/corrupted-once"
export CORRUPT_MARKER
PATH="$TMP/bin:$PATH" bash "$ROOT/scripts/download-resumable.sh" \
  "file://$SOURCE" "$RETRY_DEST" "$size" "$sha256"
cmp -s "$SOURCE" "$RETRY_DEST"
[ -e "$CORRUPT_MARKER" ]
echo "PASS: checksum mismatch restarted from zero"
