#!/usr/bin/env python3
"""Diagnose the guest display frame rate against the host frame rate.

Runs once, after an app is on screen, and measures for 10 seconds:
  - frames Android itself rendered (dumpsys gfxinfo and SurfaceFlinger --latency)
  - guest CPU for surfaceflinger and the focused app (top -n 1 -b)
  - the guest EGL renderer
  - frames the daemon received on the host (fps and frame_seq from the API)

Every output line starts with GUESTFPS: and is written to logs/guest-fps.log and
data/instances/beta/guest-fps.log so the boot-check artifact carries it.
This is a diagnostic only: it does not change the daemon or product behaviour.
"""

import json
import os
import re
import subprocess
import sys
import time
import urllib.request

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
os.chdir(ROOT)
TOOLS = os.path.join(ROOT, ".toolchain", "android-platform-tools", "platform-tools")
if os.path.isdir(TOOLS):
    os.environ["PATH"] = TOOLS + os.pathsep + os.environ.get("PATH", "")

LOG_DIR = "logs"
INST_DIR = os.path.join("data", "instances", "beta")
os.makedirs(LOG_DIR, exist_ok=True)
os.makedirs(INST_DIR, exist_ok=True)
LOG_PATHS = [os.path.join(LOG_DIR, "guest-fps.log"), os.path.join(INST_DIR, "guest-fps.log")]
for p in LOG_PATHS:
    with open(p, "w", encoding="utf-8"):
        pass


def say(text):
    line = "GUESTFPS: " + str(text)
    print(line, flush=True)
    for p in LOG_PATHS:
        with open(p, "a", encoding="utf-8") as f:
            f.write(line + "\n")


def read_port():
    for path in ("logs/instance-input.json", "logs/instance.json"):
        try:
            with open(path, encoding="utf-8") as f:
                data = json.load(f)
            inst = data.get("instance", data)
            port = inst.get("adb_port")
            if port:
                return int(port)
        except Exception:
            pass
    return 15557


SERIAL = "127.0.0.1:%d" % read_port()
API = "http://127.0.0.1:19400/api/instances/beta"


def sh(args, timeout=45):
    try:
        r = subprocess.run(args, capture_output=True, text=True, errors="replace", timeout=timeout)
        return (r.stdout or "") + (r.stderr or "")
    except subprocess.TimeoutExpired as exc:
        out = exc.stdout or ""
        if isinstance(out, bytes):
            out = out.decode("utf-8", "replace")
        return out + "\n(timed out after %ss)" % timeout
    except Exception as exc:
        return "(command failed: %s)" % exc


def adb_shell(cmd, timeout=45):
    return sh(["adb", "-s", SERIAL, "shell", cmd], timeout).replace("\r", "")


def api_stats():
    try:
        with urllib.request.urlopen(API, timeout=10) as r:
            data = json.load(r)
        inst = data.get("instance", data)
        return {
            "fps": inst.get("fps"),
            "frame_seq": inst.get("frame_seq"),
            "display_path": inst.get("display_path"),
            "avg_frame_ms": inst.get("avg_frame_ms"),
            "t": time.monotonic(),
        }
    except Exception as exc:
        say("host api read error: %s" % exc)
        return None


def gfx_total(pkg):
    out = adb_shell("dumpsys gfxinfo %s" % pkg, 45)
    m = re.search(r"Total frames rendered:\s*(\d+)", out)
    if m:
        return int(m.group(1))
    return None


def parse_sf_latency(text):
    refresh = None
    layers = {}
    current = "(current)"
    layers.setdefault(current, [])
    for raw in text.splitlines():
        line = raw.strip()
        if not line:
            continue
        toks = line.split()
        if len(toks) == 1:
            try:
                v = int(toks[0])
                if refresh is None and v > 0:
                    refresh = v
                continue
            except ValueError:
                pass
        if len(toks) == 3:
            try:
                vals = [int(x) for x in toks]
            except ValueError:
                current = line[:100]
                layers.setdefault(current, [])
                continue
            layers.setdefault(current, []).append(vals)
            continue
        # A layer name or heading starts a new section.
        current = line[:100]
        layers.setdefault(current, [])
    max_valid = (1 << 63) - 1
    best_name, best = "(none)", []
    for name, rows in layers.items():
        valid = [r for r in rows if r[1] > 0 and r[1] < max_valid]
        if len(valid) > len(best):
            best_name, best = name, valid
    if not best:
        return {"layer": best_name, "refresh_ns": refresh, "rows": 0,
                "first_ns": None, "last_ns": None, "span_s": 0.0, "fps": 0.0,
                "raw": text}
    first = min(r[1] for r in best)
    last = max(r[1] for r in best)
    span_s = (last - first) / 1e9 if last > first else 0.0
    fps = (len(best) - 1) / span_s if span_s > 0 and len(best) > 1 else 0.0
    return {"layer": best_name, "refresh_ns": refresh, "rows": len(best),
            "first_ns": first, "last_ns": last, "span_s": span_s, "fps": fps,
            "raw": text}


def sf_stats():
    out = adb_shell("dumpsys SurfaceFlinger --latency", 45)
    return parse_sf_latency(out)


def focus_package():
    out = adb_shell("dumpsys window windows", 45)
    for line in out.splitlines():
        if "mCurrentFocus" in line or "mFocusedApp" in line:
            m = re.search(r"([A-Za-z0-9_.]+)/[A-Za-z0-9_.$]+", line)
            if m:
                return m.group(1)
    out = adb_shell("dumpsys activity activities", 45)
    for line in out.splitlines():
        if "mResumedActivity" in line:
            m = re.search(r"([A-Za-z0-9_.]+)/[A-Za-z0-9_.$]+", line)
            if m:
                return m.group(1)
    return "com.android.settings"


def parse_top_cpu(pkg):
    # -o %cpu,args gives one easy row per process: "<percent> <args>".
    out = adb_shell("top -b -n 1 -q -o %cpu,args", 60)
    sf_cpu = []
    app_cpu = []
    for line in out.splitlines():
        toks = line.strip().split(None, 1)
        if len(toks) < 2:
            continue
        pct_s, args = toks
        pct_s = pct_s.strip()
        if not re.match(r"^\d+(\.\d+)?%?$", pct_s):
            continue
        try:
            pct = float(pct_s.rstrip("%"))
        except ValueError:
            continue
        if "surfaceflinger" in args:
            sf_cpu.append((pct, args.strip()))
        elif pkg in args:
            app_cpu.append((pct, args.strip()))
    return {
        "sf_sum": sum(p for p, _ in sf_cpu),
        "sf_rows": sf_cpu,
        "app_sum": sum(p for p, _ in app_cpu),
        "app_rows": app_cpu,
        "raw": out,
    }


def top_snapshot(pkg, label):
    raw = adb_shell("top -n 1 -b", 60)
    parsed = parse_top_cpu(pkg)
    say("top %s (top -n 1 -b): surfaceflinger_cpu=%.1f%% app_cpu=%.1f%%"
        % (label, parsed["sf_sum"], parsed["app_sum"]))
    for pct, args in parsed["sf_rows"]:
        say("top %s surfaceflinger row: %.1f%% %s" % (label, pct, args[:140]))
    for pct, args in parsed["app_rows"]:
        say("top %s app row: %.1f%% %s" % (label, pct, args[:140]))
    # Keep a short excerpt of the raw top output so the artifact has the header
    # (load average, CPU split) as well as the two parsed rows.
    lines = [l for l in raw.splitlines() if l.strip()][:6]
    for l in lines:
        say("top %s raw: %s" % (label, l[:200]))
    return parsed


say("starting guest frame probe on %s" % SERIAL)
sh(["adb", "connect", SERIAL], 25)
sh(["adb", "-s", SERIAL, "wait-for-device"], 40)

# Make sure an app is on screen, like the own-window check does.
launch = adb_shell("monkey -p com.android.settings -c android.intent.category.LAUNCHER 1", 45)
say("launch com.android.settings: %s" % " ".join(launch.split())[:200])
time.sleep(3)

pkg = focus_package()
say("focused package: %s" % pkg)
say("focused activity: %s" % " ".join(
    adb_shell("dumpsys activity activities | grep -m1 mResumedActivity", 30).split())[:200])

# Guest renderer.
egl = " ".join(adb_shell("getprop ro.hardware.egl", 25).split())
say("renderer ro.hardware.egl = %s" % (egl or "(empty)"))
sf_dump = adb_shell("dumpsys SurfaceFlinger", 45)
render_lines = [l.strip() for l in sf_dump.splitlines()
                if re.search(r"gles|renderer", l, re.IGNORECASE)]
if render_lines:
    for l in render_lines[:8]:
        say("renderer SurfaceFlinger: %s" % l[:200])
else:
    say("renderer SurfaceFlinger: no GLES or renderer line in dumpsys SurfaceFlinger")

# Start-of-window snapshots.
host0 = api_stats()
gfx0 = gfx_total(pkg)
sf0 = sf_stats()
t_gfx0 = time.monotonic()
top0 = top_snapshot(pkg, "before")

say("surfaceflinger latency before: layer=%s rows=%s span=%.2fs fps=%.2f refresh_ns=%s"
    % (sf0["layer"], sf0["rows"], sf0["span_s"], sf0["fps"], sf0["refresh_ns"]))
say("gfxinfo before: total_frames_rendered=%s" % gfx0)
say("host before: fps=%s frame_seq=%s display_path=%s avg_frame_ms=%s"
    % (host0 and host0["fps"], host0 and host0["frame_seq"],
       host0 and host0["display_path"], host0 and host0["avg_frame_ms"]))

# A static screen presents no new frames, so drive a small scroll animation
# (a slow swipe up and down on the Settings list) for the window. This is a
# diagnostic redraw load only; it does not change the daemon or the display.
motion_cmd = ("i=0; while [ $i -lt 40 ]; do "
              "input swipe 320 420 320 140 700; "
              "input swipe 320 140 320 420 700; "
              "i=$((i+1)); done")
motion = None
try:
    motion = subprocess.Popen(["adb", "-s", SERIAL, "shell", motion_cmd],
                              stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
except Exception as exc:
    say("scroll animation could not start: %s" % exc)
else:
    say("scroll animation active during the 10 s window")
time.sleep(0.5)

# Fixed 10 second measurement window.
t0 = time.monotonic()
time.sleep(10.0)
t1 = time.monotonic()

host1 = api_stats()
gfx1 = gfx_total(pkg)
t_gfx1 = time.monotonic()
sf1 = sf_stats()
top1 = top_snapshot(pkg, "after")
if motion is not None:
    try:
        motion.kill()
        motion.wait(timeout=5)
    except Exception:
        pass
dt = t1 - t0

say("measurement window: %.2f s" % dt)
say("surfaceflinger latency after: layer=%s rows=%s span=%.2fs fps=%.2f refresh_ns=%s"
    % (sf1["layer"], sf1["rows"], sf1["span_s"], sf1["fps"], sf1["refresh_ns"]))
say("gfxinfo after: total_frames_rendered=%s" % gfx1)

if gfx0 is not None and gfx1 is not None and dt > 0:
    delta = gfx1 - gfx0
    say("guest app frames: gfxinfo delta=%d over %.2fs => %.2f fps (%s)"
        % (delta, dt, delta / dt, pkg))
else:
    say("guest app frames: gfxinfo unavailable (%s)" % pkg)

# New SurfaceFlinger presentations since the before snapshot (cap: ring size).
sf_new = None
if sf0["last_ns"] and sf1["last_ns"] and sf1["last_ns"] > sf0["last_ns"] and dt > 0:
    # The after buffer holds the newest runs; rows newer than sf0's last
    # timestamp are frames presented during the window. The 127-row ring caps
    # this value, so the span fps above is the rate when the buffer wrapped.
    max_valid = (1 << 63) - 1
    newer = 0
    for line in sf1["raw"].splitlines():
        toks = line.strip().split()
        if len(toks) == 3:
            try:
                vals = [int(x) for x in toks]
            except ValueError:
                continue
            if vals[1] > sf0["last_ns"] and vals[1] < max_valid:
                newer += 1
    sf_new = newer
    say("guest surfaceflinger frames: %d newer presentations in the buffer over %.2fs => %.2f fps (buffer limit 127; span fps %.2f)"
        % (newer, dt, newer / dt, sf1["fps"]))
elif sf1["fps"] > 0:
    say("guest surfaceflinger frames: buffer span => %.2f fps" % sf1["fps"])

if host0 and host1 and isinstance(host0.get("frame_seq"), (int, float)) \
        and isinstance(host1.get("frame_seq"), (int, float)) and dt > 0:
    hdelta = host1["frame_seq"] - host0["frame_seq"]
    say("host frames: frame_seq delta=%d over %.2fs => %.2f fps (daemon fps field %.2f)"
        % (hdelta, dt, hdelta / dt, float(host1.get("fps") or 0)))
else:
    say("host frames: daemon frame_seq unavailable")

if host1:
    say("host after: fps=%s frame_seq=%s display_path=%s avg_frame_ms=%s"
        % (host1["fps"], host1["frame_seq"], host1["display_path"], host1["avg_frame_ms"]))

say("cpu summary: surfaceflinger before=%.1f%% after=%.1f%%; app (%s) before=%.1f%% after=%.1f%%"
    % (top0["sf_sum"], top1["sf_sum"], pkg, top0["app_sum"], top1["app_sum"]))
say("probe done")
