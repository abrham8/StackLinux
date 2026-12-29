#!/usr/bin/env python3
"""Test scripts/patch-initrd.py on a small fake initrd.

The real initrd is a 1.3 MB gzip of a newc cpio archive, which is slow to fetch
and differs per ISO. This test builds a tiny archive with the same shape: a
directory, a file, and an /init that holds the printk line and the debug log
redirect that the patch looks for. It then checks what the patch promises:

  * the printk line is replaced, so the guest keeps its console log;
  * /tmp is made before the debug log redirect;
  * every entry, name, mode and the order stay the same;
  * a second run says "already patched" and changes nothing;
  * a file that is not a gzip cpio, an archive without /init, and an /init
    without the printk line are all left alone with exit status 1.

It needs only python3, so it runs anywhere the setup script runs.
"""
import gzip
import hashlib
import importlib.util
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
PATCH = os.path.join(HERE, "patch-initrd.py")

PRINTK_OLD = b"echo 0 0 0 0 > /proc/sys/kernel/printk"
PRINTK_NEW = b"echo 8 4 1 7 > /proc/sys/kernel/printk"
MARKER = b"StackLinux: keep the console log"
LOG_REDIRECT = b"LOG=/tmp/log"

INIT_SCRIPT = b"""#!/bin/sh
mount -t tmpfs tmpfs /tmp
""" + PRINTK_OLD + b"""
if [ -n "$DEBUG" ]; then
  """ + LOG_REDIRECT + b"""
  exec 2>>$LOG
  sh
fi
exec switch_root /android /init
"""


def load_patch_module():
    spec = importlib.util.spec_from_file_location("patch_initrd", PATCH)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def build_archive(entries):
    """Build a newc cpio archive from (name, mode, data) tuples."""
    out = bytearray()

    def add(name, mode, data):
        fields = [
            0,              # ino
            mode,           # mode
            0, 0,           # uid, gid
            1,              # nlink
            0,              # mtime
            len(data),      # filesize
            0, 0, 0, 0,     # devmajor, devminor, rdevmajor, rdevminor
            len(name) + 1,  # namesize
            0,              # check
        ]
        out.extend(b"070701" + b"".join(b"%08X" % x for x in fields))
        out.extend(name.encode() + b"\0")
        while len(out) % 4:
            out.append(0)
        out.extend(data)
        while len(out) % 4:
            out.append(0)

    for name, mode, data in entries:
        add(name, mode, data)
    add("TRAILER!!!", 0, b"")
    return bytes(out)


def write_initrd(path, entries):
    with gzip.open(path, "wb") as fh:
        fh.write(build_archive(entries))


def run_patch(path):
    proc = subprocess.run([sys.executable, PATCH, path], capture_output=True, text=True)
    return proc.returncode, proc.stdout + proc.stderr


def digest(path):
    with open(path, "rb") as fh:
        return hashlib.sha256(fh.read()).hexdigest()


def read_init(path, mod):
    with gzip.open(path, "rb") as fh:
        entries = mod.read_archive(fh.read())
    for e in entries:
        if mod.entry_name(e["name"]) == b"init":
            return entries, e["data"]
    return entries, None


def check(cond, message):
    if not cond:
        print("FAIL: " + message)
        raise SystemExit(1)


def case_patch(tmp, mod):
    path = os.path.join(tmp, "initrd.img")
    entries = [
        ("bin", 0o040755, b""),
        ("bin/toolbox", 0o100755, b"\x7fELF fake"),
        ("init", 0o100755, INIT_SCRIPT),
    ]
    write_initrd(path, entries)

    code, out = run_patch(path)
    check(code == 0, "the patch failed on a good initrd: " + out)
    check("keeps its console log" in out, "the patch did not say it worked: " + out)

    got, script = read_init(path, mod)
    check(script is not None, "/init is gone after the patch")
    names = [mod.entry_name(e["name"]) for e in got]
    check(names == [b"bin", b"bin/toolbox", b"init"], "the entries changed: %r" % names)
    modes = [e["fields"][1] for e in got]
    check(modes == [0o040755, 0o100755, 0o100755], "the modes changed: %r" % modes)
    check(got[1]["data"] == b"\x7fELF fake", "an unrelated file changed")
    check(MARKER in script, "the patch marker is not in /init")
    check(PRINTK_NEW in script, "printk is not kept at 8 4 1 7")
    check(PRINTK_OLD not in script, "the old printk line is still there")
    check(b"mkdir -p /tmp\n" + LOG_REDIRECT in script, "/tmp is not made before the debug log redirect")
    check(script.count(b"mkdir -p /tmp") == 1, "the /tmp line was added more than once")

    before = digest(path)
    code, out = run_patch(path)
    check(code == 0, "the second run failed: " + out)
    check("already patched" in out, "the second run did not report already patched: " + out)
    check(digest(path) == before, "the second run changed the initrd")
    print("ok - patches a good initrd and stays idempotent")


def case_no_log_redirect(tmp, mod):
    path = os.path.join(tmp, "noredirect.img")
    script = b"#!/bin/sh\n" + PRINTK_OLD + b"\nexec switch_root /android /init\n"
    write_initrd(path, [("init", 0o100755, script)])
    code, out = run_patch(path)
    check(code == 0, "the patch failed without the log redirect: " + out)
    _, got = read_init(path, mod)
    check(MARKER in got, "the patch marker is missing")
    check(b"mkdir -p /tmp" not in got, "/tmp was made although nothing redirects to it")
    print("ok - patches an initrd with no debug log redirect")


def case_not_gzip(tmp):
    path = os.path.join(tmp, "plain.img")
    with open(path, "wb") as fh:
        fh.write(b"not a gzip file")
    code, out = run_patch(path)
    check(code == 1, "a file that is not gzip was accepted: " + out)
    check("not gzip-compressed" in out, "the reason is missing: " + out)
    print("ok - refuses a file that is not gzip")


def case_no_init(tmp):
    path = os.path.join(tmp, "noinit.img")
    write_initrd(path, [("bin", 0o040755, b""), ("bin/sh", 0o100755, b"#!")])
    code, out = run_patch(path)
    check(code == 1, "an initrd without /init was accepted: " + out)
    check("no /init" in out, "the reason is missing: " + out)
    print("ok - refuses an initrd without /init")


def case_no_printk(tmp):
    path = os.path.join(tmp, "noprintk.img")
    write_initrd(path, [("init", 0o100755, b"#!/bin/sh\nexec switch_root /android /init\n")])
    before = digest(path)
    code, out = run_patch(path)
    check(code == 1, "an initrd without the printk line was accepted: " + out)
    check("could not find the printk line" in out, "the reason is missing: " + out)
    check(digest(path) == before, "the initrd changed although the patch was refused")
    print("ok - refuses an /init without the printk line")


def main():
    mod = load_patch_module()
    tmp = tempfile.mkdtemp(prefix="patch-initrd-test-")
    try:
        case_patch(tmp, mod)
        case_no_log_redirect(tmp, mod)
        case_not_gzip(tmp)
        case_no_init(tmp)
        case_no_printk(tmp)
    finally:
        shutil.rmtree(tmp, ignore_errors=True)
    print("initrd patch tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
