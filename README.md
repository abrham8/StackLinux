# StackLinux

StackLinux is a Linux desktop app player and gaming emulator for Android
apps. It runs an Android x86_64 system in a QEMU virtual machine and shows
it in a window on your Linux desktop.

This project is in beta. The basic demo works (boot Android, open one app,
use keyboard and mouse), but it is not ready for regular gaming use yet.

## Download the beta

The current beta is **StackLinux beta 0.1.24**:
<https://github.com/abrham8/StackLinux/releases/tag/v0.1.24-beta>

This beta fixes the Linux packages on Arch Linux. The bundled coreutils link
`libselinux.so.1`, and the packages left that library to the system. Debian and
Fedora have it, Arch does not, so the first-run copy failed on Arch. The
package now carries the library itself, and the deb, rpm and Arch recipes no
longer ask for it. The release carries a `.deb`, an `.rpm` and an Arch
`PKGBUILD`, next to the AppImage and the tarball. The Flatpak and Snap recipes
build on a GitHub runner, but they are drafts and are not published here.

**AppImage.** Download `StackLinux-v0.1.24-beta-x86_64.AppImage` and make it
executable (`chmod +x`). It needs FUSE to run; without FUSE, start it with
`--appimage-extract-and-run`.

SHA-256: `d51f5f17168ef3a2da0c1955bda38cf146c6f7dc8cb3024e91ff46b9a73a78a2`

**Tarball.** Download `stacklinux-beta-20270101.tar.gz`, unpack it and follow
`RUN-ME.md`. The Android 9 image (about 920 MB) is downloaded during the first
setup. The package also carries the source, so the self test and a rebuild work
inside it. The prebuilt binaries are built on Ubuntu 22.04, so they need only
glibc 2.35, the same as the AppImage.

SHA-256: `513d4d113b32d7bfccd790bdf3bb34dceeb5440ece1236466d20a07d6711b65d`

**Linux packages.** The beta release also carries a `.deb`, an `.rpm` and an
Arch `PKGBUILD`, built from the same staged app tree as the AppImage:

- `StackLinux-v0.1.24-beta-amd64.deb` (96,486,348 bytes)
  SHA-256: `4913d2cee3e50199baacde4348236017cf0edc36ef24a4a851dbf38164c1ae1f`
- `StackLinux-v0.1.24-beta-1.x86_64.rpm` (131,264,619 bytes)
  SHA-256: `b29b366fc724f3c176c42a295dd383f5625a82bad557c674fbcb2b4cda11859e`
- `PKGBUILD` (1,280 bytes) with `stacklinux-v0.1.24-beta-x86_64.tar.gz`
  (131,642,973 bytes) as its source
  SHA-256: `37b834ab7bd528017478902e5978c62dddcfcb5db2348d5480d72984faa0b330`
  and `732381b47f2c5be16ca8408db72902fae5567da284d15611df772f6de32caa7f`

The `Linux packages` workflow builds them from the same staged app tree as the
AppImage. Each run leaves them as the `stacklinux-linux-packages` artifact and
prints the file name, size and SHA-256 sum. A later step installs the `.deb` in
a clean `debian:12` container, and another installs the `.rpm` in a clean Fedora
41 container, then each runs the app once, so a package that builds but cannot
install fails the job. The `Package install check` workflow tests the public
download itself: it takes the `.deb` from the release page, installs it with
apt on a clean Ubuntu 22.04 machine, runs `stacklinux` once and opens the launcher on a virtual display. The first such run passed (run 53192267864,
`0.1.23~beta` unpacked and set up by apt, daemon reported `stacklinuxd 1.0.0`,
launcher window opened, status `ok`); the picture is in
`docs/installed-deb.png`. The same workflow installs the `.rpm` inside a clean
Fedora 40 container and runs the daemon from it. The package installs the app under
`/opt/stacklinux`, adds the `stacklinux` command, a desktop entry and an icon.
On first run the app copies itself to `~/.local/share/stacklinux/package/`
so the user can write logs and data. The Android image is not in the package:
the app downloads it on first run, same as the AppImage.

![The launcher opened from the installed .deb on a clean machine](docs/installed-deb.png)

- `.deb` (Debian, Ubuntu): `sudo apt install ./StackLinux-<version>-amd64.deb`
- `.rpm` (Fedora, openSUSE): `sudo dnf install ./StackLinux-<version>-1.x86_64.rpm`
- Arch: take `PKGBUILD` and the `stacklinux-<version>-x86_64.tar.gz` source
  tarball from the release page, put both in one folder, then run
  `makepkg -si`. The `Package install check` workflow does this same build in
  a clean Arch container (needs a full `base-devel`, so it takes longer than
  the other two jobs) and checks the daemon runs from the built package.
  The package depends only on libraries Arch ships; the bundled coreutils
  carry `libselinux.so.1` themselves, so Arch does not need it.

The `.deb` `Depends` line lists only libraries the bundle does not carry. The
package carries QEMU, Xvfb and the X11 libraries, so `libx11-6` and
`qemu-system-x86` are not listed.

Start it from the desktop menu or with:

```sh
stacklinux              # launcher
stacklinux daemon       # daemon in the foreground
stacklinux verify       # full check: boot, frame rate, own window
stacklinux host-check   # machine check report
stacklinux shell CMD    # run a command inside the app tree
```

To build them locally:

```sh
bash scripts/package-deb.sh              # dist/StackLinux-<version>-amd64.deb
bash scripts/package-rpm.sh              # dist/StackLinux-<version>-1.x86_64.rpm
bash scripts/package-arch.sh             # dist/PKGBUILD + source tarball
bash scripts/test-package-linux.sh --dry-run
```

Each script takes the staged tree from `scripts/package-appimage.sh` by
default, or `--tree DIR` to use a staged tree you already have. To attach a
finished run to a release, run the `Attach Linux packages` workflow with the
run id and the tag.

### Flatpak and Snap

Neither package is published yet. To build them locally:

```sh
flatpak-builder --disable-rofiles-fuse --repo=/tmp/repo --force-clean \
  /tmp/build packaging/flatpak/io.github.abrham8.StackLinux.yml
flatpak build-bundle /tmp/repo stacklinux.flatpak io.github.abrham8.StackLinux
snapcraft pack --destructive-mode
```

See `packaging/flatpak/README.md` and `snap/README.md`.

Check that this download section matches the real release and the file:

```sh
bash scripts/check-release.sh             # newest beta release, downloads the asset
bash scripts/check-release.sh v0.1.24-beta  # one tag
bash scripts/check-release.sh --dry-run   # README checks only, no network
bash scripts/check-release.sh --json      # print one JSON report
```

It compares the tag, the asset name, the size and the SHA-256 with GitHub,
and fails when the README is out of date. It also checks that the release
carries all six files (AppImage, `.deb`, `.rpm`, `PKGBUILD`, Arch source tarball
and beta tarball) and that this README names each one. CI runs it on every push
to `main`. With `--json` it prints one object with `dry_run`, `tag`,
`release_tag`, `readme_tag`, `checks`, `counts` and `verdict`. The exit code is
the same as in the printed report. `bash scripts/test-check-release-json.sh`
tests both forms.

## Quick start

Install StackLinux and start the demo:

```sh
bash scripts/install.sh
bash scripts/beta-demo.sh
```

Add and launch an APK in the default `beta` instance:

```sh
bash scripts/add-app.sh /path/to/game.apk
```

Choose another instance or supply its package name explicitly with
`--instance <id>` and `--package <name>`. Use
`bash scripts/install.sh --skip-image` to prepare the tools without
downloading the Android image.

Check the whole beta in one command (boot, frame rate, own window):

```sh
bash scripts/verify-beta.sh                # boot, measure, open Settings in its own window
bash scripts/verify-beta.sh --apk game.apk # the same, plus install and open the game
```

It starts the daemon when it is not running, waits for the instance to boot,
measures the display frame rate, opens one app in its own desktop window and
writes `logs/verify-beta.json`. It exits 0 when every check passed.

The frame rate is measured after a 3 second warm-up, because the first frames
right after boot are slow. `--bench <seconds>` sets the measured window (default
10).

## What the boot test checks

The boot test starts with a preflight step. It checks two things on the test
machine:

- `/dev/kvm` is present and writable. This lets the Android guest use hardware
  acceleration.
- The host CPU is Intel. On AMD hosts the Android guest can hang and never
  boot.

If either check fails, the run stops in seconds with a clear message. A failed
first attempt is then retried once on a fresh machine. The retry runs only one
time, so it cannot loop.

## What works now

- Android 9 (Android-x86 9.0-r2, x86_64, API 28) boots in QEMU.
- One Android app can be launched and shown in one host window
  (`build/stacklinux-viewer`, an X11 window).
- The host window mirrors the Android screen, like scrcpy. The daemon
  receives the scrcpy H.264 video stream and decodes it in real time with the
  host `ffmpeg` program (raw RGBA frames over pipes, no disk writes). If the
  stream stops or `ffmpeg` exits, it attempts to restart the stream up to
  three times before falling back automatically to `adb exec-out screencap`.
  Keyboard, mouse and touch input go through the scrcpy control connection.
  Pick the path with `SL_DISPLAY=stream|screencap`; `/api/status` and instance
  summaries report the active `display_path`, `decode_mode` (`software`,
  `vaapi` or `none`), `display_error`, and `display_restarts`.
- The daemon also publishes each frame in a POSIX shared-memory ring (two
  slots, header with magic, version, size and sequence number, named per port
  and instance). The viewer mmaps it and renders each new frame as fast as the
  pipeline produces it, with no HTTP poll gate. It blits with XShm
  (`XShmPutImage`) when MIT-SHM is available, otherwise with `XPutImage`. It
  scales only when the window size differs from the frame size. If shared
  memory or XShm is unavailable, the viewer falls back to the HTTP `/frame`
  endpoint. The window title shows the visible fps and transport (`shm` or
  `http`).
- Key mapping works: host keys map to taps, swipes, D-pad, mouse-look
  aiming, skillshots, macros and gamepad buttons.
- Click **Keymap** (or press F2) in the running viewer to add, move, resize and bind controls; profiles are saved per package in `~/.config/stacklinux/keymaps/`.
- The daemon watches the QEMU process. If QEMU dies, the instance is marked
  offline and can be started again.
- On a compatible Linux desktop, the daemon can use Waydroid for a shared-kernel
  Android session and launch apps in separate desktop windows.

## Requirements

For the demo to run at all:

- A Linux PC.
- `bash`, `python3`, `curl` and a C++17 compiler (`g++`) for setup and build.
- An X11 display, or no display at all: without `DISPLAY` the demo starts a
  virtual display with Xvfb (`scripts/start-xvfb.sh`).

The launcher uses Xft and fontconfig for smooth text when their development
files are installed (`libxft-dev` and `libfontconfig1-dev` on Debian/Ubuntu).
They are optional: without them, it builds with the core X11 text renderer.

The `ffmpeg` command (package `ffmpeg` on Debian/Ubuntu) is optional and only
needed at run time for the fast display stream (about 80 fps at 800x600 on
the reported laptop, against about 10 fps for screencap). The build needs no
libavcodec headers. Without `ffmpeg` the daemon logs the reason and uses the
screencap fallback. `SL_DECODE=auto|software|vaapi` selects the stream decoder
(default `auto`): auto and `software` use the software decoder (software was
faster than VAAPI on the test laptop); `vaapi` requests hardware decode when
ffmpeg advertises it and `/dev/dri/renderD128` exists, then retries with
software decoding if VAAPI fails. `SL_FFMPEG_THREADS=auto|1|2` selects the
ffmpeg decoder thread count (default `auto`).

The X11 viewer uses MIT-SHM (`libXext`/`libXext-dev`, header
`X11/extensions/XShm.h`) when present for faster blits. The build scripts use
the bundled toolchain copy when available; without the header the viewer
still builds and uses `XPutImage`.

For usable speed:

- `/dev/kvm` readable and writable (KVM CPU acceleration, from the
  `kvm_intel` or `kvm_amd` kernel module). Without it, QEMU uses software
  CPU emulation (TCG) and boot takes minutes.
- A GPU render node at `/dev/dri/renderD128` (for example from Mesa) for the
  `virtio-vga-gl` display. Without it, the guest uses the software 2D
  adapter (`vmware-svga`).
- On QEMU builds without `virtio-vga-gl`, StackLinux uses the software renderer automatically.

Setup needs no root and puts everything in `.toolchain/` and `data/`.

## Check your machine first

`scripts/check-host.sh` prints one line per thing StackLinux needs (KVM, GPU,
X11, build tools, disk, binder, lxc, waydroid) and says which mode this host
can run. It changes nothing.

```sh
bash scripts/check-host.sh           # full report
bash scripts/check-host.sh --quiet   # only the problems and the verdict
bash scripts/check-host.sh --json    # the same report as one JSON object
```

It exits 0 when the QEMU demo can start and 1 when something must be fixed
first, so a setup script can call it before doing any work. The `--json` report
holds `machine`, `checks` (each with `level`, `text` and `detail`), `counts`
and `verdict`, so a tool or a status page reads it without parsing the printed
text. `bash scripts/test-check-host.sh` runs the check three ways and proves the
report still reads as JSON on any Linux host.

## Reporting a problem

Run `bash scripts/collect-logs.sh` and attach the generated archive to your
bug report. Daemon and instance logs rotate at 8 MB by default; set
`SL_LOG_MAX_MB` to change the limit. A running child may keep writing to its
already-open file descriptor after rotation; renaming and recreating the path
keeps those writes working while new opens use the fresh log.

## Setup

The scripts in this repo have no executable bit set in git, so run them
with `bash`:

```sh
bash scripts/setup.sh
```

This downloads the toolchain and the Android 9 image, builds the daemon
(`build/stacklinuxd`) and the viewer (`build/stacklinux-viewer`), and puts
everything under `.toolchain/` and `data/`. Interrupted Android image downloads
resume on the next setup run and are checksum-verified before extraction. To
skip the Android image download and build (for example if `data/system/` is
already prepared):

```sh
bash scripts/setup.sh --skip-image
```

## Run the demo

```sh
bash scripts/beta-demo.sh
```

This starts the daemon if needed, creates and boots an instance named
`beta`, launches the Settings app (`com.android.settings`), and opens the
host window. Open the launcher hub with `build/stacklinux-launcher`.
To launch a different app instead:

```sh
bash scripts/beta-demo.sh <package-name>
```

The `--port` flag wins over `SL_PORT`.

Environment variables: `SL_PORT` (default `19400`), `SL_DISPLAY` for the
daemon display path (`stream` or `screencap`, default `stream`), `SL_DECODE`
(`auto`, `software`, `vaapi`), `SL_FFMPEG_THREADS` (`auto`, `1`, `2`),
`SL_MAX_DECODERS` (default half the online CPU cores, at least 1 and at most 8),
`SL_DUMP_FPS` (frames per second for the software display path, 1 to 60,
default `5`; `0` takes no frames at all, for a diagnosis run), `SL_CPUS`, `SL_MEM` (MB),
`SL_RENDERER` (`auto`, `virgl`, `virtio`, `software`).
Without
`/dev/kvm` or a GPU node the script warns and still runs in software mode.
The demo script uses `SL_DISPLAY` as the X display only when it is not
`stream` or `screencap` (old default `:99`); otherwise it uses `DISPLAY`.

By hand:

```sh
bash bin/stacklinuxd                                # daemon on 127.0.0.1:19400
curl -s http://127.0.0.1:19400/api/status           # check it is up
DISPLAY=:0 build/stacklinux-viewer --instance beta
```

Stop an instance: `curl -s -X POST http://127.0.0.1:19400/api/instances/beta/stop`

## Farm mode

Farm mode runs several Android instances at the same time and shows them in one
grid. Open the launcher and click **Farm** in the sidebar (or run
`build/stacklinux-launcher --view farm`). Pick a count from 1 to 4, then click
**Start farm** to create and boot that many instances. **Stop all** stops them.
Each tile has a live thumbnail (about one frame per second), the state
(`booting`, `running`, `stopped` or `failed`), boot progress, PID, adb port,
memory, CPU and the age of the last frame. The buttons are **Open window**,
**Start** and **Stop**. **Open window** still opens the instance in its own
resizable desktop window, so games keep the per-game window.

![The Farm view](docs/farm-view.png)

That picture comes from the "Farm view check" workflow, which opens the real
launcher on the Farm view against a mock daemon and takes a picture of the
window, so the view itself is checked on every push to main.

Every farm instance gets its own name, data disk, adb port, scrcpy port and MAC
address. The defaults are 1 vCPU and 1536 MB RAM per instance, so 3 or 4
instances fit on a 16 GB laptop. Set `SL_FARM_MAX` to change the farm limit
(default 4). The daemon refuses a start with a clear message when `/dev/kvm` is
not usable, when the farm limit (KVM slots) would be exceeded, or when the host
does not have enough free memory for the requested instances plus a 512 MB
host reserve.

The daemon API is `POST /api/farm/start` with `{"count":N}` (optional `cpus`
and `mem_mb`), `POST /api/farm/stop`, and `GET /api/farm`. The farm tile
previews come from `GET /api/instances/:id/thumbnail`, which scales the current
frame from the display stream to a small raw RGB image.

```sh
curl -s http://127.0.0.1:19400/api/farm
curl -s -X POST http://127.0.0.1:19400/api/farm/start \
  -H 'Content-Type: application/json' -d '{"count":3}'
curl -s -X POST http://127.0.0.1:19400/api/farm/stop
```

## Own window

Own-window mode works with both QEMU and Waydroid. Enable it in the launcher,
select an installed app, then use **Own window** to open a separate resizable
desktop window. QEMU windows show the instance screen and remember their size
and position per package in `~/.config/stacklinux/config.json`. In Settings,
**Game window size** cycles the default size for new QEMU game windows; saved
per-package sizes take precedence.

## Start a game from the desktop

Create a desktop-menu entry for an installed app with
`bash scripts/make-shortcut.sh <instance> <package> [label]`, or use
**Create desktop shortcut** in the launcher's instance menu. The shortcut
starts the app in its own StackLinux window. Use `--list` to show StackLinux
entries or `--remove <instance> <package>` to remove one. The underlying
launcher is also available directly:

```sh
bash scripts/own-window.sh [--port <port>] [--wait <seconds>] <instance> <package>
```

It waits up to 60 seconds by default for the instance to finish booting and
uses daemon port `19400` by default.

## Daemon HTTP API

The daemon (`stacklinuxd`, C++ in `daemon/`) listens on
`http://127.0.0.1:<port>` (default `19400`). Most responses are JSON.

| Endpoint | What it does |
|---|---|
| `GET /api/status` | Daemon version, host capabilities (KVM, GPU node, X11), instances, and active `display_path`, `decode_mode`, `display_error` and `display_restarts` |
| `GET /api/instances` | List instances |
| `GET /api/farm` | Farm limits, host KVM and memory state, and every instance with farm fields (`mac`, `boot_progress`, `pid`, `adb_port`, `rss_kb`, `cpu_pct`, `last_frame_ms`) |
| `POST /api/farm/start` | Create and start N instances at once, body `{"count":N}` (default 1 vCPU, 1536 MB RAM each) |
| `POST /api/farm/stop` | Stop every instance |
| `POST /api/instances` | Create an instance (`id`, `cpus`, `mem_mb`, `renderer`, ...) |
| `GET /api/instances/:id` | One instance and its runtime state |
| `DELETE /api/instances/:id` | Delete an instance |
| `POST /api/instances/:id/start` / `stop` | Start or stop the instance |
| `POST /api/instances/:id/config` | Change settings (cpu, memory, size, renderer, keymap) |
| `POST /api/instances/:id/clone` | Copy an instance and its data disk |
| `GET /api/instances/:id/frame?format=png` | Current screen frame (RGBA by default, PNG with `format=png`) |
| `GET /api/instances/:id/thumbnail` | Small raw RGB preview (160x120 by default) for the farm view |
| `POST /api/instances/:id/screenshot` | Save a PNG screenshot on the host |
| `GET /api/instances/:id/apps` / `packages` | Installed apps/packages in the guest |
| `POST /api/instances/:id/launch` | Launch an app, body `{"package":"..."}` |
| `POST /api/instances/:id/own-window` | Open a QEMU app viewer, body `{"package":"...","label":"..."}` |
| `GET /api/instances/:id/window` | Focused app window and freeform state |
| `POST /api/instances/:id/freeform` | Enable freeform windows in the guest |
| `POST /api/instances/:id/input` | Inject touch/key/text input |
| `GET /api/instances/:id/keymap/state` | Active keymap and aim state |
| `POST /api/instances/:id/keymap/assign` | Assign a keymap by name |
| `GET /api/keymaps` | List keymap profiles |
| `GET` / `PUT` / `DELETE /api/keymaps/:name` | Read, save or delete a keymap profile |
| `POST /api/instances/:id/install` | Install an APK in the guest |
| `POST /api/upload` | Upload a file to the host data folder |
| `GET /api/instances/:id/files` | List shared host files, or guest files with `?dir=guest` |
| `POST /api/instances/:id/files/push` / `pull` | Copy files to/from the guest |
| `POST /api/instances/:id/record/start` / `stop` | Record the guest screen to a host `.mp4` |
| `GET` / `POST /api/instances/:id/gps` | Read or set the mocked GPS position |
| `GET` / `POST /api/instances/:id/root` | Check or toggle `adb root` |
| `POST /api/bench` | Run a short benchmark on an instance |
| `GET /api/benchmarks` | Past benchmark results |
| `GET /api/logs?lines=120` | Recent daemon log lines |
| `POST /api/shutdown` | Stop all instances and exit the daemon |

`/api/status` includes these display fields at the top level and in every
instance summary. For example:

```json
{
  "display_path": "stream",
  "decode_mode": "software",
  "display_error": "",
  "display_restarts": 0,
  "instances": [
    {
      "display_path": "stream",
      "decode_mode": "software",
      "display_error": "",
      "display_restarts": 0
    }
  ]
}
```

`display_error` is empty while the display is healthy; during recovery or
after fallback it explains the most recent stream failure. `display_restarts`
counts stream restart attempts for the current instance run.

New instances use the detected backend by default. Pass `"backend":"qemu"` or
`"backend":"waydroid"` to `POST /api/instances` to select one explicitly; the
backend is included in instance summaries and can be changed while stopped.
Older saved instances remain on QEMU.

## Display benchmark

With the Android system image and QEMU toolchain installed, run
`sh scripts/bench-display.sh` to start an isolated daemon and measure one
800x600 and one 1280x720 QEMU instance for 20 seconds each after startup.
The report includes daemon frame rate, average and p95 frame time, active
decoder, selected thread count, and daemon/ffmpeg CPU time. Use `--quiet` for
one result line per resolution. `SL_BENCH_SECONDS` and `SL_BENCH_PORT` override
the sample duration and daemon port. Compare software thread settings with,
for example,
`SL_DECODE=software SL_FFMPEG_THREADS=1 sh scripts/bench-display.sh`.

When a stream ends, the daemon writes one line to its log:

```
[beta] stream stats: 1180 encoded packets, 9420800 bytes, 940 decoded frames in 20041 ms
```

The two ends of the pipeline are in that line. Encoded packets are the H.264
frames the guest encoder (scrcpy) sent over the video socket. Bytes is their
total size. Decoded frames are the full pictures ffmpeg turned into frames that
the daemon published. Divide each number by the time in ms and multiply by 1000
to get a rate. Use the guest rate from `dumpsys gfxinfo <package>` to compare.

When the packet rate is near the guest rate and the decoded rate is lower, the
daemon decode loop loses frames: check `SL_FFMPEG_THREADS`, `SL_DECODE` and the
CPU time in the benchmark report. When the packet rate is below the guest rate,
the guest encoder drops frames: the guest is too slow, or the video bit rate
and frame rate in the scrcpy start arguments are too low.

The daemon also writes one line when the stream stalls and one when it comes
back:

```
[beta] stream stalled: no decoded frame for 2102 ms (frame_seq=188 avg_frame_ms=113)
[beta] stream resumed after 4105 ms (frame_seq=207)
```

The stall line is written as soon as the gap passes 500 ms, so its number is
near 500. The real length of the gap is on the matching "stream resumed" line
with the same `frame_seq`.

A stall during boot is normal: the guest changes its screen while the boot
animation and the launcher replace each other, so the encoder sends nothing for
a moment. A stall while an app is on screen is worth a bug report, with these
lines and the frame rates next to them.

To read a whole daemon log, run `python3 scripts/stream-summary.py daemon.log`.
It pairs every stall with its resume and prints the count, the total and the
longest stall, the encoded and decoded rates from the stats line, and the share
of the stream time spent stalled.

### Measured result (2026-12-31, GitHub Actions, KVM, 1024x768)

The guest display refresh is 60 Hz. In boot check 202 a scrolling Settings list
measured 57.0 fps in the guest (`dumpsys gfxinfo`) and the daemon published
55.8 fps over the same 10 s window: the host keeps up with the guest and
delivers 97.9% of its frames. The whole stream was 1001 encoded packets,
3116953 bytes and 995 decoded frames in 42064 ms, and the instance booted to a
running adb in 26022 ms.

Before that run the guest booted with the kernel audit log on. SELinux
denials flooded the serial console, the guest soft-locked and rebooted during
boot, and the earlier measurement (guest 49.2 fps, daemon 37.7 fps) came from
a stream that kept stalling. The guest now boots with `audit=0`, so a boot does
not turn into an audit storm. The remaining gap is about 2%, and the guest
picture rate follows the 60 Hz display.

In boot check 204 the same 10 s scrolling window measured 58.7 fps in the guest
(587 frames) and 52.3 fps in the daemon. That log had 10 stall and resume
pairs, 11581 ms in total, the longest 4268 ms (frame_seq=190). The pairs came
at frame_seq 101 to 392, while the boot screen and the launcher changed. This
is what the new log lines were added to show.

### Tune the video stream

The scrcpy server starts with its own defaults: no frame cap, and the 8 Mbps
video bit rate. Two environment variables add one server argument each, so you
can test another setting without a rebuild:

- `SL_SCRCPY_BIT_RATE` sets `video_bit_rate` in bits per second, for example
  `16000000` for 16 Mbps.
- `SL_SCRCPY_MAX_FPS` sets `max_fps`, for example `30` to cap the rate at 30
  frames per second.

Start the daemon with them set, for example
`SL_SCRCPY_BIT_RATE=16000000 stacklinux daemon`. The daemon writes the server
arguments it used to `input.log` in the instance folder, so you can check that
the setting arrived. A higher bit rate makes a busy screen look cleaner. A lower
value, or a frame cap, makes the guest encoder do less work and the host decode
lighter.

## Fast mode (waydroid)

Waydroid runs Android in a Linux container and shares the host kernel and GPU.
The daemon probe selects it only when Waydroid, LXC, a binder device/module, a
GPU render node, and an active Wayland or X11 session are available. Otherwise
new instances use the existing QEMU backend.

On a supported Debian/Ubuntu desktop, install and initialize Waydroid:

```sh
sudo apt install waydroid
sudo waydroid init -s GAPPS
```

The kernel must provide `binder_linux` (typically `CONFIG_ANDROID_BINDER_IPC`
and binderfs); check that `/dev/binder`, `/dev/hwbinder`, and `/dev/vndbinder`
or binderfs devices are present. A DRM render node such as
`/dev/dri/renderD128`, LXC, and a logged-in Wayland or X11 desktop are also
required. The daemon sets `persist.waydroid.multi_windows` to `true` when the
Waydroid session starts, allowing apps to appear as separate resizable desktop
windows. Run the daemon with the permissions required to start and stop the
Waydroid container.

For ARM-only apps, the optional helper installs libndk translation using
[casualsnek/waydroid_script](https://github.com/casualsnek/waydroid_script):

```sh
bash scripts/waydroid-setup.sh
```

## redroid alternative

redroid is another container-based option, but is currently a manual Docker
path rather than a daemon-managed backend. It requires binder devices and a
host GPU render node:

```sh
docker run -d --name redroid --privileged \
  -v /dev/binder:/dev/binder -v /dev/hwbinder:/dev/hwbinder \
  -v /dev/vndbinder:/dev/vndbinder -v /dev/dri:/dev/dri \
  -p 5555:5555 redroid/redroid:11.0.0-latest \
  androidboot.redroid_gpu_mode=host
```

## Project layout

- `daemon/` — the `stacklinuxd` daemon and its HTTP API.
- `launcher/stacklinux-launcher.cpp` — the X11 launcher hub for instances and apps.
- Launcher design based on AndroidBox by Wolklaw, MIT.
- `viewer/stacklinux-viewer.cpp` — the X11 host window.
- `scripts/check-host.sh` — host readiness report (KVM, GPU, X11, binder, disk); supports `--quiet` and `--json`.
- `scripts/make-shortcut.sh` — create, list or remove desktop-menu shortcuts.
- `scripts/own-window.sh` — open an installed app in its own window.
- `scripts/window-size.sh` — read or set the window size (`small` 640x480, `medium` 900x700, `large` 1280x800, or an exact size such as `1024x768`) from a terminal; new windows take it when they open. The launcher menu sets the three presets, and a preset replaces an exact size.
- `scripts/verify-beta.sh` — end-to-end beta check (boot, frame rate, own window; new instances get `--cpus <n>` default 4 and `--mem <MB>` default 4096; frame rate is measured after a warm-up, `--bench <seconds>` default 10).
- `scripts/test-stream-recover.sh` — terminate the instance's ffmpeg child and verify stream recovery; supports `--dry-run`.
- `scripts/check-script-syntax.sh` — check that every `.sh` and `.py` script in `scripts/` parses.
- `scripts/check-doc-paths.sh` — check that every `scripts/`, `packaging/`, `snap/` and `docs/` path named in the project documents exists; this catches a README command that points at a script that is gone.
- `scripts/check-release.sh` — verify the beta download in this README against the GitHub release (tag, asset, size, SHA-256, and all six release files); `--dry-run`, `--asset <file>` and `--json` supported.
- `scripts/test-check-release-json.sh` — test the `--json` report and the printed report of the release check.
- `scripts/promote-changelog.sh` — move the CHANGELOG `## Unreleased` section to a release tag (for example `v0.1.25-beta`) and open a new empty `## Unreleased`; `--dry-run` supported.
- `scripts/test-promote-changelog.sh` — test the promote script on a temporary changelog; it needs no repo files.
- `scripts/pre-release.sh` — run the three release steps in order (`make -C daemon`, the smoke test, the release check) and stop at the first one that fails; `--dry-run` and `--skip-build`, `--skip-smoke`, `--skip-release` supported.
- `scripts/test-pre-release.sh` — test the pre-release script with stub steps; it needs no repo files.
- `scripts/test-make-shortcut.sh` — test the desktop shortcut script in a temporary `HOME`: create, list, remove, bad names and a messy label; it needs no repo files.
- `scripts/test-verify-beta.sh` — test the options and `--dry-run` plan of `scripts/verify-beta.sh`; it needs no QEMU.
- `scripts/package-deb.sh`, `scripts/package-rpm.sh`, `scripts/package-arch.sh` - build Linux packages from the staged AppImage tree.
- `scripts/test-package-linux.sh` - check the Linux package scripts; supports `--dry-run`.
- `scripts/setup.sh` — rootless setup and build.
- `scripts/beta-demo.sh` — one-command demo.
- `scripts/start-xvfb.sh` — starts a virtual X display when there is no desktop.
- `scripts/experiments/` — older QEMU boot scripts, kept for debugging.
- `tools/` — helper scripts (deb fetcher, serial console, QMP).

## Troubleshooting

- **The daemon crashed while an instance was running.** Stale QEMU and scrcpy
  decoder processes and their runtime sockets are cleaned up automatically on
  the next daemon start.
- **ADB drops and comes back.** When three reconnects in a row fail, the
  daemon restarts the host adb server and keeps retrying every 20 attempts.
  It does not give up on the instance. `display_error` and the daemon log say
  what happened. If the guest froze, the log shows the last display source.
- **The game window is slow (a few frames per second).** Check the `display_path`
  field of `GET /api/status` and of the instance summary. `stream` is the fast
  path and needs `ffmpeg` on `PATH`; `screencap` means the fast path failed and
  the daemon fell back. Force it with `SL_DISPLAY=stream` or
  `SL_DISPLAY=screencap`. The daemon log names the decode error. Compare two
  settings with `sh scripts/bench-display.sh`.
- **Some instances use screencap while others use the stream.** The daemon
  limits ffmpeg children with `SL_MAX_DECODERS`. Its default is based on online
  CPU cores because each software decoder competes for host CPU; set the
  variable before starting the daemon to choose another budget.
- **The picture is slow and the log says `display source: qemu screendump`.**
  On a host with no KVM and no GPU the daemon does not use the video stream.
  It reads frames from the QEMU frame buffer instead, because the software
  video stream stalls on those hosts and then wedges adb. Each frame read holds
  the guest while QEMU copies it, so the rate is capped at 5 fps and the loop
  waits three times as long as the last frame took. Change the cap with
  `SL_DUMP_FPS` (1 to 60) before you start the daemon. A higher value gives a
  smoother picture and slows the guest down; a lower value does the opposite.
  The log line `slow screendump: N ms` shows what one frame costs. On a host
  with KVM the daemon keeps using the video stream.
- **The display stream stops updating.** The daemon now restarts the stream
  automatically when ffmpeg exits or frames stall, then falls back to
  screencap after three failed restarts. `display_error` in the API explains
  the current/recent display failure and is empty when healthy.
- **A new instance stays at "starting".** The daemon picks a backend from the
  host. Force the tested one with `scripts/verify-beta.sh --backend qemu`, or
  pass `"backend": "qemu"` in the `POST /api/instances` body.
- **Boot times out before ADB is available.** The instance changes to `error`
  with a `boot_error` message. The overall boot deadline defaults to 30 minutes;
  set `SL_BOOT_TIMEOUT_MS` (milliseconds) when starting the daemon to change it.
- **ADB does not connect and the guest shows no shell prompt.** Some images
  (Bliss OS 14) write logs on the serial line but never give a prompt, so the
  daemon can not set the guest network up that way. `scripts/setup.sh` adds a
  small network bootstrap to the image itself: `/system/etc/stacklinux-net.sh`
  and the init service `/system/etc/init/stacklinux-net.rc`. The service starts
  after Android's network stack and keeps `10.0.2.15/24`, the default route
  through `10.0.2.2` and adb on port 5555 in place. It logs to
  `/data/local/tmp/stacklinux-net.log` and prints one `SLNET` line a minute on
  the serial console. Test that path on an image that does boot with
  `SL_SKIP_NET_HELPER=1` (Boot check input `skip_net_helper=1`); the daemon then
  keeps its hands off the guest network.
- **The own-window request returns "viewer executable not found".** The daemon
  looks for `bin/stacklinux-viewer` first, then `build/stacklinux-viewer`. Run
  `make -C viewer` or `bash scripts/install.sh`.
- **The daemon port is busy.** Start it with `bash bin/stacklinuxd --port 19450`
  or set `SL_PORT=19450`. The flag wins over the variable.
- **No desktop shortcut appears.** `scripts/make-shortcut.sh --list` shows what
  exists, and the file belongs in `~/.local/share/applications`. Reboot the
  desktop session or run `update-desktop-database` if the menu does not refresh.
- **Boot is slow the first time.** Android compiles its bundled apps on first
  boot. Killing QEMU by hand makes the next boot slower as well.

## Known limits

- Without KVM and a GPU, boot takes minutes and the display updates slowly.
  With KVM the display stream reached about 80 fps at 800x600 and 37-38 fps at
  1280x720 in a test laptop, and the viewer window showed 48-53 fps. The limit
  is one ffmpeg H.264 decoder plus the guest software renderer. Instances beyond
  the daemon's decoder budget fall back to screencap until a decoder slot frees.
- Waydroid app start/stop and app launch are implemented but have not been
  exercised on a real Linux desktop with a Waydroid installation. QEMU remains
  the tested path in the current development environment.
- ARM-only Android apps run on the Android 9 image through Intel Houdini
  (`scripts/install-houdini.sh`, see "ARM apps on Android 9" below). The arm64
  Roblox test drew its first frame in 1.98 s in the cloud test (boot check run
  129). The libndk route is the other option and still needs an Android 11 or
  newer guest: the Android 11 libndk bundle uses 13 liblog/libbase symbols that
  Android 9 does not export, so ARM apps crash on launch with
  `UnsatisfiedLinkError` there. x86 and x86_64 apps run today.
- The launcher hub (`build/stacklinux-launcher`) needs a display. Per-app
  windows work on QEMU and Waydroid; each QEMU app window keeps its own size
  and position per package.
- First boot is slow even with KVM (Android compiles bundled apps), and
  killing QEMU by hand makes the next boot slower still.

## ARM apps (libndk)

The optional `scripts/install-libndk.sh` downloads Google's libndk translation
prebuilt at install time and configures the Android guest to translate ARM
native code on x86_64. The proprietary libndk binaries are **not included** in
this repository; their redistribution may be restricted by their license.
The installer uses the Android 11 bundle by default, based on the
[casualsnek/waydroid_script libndk installer](https://github.com/casualsnek/waydroid_script/blob/main/stuff/ndk.py),
and checks its upstream MD5 before installing.

For a running QEMU guest, make sure `adb` is on `PATH` (or set
`ANDROID_SERIAL`, for example `127.0.0.1:15558`), then run:

```sh
bash scripts/install-libndk.sh --dry-run
bash scripts/install-libndk.sh
# Reboot the guest after installation:
bash scripts/install-libndk.sh --verify
```

The QEMU guest must support `adb root` and remounting `/system` read-write.
Waydroid with overlay mounts can use the same installer:

```sh
sudo bash scripts/install-libndk.sh --target waydroid
bash scripts/install-libndk.sh --target waydroid --verify
```

If Waydroid overlays are disabled, use
[waydroid_script's documented libndk install](https://github.com/casualsnek/waydroid_script#install-libndk-arm-translation),
which handles the mounted-image path. Verify with `--verify` once its guest
is reachable using adb. `--dry-run` prints the selected bundle URL and planned
operations without downloading or changing a guest.

The installer and `--verify` also read the guest Android version. The Android 11
libndk bundle needs API 30 or newer, so `--verify` exits with code 3 on the
Android 9 image, and an install on an older guest prints a warning first.

The optional [Slappy826/libndk-fixer](https://github.com/Slappy826/libndk-fixer)
is a Roblox-specific workaround, not a general stability patch, and is not
bundled or automatically installed. Its upstream manual instructions are to
obtain/build `libndk_fixer.so`, put it in
`/var/lib/waydroid/overlay/system/lib64/`, and change
`ro.dalvik.vm.native.bridge` to `libndk_fixer.so`; follow that project's
instructions. For Waydroid, keep the property change in the `[properties]`
section of `/var/lib/waydroid/waydroid.cfg` as well as its generated
`waydroid_base.prop`, so an upgrade does not overwrite it. The documented
overlay destination applies only when Waydroid overlays are enabled.
This optional fix and running an actual ARM-only app/game have not been tested
in StackLinux.

## ARM apps on Android 9 (libhoudini)

The default image is Android 9, and the libndk bundle needs Android 11 or newer.
The other route is Intel's libhoudini, which has an Android 9 build with both
arm64 and arm32 support. `scripts/install-houdini.sh` writes it straight into
the Android system image on the host, so the guest needs no adb, no root and no
network:

```sh
bash scripts/install-houdini.sh --dry-run     # show the plan, change nothing
bash scripts/install-houdini.sh               # arm64 and arm32 halves
bash scripts/install-houdini.sh --abi arm64   # arm64-v8a only (smaller)
bash scripts/install-houdini.sh --verify      # check what is in the image
```

What it does:

- downloads the pinned libhoudini 9.0 payload from
  [SGNight/Arm-NativeBridge](https://github.com/SGNight/Arm-NativeBridge) into
  `data/houdini` (about 240 MB, once)
- writes `libhoudini.so`, the `houdini`/`houdini64` binfmt runners, the
  `/lib/arm` and `/lib64/arm64` guest libraries and the `binfmt_misc` entries
  into the image with `debugfs`
- sets `ro.dalvik.vm.native.bridge=libhoudini.so` and adds `arm64-v8a` to the
  ABI lists in `build.prop`
- adds `/system/etc/init/stacklinux-houdini.rc`, which registers the binfmt
  entries on every boot
- grows the image when it is too small (about 110 MB more), or stops and says
  so with `--no-grow`

Set `STACKLINUX_WITH_HOUDINI=1` before `scripts/setup.sh` to do this during the
first image build. `STACKLINUX_HOUDINI_ABI=arm64` limits it to arm64. The
`Boot check` workflow has `install_houdini` and `houdini_abi` inputs and prints
the guest properties when it runs.

Houdini is Intel's proprietary code and is not in this repository: the script
fetches it from the upstream project at run time. ARM app support is not tested
end to end yet, so check `/dev/console`, `adb shell getprop
ro.dalvik.vm.native.bridge` and `logcat | grep -i nativebridge` after a boot.

#### When an ARM app still does not start

Houdini from ChromeOS checks the CPU for `GenuineIntel`. When it sees another
vendor, it says
`Initialize library(version: ...)... failed(0x00010002)` and refuses to start.
Then the linker refuses every ARM library of the app:
`dlopen failed: ... has unexpected e_machine: 183`.

The daemon gives the guest an Intel CPU model, so this check passes. Two things
to check when the error still comes back:

- `adb shell cat /proc/cpuinfo | head -3` must show `GenuineIntel`.
- `grep -o '\-cpu [^ ]*' data/instances/<id>/qemu.cmd` shows the model that the daemon used. `STACKLINUX_QEMU_CPU` overrides it: set it before you start the daemon, for example `STACKLINUX_QEMU_CPU=Skylake-Client bash bin/stacklinuxd`.

Under KVM the daemon keeps the host CPU, and only when the host is a real
Intel CPU. On an AMD host it uses an Intel model too.

### Try another Android image

The default guest is Android-x86 9.0-r2 (API 28). The Android 11 libndk bundle
needs API 30 or newer. To test a newer x86_64 image, such as Bliss OS 14.x
(Android 11), point the setup at it before the first run:

```sh
export STACKLINUX_ISO_URL="https://downloads.sourceforge.net/project/blissos-x86/Official/BlissOS14/OpenGApps/Generic/Bliss-v14.10.3-x86_64-OFFICIAL-opengapps-20241012.iso"
export STACKLINUX_ISO_SHA256="9feb9482e6e5c41c52172a0d42a436ea808de1cfdd6b1e0187dc883b2df9085c"
export STACKLINUX_ISO_NAME="Bliss-v14.10.3-x86_64-OFFICIAL-opengapps-20241012.iso"
bash scripts/setup.sh
```

`STACKLINUX_ISO_SIZE` is optional. Set it to `0` when you do not know the
file size: the download then checks the SHA-256 only. `ramdisk.img` is optional in the image: the
setup skips it when the image has none. The `Boot check` workflow takes the
same three values as inputs, so a cloud run can test a new image without a
local download. Bliss OS is not tested in StackLinux yet.

## ARM-only games (Roblox and others)

Some games ship only 64-bit ARM (`arm64-v8a`) native code. The beta guest is
Android 9 x86_64, so these games run through Intel Houdini. Set it up once, then
add the game like any other app.

1. Install the image and the tools:

   ```sh
   bash scripts/install.sh
   ```

2. Put Houdini into the guest image. Use the arm64 half only; it is smaller:

   ```sh
   bash scripts/install-houdini.sh --abi arm64
   ```

   Do this before the first boot, or reboot the guest after it. The boot
   check workflow does the same with the `install_houdini` and `houdini_abi`
   inputs.

3. Add the game and start it:

   ```sh
   bash scripts/add-app.sh game.apk
   ```

4. Open the game. To run it in its own desktop window, use the app's
   "Own window" button in the launcher, or `bash scripts/own-window.sh`.

A working setup looks like this. Run the check on a started instance:

```sh
bash scripts/check-arm64.sh --instance demo
```

All four checks must print `OK`, and the check exits with code 0:

- the guest `abilist64` contains `arm64-v8a`
- `ro.dalvik.vm.native.bridge` is `libhoudini.so`
- the Houdini files are in the guest (`/system/lib64/libhoudini.so`,
  `/system/lib/houdini`, `/system/bin/houdini64`)
- the `binfmt_misc` entries `arm64_dyn` and `arm64_exe` are registered (the
  boot service `enable_nativebridge` adds them on every boot)

With the game running, `adb shell cat /proc/<pid>/maps | grep houdini64`
shows `houdini64` lines. That proves the game's native code runs through the
translation layer.

Known limits:

- No Google Play. Side-load the APK with `scripts/add-app.sh`. Some games need
  Google Play services and will not start without them.
- The renderer is software (SwiftShader) on a host without a GPU. In the cloud
  boot check the guest drew 50 to 56 frames a second at 640x480, and the arm64
  Roblox APK drew its first screen in about 2 s after launch.
- A 64-bit ARM app runs slower than the same app built for x86_64, because
  every native call goes through Houdini.
- Houdini is Intel's code and is not in this repository. The installer fetches
  it at run time.

When the game still does not start, see "When an ARM app still does not start"
above.

## Pack a beta copy

`scripts/package-beta.sh` builds the daemon, the viewer and the launcher, then
packs them into one tarball with the scripts and a short `RUN-ME.md`:

```sh
bash scripts/package-beta.sh              # build, then pack dist/stacklinux-beta-<date>.tar.gz
bash scripts/package-beta.sh --no-build   # pack the binaries that are already built
bash scripts/package-beta.sh --keep       # keep the staging folder for inspection
```

Send that tarball to a test machine, unpack it and follow `RUN-ME.md` (check the
host, start the daemon, open the launcher). It needs the same runtime pieces as
a normal install: an X11 display, `bash` and the Android image under `data/`.

## Put out a new beta

`docs/RELEASING.md` lists every step in order: build the files, make the
release, update the README and the package pins, then run the checks. Follow it
and the Build check stays green.

