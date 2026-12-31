#!/usr/bin/env python3
"""Summarise the display stream lines of a StackLinux daemon log.

Usage: scripts/stream-summary.py [daemon.log ...]

Reads every "stream stalled", "stream resumed" and "stream stats" line and
prints:
  - number of stalls, total stalled time and the longest stall
  - the share of the stream time that was spent in a stall
  - encoded packets, bytes and decoded frames from the stats line, with rates

A stall is a gap where no decoded frame arrived for 500 ms or more. The stall
line names the moment the gap passed 500 ms, so the real length of the gap is
the value on the matching "stream resumed" line (same frame_seq). Boot screen
changes cause stalls early in boot, so a few stalls before the first app draws
are normal.
"""
import re
import sys

STALL = re.compile(r"stream stalled: no decoded frame for (\d+) ms \(frame_seq=(\d+)")
RESUME = re.compile(r"stream resumed after (\d+) ms \(frame_seq=(\d+)")
STATS = re.compile(
    r"stream stats: (\d+) encoded packets, (\d+) bytes, (\d+) decoded frames in (\d+) ms"
)


def read_lines(paths):
    for path in paths:
        try:
            with open(path, "rb") as fh:
                for raw in fh:
                    yield raw.decode("utf-8", "replace").rstrip("\n")
        except OSError as exc:
            print(f"cannot read {path}: {exc}", file=sys.stderr)


def main():
    paths = sys.argv[1:]
    if not paths:
        print(__doc__.strip())
        return 2

    stalls = []
    resumes = []
    stats = None
    for line in read_lines(paths):
        m = STALL.search(line)
        if m:
            stalls.append((int(m.group(2)), int(m.group(1))))
            continue
        m = RESUME.search(line)
        if m:
            resumes.append((int(m.group(2)), int(m.group(1))))
            continue
        m = STATS.search(line)
        if m:
            stats = tuple(int(v) for v in m.groups())

    gaps = {seq: ms for seq, ms in resumes}
    lengths = [(seq, gaps.get(seq, 0)) for seq, _ in stalls]

    print(f"stalls: {len(stalls)}")
    print(f"resumes: {len(resumes)}")
    if stalls:
        total_ms = sum(ms for _, ms in lengths)
        print(f"stalled time: {total_ms} ms")
        unresolved = [seq for seq, ms in lengths if ms == 0]
        if unresolved:
            print(f"still stalled at end of log: {', '.join(str(s) for s in unresolved)}")
        longest_seq, longest_ms = max(lengths, key=lambda s: s[1])
        print(f"longest stall: {longest_ms} ms (frame_seq={longest_seq})")
        for seq, ms in lengths:
            print(f"  frame_seq={seq} gap {ms} ms")
    if stats:
        packets, nbytes, frames, span_ms = stats
        print(f"stream stats: {packets} packets, {nbytes} bytes, {frames} frames in {span_ms} ms")
        if span_ms > 0:
            seconds = span_ms / 1000.0
            print(f"  packet rate: {packets / seconds:.1f}/s")
            print(f"  decoded rate: {frames / seconds:.1f} fps")
            print(f"  bit rate: {nbytes * 8 / seconds / 1e6:.2f} Mbps")
        if stalls:
            share = 100.0 * sum(ms for _, ms in lengths) / span_ms
            print(f"stalled share of stream time: {share:.1f}%")
    if not stalls and not stats:
        print("no stream lines found")
    return 0


if __name__ == "__main__":
    sys.exit(main())
