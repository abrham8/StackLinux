#!/bin/bash
# Test scripts/patch-default-prop.py on a small gzipped cpio ramdisk.
# It checks the three things that matter: a value is replaced, a missing value
# is added, and a wrong value is reported by --check.
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WORK="$(mktemp -d)"
trap 'rm -rf "$WORK"' EXIT

python3 - "$WORK/ramdisk.img" <<'PY'
import gzip, sys
def entry(name, content, mode=0o100644):
    nb = name.encode()
    f = [0] * 13
    f[1] = mode; f[6] = len(content); f[11] = len(nb) + 1
    out = b'070701' + b''.join(b'%08X' % x for x in f) + nb + b'\0'
    while len(out) % 4: out += b'\0'
    out += content
    while len(out) % 4: out += b'\0'
    return out
body = entry('default.prop', b'ro.dalvik.vm.native.bridge=libnb.so\nro.foo=bar\n')
body += entry('init.rc', b'on init\n')
body += entry('TRAILER!!!', b'')
open(sys.argv[1], 'wb').write(gzip.compress(body))
PY

PASS=0
FAIL=0
ok()  { printf 'PASS %s\n' "$1"; PASS=$((PASS + 1)); }
bad() { printf 'FAIL %s\n' "$1"; FAIL=$((FAIL + 1)); }

python3 "$ROOT/scripts/patch-default-prop.py" "$WORK/ramdisk.img" \
  ro.dalvik.vm.native.bridge=libhoudini.so ro.enable.native.bridge.exec=1 >/dev/null \
  && ok "patch runs" || bad "patch runs"

python3 "$ROOT/scripts/patch-default-prop.py" "$WORK/ramdisk.img" --check \
  ro.dalvik.vm.native.bridge=libhoudini.so >/dev/null \
  && ok "bridge value replaced" || bad "bridge value replaced"

python3 "$ROOT/scripts/patch-default-prop.py" "$WORK/ramdisk.img" --check \
  ro.enable.native.bridge.exec=1 >/dev/null \
  && ok "new value added" || bad "new value added"

python3 "$ROOT/scripts/patch-default-prop.py" "$WORK/ramdisk.img" --check \
  ro.foo=bar >/dev/null \
  && ok "other values kept" || bad "other values kept"

if python3 "$ROOT/scripts/patch-default-prop.py" "$WORK/ramdisk.img" --check \
     ro.dalvik.vm.native.bridge=libndk_translation.so >/dev/null; then
  bad "wrong value is reported"
else
  ok "wrong value is reported"
fi

if python3 "$ROOT/scripts/patch-default-prop.py" "$WORK/ramdisk.img" ro.key >/dev/null 2>&1; then
  bad "a key without a value is refused"
else
  ok "a key without a value is refused"
fi

if python3 "$ROOT/scripts/patch-default-prop.py" "$WORK/missing.img" ro.a=b >/dev/null 2>&1; then
  bad "a missing file is refused"
else
  ok "a missing file is refused"
fi

python3 - "$WORK/ramdisk.img" <<'PY' && ok "the archive still reads" || bad "the archive still reads"
import gzip, sys
d = gzip.open(sys.argv[1], 'rb').read()
assert d.count(b'070701') >= 3, d.count(b'070701')
assert b'init.rc' in d
PY

printf '\n%d PASS, %d FAIL\n' "$PASS" "$FAIL"
[ "$FAIL" = 0 ]
