#!/usr/bin/env python3
"""Unpack / repack Android ramdisk images (newc cpio, optionally gzip).

Android ramdisks can contain several concatenated cpio archives inside one
gzip stream (for example the generic ramdisk plus the vendor ramdisk with
kernel modules).  This tool preserves every archive.

Usage:
  ramdisk.py ls     <ramdisk.img>
  ramdisk.py unpack <ramdisk.img> <dir>
  ramdisk.py pack   <dir> <out.img> [--gzip]
  ramdisk.py inject <in.img> <out.img> <srcdir> [--gzip]
      Copies every file under <srcdir> into the root of the first archive of
      the ramdisk.  Later archives are copied through unchanged.
"""
import gzip
import os
import stat
import sys

MAGIC = (b"070701", b"070702")
TRAILER = "TRAILER!!!"


def parse_archive(d, off):
    """Parse one newc archive starting at off.  Returns (entries, end_off)."""
    entries = []
    while off + 110 <= len(d) and d[off:off + 6] in MAGIC:
        hdr = d[off:off + 110]
        fields = [int(hdr[6 + i * 8: 6 + (i + 1) * 8], 16) for i in range(13)]
        ino, mode, uid, gid, nlink, mtime, filesize = fields[0:7]
        rmaj, rmin = fields[9], fields[10]
        namesize = fields[11]
        name = d[off + 110: off + 110 + namesize - 1].decode("utf-8", "replace")
        dataoff = (off + 110 + namesize + 3) & ~3
        data = d[dataoff:dataoff + filesize]
        entries.append(dict(ino=ino, mode=mode, uid=uid, gid=gid, nlink=nlink, mtime=mtime,
                            rmaj=rmaj, rmin=rmin, name=name, data=data))
        end = (dataoff + filesize + 3) & ~3
        if name == TRAILER:
            return entries, end
        off = end
    return entries, off


def read_ramdisk(path):
    raw = open(path, "rb").read()
    compressed = raw[:2] == b"\x1f\x8b"
    d = gzip.decompress(raw) if compressed else raw
    archives = []
    off = 0
    while off < len(d):
        if d[off:off + 6] not in MAGIC:
            # scan forward (4-byte aligned) for the next archive
            i = (off + 3) & ~3
            while i < len(d) - 6 and d[i:i + 6] not in MAGIC:
                i += 4
            if i >= len(d) - 6:
                break
            off = i
        entries, end = parse_archive(d, off)
        if not entries:
            break
        # raw tail of this archive: from TRAILER end up to the next archive
        nxt = (end + 3) & ~3
        while nxt < len(d) - 6 and d[nxt:nxt + 6] not in MAGIC:
            nxt += 4
        if nxt >= len(d) - 6:
            nxt = len(d)
        archives.append(dict(entries=entries, raw=d[off:nxt]))
        off = nxt
    return compressed, archives, d


def build_archive_bytes(entries):
    buf = bytearray()
    ino = 300000

    def emit(e):
        nonlocal ino
        name = e["name"].encode() + b"\0"
        data = e["data"]
        hdr = b"070701" + b"".join(
            b"%08X" % x for x in (ino, e["mode"], e["uid"], e["gid"], e["nlink"], e["mtime"],
                                  len(data), 0, 0, e["rmaj"], e["rmin"], len(name), 0))
        buf.extend(hdr)
        buf.extend(name)
        buf.extend(b"\0" * ((4 - (len(buf) % 4)) % 4))
        buf.extend(data)
        buf.extend(b"\0" * ((4 - (len(buf) % 4)) % 4))
        ino += 1

    for e in entries:
        if e["name"] == TRAILER:
            continue
        emit(e)
    emit(dict(ino=0, mode=0, uid=0, gid=0, nlink=1, mtime=0, rmaj=0, rmin=0,
              name=TRAILER, data=b""))
    return bytes(buf)


def add_file(entries, name, data, mode=0o100644):
    name = name.lstrip("/")
    for e in entries:
        if e["name"] == name:
            e["data"] = data
            e["mode"] = mode
            return
    idx = next((i for i, e in enumerate(entries) if e["name"] == TRAILER), len(entries))
    parts = name.split("/")[:-1]
    cur = ""
    for p in parts:
        cur = cur + p if not cur else cur + "/" + p
        if not any(e["name"].rstrip("/") == cur for e in entries):
            entries.insert(idx, dict(ino=0, mode=stat.S_IFDIR | 0o755, uid=0, gid=0, nlink=2,
                                     mtime=0, rmaj=0, rmin=0, name=cur, data=b""))
            idx += 1
    entries.insert(idx, dict(ino=0, mode=mode, uid=0, gid=0, nlink=1, mtime=0, rmaj=0, rmin=0,
                             name=name, data=data))


def write_ramdisk(path, archives, gzip_out):
    out = bytearray()
    for i, a in enumerate(archives):
        if i > 0:
            while len(out) % 4:
                out.append(0)
        blob = a.get("raw")
        if blob is None:
            blob = build_archive_bytes(a["entries"])
        out.extend(blob)
        while len(out) % 4:
            out.append(0)
    data = bytes(out)
    if gzip_out:
        data = gzip.compress(data, 6)
    with open(path, "wb") as f:
        f.write(data)
    os.chmod(path, 0o644)


def main():
    if len(sys.argv) < 3:
        print(__doc__)
        return 1
    cmd = sys.argv[1]
    if cmd == "ls":
        comp, archives, _ = read_ramdisk(sys.argv[2])
        print(f"{len(archives)} archive(s), compressed={comp}")
        for ai, a in enumerate(archives):
            print(f"--- archive {ai}: {len(a['entries'])} entries")
            for e in a["entries"]:
                print(f"{e['mode']:07o} {len(e['data']):>10} {e['name']}")
        return 0
    if cmd == "unpack":
        _, archives, _ = read_ramdisk(sys.argv[2])
        dst = sys.argv[3]
        for a in archives:
            for e in a["entries"]:
                if e["name"] == TRAILER:
                    continue
                p = os.path.join(dst, e["name"])
                if stat.S_ISDIR(e["mode"]):
                    os.makedirs(p, exist_ok=True)
                elif stat.S_ISREG(e["mode"]):
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    open(p, "wb").write(e["data"])
                    os.chmod(p, e["mode"] & 0o7777)
                elif stat.S_ISLNK(e["mode"]):
                    os.makedirs(os.path.dirname(p), exist_ok=True)
                    if os.path.lexists(p):
                        os.unlink(p)
                    os.symlink(e["data"].decode(), p)
        return 0
    if cmd == "pack":
        src, out = sys.argv[2], sys.argv[3]
        use_gzip = "--gzip" in sys.argv
        entries = []
        for root, dirs, files in os.walk(src):
            for d in dirs:
                p = os.path.join(root, d)
                rel = os.path.relpath(p, src)
                entries.append(dict(ino=0, mode=stat.S_IFDIR | 0o755, uid=0, gid=0, nlink=2,
                                    mtime=0, rmaj=0, rmin=0, name=rel, data=b""))
            for fn in files:
                p = os.path.join(root, fn)
                rel = os.path.relpath(p, src)
                if os.path.islink(p):
                    mode = stat.S_IFLNK | 0o777
                    data = os.readlink(p).encode()
                else:
                    mode = stat.S_IFREG | (os.stat(p).st_mode & 0o7777)
                    data = open(p, "rb").read()
                entries.append(dict(ino=0, mode=mode, uid=0, gid=0, nlink=1, mtime=0, rmaj=0,
                                    rmin=0, name=rel, data=data))
        write_ramdisk(out, [dict(entries=entries)], use_gzip)
        return 0
    if cmd == "inject":
        src_img, out_img, srcdir = sys.argv[2], sys.argv[3], sys.argv[4]
        use_gzip = "--gzip" in sys.argv
        comp, archives, _ = read_ramdisk(src_img)
        first = archives[0]
        for root, dirs, files in os.walk(srcdir):
            for fn in files:
                p = os.path.join(root, fn)
                rel = os.path.relpath(p, srcdir)
                add_file(first["entries"], rel, open(p, "rb").read())
        first["raw"] = None  # rebuild this archive, keep the others verbatim
        write_ramdisk(out_img, archives, use_gzip or comp)
        return 0
    print(__doc__)
    return 1


if __name__ == "__main__":
    sys.exit(main())
