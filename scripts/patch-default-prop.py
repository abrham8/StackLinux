#!/usr/bin/env python3
"""Set a property inside a gzipped cpio ramdisk (default.prop).

Android reads /default.prop from the ramdisk first, and that value overrides
the same key in build.prop. So a native bridge that is set in build.prop is
ignored when the ramdisk still says something else.

Usage:
  patch-default-prop.py RAMDISK KEY=VALUE [KEY=VALUE ...]
  patch-default-prop.py RAMDISK --check KEY          print the current value
  patch-default-prop.py RAMDISK --check KEY=VALUE    exit 1 when it differs

The file is rewritten in place (a .bak copy is kept unless --no-backup).
Exit codes: 0 ok, 1 mismatch or key missing, 2 bad file or usage.
"""

import gzip
import os
import shutil
import sys


def read_cpio(data):
    """Return (entries, tail) where entries is a list of (name, mode, content)."""
    entries = []
    pos = 0
    while True:
        hdr = data[pos:pos + 110]
        magic = hdr[:6]
        if magic not in (b"070701", b"070702"):
            raise SystemExit("not a cpio newc archive")
        fields = [int(hdr[6 + i * 8:14 + i * 8], 16) for i in range(13)]
        mode = fields[1]
        filesize = fields[6]
        namesize = fields[11]
        name = data[pos + 110:pos + 110 + namesize - 1]
        start = (pos + 110 + namesize + 3) & ~3
        content = data[start:start + filesize]
        nxt = (start + filesize + 3) & ~3
        entries.append((name, mode, magic, content))
        pos = nxt
        if name == b"TRAILER!!!":
            return entries, data[pos:]


def write_cpio(entries, tail):
    out = bytearray()
    for name, mode, magic, content in entries:
        fields = [0] * 13
        fields[1] = mode
        fields[6] = len(content)
        fields[11] = len(name) + 1
        if magic == b"070702":
            fields[12] = sum(content) & 0xFFFFFFFF
        out += magic + b"".join(b"%08X" % f for f in fields) + name + b"\0"
        while len(out) % 4:
            out.append(0)
        out += content
        while len(out) % 4:
            out.append(0)
    out += tail
    return bytes(out)


def find_entry(entries, target):
    for i, (name, mode, magic, content) in enumerate(entries):
        if name.lstrip(b"./") == target:
            return i
    return -1


def main(argv):
    if len(argv) < 3:
        sys.stderr.write(__doc__)
        return 2
    path = argv[1]
    check = False
    args = []
    for a in argv[2:]:
        if a == "--check":
            check = True
        elif a == "--no-backup":
            continue
        else:
            args.append(a)
    if not os.path.isfile(path):
        sys.stderr.write("missing file: %s\n" % path)
        return 2

    wants = []
    for a in args:
        if "=" in a:
            k, v = a.split("=", 1)
            wants.append((k, v))
        else:
            wants.append((a, None))
    if not wants:
        sys.stderr.write("no property given\n")
        return 2
    if not check:
        for k, v in wants:
            if v is None:
                sys.stderr.write("KEY needs a value: %s\n" % k)
                return 2

    with gzip.open(path, "rb") as f:
        data = f.read()
    entries, tail = read_cpio(data)
    idx = find_entry(entries, b"default.prop")
    if idx < 0:
        sys.stderr.write("default.prop not found in %s\n" % path)
        return 2

    name, mode, magic, content = entries[idx]
    lines = content.split(b"\n")
    current = {}
    for line in lines:
        if b"=" in line and not line.lstrip().startswith(b"#"):
            k, v = line.split(b"=", 1)
            current[k.strip()] = v.strip()

    if check:
        bad = 0
        for k, v in wants:
            have = current.get(k.encode(), b"")
            if v is None:
                print("%s=%s" % (k, have.decode(errors="replace")))
                if not have:
                    bad = 1
            else:
                print("%s=%s (want %s)" % (k, have.decode(errors="replace"), v))
                if have != v.encode():
                    bad = 1
        return bad

    for k, v in wants:
        key = k.encode()
        replaced = False
        for i, line in enumerate(lines):
            if line.startswith(key + b"="):
                lines[i] = key + b"=" + v.encode()
                replaced = True
        if not replaced:
            if lines and lines[-1] == b"":
                lines.insert(len(lines) - 1, key + b"=" + v.encode())
            else:
                lines.append(key + b"=" + v.encode())
    new_content = b"\n".join(lines)
    entries[idx] = (name, mode, magic, new_content)

    if "--no-backup" not in argv:
        shutil.copy2(path, path + ".bak")
    tmp = path + ".new"
    with gzip.open(tmp, "wb", compresslevel=9) as f:
        f.write(write_cpio(entries, tail))
    os.replace(tmp, path)
    # Read it back so a broken archive cannot pass silently.
    with gzip.open(path, "rb") as f:
        entries2, _ = read_cpio(f.read())
    i2 = find_entry(entries2, b"default.prop")
    body = entries2[i2][3].decode(errors="replace")
    for k, v in wants:
        if ("%s=%s" % (k, v)) not in body.split("\n"):
            sys.stderr.write("write check failed for %s\n" % k)
            return 2
    print("patched %s: %s" % (path, ", ".join("%s=%s" % (k, v) for k, v in wants)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
