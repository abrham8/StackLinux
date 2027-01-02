# Project StackLinux — Status

Last update: 2027-01-01

## Goal
Native Linux desktop Android gaming emulator and app player ("Project StackLinux"),
replicating the core of BlueStacks: Android x86_64 VM backend, ARM translation,
low-latency display, keymapping + overlay, and a launcher hub GUI.

## Where things stand now (2027-01-01)

- Newest release: v0.1.24-beta, with a tarball, an AppImage, a `.deb`, an
  `.rpm`, and an Arch `PKGBUILD` with its source tarball on the
  [releases page](https://github.com/abrham8/StackLinux/releases). See
  `CHANGELOG.md` for what each beta added or fixed.
- Packages: the Package install check run 53214815545 installed and ran the
  v0.1.24-beta files on a clean Ubuntu 22.04 (`apt`), a clean Fedora 40
  container (`dnf`), and a clean Arch container (`makepkg` + `pacman -U`, then
  the daemon from the built package). All three jobs passed.
- Flatpak and Snap: the recipes build on a GitHub runner (PRs #53 and #54 are
  merged), but no file is published yet.
- Boot: the boot check reaches `state=online` in about 25 s on an Intel cloud
  runner. Good runs since run 169: 24.9 s to 25.5 s.
- Speed: no 15 fps limit in the guest or in the host copy path. With a moving
  screen the guest draws 50 to 56 fps and the host copies 39 to 56 fps. The old
  ~15 fps numbers came from a nearly still screen, which sends no new frames.
  Measure with `gfxinfo` frame counts and the daemon frame counter, not with
  `SurfaceFlinger --latency`.
- ARM apps: arm64-v8a apps run in the QEMU backend through Houdini. The arm64
  Roblox APK installs, launches and draws its first screen in about 2 s (run
  129). `scripts/check-arm64.sh` checks a running guest for arm64 support, and
  the README section "ARM-only games (Roblox and others)" has the setup steps.
  The check passed on a real guest in boot check 192: OK for the ABI list, the
  native bridge, the Houdini files and both binfmt entries, exit code 0.
- Boot test: the workflow starts with a preflight step that stops in seconds on
  a runner without a writable `/dev/kvm` or on a host far too slow for KVM. A
  non-Intel (AMD) host gets a warning and a real try, because the boot probe,
  the wedge retry and the retry on a fresh runner now cover a stalled guest. A
  failed run retries once on a fresh runner. The guest frame rate probe is a
  normal step of the test.
- Game window size: launcher Settings has a "Game window size" control for
  Small (640x480), Medium (900x700) and Large (1280x800), shipped in
  v0.1.16-beta. New game windows use it. A window you already resized keeps its
  saved size.
- Issues 44 (Houdini boot hang) and 45 (adb offline after boot) are fixed and
  closed. Issue #31 (beta tarballs) is the only open issue.
- Before a release: `make -C daemon`, `bash scripts/smoke-test.sh`, and
  `bash scripts/check-release.sh`. `docs/RELEASING.md` lists the full order.
- The Build check runs `scripts/smoke-test.sh`. Five of its checks guard the
  release itself: `scripts/test-bump-package-pins.sh` (16 cases around the
  Flatpak and Snap pins), `scripts/check-docs-links.sh` (every relative link
  in the repo's Markdown, `docs/` included, points at a real file),
  `scripts/check-doc-paths.sh` (every `scripts/`, `packaging/`, `snap/` or
  `docs/` path named in those documents exists) and
  `scripts/check-script-syntax.sh` (every `.sh` and `.py` under `scripts/`
  parses) and `scripts/test-check-release-json.sh` (the release check prints
  one JSON report and its counts match the lines). The first three print
  `SKIP` inside the beta tarball, which does not carry `packaging/`, `snap/`
  or `docs/`.
- The sections below are history from 2026-12-27 and earlier.

## Latest cloud test (2026-12-27)

Boot check runs 38 to 52 on a clean cloud runner with no KVM and no GPU:

| Check | Result |
|---|---|
| Android 9 image + Houdini both ABIs | pass |
| Houdini mapped in the guest | `native.bridge=libhoudini.so`, `abilist64=x86_64,arm64-v8a` |
| ARM app install and launch | pass, Termux arm64 ran (pid alive, activity RESUMED) |
| App screen draws | pass since run 39; run 40 shot is lit (mean 0.53, run 38 was black) |
| Termux shell in the app | pass in runs 48 and 49: the host-pushed prefix unpacks as the app user (3668 files, 117 to 123 MB), all 1218 links are made, `bin/sh` and `bin/login` are there, and the Termux window shows a live shell running its own bootstrap second stage |
| ARM proof on the pushed bash | pass in runs 50 and 51: `bash-ok`, `machtype: aarch64-unknown-linux-android`, `hosttype: aarch64`, `houdini_in_bash: 2`, with `houdini64` r-xp and rw-p map lines, before and after the app is relaunched |

Run 40 failed in the app step only because a full `logcat -d` dump is very slow
here and the step hit its 40 minute limit. Commit 98c2fd9 bounds every dump with
`timeout`, gives the app step 55 minutes and polls for the Termux prefix instead
of sleeping a fixed time.

Run 41 passed but showed two test faults, both fixed in e02b055. The image has no
default home app, so the "Select a Home app" dialog took the focus over the
Termux window in the later shots. And the prefix check used `adb shell test -x`
on the app's private data, which always answers `Permission denied` for the
shell user, so the ARM proof was empty for the same reason. The workflow now
sets a home app, asks for the prefix and the app's own maps through
`run-as com.termux`, and brings Termux back to the front when it loses focus.
Run 42 waits 25 minutes for the bootstrap.

Run 43 proved the fix for the push is close but not there: the 36 MB bootstrap
zip reached the guest in 50 s, then `tar xzf` failed with `invalid tar format`,
because Android 9 ships toybox tar, which reads no gzip. Commit c94c8a4's follow-
up unpacks the zip on the host, turns `SYMLINKS.txt` into real links, packs one
plain tar and pushes that, then extracts it as the app user. It also runs the
pushed arm64 `bash` and greps its own maps for `libhoudini`, so the ARM proof
comes from an ARM process and not from a toybox shell.

Run 44 showed the last two faults: the host side now works (1218 links listed, a
104 MB plain tar, pushed in 22 s), but the guest commands were passed as
`adb shell run-as com.termux sh -c '...'`, and the device shell re-splits that
string, so only `rm` reached `sh -c` (`rm: Needs 1 argument`) and the extract ran
as the shell user, where it could not write the app's prefix. Commit 9d3e90d
pushes one script instead (`/data/local/tmp/unpack-prefix.sh`) and runs it as
the app user, keeps only real files and folders in the tar, and makes the 1218
links inside the guest with `ln -s` from a pushed list, because the guest toybox
tar may not create links. Run 45 tested that.

Run 45 showed the prefix at 18 MB with `can't link './bin/unshare' ->
'./bin/unshare'` and a missing links list: the tar walked each listed folder
again, and the paths were pushed to the wrong names. Commit b8bf320 added
`--no-recursion` and pushed every file to its exact name; commit 519ef94 moved
the 55 minute app step into `scripts/ci/app-check.sh`, because GitHub refused
the workflow with "Exceeded max expression length 21000".

Run 47 (main 519ef94) passed every step and proved the rest of the path: Termux
arm64 installed and stayed up (pid alive, `mResumedActivity com.termux`), the
screen is lit (mean 0.50), and the own-window check opened Settings in its own
desktop window again. The prefix files landed (120 MB, `bin/bash` there), but the
guest `tar` exits 2 after one refused `chown` per entry, and the unpack script
stopped on that code before the `ln -s` loop. So `bin/sh` was missing and
Termux failed with `exec(".../usr/bin/login"): No such file or directory`, then
the ARM proof with `library "libreadline.so.8" not found`. The fix ignores the
tar exit code, tries `--no-same-owner` first, counts the unpacked files, and
requires `bin/sh` (a link) before it prints `PREFIX_READY`. Run 48 tests that.

Run 48 (main d3f4d55) is the first run with a working Linux shell inside the app.
The prefix unpacked as the app user: `files unpacked: 3668`, `links made: 1218`,
`bin/bash`, `bin/login` and `bin/sh -> dash` all listed, `PREFIX_READY`, 123 MB on
disk, and the daemon log shows `houdini Initialize library(version: 9.0.7a_z.38597)
successfully`. The app shot is a real Termux shell: the welcome banner, then
`Running termux-bootstrap second stage` and `Running 'coreutils' package postinst`.
The app kept pid 16189 alive for the whole check.

The ARM proof text was the only weak part: it printed `bash-ok` and then failed on
`uname` and `grep` with `"/system/lib64/arm64/libaeabi_map.so" has unexpected
e_machine: 183 (EM_AARCH64)`, because those two binaries are from coreutils and
the app was still installing coreutils at that moment. Commit 5be2c37 changes the
proof to bash builtins only (`$MACHTYPE`, a builtin loop over `/proc/self/maps`),
retries bash while the first run setup is busy, and repeats the proof 45 s after
the app is started again. Run 49 tests that.

Run 49 (main 1a78627) fixed the prefix path in the proof, but its own proof text
still said `./bin/bash: not found`, so the check read the wrong path. Commit
673dda2 recorded run 49 and moved the proof onto the full prefix path.

Run 50 (main 1a78627) passed everything but the count: the prefix unpacked (3668
files, 1218 links, `PREFIX_READY`, 117 MB), the Termux app installed, started and
stayed up (pid 16748), the own-window check passed, the screen was lit, and the
ARM bash ran through `/system/bin/houdini64` in the audit log. The proof printed
`bash-ok`, `aarch64-unknown-linux-android` and `hosttype: aarch64`, yet
`houdini_in_bash` was 0 because the case pattern only matched `libhoudini`. Commit
b8b805b matches any `houdini` map line and prints the first five matches.

Run 51 (main b8b805b) is the clean ARM proof. Both sections, before and after the
app is relaunched, show `bin/bash` at 880416 B, `bash-ok`, `machtype:
aarch64-unknown-linux-android`, `hosttype: aarch64`, the `houdini64` r-xp and rw-p
map lines, and `houdini_in_bash: 2`. The bootstrap log shows `files unpacked:
3668`, `links made: 1218`, `bin/bash`, `bin/login`, `bin/sh -> dash` and
`PREFIX_READY`, and the app screen is lit at the first shot (mean 0.52).

No new release follows runs 50 and 51: only CI and docs changed since
v0.1.11-beta, so the beta tarball stays as it is.

Run 52 (main cadf40a) ran the new host framebuffer source and passed the app
checks: the ARM proof is still clean (`bash-ok`, `machtype:
aarch64-unknown-linux-android`, `hosttype: aarch64`, `houdini_in_bash: 2` before
and after the relaunch), the prefix still unpacks and the Termux shell draws.
The display part is the finding: the daemon reaches QEMU over the control socket
and switches to the host readback (`display source: qemu screendump`), but the
pictures come out striped and doubled, and a QMP still taken by the workflow
shows the same fault. The guest has no DRM driver on this adapter: `vmwgfx`
refuses it (`Hardware has no pitchlock`, probe error -38), so Android runs on a
16-bit VESA frame buffer (`vesafb: mode is 800x600x16`) while its composer draws
32-bit pixels. Run 53 tests plain std VGA plus a 24-bit VESA mode on the
software path, which should give the guest a 32-bit frame buffer.

Run 53 (main 7c756cf) proved the display fix: the guest screens are clean and
the Android boot logo renders correctly at 1024x768, with no stripes. The run
still failed at the app step, on the guest side: the scrcpy server dies on this
Android 9 image (`WindowManager.registerRotationWatcher` exception), the jar
push waited 240 s per try and timed out, and the adb link was lost for the rest
of the run. Commit dc4203a cuts that load: every jar push waits 90 s and the
display stream gives up after two failed restarts.

## Roblox test APK

All the usual APK mirrors answer 403 to a cloud host, but the Aptoide API works
and gives a direct download:

- URL: https://pool.apk.aptoide.com/appupdaterx/com-roblox-client-22294-77603060-a5e7e109525ee4b6566d533c6d8b2c2b.apk
- Roblox 2.748.1527, package `com.roblox.client`, 239,484,151 B
- md5 a5e7e109525ee4b6566d533c6d8b2c2b (matches the store listing)
- sha256 6674ca356ed366c3b30f03112c859422e22cb436c850a48a04b6598f35fad786
- native libs for arm64-v8a, armeabi-v7a and **x86_64**, so it can run natively
  on the x86_64 Android 9 image without ARM translation
- signed with the Roblox Corporation key (APK Signature Scheme v2)

Use it as `apk_url` with `apk_package=com.roblox.client` in the boot check.

## Where things stand (beta)

The beta path works end to end on this cloud host:

1. `stacklinuxd` starts QEMU (TCG when `/dev/kvm` is missing, KVM when present).
2. Android-x86 9.0-r2 (x86_64, API 28) boots from the ext4 system disk
   (`data/system/sysdisk.img`) and a writable `data.img` per instance.
3. The daemon sets up `wifi_eth` + `adbd` over the serial console, connects ADB,
   waits for `sys.boot_completed=1` and reads the real panel size (`wm size`).
4. Display: `adb exec-out screencap` frames are cached in the daemon and served as
   RGBA/PNG on `GET /api/instances/:id/frame`; `build/stacklinux-viewer` shows them
   in a native X11 window (Xvfb when no desktop session exists).
5. Input: the daemon starts scrcpy-server 1.25 (control channel only) and injects
   touch/key/text over its control socket; `adb shell input` is the fallback.
   Keymap profiles (`PUT /api/keymaps/:name`) map host keys to taps, swipes,
   D-pad, mouse-look, skill-shots, macros and gamepad buttons.

## Host audit (2026-12-23, now 4 vCPU / 8 GiB)

| Item | Result |
|---|---|
| OS / kernel | Ubuntu 24.04.5 userland, kernel `4.19.0-gvisor` (gVisor sandbox) |
| CPU / RAM | 4 vCPU, 8 GiB visible to the container; VT-x flag visible, **no `/dev/kvm`** |
| GPU | **no `/dev/dri`**, no render nodes |
| Input | no `/dev/uinput`, no `/dev/binder*`, no `/dev/ashmem` |
| Root | no sudo / no apt; user namespaces work (`unshare -Ur -m`) |
| Tools | QEMU 8.2.2, adb 37.0.3, Xvfb 21.1.11 (fetched into `.toolchain/`), g++ 13, python3 |

Why not a container backend (Waydroid / redroid) on this host: they need the
`binder_linux` kernel driver (`/dev/binder*`, absent), LXC/privileged containers
(no root) and a real DRM render node (`/dev/dri`, absent). QEMU + TCG with the
`vmware-svga` 2D adapter is the backend that runs here. On bare metal the same
daemon switches to `-accel kvm -cpu host` and `virtio-vga-gl` automatically.

## Files

| Path | Purpose |
|---|---|
| `daemon/` | C++17 daemon `stacklinuxd` with the HTTP JSON API (kept from session 1, extended) |
| `viewer/stacklinux-viewer.cpp` | Native X11 app window: shows frames, forwards key/mouse to the API |
| `scripts/setup.sh` | Rootless setup: QEMU/Xvfb/X11 debs, adb, scrcpy-server, Android-x86 ISO -> sysdisk |
| `scripts/start-xvfb.sh` | Starts Xvfb in a user/mount namespace (maps xkbcomp, X11 data, /var/lib) |
| `scripts/beta-demo.sh` | One command: daemon, boot instance `beta`, launch app, open window |
| `scripts/experiments/` | Low-level QEMU boot scripts kept for debugging |
| `tools/bootstrap/fetch_debs.py` | Userspace .deb fetcher (no root) |
| `tools/sl-serial.py`, `tools/qmp.py` | Serial console / QMP helpers |

## Verified on this host (session 2)

- `bash scripts/experiments/boot-ax86-sysdisk.sh /tmp/slrun 15557` -> serial log shows
  `Detecting Android-x86... found at /dev/vdb` and the Android console shell.
- `POST /api/instances/beta/start` with 4 vCPU / 3072 MB -> daemon log:
  `adb connected`, `boot completed in 146357 ms`, `guest screen 800x600`,
  `input channel: scrcpy`.
- `adb -s 127.0.0.1:15558 wait-for-device` -> exit 0; `getprop sys.boot_completed` -> `1`;
  `getprop ro.build.version.release` -> `9`; `wm size` -> `Physical size: 800x600`.
- `POST /api/instances/beta/launch {"package":"com.android.settings"}` -> `ok:true`;
  `mResumedActivity: com.android.settings/.Settings`; PNG frame shows the Settings UI.
- `build/stacklinux-viewer` on Xvfb -> window `StackLinux - Beta` 1024x768 in `xwininfo -root -tree`.
- Keymap `beta_test` (`K` -> tap) -> `PUT /api/keymaps/beta_test`, assign, then
  `POST /api/instances/beta/input {"type":"key","key":"K","action":"down"}` returned
  `mode":"scrcpy"`, `inject_us` 42634 (40 ms hold + ~2.6 ms write), action
  `tap x=0.694 y=0.825`; guest UI afterwards showed Settings resumed.

## Notes and limits on this host

- First boot of a fresh `data.img` runs `dex2oat` for the bundled apps. Under TCG
  this took ~25 min with 2 vCPU and hit Android's 60 s watchdog (system_server
  killed, boot loop). With 4 vCPU / 3 GB it finished and `sys.boot_completed=1`;
  later boots of the same `data.img` take ~2.3 min.
- Frame rate is low here: `screencap` round trips take 3-12 s under TCG, so the
  host window updates a few frames per minute. Needs KVM + GPU for real gaming FPS.
- QEMU exited once after ~8 min of uptime (first session-2 run); the cause is
  not yet identified. The daemon now notices a dead QEMU process (zombie or
  missing `/proc/<pid>`) and marks the instance `offline` with error
  `qemu process exited unexpectedly`; the instance can be started again.
- ANR / crash dialogs: after boot the daemon runs
  `settings put global hide_error_dialogs 1` (confirmed: guest returns `1`) so
  "isn't responding" dialogs do not cover the app on slow software hosts.
  `scripts/beta-demo.sh` prints warnings when `/dev/kvm` or
  `/dev/dri/renderD128` is missing and reports the accel/GPU the daemon used.
  Verified run on this host (software path): warnings shown, then
  `online: boot 117.4s, 4 vCPU, 3072 MB, accel=tcg, gpu=vmware-svga (software 2D),
  screen 800x600, input=scrcpy`, launch ok, host window title
  `StackLinux - Beta [800x600, 0.4 fps]`.
- Stability checks: `kill -9 <qemu pid>` -> API shows `state: offline`, error
  `qemu process exited unexpectedly`, `boot_completed: false` within 6 s.
  `POST /api/instances/beta/start` after that boots the same instance again
  (old worker threads are joined first; failed boots kill their own QEMU);
  verified: `state: online`, `boot_completed: true` after restart.
- A `kill -9` during a running guest leaves `data.img` dirty. The next boot on
  this TCG host took ~11 min: Android's system_server watchdog restarted
  system_server twice while dex2oat was running. On KVM this should be much
  shorter. The serial wait is now 600 s and the adb wait is 600 s.
- Boot-failure paths (`failed boot`) now kill the QEMU process they started,
  so a timed-out attempt leaves no orphan VM.
- Source tarball for GitHub: `git archive --format=tar.gz --prefix=stacklinux/
  -o sl-src.tgz HEAD` (33 tracked files, 49 KB, no binaries/images/logs).
  Uploaded via tmpfiles.org because 0x0.st, transfer.sh and file.io refused
  (see session-2 notes). Uploads on tmpfiles.org expire after about 60 min.
- GPU selection in the daemon: renderer `auto` uses `virtio-vga-gl` when
  `/dev/dri/renderD128` exists, `virtio-vga` for `renderer=virtio`, and the
  software `vmware-svga` adapter otherwise.
- GitHub: the repository `abrham8/StackLinux` exists (created private, empty),
  `origin` points to it, but `git push` failed because no git credentials exist
  in this container: `fatal: could not read Username for 'https://github.com':
  terminal prompts disabled`. The code is committed locally (branch
  `freebuff/562a185e2e0162afdf6c4882`) and needs a credential helper or a token
  to be pushed.
- OpenCode (big-pickle) was asked why Android-x86 gralloc rejects virtio_gpu:
  its answer says the DRM driver allowlist/dumb-buffer path does not accept
  `virtio_gpu`, and recommends `virtio-vga-gl` + `GRALLOC=gbm` (needs a host GL
  driver) or the `vmware-svga` fallback this daemon already uses.
- ARM translation (libndk/libhoudini), the overlay editor, the launcher hub GUI,
  benchmarks and packaging are not done yet.

## Next steps

1. Done: the boot test no longer stops on AMD runners. They are allowed with a
   warning, and the boot retry covers a stalled guest. Only a missing `/dev/kvm`
   or a very slow host still stops the check fast.
2. Publish the Flatpak and Snap packages, or keep them as drafts.
3. More real-game coverage for the arm64 path (Roblox and other ARM-only
   games). The docs and `scripts/check-arm64.sh` are done; the games still need
   real runs.
4. A full check of v0.1.24-beta on the laptop when it is connected again.

## Run 49 (2026-12-27)

Run 49 (52131206154, main 5be2c37) passed in 34 minutes. The pushed prefix landed
again as the app user: `files unpacked: 3668`, `links made: 1218`, `bin/bash`
880416 B, `bin/login`, `bin/sh -> dash`, `PREFIX_READY`, 117 MB. Termux pid 14533
stayed alive with its activity RESUMED, and the app screen was lit on the first
shot (mean 0.52).

Only the ARM proof text failed, for a test fault: the new proof script did
`cd /data/data/com.termux/files` and then ran `./bin/bash`, but the shell lives in
`.../files/usr/bin/bash`. Commit 1a78627 names the full prefix path, sets
`PREFIX`, and drops the two old map sections that printed nothing. Run 50
(52136506139) checks the clean proof on main 1a78627.
