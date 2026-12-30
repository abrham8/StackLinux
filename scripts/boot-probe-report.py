#!/usr/bin/env python3
"""Turn a boot-probe.log into one line per sample.

The daemon writes data/instances/<id>/boot-probe.log while a boot runs. Each
sample starts with a "==== probe <when> ====" line and holds the guest console
answer after a BEGIN marker: init.svc values, sys.boot_completed, the uptime,
the process list and the last logcat lines.

This script reads that file and prints a table, so a failed boot can be read
without opening a 150 KB log. It never changes the file.

    python3 scripts/boot-probe-report.py data/instances/beta/boot-probe.log
    python3 scripts/boot-probe-report.py --selftest
"""
import re
import sys

SERVICES = ("zygote", "surfaceflinger", "bootanim", "adbd", "netd", "vold", "installd")
SAMPLE = re.compile(r"^==== probe (.+) ====\s*$")
BEGIN = re.compile(r"SLPROBE\d+_\d+BEGIN")


def split_samples(text):
    """Yield (when, answer) pairs. answer is the text after the BEGIN marker."""
    chunks = []
    when = None
    body = []
    for line in text.splitlines():
        m = SAMPLE.match(line.strip())
        if m:
            if when is not None:
                chunks.append((when, "\n".join(body)))
            when = m.group(1).strip()
            body = []
            continue
        if when is not None:
            body.append(line)
    if when is not None:
        chunks.append((when, "\n".join(body)))
    pairs = []
    for when, chunk in chunks:
        m = BEGIN.search(chunk)
        pairs.append((when, chunk[m.end():] if m else ""))
    return pairs


def value(answer, key):
    """Read KEY=value from an answer, ignoring the typed command echo.

    The guest console interleaves kernel messages with the answer, so a cut
    line can end in shell text such as "$(g". A value with a shell character
    or a length no service name or number reaches is not a value.
    """
    for line in answer.splitlines():
        line = line.strip()
        if line.startswith(key):
            got = line[len(key):].strip()
            if "$" in got or "(" in got or len(got) > 40:
                return ""
            return got
    return ""


def read_sample(answer):
    row = {"uptime": value(answer, "UPTIME="), "boot_completed": value(answer, "BOOTCOMPLETED=")}
    for s in SERVICES:
        row[s] = value(answer, "SVC_" + s + "=")
    row["system_server"] = "yes" if re.search(r"^\s*\S+\s+\d+\s+\S+\s+\S+\s+\S+\s+\S+\s+\S+\s+(system_server|zygote64|zygote)\b",
                                               answer, re.M) else ""
    return row


def report(path):
    try:
        text = open(path, "r", errors="replace").read()
    except OSError as exc:
        print("cannot read %s: %s" % (path, exc), file=sys.stderr)
        return 1
    samples = split_samples(text)
    if not samples:
        print("%s holds no probe sample" % path, file=sys.stderr)
        return 1
    head = ["when", "uptime"] + list(SERVICES) + ["boot_completed"]
    rows = []
    for when, answer in samples:
        row = read_sample(answer)
        rows.append([when, row["uptime"] or "-"] +
                    [row[s] or "-" for s in SERVICES] +
                    [row["boot_completed"] or "-"])
    widths = [max(len(head[i]), *(len(r[i]) for r in rows)) for i in range(len(head))]
    print("  ".join(h.ljust(w) for h, w in zip(head, widths)))
    for r in rows:
        print("  ".join(c.ljust(w) for c, w in zip(r, widths)))
    # The newest sample may be empty when a boot was cut in the middle of an
    # answer, so the summary names the newest sample that answered.
    read = [r for r in rows if r[1] != "-"] or rows
    last = read[-1]
    print("")
    print("%d samples; newest answer (%s): zygote=%s boot_completed=%s uptime=%s" %
          (len(rows), last[0], last[2] or "-", last[-1], last[1]))
    return 0


def selftest():
    text = (
        "\n==== probe at the console prompt ====\n"
        "echo SLPROBE1_1BEGIN; echo SVC_zygote=$(getprop init.svc.zygote)\n"
        "SLPROBE1_1BEGIN\nSVC_zygote=restarting\nSVC_netd=restarting\n"
        "BOOTCOMPLETED=\nUPTIME=2.57\nSLPROBE1_1END\n"
        "\n==== probe t+60s ====\nSLPROBE2_2BEGIN\nSVC_zygote=running\n"
        "SVC_surfaceflinger=running\nBOOTCOMPLETED=1\nUPTIME=61.20\nSLPROBE2_2END\n"
    )
    samples = split_samples(text)
    assert [w for w, _ in samples] == ["at the console prompt", "t+60s"], samples
    first = read_sample(samples[0][1])
    second = read_sample(samples[1][1])
    # The typed command echo must not become a value.
    assert first["zygote"] == "restarting", first
    assert first["boot_completed"] == "", first
    assert second["zygote"] == "running", second
    assert second["boot_completed"] == "1", second
    assert second["surfaceflinger"] == "running", second
    assert read_sample("SVC_zygote=running\n").get("boot_completed") == ""
    # A cut line that holds shell text is not a value.
    assert read_sample(samples[0][1] + "BOOTCOMPLETED=$(g\n")["boot_completed"] == "", samples[0]
    print("selftest passed")
    return 0


def main(argv):
    if len(argv) == 2 and argv[1] == "--selftest":
        return selftest()
    if len(argv) != 2:
        print(__doc__.strip(), file=sys.stderr)
        return 2
    return report(argv[1])


if __name__ == "__main__":
    sys.exit(main(sys.argv))
