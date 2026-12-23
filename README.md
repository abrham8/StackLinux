# StackLinux

StackLinux is a Linux desktop app player and gaming emulator for Android
apps. It runs an Android x86_64 system in a QEMU virtual machine and shows
it in a window on your Linux desktop.

This project is in beta. The basic demo works (boot Android, open one app,
use keyboard and mouse), but it is not ready for regular gaming use yet.

## What works now

- Android 9 (Android-x86 9.0-r2, x86_64, API 28) boots in QEMU.
- One Android app can be launched and shown in one host window
  (`build/stacklinux-viewer`, an X11 window).
- The host window mirrors the Android screen, like scrcpy. Frames are
  captured with `adb exec-out screencap` and served by the daemon; keyboard,
  mouse and touch input go through a scrcpy server control channel.
- Key mapping works: host keys map to taps, swipes, D-pad, mouse-look
  aiming, skillshots, macros and gamepad buttons.
- The daemon watches the QEMU process. If QEMU dies, the instance is marked
  offline and can be started again.

## Requirements

For the demo to run at all:

- A Linux PC.
- `bash`, `python3`, `curl` and a C++17 compiler (`g++`) for setup and build.
- An X11 display, or no display at all: without `DISPLAY` the demo starts a
  virtual display with Xvfb (`scripts/start-xvfb.sh`).

For usable speed:

- `/dev/kvm` readable and writable (KVM CPU acceleration, from the
  `kvm_intel` or `kvm_amd` kernel module). Without it, QEMU uses software
  CPU emulation (TCG) and boot takes minutes.
- A GPU render node at `/dev/dri/renderD128` (for example from Mesa) for the
  `virtio-vga-gl` display. Without it, the guest uses the software 2D
  adapter (`vmware-svga`).

Setup needs no root and puts everything in `.toolchain/` and `data/`.

## Setup

The scripts in this repo have no executable bit set in git, so run them
with `bash`:

```sh
bash scripts/setup.sh
```

This downloads the toolchain and the Android 9 image, builds the daemon
(`build/stacklinuxd`) and the viewer (`build/stacklinux-viewer`), and puts
everything under `.toolchain/` and `data/`. To skip the Android image
download and build (for example if `data/system/` is already prepared):

```sh
bash scripts/setup.sh --skip-image
```

## Run the demo

```sh
bash scripts/beta-demo.sh
```

This starts the daemon if needed, creates and boots an instance named
`beta`, launches the Settings app (`com.android.settings`), and opens the
host window. To launch a different app instead:

```sh
bash scripts/beta-demo.sh <package-name>
```

Environment variables: `SL_PORT` (default `19400`), `SL_DISPLAY` (default
`:99`), `SL_CPUS`, `SL_MEM` (MB), `SL_RENDERER` (`auto`, `virgl`, `virtio`,
`software`). Without `/dev/kvm` or a GPU node the script warns and still
runs in software mode.

By hand:

```sh
bash bin/stacklinuxd                                # daemon on 127.0.0.1:19400
curl -s http://127.0.0.1:19400/api/status           # check it is up
DISPLAY=:0 build/stacklinux-viewer --instance beta
```

Stop an instance: `curl -s -X POST http://127.0.0.1:19400/api/instances/beta/stop`

## Daemon HTTP API

The daemon (`stacklinuxd`, C++ in `daemon/`) listens on
`http://127.0.0.1:<port>` (default `19400`). Most responses are JSON.

| Endpoint | What it does |
|---|---|
| `GET /api/status` | Daemon version, host capabilities (KVM, GPU node, X11), instances |
| `GET /api/instances` | List instances |
| `POST /api/instances` | Create an instance (`id`, `cpus`, `mem_mb`, `renderer`, ...) |
| `GET /api/instances/:id` | One instance and its runtime state |
| `DELETE /api/instances/:id` | Delete an instance |
| `POST /api/instances/:id/start` / `stop` | Start or stop the instance |
| `POST /api/instances/:id/config` | Change settings (cpu, memory, size, renderer, keymap) |
| `POST /api/instances/:id/clone` | Copy an instance and its data disk |
| `GET /api/instances/:id/frame?format=png` | Current screen frame (RGBA by default, PNG with `format=png`) |
| `POST /api/instances/:id/screenshot` | Save a PNG screenshot on the host |
| `GET /api/instances/:id/apps` / `packages` | Installed apps/packages in the guest |
| `POST /api/instances/:id/launch` | Launch an app, body `{"package":"..."}` |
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

## Project layout

- `daemon/` — the `stacklinuxd` daemon and its HTTP API.
- `viewer/stacklinux-viewer.cpp` — the X11 host window.
- `scripts/setup.sh` — rootless setup and build.
- `scripts/beta-demo.sh` — one-command demo.
- `scripts/start-xvfb.sh` — starts a virtual X display when there is no desktop.
- `scripts/experiments/` — older QEMU boot scripts, kept for debugging.
- `tools/` — helper scripts (deb fetcher, serial console, QMP).

## Known limits

- Software rendering is slow: without KVM and a GPU, the display updates at
  about half a frame per second, and boot can take minutes. This is not
  usable for games yet.
- ARM-only Android apps require the optional translation installation below;
  ARM app compatibility is not yet verified.
- There is no launcher GUI yet. You start apps through the demo script or
  the HTTP API, and the keymap overlay editor is not done yet.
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
