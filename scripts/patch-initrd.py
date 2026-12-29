#!/usr/bin/env python3
"""Patch the Android-x86 initrd so a failed boot leaves a trace on the console.

Android-x86's initrd /init runs

    echo 0 0 0 0 > /proc/sys/kernel/printk

before it boots Android, unless DEBUG or INSTALL is in the kernel command line.
That silences the kernel and Android's own init, so a guest that stops part way
through the boot leaves an almost empty serial.log and there is nothing to read
(runs 134 to 141 all failed like that). DEBUG=1 is not the answer: it also stops
at a debug shell and waits for the word "exit", and its log redirect fails when
/tmp is missing, which kills init and panics the kernel.

This script unpacks the gzip-compressed newc cpio initrd, keeps printk at a
useful level, makes /tmp before the debug log redirect, and packs it back with
the same entries and modes. It needs only python3. It is idempotent, and it
leaves the original in place unless the patched initrd really holds the change.

Usage: patch-initrd.py <initrd.img>
Exit status 0 when the initrd holds the patch, 1 with a reason otherwise.
"""
import gzip
import os
import sys

PRINTK_OLD = b"echo 0 0 0 0 > /proc/sys/kernel/printk"
PRINTK_NEW = b"# StackLinux: keep the console log\necho 8 4 1 7 > /proc/sys/kernel/printk"
MARKER = b"StackLinux: keep the console log"
LOG_REDIRECT = b"LOG=/tmp/log"


def read_archive(data):
    """Return a list of (header fields, name, data) for a newc cpio archive."""
    entries = []
    i = 0
    while i + 110 <= len(data):
        magic = data[i:i + 6]
        if magic not in (b"070701", b"070702"):
            break
        head = data[i:i + 110]
        i += 110
        f = [int(head[6 + j * 8:14 + j * 8], 16) for j in range(13)]
        mode, fsize, namesize = f[1], f[6], f[11]
        name = data[i:i + namesize - 1]
        i += namesize
        i = (i + 3) & ~3
        body = data[i:i + fsize]
        i += fsize
        i = (i + 3) & ~3
        if name == b"TRAILER!!!":
            break
        entries.append({"fields": f, "name": name, "data": body})
    if not entries:
        raise ValueError("no cpio entries found")
    return entries


def write_archive(entries):
    """Build a newc cpio archive. Checksums are not used, so 070701 is enough."""
    out = bytearray()

    def add(fields, name, body):
        f = list(fields)
        f[6] = len(body)
        f[11] = len(name) + 1
        h = b"070701" + b"".join(b"%08X" % x for x in f)
        out.extend(h)
        out.extend(name)
        out.append(0)
        # The newc format keeps every file's name and data start on a 4-byte
        # boundary of the whole archive, not of the name or the data alone.
        while len(out) % 4:
            out.append(0)
        out.extend(body)
        while len(out) % 4:
            out.append(0)

    for e in entries:
        add(e["fields"], e["name"], e["data"])
    # Trailer, with the same shape as the rest.
    add([0] * 13, b"TRAILER!!!", b"")
    return bytes(out)


def entry_name(name):
    return name.lstrip(b"./").lstrip(b"/")


def main():
    if len(sys.argv) != 2:
        print("usage: patch-initrd.py <initrd.img>", file=sys.stderr)
        return 1
    path = sys.argv[1]
    if not os.path.isfile(path) or os.path.getsize(path) == 0:
        print("patch-initrd: no initrd at %s" % path, file=sys.stderr)
        return 1

    with open(path, "rb") as fh:
        raw = fh.read()
    try:
        plain = gzip.decompress(raw)
    except OSError:
        print("patch-initrd: the initrd is not gzip-compressed; leaving it alone", file=sys.stderr)
        return 1

    try:
        entries = read_archive(plain)
    except ValueError as err:
        print("patch-initrd: could not read the initrd: %s" % err, file=sys.stderr)
        return 1

    init_entry = None
    for e in entries:
        if entry_name(e["name"]) == b"init":
            init_entry = e
            break
    if init_entry is None:
        print("patch-initrd: the initrd has no /init; leaving it alone", file=sys.stderr)
        return 1

    script = init_entry["data"]
    if MARKER in script:
        print("patch-initrd: already patched")
        return 0
    if PRINTK_OLD not in script:
        print("patch-initrd: could not find the printk line; leaving the initrd alone", file=sys.stderr)
        return 1

    script = script.replace(PRINTK_OLD, PRINTK_NEW, 1)
    if LOG_REDIRECT in script:
        script = script.replace(LOG_REDIRECT, b"mkdir -p /tmp\n" + LOG_REDIRECT, 1)
    init_entry["data"] = script

    new_plain = write_archive(entries)
    if MARKER not in read_archive(new_plain)[[entry_name(e["name"]) for e in read_archive(new_plain)].index(b"init")]["data"]:
        print("patch-initrd: the new initrd does not hold the patch; leaving the original", file=sys.stderr)
        return 1

    tmp = path + ".new"
    with gzip.open(tmp, "wb", compresslevel=9) as fh:
        fh.write(new_plain)
    if os.path.getsize(tmp) == 0:
        os.unlink(tmp)
        print("patch-initrd: the new initrd is empty; leaving the original", file=sys.stderr)
        return 1
    os.replace(tmp, path)
    print("patch-initrd: the guest now keeps its console log (%d bytes)" % os.path.getsize(path))
    return 0


if __name__ == "__main__":
    sys.exit(main())
