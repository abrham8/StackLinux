#!/usr/bin/env python3
"""Userspace package fetcher for StackLinux.

Downloads Ubuntu .deb packages (with recursive dependency resolution) from the
Ubuntu archive, extracts them into a private prefix, and never needs root.
Used when the host has no sudo/apt access (for example inside a container).
"""
import argparse
import gzip
import os
import re
import shutil
import subprocess
import sys
import urllib.request

MIRRORS = [
    "http://archive.ubuntu.com/ubuntu",
    "http://security.ubuntu.com/ubuntu",
]
# The packages we extract must run on this machine, so take the Ubuntu release
# that matches the host. noble packages on a jammy host need glibc 2.38 and
# refuse to start. STACKLINUX_UBUNTU_SUITE overrides the choice.
UBUNTU_CODENAMES = {
    "20.04": "focal", "22.04": "jammy", "24.04": "noble", "26.04": "resolute",
}
DEFAULT_SUITE = "noble"


def host_suite():
    forced = os.environ.get("STACKLINUX_UBUNTU_SUITE", "").strip()
    if forced:
        return forced
    try:
        with open("/etc/os-release", encoding="utf-8") as f:
            values = dict(
                line.rstrip("\n").split("=", 1)
                for line in f
                if "=" in line
            )
    except OSError:
        return DEFAULT_SUITE
    if values.get("ID", "").strip('"') != "ubuntu":
        return DEFAULT_SUITE
    version = values.get("VERSION_ID", "").strip('"')
    return UBUNTU_CODENAMES.get(version, DEFAULT_SUITE)


SUITES = [host_suite(), host_suite() + "-updates", host_suite() + "-security"]
COMPONENTS = ["main", "universe"]
ARCH = "amd64"

# Packages that we always take from the host (never extract over a private prefix).
NEVER_EXTRACT = {
    "libc6", "libc-bin", "libc-dev-bin", "libgcc-s1", "libstdc++6", "zlib1g",
    "base-files", "base-passwd", "dpkg", "debconf", "perl-base", "apt",
    "libapt-pkg6.0t64", "libapt-private0t64", "gcc-13-base", "gcc-14-base",
}


def log(*a):
    print("[fetch_debs]", *a, flush=True)


def cache_dir():
    d = os.environ.get("STACKLINUX_CACHE", os.path.expanduser("~/.cache/stacklinux"))
    os.makedirs(d, exist_ok=True)
    return d


def installed_host_packages():
    """Names installed according to dpkg (best effort)."""
    names = set()
    try:
        out = subprocess.run(["dpkg-query", "-W", "-f=${Package}\n"],
                             capture_output=True, text=True, timeout=60).stdout
        names.update(x.strip() for x in out.splitlines() if x.strip())
    except Exception:
        pass
    # If dpkg status is unavailable, probe the usual runtime libraries.
    for probe, pkg in [("lib/x86_64-linux-gnu/libc.so.6", "libc6"),
                       ("lib/x86_64-linux-gnu/libz.so.1", "zlib1g"),
                       ("lib/x86_64-linux-gnu/libstdc++.so.6", "libstdc++6"),
                       ("lib/x86_64-linux-gnu/libssl.so.3", "libssl3t64")]:
        if os.path.exists("/usr/" + probe) or os.path.exists("/" + probe):
            names.add(pkg)
    return names


def download(url, dest):
    if os.path.exists(dest) and os.path.getsize(dest) > 0:
        return dest
    tmp = dest + ".part"
    req = urllib.request.Request(url, headers={"User-Agent": "stacklinux-bootstrap/1.0"})
    with urllib.request.urlopen(req, timeout=120) as r, open(tmp, "wb") as f:
        shutil.copyfileobj(r, f)
    os.replace(tmp, dest)
    return dest


def load_index(refresh=False):
    cd = cache_dir()
    pkgs = {}
    for suite in SUITES:
        for comp in COMPONENTS:
            fn = os.path.join(cd, f"Packages-{suite}-{comp}-{ARCH}.gz")
            if refresh or not os.path.exists(fn):
                ok = False
                for m in MIRRORS:
                    url = f"{m}/dists/{suite}/{comp}/binary-{ARCH}/Packages.gz"
                    try:
                        log("index", url)
                        download(url, fn)
                        ok = True
                        break
                    except Exception as e:  # noqa
                        log("  failed:", e)
                if not ok:
                    continue
            with gzip.open(fn, "rt", encoding="utf-8", errors="replace") as f:
                stanza = {}
                key = None
                for line in f:
                    line = line.rstrip("\n")
                    if not line:
                        if "Package" in stanza:
                            pkgs[stanza["Package"]] = stanza
                        stanza, key = {}, None
                        continue
                    if line[0] in " \t" and key:
                        stanza[key] += "\n" + line.strip()
                    elif ":" in line:
                        key, val = line.split(":", 1)
                        stanza[key] = val.strip()
                        key = key
                if "Package" in stanza:
                    pkgs[stanza["Package"]] = stanza
    return pkgs


def parse_deps(stanza):
    out = []
    for field in ("Pre-Depends", "Depends"):
        raw = stanza.get(field, "")
        # Join continuation lines, split on commas
        raw = raw.replace("\n", " ")
        for group in raw.split(","):
            alts = []
            for alt in group.split("|"):
                alt = alt.strip()
                if not alt:
                    continue
                name = re.split(r"[\s(:]", alt, 1)[0]
                alts.append(name)
            if alts:
                out.append(alts)
    return out


def build_provides(pkgs):
    prov = {}
    for n, st in pkgs.items():
        for p in st.get("Provides", "").replace("\n", " ").split(","):
            p = p.strip()
            if p:
                pn = re.split(r"[\s(:]", p, 1)[0]
                prov.setdefault(pn, []).append(n)
    return prov


def resolve(pkgs, roots, host_installed):
    provides = build_provides(pkgs)
    selected = []
    seen = set()
    queue = list(roots)
    unresolved = []
    while queue:
        name = queue.pop(0)
        if name in seen:
            continue
        seen.add(name)
        if name not in pkgs:
            # Ubuntu 24.04 renamed many libraries to *t64; follow Provides.
            cands = [c for c in provides.get(name, []) if c in pkgs]
            if cands:
                queue.insert(0, cands[0])
            else:
                unresolved.append(name)
            continue
        if name in NEVER_EXTRACT or name in host_installed:
            continue
        st = pkgs[name]
        selected.append(name)
        for alts in parse_deps(st):
            # find first alternative that we can get
            pick = None
            for a in alts:
                if a in NEVER_EXTRACT or a in host_installed or a in seen:
                    pick = a
                    break
                if a in pkgs:
                    pick = a
                    break
                cands = [c for c in provides.get(a, []) if c in pkgs]
                if cands:
                    pick = cands[0]
                    break
            if pick is None:
                unresolved.append(alts[0])
                continue
            if pick not in seen:
                queue.append(pick)
    return selected, unresolved


def extract(deb, prefix, logf):
    r = subprocess.run(["dpkg-deb", "-x", deb, prefix], capture_output=True, text=True)
    if r.returncode != 0:
        logf.write(f"FAILED extract {deb}: {r.stderr}\n")
        return False
    logf.write(f"extracted {os.path.basename(deb)}\n")
    return True


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--prefix", required=True)
    ap.add_argument("--refresh", action="store_true")
    ap.add_argument("packages", nargs="+")
    args = ap.parse_args()

    prefix = os.path.abspath(args.prefix)
    os.makedirs(prefix, exist_ok=True)
    pkgs = load_index(refresh=args.refresh)
    log(f"index: {len(pkgs)} packages")
    # A normal install can lean on the host's own libraries. A portable bundle
    # (the AppImage) cannot: the target machine may have none of them, so
    # STACKLINUX_BUNDLE_TOOLCHAIN=1 extracts every package it resolves.
    if os.environ.get("STACKLINUX_BUNDLE_TOOLCHAIN") == "1":
        host = set()
    else:
        host = installed_host_packages()
    selected, unresolved = resolve(pkgs, args.packages, host)
    log(f"resolved {len(selected)} packages to extract; unresolved={unresolved}")
    debdir = os.path.join(cache_dir(), "debs")
    os.makedirs(debdir, exist_ok=True)
    dl_log = open(os.path.join(prefix, "fetch.log"), "a")
    fetched = ok = fail = 0
    for name in selected:
        st = pkgs[name]
        fn = st["Filename"]
        debname = os.path.basename(fn)
        dest = os.path.join(debdir, debname)
        url = None
        for m in MIRRORS:
            try:
                download(f"{m}/{fn}", dest)
                url = f"{m}/{fn}"
                break
            except Exception as e:  # noqa
                last = e
        if url is None:
            fail += 1
            dl_log.write(f"FAILED download {name}: {last}\n")
            log("FAILED download", name, last)
            continue
        fetched += 1
        if extract(dest, prefix, dl_log):
            ok += 1
        else:
            fail += 1
    dl_log.close()
    log(f"summary: resolved={len(selected)} fetched={fetched} files extracted={ok} failed={fail} -> {prefix}")
    return 1 if fail else 0


if __name__ == "__main__":
    sys.exit(main())
