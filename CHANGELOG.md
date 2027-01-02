# Changelog

Every release here is a beta. Download the newest beta tarball from the
[releases page](https://github.com/abrham8/StackLinux/releases).

## Unreleased

- Added: an exact window size. Before, a game window opened at one of three
  presets only. `POST /api/window-size` now also takes `{"size":"1024x768"}`
  from 320x240 up to 7680x4320, and `scripts/window-size.sh 1024x768` sets it
  from a terminal. `GET /api/window-size` reports `custom` and the size, and
  the daemon passes it to the viewer. A preset replaces a saved size, and a
  saved size replaces a preset. A value out of range is refused and changes
  nothing. The smoke test covers the size, the script, a bad size and the
  reset.

- Added: `scripts/test-make-shortcut.sh`. The desktop shortcut script had no
  test. The new test runs it in a temporary `HOME`, so it never touches real
  desktop files. It checks creating a shortcut and its fields (`Exec`, `Path`,
  `Terminal`), that a messy label becomes one clean line and a backslash is
  escaped, `--list` sorted, `--remove` and a second `--remove`, and the refusals
  for a bad name, a label on `--remove` and an extra `--list` argument. It is
  in the smoke test and needs no repo files.

- Added: `scripts/pre-release.sh`. The release steps in `docs/RELEASING.md`
  were run by hand, and it is easy to skip one. The script builds the daemon,
  runs the smoke test and runs the release check in that order, and it stops at
  the first step that fails with that step's exit code. `--dry-run` prints the
  steps, and `--skip-build`, `--skip-smoke` and `--skip-release` leave one out.

- Added: `scripts/test-pre-release.sh`. It runs the script against small stub
  steps, so it shows the order of the steps, that it stops at the first
  failure, the skip options, the dry run and the bad input cases. It needs no
  repo files and runs inside the beta tarball. It is now part of the Build
  check.

- Added: `scripts/window-size.sh`. The three window size presets were only in
  the launcher menu and in the daemon API. A script or a shortcut can now read
  the preset, or set `small` (640x480), `medium` (900x700) or `large`
  (1280x800), from a terminal. It refuses a bad preset and a bad port with exit
  code 2, and says so when the daemon is not running.

- Fixed: the Build check did not test that `/api/window-size` refuses a bad
  preset. It now sends `huge` and checks the error reply and that the saved
  preset did not change. It also runs `scripts/window-size.sh` against the
  running daemon for the read, the set, the bad preset and the bad port.

- Added: `scripts/promote-changelog.sh`. Before a release the notes sit under
  `## Unreleased`, and `scripts/check-release.sh` needs a heading that is
  exactly the release tag. This script renames that heading to the tag and
  opens a new empty `## Unreleased` above it, in one step. It refuses a tag that
  is not `vX.Y.Z-beta`, a tag that already has a section, and a changelog with
  no `## Unreleased` heading. `--dry-run` shows the change and edits nothing.

- Added: `scripts/test-promote-changelog.sh`, 22 cases on a temporary
  changelog, so it needs no repo files and works in the beta tarball. The Build
  check runs it.

- Fixed: the Flatpak manifest and the Snap recipe named the v0.1.23-beta `.deb`
  and its SHA-256. A new beta changes the `.deb`, so the build check failed on
  both. They now point at the v0.1.24-beta `.deb`, and the Snap version is
  `0.1.24-beta`.

- Added: `scripts/bump-package-pins.sh`. For a new beta it reads the released
  `.deb` and its SHA-256 from GitHub, writes them into the Flatpak manifest and
  the Snap recipe (plus the Snap version), and then runs `test-flatpak.sh` and
  `test-snap.sh`. This edits the two files that broke the build check, in one
  step.

- Added: `scripts/test-bump-package-pins.sh`. It runs the pin script on a
  temporary copy of the two recipes and checks the edits, a repeat run, the
  dry run and the refused inputs. The Build check now runs it too.

- Fixed: `scripts/check-release.sh` checked only the beta tarball, so a release
  that lost its `.rpm` or `PKGBUILD` upload still passed. It now checks that the
  release carries all six files (AppImage, `.deb`, `.rpm`, `PKGBUILD`, Arch
  source tarball and beta tarball) and that `README.md` names each one. That
  takes it from 13 checks to 18.

- Added: `scripts/check-script-syntax.sh`. It runs `bash -n` on every `.sh`
  file and a Python parse on every `.py` file under `scripts/`. A broken script
  now fails the Build check before a beta is packed. The Build check runs it.

- Added: `scripts/check-docs-links.sh`. It reads every Markdown file in the
  repo (`README.md`, `CHANGELOG.md`, `PROJECT_STATUS.md` and `docs/` at any
  depth) and fails when a relative link points at a file that does not exist.
  The Build check now runs it, so a moved picture or page shows up before a
  release.

- Added: `scripts/check-doc-paths.sh`. The link check only reads Markdown
  links, so a path in plain text or in backticks could point at a script that
  is gone. This check reads `README.md`, `CHANGELOG.md`, `PROJECT_STATUS.md`
  and `docs/*.md` and fails when a `scripts/`, `packaging/`, `snap/` or `docs/`
  path does not exist. It prints `SKIP` in the beta tarball. The Build check
  runs it.

- Added: `scripts/check-host.sh --json`. The host check printed a report for
  people only, so a setup script had to read the text. It now also prints one
  JSON object with `machine`, `checks`, `counts` and `verdict`, and the exit
  code is the same. The printed report did not change. A new
  `scripts/test-check-host.sh` runs the check three ways on any Linux host and
  proves the JSON parses and the counts match the lines; the Build check runs
  it.

- Added: `scripts/check-release.sh --json`. The release check also prints its
  report as one JSON object (`dry_run`, `tag`, `release_tag`, `readme_tag`,
  `checks`, `counts`, `verdict`), so a status page or release script can read
  it. The printed report and the exit code did not change. A new
  `scripts/test-check-release-json.sh` tests the JSON report, a failure case
  and the human report; the Build check runs it.

- Added: `scripts/test-verify-beta.sh`. It tests `scripts/verify-beta.sh`
  without QEMU: the `--dry-run` plan follows the options you give, and a bad
  port, wait, backend, CPU count, memory size or bench time exits 2. The Build
  check now runs it.

## v0.1.24-beta

- Fixed: on Arch Linux the packages could not run. The bundled coreutils
  (`mkdir`, `chmod`, `chown` in `.toolchain/sys/bin`) link `libselinux.so.1`,
  and every package left that library to the system. Debian and Fedora have
  it, Arch does not (the package is only in the AUR), so `mkdir` died with
  "cannot open shared object file: libselinux.so.1" and the first-run copy
  failed. The bundle now carries the library, and the deb, rpm and Arch
  recipes no longer list it as a system dependency. The Arch check builds the
  package in a clean Arch container and found this.

- Added: the package install check also installs the released `.rpm` inside a
  clean Fedora 40 container and builds and installs the Arch package with
  `makepkg` in a clean Arch container.

- Added: a "Package install check" workflow tests the public download, not
  just a fresh build. It takes the `.deb` from the release page, installs it
  with apt on a clean Ubuntu 22.04 machine, checks the files and the first-run
  copy, runs `stacklinux` and opens the launcher on a virtual display, then
  keeps a picture of the installed launcher. Use it before telling anyone to
  download a beta.

- Fixed: the Farm view check used `actions/upload-artifact@v4`, which GitHub
  now forces onto Node.js 24 and reports a warning on every run. It uses v5,
  like the other workflows.

- Boot check preflight now fails in seconds on a host that is far too slow
(400+ ns/iter) instead of burning the 12 minute boot cap, so the retry
workflow asks for a fresh runner sooner.

- Added: the Farm view now has a screen check. A new "Farm view check"
  workflow opens the real launcher on the Farm view against a mock daemon
  (`scripts/ci/mock-farm-server.py`, so no KVM is needed), takes a picture of
  the window with `scripts/ci/farm-view-shot.sh`, and fails when the picture is
  blank, has no accent green, or has no live thumbnails. The first run passed
  (run 53185125855, 40,374 colours, 4.9% saturated pixels, live previews on
  both running tiles). The picture is in `docs/farm-view.png`.

## v0.1.23-beta

- Verified: the farm path is clean end to end on a real host (Boot check 214,
  run 53156139796, main 9431b12, passed on the first attempt in 5 min). Both
  farm instances answered their first thumbnail request with a full 57600-byte
  picture, so the 404 described below is gone: logs/farm.log has zero 404 lines, farm-1
  and farm-2 were 160x120 raw RGB, stop answered http 200 and left 0 instances
  running. The three displays were 5900 (beta), 5901 (farm-1) and 5902
  (farm-2). The beta guest booted in 27.0 s with 0 fatal signals, and the
  Houdini, ARM64 path and own-window steps all passed.

- Fixed: a thumbnail request from a farm tile could get a 404 right after an
  instance came online, because the state flips to online just before the first
  frame arrives. The thumbnail route now waits up to one second for the first
  frame and answers as soon as it has it, so the farm view no longer shows a
  blank tile for a moment. Boot check 213 showed the 404 and then 57600 bytes on
  a retry, which is what this removes.
- Fixed: two farm instances started at the same time could pick the same VNC
  display and the same port (127.0.0.1:5901). The second QEMU then could not
  bind and that instance failed. Boot check 212 on 6417f2c showed farm-1 and
  farm-2 both on 5901, and farm-1 ended in state error. A picked display is now
  reserved until its QEMU owns the port, and the reservation is released when a
  boot gives up or the instance stops. New unit test:
  daemon/test/vnc_port_test.cpp (two picks, eight threads, no shared port).

## v0.1.22-beta

- Verified: the CPU fix below now passes the full boot check on an AMD host
  (run 211, main 56729d9): guest cpu: host (host vendor: AuthenticAMD), 1 kernel
  boot, 0 Fatal signal lines, and the guest came online in 27 s. Boot check 210
  on the same AMD host failed 3 times with 3 kernel boots and 30 Fatal signal 7
  (SIGBUS) lines before the fix. Houdini and the ARM64 game path both passed on
  AMD too. On this AMD host the software display gave 30.9 fps in the guest
  (com.android.settings) and 24.7 fps on the host stream, against 50.6 fps for
  the same guest app on the Intel runner.

- Verified: the farm mode check passed on a real host. farm-1 came online in
  60 s, its thumbnail was 160x120 (57,600 bytes), and stop left 0 instances
  running.


- Fixed: the guest now always gets the real host CPU under KVM. An AMD host
  used to get "Skylake-Client,vendor=GenuineIntel", and Android then died in a
  crash loop (Fatal signal 7, SIGBUS) in every 32-bit process, so the guest
  never came online. A named Intel model is still used under software
  emulation, where Houdini needs it. The boot log now names the host CPU
  vendor. Known limit: on an AMD host Houdini may refuse to start, which the
  Houdini check step reports.

- Added: `Boot check` now runs a farm mode check (`scripts/ci/farm-check.sh`)
  after the guest is online and before the instance stops. The daemon starts one
  extra instance through `POST /api/farm/start`, the check waits for it,
  reads its launcher thumbnail (`GET /api/instances/:id/thumbnail`, raw RGB),
  refuses a bad count, then calls `POST /api/farm/stop` and checks that nothing
  is left running. Farm mode shipped in v0.1.21-beta with unit tests only, so
  this is its first run on a real host.

## v0.1.21-beta

- Added: Farm mode, the main feature of this beta. The launcher has a Farm
  view (`--view farm`) with live thumbnails, start farm (1-4), stop all, and
  start/stop/open window per tile. See the farm bullet below for the API.

- Added: Flatpak and Snap recipes (`packaging/flatpak/`, `snap/`) that package
  the released beta `.deb`, a `packages-extra.yml` workflow that builds both
  on a runner, and `scripts/test-flatpak.sh` / `scripts/test-snap.sh` host
  checks in the smoke test. Both recipes build green on the runner: the
  `.flatpak` is 88.9 MB and the `.snap` is 105.4 MB. Neither package is
  published yet.

- Changed: both recipes now take the v0.1.21-beta `.deb` as their source, so
  the Flatpak and the Snap carry farm mode too. The new checksum is in each
  recipe and in README.

- Docs: README "Known limits" now says that ARM-only apps run on the Android 9
  image through Intel Houdini, with the cloud result, and that the libndk route
  still needs an Android 11 or newer guest.

- Added: Farm mode. The daemon has `POST /api/farm/start` (count and optional
  cpus/mem_mb, default 1 vCPU and 1536 MB each), `POST /api/farm/stop` and
  `GET /api/farm`, and refuses with a clear message when KVM is not usable,
  the KVM slot limit (`SL_FARM_MAX`, default 4) is hit, or host memory is too
  low. Each instance keeps its own name, data disk, adb port and MAC. Instance
  summaries now include `mac`, `boot_progress`, `rss_kb`, `cpu_pct` and frame
  times, and `GET /api/instances/:id/thumbnail` returns a small preview. The
  launcher has a Farm view with a thumbnail grid, start farm (1-4), stop all,
  and open window/start/stop per tile, plus `--view farm`. README "Farm mode"
  documents it and `scripts/smoke-test.sh` checks the farm API and launcher view.

- Added: `scripts/stream-summary.py <daemon.log>` reads a daemon log and
  prints the stall count, the total and longest stall, the encoded and decoded
  rates, and the share of stream time spent stalled. README "Display
  benchmark" explains the tool and records the boot check 204 result.

- Changed: the daemon logs one line when the video stream stalls (no decoded
  frame for more than 500 ms) and one line when frames come back, with the
  length of the pause. The old repeating "stream idle" line every 2 s is gone.

- Added: two environment variables tune the video stream without a rebuild.
  `SL_SCRCPY_BIT_RATE` sets the scrcpy `video_bit_rate` server argument and
  `SL_SCRCPY_MAX_FPS` sets `max_fps`. Both are opt-in, so the defaults do not
  change. The daemon logs the server arguments it used to `input.log`.

## v0.1.20-beta

- Docs: README "Display benchmark" records the measured 2026-12-31 result on CI
  (guest 57.0 fps, daemon 55.8 fps over the same 10 s window, 97.9% delivered,
  boot 26022 ms) and explains the earlier gap as boot-time audit stalls.
- Fixed: the guest kernel boots with `audit=0`. With SELinux permissive the
  image logged every denial to the serial console. On a slow host those lines
  kept `logd.auditd` in `console_unlock` long enough for a soft lockup, the
  audit backlog overflowed and `audit_panic` rebooted the guest during boot.
  The host then never got an adb link. Boot check 201 lost all three attempts
  that way.
- Added: the daemon writes one `stream stats` line when a video stream ends. It
  holds the number of H.264 packets the guest encoded, their total bytes, the
  number of frames the daemon decoded, and the session length. Boot check 200
  measured 49.2 fps in the guest and 37.7 fps in the daemon, and the logs did
  not say where the other 11 fps went. The next run shows if the guest encoder
  or the daemon decode path loses them.

## v0.1.19-beta

- Added: Linux packages next to the AppImage and tarball. `scripts/package-deb.sh`
  builds `dist/StackLinux-<version>-amd64.deb` from the staged tree the AppImage
  uses. The app goes under `/opt/stacklinux`, with a `/usr/bin/stacklinux`
  launcher, a desktop entry and an icon. `Depends` lists only libraries the
  bundle does not carry, so `libx11-6` and `qemu-system-x86` are not listed.
  The Android image is not in the package and the app downloads it on first use.
- Added: `scripts/package-rpm.sh` builds an `.rpm` from the same tree with
  `rpmbuild`, and `scripts/package-arch.sh` writes an Arch `PKGBUILD` plus its
  source tarball. `makepkg` is not on Ubuntu 22.04, so the workflow does not
  build an Arch package file.
- Added: the `Linux packages` workflow. It takes a version input, or reads the
  first `## vX` heading in this file, builds the packages on ubuntu-22.04,
  uploads them as `stacklinux-linux-packages` and prints each file name with
  its size and SHA-256 sum. `Attach Linux packages` puts a finished run on a
  release.
- Added: `scripts/test-package-linux.sh` with a `--dry-run` check of the new
  package scripts.

## v0.1.18-beta

- Fixed: stopping an instance killed the video decoder at once instead of
  asking it to leave. Run 199 showed the polite stop never worked: ffmpeg sat
  alive for the full 5 s wait and then took a SIGKILL, because the daemon
  ignores SIGPIPE (children inherit that) and a blocked pipe write kept its
  input open. The decoder now gets SIGKILL first and the stop log says how long
  it took. The stop is milliseconds instead of about 6.5 s.
- Fixed: the boot check watched the wrong console log for the stall test. It read
  `serial-console.log`, which the daemon never writes (it writes `serial.log`), so
  the console size stayed `na` and the 25 minute silence abort could never fire.
  Runs 198 and 199 each sat in the boot step with qemu busy and no output. The
  test now reads `serial.log`, counts a missing file as zero bytes, and aborts
  after 15 minutes with no new console byte.
- Changed: the boot check now waits 30 minutes for Android to boot by default
  (it was 75). A boot on a KVM host takes about 25 s, so a stalled host no
  longer keeps the retry waiting. Pass boot_minutes to wait longer.
- Changed: the boot check now fails its boot step after 45 minutes even on a
  wedged host, so the retry workflow gets a fresh runner sooner. Runs 195 and
  198 each held a host for the full 75 minute boot budget.
- Fixed: stopping an instance waited the full 5 s for ffmpeg and then killed it,
  because ffmpeg sat in a blocked write to the frame pipe that nobody read any
  more (boot check 197 logged this on every stop). The stream teardown now closes
  the read end of that pipe before it signals ffmpeg, so ffmpeg's next write
  fails with a broken pipe and it exits by itself. A short drain was not enough:
  boot check 198 showed ffmpeg filling the pipe again right after the drain.
- Added: the boot check now stops a boot that makes no progress even when qemu
  keeps using CPU. The step prints the guest console size every 10 s and aborts
  after 25 minutes with no new console byte, so a stuck host no longer holds the
  whole step budget (runs 195 and 197 each spent an hour in the boot step).
- Fixed: the daemon could hang for ever when the video stream stalled. The
  stream teardown joined the video writer thread and then waited for ffmpeg with
  no timeout, so when ffmpeg stopped reading the display thread waited inside
  the cleanup: no restart, no screencap fallback and no log line. Boot check 196
  lost the picture this way while the guest kept drawing 55 fps. The teardown is
  now bounded (1.5 s for the writer, 5 s for ffmpeg, then SIGKILL) and a new
  "stream loop ended: <reason>" line always says why the stream stopped.
- Added: the display watchdog now names the display thread and says whether that
  thread still exists, so a missing display thread is not confused with a
  blocked one.
- Added: a display watchdog in the daemon. When no new frame arrives for 15
  seconds it writes one log line with the frame counter, the state of every
  daemon thread and the kernel wait channel of each. Boot check 193 froze the
  picture with no log line at all, so this tells a stuck display thread apart
  from a daemon that stopped.
- Added: the boot check now stops the boot step early when qemu uses almost no
  CPU for 15 minutes. Boot check 194 spent 78 minutes on a stalled guest and
  left no time for a fresh host; the retry workflow now gets a new attempt.
- Added: the daemon now logs "stream idle" every 2 s while the video stream is
  up but sends no frame, with the frame counter and the average frame time. Boot
  check 193 showed a frozen frame counter and no log line at all, so this line
  shows where the stream thread was when the frames stopped.
- Added: each instance now has its own MAC address, derived from its instance
  id. Before, every instance shared QEMU's default card address.
- Changed: the boot check preflight no longer rejects AMD hosts. It prints a
  warning and lets the boot run. Our rule: AMD is allowed now.
- Added: the boot check now opens the launcher on the virtual display while the
  instance is online and saves `logs/launcher.png`. This screenshot shows the
  instance card and is kept with the other run logs. A failure does not fail
  the run.

## v0.1.17-beta

- Fixed: `scripts/check-arm64.sh` now passes on a real guest. Boot check 192
  (run 52829648548) printed OK for the ABI list, the native bridge, the Houdini
  files and both binfmt entries, then exit code 0.
- Changed: the boot check retry workflow now retries twice instead of once, so
  a run gets three attempts. The preflight rejects AMD hosts in about 40
  seconds, and two AMD hosts in a row lost the whole run (run 191).
- Fixed: `scripts/check-arm64.sh` looked for binfmt entries named `houdini` and
  `houdini64`. Houdini registers `arm64_dyn` and `arm64_exe` (64-bit ARM) and
  `arm_dyn` and `arm_exe` (32-bit ARM), so the check failed on a good guest.
  The first real run (boot check 190) showed the guest was correct all along.
- Added: the boot check runs `scripts/check-arm64.sh` against the booted guest
  when it adds Houdini (`install_houdini` is set). It writes
  `logs/check-arm64.log` and its result does not fail the run.
- Added: the boot check preflight measures how fast its host is and writes the
  CPU and the speed to the run summary. A slow host boots the guest late, so
  the number makes a late boot easy to explain. It only warns.

## v0.1.16-beta

- Added: choose Small (640x480), Medium (900x700), or Large (1280x800) as the
  default size for new game windows in launcher Settings. Saved per-package
  window sizes are unchanged.
- Added: `scripts/check-arm64.sh` checks that a running guest can run arm64
  games through Houdini. It prints OK or FAIL for the ABI list, the native
  bridge property, the Houdini files and the binfmt entries, takes `--dry-run`
  and `--instance`, and exits 1 on a failure. The README has a new section
  "ARM-only games (Roblox and others)" with the setup steps and the limits.
- Added: the smoke test runs `scripts/check-arm64.sh --dry-run`.

## v0.1.15-beta

- Added: the boot check starts with a preflight step. It checks that `/dev/kvm`
  is present and writable and that the runner CPU is Intel (`GenuineIntel`). A
  host that fails these checks stops in seconds instead of spending up to 24
  minutes on a boot that cannot finish.
- Added: a failed boot check now retries once by itself on a fresh runner
  (`boot-check-retry.yml`). The retry runs only after attempt 1 fails, so it
  cannot loop.
- Added: the boot check measures the guest frame rate after the own-window step
  and writes the result as a `GUESTFPS:` line in `logs/guest-fps.log`.
- Added: `SL_DISPLAY=vnc` lets the daemon use the VNC frame source. The boot
  check takes `frame_source=vnc` (or `screencap`, `adb`, `screendump`).
- Proven: boot check run 179 on `b1ea175` booted in 25.2 s on an Intel runner
  and measured 52.6 fps in the guest app. Run 181 failed preflight in 7 s on an
  AMD host, retried on a fresh Intel runner and booted in 25.2 s.

## v0.1.14-beta

- Added: the Android image now carries its own network helper. An init
  service starts it at boot and when `adbd` starts, gives the guest its
  address (`10.0.2.15`) and default route, and starts `adbd` over TCP so the
  host can reach it. The install step now looks at the image to pick `/etc`
  or `/system/etc`, then reads both files back, so a failed write cannot pass.
- Added: the daemon can read a finished boot from the guest console, asks the
  guest again while the boot runs, and keeps the guest's own boot log on the
  serial console.
- Fixed: adb comes up without the serial console. The progress check sets
  `service.adb.tcp.port` and restarts `adbd` when the property is missing, and
  the image helper restarts it once after setting the port.
- Fixed: the guest display is resized when the instance asks for another size.
- Fixed: `virtio-vga-gl` now gets the EGL display it needs.
- Fixed: extra kernel parameters can replace the built-in console parameter.
- Proven: boot check run 152 reached `state=online` in 25 s on the cloud
  runner. `adb connected`, the guest got `10.0.2.15`, and the Settings app
  opened in its own desktop window at 800x600, 17 fps on the software display.

## v0.1.13-beta

- Added: 64-bit ARM (arm64-v8a) apps now run in the QEMU backend through
  Houdini. The guest reports `x86_64,arm64-v8a` in `ro.product.cpu.abilist64`,
  and both Houdini ABIs are installed. First proof: the arm64 Roblox APK
  (`com.roblox.client`) installs, launches, and draws its first screen in
  2 s on a normal boot (boot check run 129).
- Fixed: Houdini failed to start on AMD hosts under KVM with
  `Initialize library failed(0x00010002)`, its GenuineIntel CPUID check.
  QEMU now uses `-cpu Skylake-Client,vendor=GenuineIntel` when the host CPU
  is not Intel.
- Fixed: the boot check finds the app pid even when `pidof` and `ps` return
  nothing.
- Fixed: a boot that goes silent is retried early. No new bytes in
  `serial.log` for 3 min during the console wait, or 4 min during the adb
  wait, marks the boot as wedged, logs the console tail, and starts the guest
  once more. Before, a wedged boot used the full timeout twice.
- Fixed: `build.prop` keeps the ARM ABI list when Houdini is installed with
  `--no-service`.
- Fixed: host adb recovery restarts the guest `adbd` from the serial console
  when the link drops.

## v0.1.12-beta

- Added: a VNC frame source for the software display path, so frame capture no
  longer holds the QEMU main loop. QEMU now starts with a loopback VNC server
  per instance (`-display none -vnc 127.0.0.1:<display>`; the TCP port is
  recorded in `vnc.port` in the instance run dir). The daemon has a minimal RFB
  client (protocol 3.8, security type None, shared=1, 32 bpp BGRX pixels, Raw
  encoding) that requests incremental updates at the `SL_DUMP_FPS` rate and
  keeps a persistent frame buffer in the same RGBA format the display stream and
  screenshots already use. Select the source with `SL_FRAME_SOURCE=vnc`,
  `screendump` or `adb`; on a software host (no KVM) with frames enabled, the
  default is now `vnc`. If VNC fails, the daemon falls back to QMP screendump
  and then adb screencap. The boot check has a new `frame_source` input.
- Fixed: the boot check finds a Termux bootstrap when the pinned URL is gone.
  Termux deletes its older bootstrap release tags, and run 65 hit a 404 on the
  pinned one, so no prefix was pushed and the ARM proof never ran. If the
  dispatch URL fails, the run now takes
  `releases/latest/download/bootstrap-aarch64.zip` from termux-packages.
- Fixed: the boot check now recovers the host adb link. When the guest goes
  "device offline", the app step reconnects the TCP link (adb disconnect plus
  adb connect, three tries) and only restarts the host adb server if that fails,
  then carries on with the install or the launch. Before, one offline link used
  up every install try and the run ended with no app data.
- Fixed: the software display path no longer starves the guest. A QEMU
  screendump runs inside the QEMU main loop and holds the guest (and the BQL)
  while it copies the frame, so the guest can stall and adbd drops. Boot checks
  58, 59, 60 and 61 all lost adb right after the first dump. The dump rate is
  now 5 fps by default (`SL_DUMP_FPS`, 1 to 60), the loop sleeps three times as
  long as the dump took (so dumps hold the guest at most 25% of the time), a
  failing dump is retried before the daemon falls back to adb screencap, and the
  log prints what the first dump cost in milliseconds. `SL_DUMP_FPS=0` turns
  frame capture off, for a boot check that shows whether the frame reads are
  what hurt the guest.
- Fixed: a guest that drops its adb link no longer skips the app step in the
  boot check. The Houdini check is a diagnosis step, so it allows failure and
  each of its adb calls gives up after 25 seconds instead of burning 15 minutes.
- Fixed: the app check keeps its own time budget (`STACKLINUX_APP_BUDGET_MINUTES`,
  45 in the boot check). The slow parts stop early, so the screenshot and the
  app state always land inside the step limit.
- Fixed: on a software host (no KVM) the display no longer starts the scrcpy
  video stream. The stream stalled within seconds, and the scrcpy jar push on
  restart wedged the adb link for the rest of the run (boot checks 55, 56, 57
  all lost adb right after the first stall). Frames now come straight from the
  QEMU frame buffer. A host with KVM keeps the video stream.
- Fixed: a stuck host adb server is now restarted. When the device stays
  offline after three reconnect tries, the daemon restarts the adb server and
  tries again, instead of logging "adb transport lost" forever.

- Fixed: on the software display path the guest was asked for an 800x600 screen
  while the frame buffer ran the 1024x768 VESA mode, so the guest did a mode
  set for a mode it did not have and could freeze on the boot logo. The guest
  now gets the same 1024x768 size as the frame buffer. The KVM path is
  unchanged.
- Fixed: a boot timeout no longer leaves the reason unknown. `daemon.out` keeps
  its last lines (stderr is flushed), and the daemon writes the last 600 bytes of
  the guest console to the instance log, so the step where the guest stopped is
  kept. The boot check uploads `data/daemon.log` too.
- Fixed: a dead adb link no longer stalls the whole session. Pushing the screen
  stream server used to wait up to 240 s per attempt, so a guest whose adb link
  was already bad kept the daemon busy for about 12 minutes and then lost the
  link for the rest of the run. Every push attempt now waits 90 s, and the
  display stream gives up after two failed restarts instead of three, so the
  display falls back to screen grabs quickly.
- Fixed: with no usable 3D driver the guest ran on a 16-bit VESA frame buffer
  while it drew 32-bit pixels, so the guest screen looked striped and every host
  readback of it was doubled. The software display path now uses plain std VGA
  and a 24-bit VESA mode, which gives the guest a 32-bit frame buffer.
- Changed: when the video stream is not usable, the daemon now reads the guest
  screen straight from QEMU over its control socket, as a raw picture on the
  host, before it falls back to in-guest `screencap`. The in-guest call costs
  seconds per frame on a host without KVM.
- Fixed: the display stream no longer falls back to slow screen grabs on a slow
  guest for a small hiccup. The stall check now waits four times the average
  frame gap (at least 5 s, at most 30 s) before it restarts the stream. A guest
  without KVM can take many seconds per frame, and the old fixed 5 s limit
  restarted a stream that was only slow.
- Fixed: the boot check now gives Termux its setup files from the host instead of
  the guest's slow network. Run 43 pushed the 36 MB bootstrap zip in 50 s, but
  the guest `tar` is toybox tar and read no gzip (`invalid tar format`), so the
  prefix never landed. The check unpacks the zip on the host, turns
  `SYMLINKS.txt` into real links, pushes one plain tar, extracts it as the app
  user, and proves the ARM layer with the pushed arm64 `bash` and its own
  `libhoudini` maps.
- Fixed: `scripts/install-houdini.sh` kept the image's own
  `/system/fake-libs{,64}/libart.so` stubs. Those belong to the image's other
  native bridge, and Houdini then refused to start
  (`Initialize library... failed(0x00010002)`), so every ARM library was refused
  by the linker. The installer now writes Houdini's own stubs and says what it
  replaced.
- Fixed: Houdini from ChromeOS checks the CPU for `GenuineIntel` and refuses to
  start when it sees another vendor (`Initialize library... failed(0x00010002)`),
  which is what a QEMU guest reports. The instance now gives the guest an Intel
  CPU model (`Skylake-Client`), so the check passes. `STACKLINUX_QEMU_CPU`
  overrides the model. Under KVM the host CPU is kept only on a real Intel host.
- Fixed: the old boot-time `/proc/cpuinfo` mount is gone. Houdini wants x86 host
  information there, and the mount showed it ARM data instead.
- Added: the daemon writes the full QEMU command line to
  `data/instances/<id>/qemu.cmd` and names the CPU model in the `starting qemu`
  log line, so you can see which CPU the guest got.
- Added: README section "When an ARM app still does not start", which names the
  `GenuineIntel` check, the `0x00010002` error, and how to check and override the
  CPU model with `STACKLINUX_QEMU_CPU`.
- Fixed: the app step could hang for its whole 30 minutes. `am start -W` waits
  for the first frame, and an app that dies on launch never answers it. The
  launch is now limited to 90 s, so the step always moves on.
- Added: the boot check saves the guest Houdini folders, the `/proc/cpuinfo`
  that processes see, the `fake-libs` sizes and `logs/app-houdini-log.txt`, so a
  refused ARM library comes with the reason Houdini gave.
- Fixed: the app step killed the live `logcat` before it launched the app, so a
  crash on start left no trace. The live log stays on through the launch now.
- Fixed: the app step launches the app with its resolved entry activity
  (`am start -W`) instead of only `monkey`, polls for the process for 60 s,
  retries the launch once, saves `ps -A`, the full activity dump and
  `app-logcat-all.txt`. When the app runs it saves its Houdini maps in
  `app-arm-proof.txt`.
- Fixed: the app step now marks the guest as set up, stops the setup apps and
  waits for the guest load to drop before it installs. A fresh data image was
  still busy and the kernel watchdog hit `system_server` under the install.
- Added: the app step keeps a live `logcat` from before the install, saves the
  full host-side memory and dmesg, and pulls `/data/tombstones`. The old
  `logcat -d` ran after the death and only showed the new `system_server`.
- Fixed: the install is tried 10 times, and each try waits for the package
  service to come back after a framework restart.

- Added: Boot check inputs `apk_url` and `apk_package`, and an "Install and launch an app (optional)" step. It downloads an APK (or an XAPK/APKS zip and installs its splits together), reads the package name from the APK when it is not given, launches the app, and saves the install output, the process id, the logcat and a screenshot. That is how a real ARM game is tested on the Android 9 + Houdini image.
- Fixed: the app step saved a single APK as `app/download`, and adb refused it
  ("filename doesn't end .apk or .apex"). It is copied to `app/app.apk` first.
- Fixed: Intel Houdini did not load even when the files were in the image. The
  guest ramdisk carries a `default.prop` that overrides `build.prop`, and the
  stock Android 9 ramdisk names its own bridge (`libnb.so`), so
  `ro.dalvik.vm.native.bridge` stayed on `libnb.so`. `scripts/install-houdini.sh`
  now takes `--ramdisk` (repeatable) and sets the bridge there too, using the new
  `scripts/patch-default-prop.py`. `setup.sh` passes the image ramdisk and the
  initrd. `--verify` checks the ramdisk, and a leftover
  `ro.enable.native.bridge.exec=0` line in `build.prop` is now replaced and
  refused by the check.
- Added: `scripts/test-patch-default-prop.sh` checks the ramdisk patch (replace,
  add, keep other values, wrong value, bad input) and runs in the smoke test.

- Added: Boot check inputs `cpus` and `mem_mb`, and a `qemu_cpu` figure in each
  wait line, so a slow guest can be told apart from a stuck one.

- Added: the Boot check saves a picture of the guest screen every two minutes
  (`scripts/qmp-screendump.py`, QEMU control socket). A guest that prints
  nothing on the serial console now leaves a visible boot stage in `logs/`.
- Fixed: images that never print a serial console prompt (Bliss OS 14) can now
  use adb. The image setup adds `service.adb.tcp.port=5555` to the guest
  `build.prop`, so the guest starts adb over TCP by itself.
- Added: `SL_EXTRA_APPEND` and `SL_CONSOLE_WAIT_MS` let a boot check add guest
  kernel parameters and cut the console wait. The Boot check workflow passes
  them as `extra_append` and `console_wait_minutes`.
- Added: the Boot check workflow takes an optional ARM translation step
  (`install_libndk`: empty, `verify` or `install`). It reads the guest API
  level, runs `scripts/install-libndk.sh --verify`, and installs libndk when
  asked. This checks the ARM layer on the Android 11 image.
- Fixed: the boot no longer fails when the guest prints no serial console prompt.
  Bliss OS 14 on a cloud runner (no KVM) reached the Android-x86 boot screen and
  then stayed quiet for 15 minutes. The console wait is now 30 minutes (Android 9
  on the same kind of runner needed up to 37), and if no prompt comes the boot
  goes on to the adb wait instead of stopping. The console is only needed for
  the guest network helper; a guest that brings its own network up can still
  connect.
- Fixed: the daemon gave the guest console prompt only ten minutes, so a newer
  Android image (Bliss OS 14, Android 11) failed on a slow machine with no KVM
  before it finished booting. It now waits as long as the boot limit allows,
  logs the bytes it has seen each minute, and records the last console output
  when it gives up, so a stuck boot is easy to read. A user shell prompt
  (`console:/ $`) is accepted too.
- Fixed: the console wait is now capped at 15 minutes, so a guest that never
  prints a console prompt no longer uses up the whole boot limit. The guest
  serial output goes to `data/instances/<id>/serial.log` (kept in the boot
  check logs). The kernel line also asks the guest to use the serial port as
  its Android console (`androidboot.console=ttyS0`), which Bliss OS needs.
- Fixed: the Boot check workflow now passes its `boot_minutes` value to the
  daemon, so the daemon and the job wait for the same time.

## v0.1.11-beta

- Fixed: the boot check skipped Houdini without a word when the dispatch sent
  `install_houdini=both` and `setup.sh` only accepted `1`. Any non-empty value
  other than `0`/`no`/`false`/`off`/`skip` now turns it on, a failed install is a
  hard error, and the boot check fails right after setup when libhoudini is
  missing from the image.
- Proven: an ARM64 app now installs and runs. Boot check run 38 on an Android 9
  image with Houdini installed Termux (`arm64-v8a`) and kept it alive: the
  package installed, `primaryCpuAbi=arm64-v8a`, the process stayed up, and
  Houdini loaded (`libhoudini.so`, `libtcb.so`). The guest reports
  `abilist64=x86_64,arm64-v8a`.

## v0.1.10-beta

- Fixed: the AppImage shipped an old copy of `libssl`, `libsystemd` and other
  base libraries, and put it in front of the system copies. On Ubuntu 24.04 and
  newer the app's own download step then failed with
  "version `OPENSSL_3.2.0' not found", because the host `curl` loaded the old
  `libssl`. The bundle now keeps only the libraries the host may not have
  (QEMU and X11 pieces), so host programs use host libraries again.
- New: a cloud check boots Android inside the released AppImage, so the file
  people download is tested, not only the tarball.
- Fixed: the tarball was built on the newest Ubuntu, so its binaries needed
  glibc 2.38 and would not start on Debian 12. The tarball is now built on
  Ubuntu 22.04, the same baseline as the AppImage (glibc 2.35).
- Changed: the GitHub workflows use `actions/checkout@v5` and
  `actions/upload-artifact@v5`, so CI no longer warns that Node.js 20 is
deprecated.
- Fixed: `install-libndk.sh --verify` now reads the guest Android version and
  fails with exit code 3 on Android 9 (API 29), because the Android 11 libndk
  bundle needs API 30 or newer and ARM apps such as Roblox will not run there.
  The installer prints the same warning before it changes a guest.
- New: `setup.sh` takes another Android image through `STACKLINUX_ISO_URL`,
  `STACKLINUX_ISO_SHA256`, `STACKLINUX_ISO_SIZE` and `STACKLINUX_ISO_NAME`, so
  an Android 11 image (API 30+) can be tested without editing the script. An
  image without `ramdisk.img` (Bliss OS has none) now installs instead of
  failing. The `Boot check` workflow takes the same values as inputs.

## v0.1.9-beta

- New: StackLinux also comes as one AppImage file. Download it, make it
  executable and run it. It holds QEMU, Xvfb and the X11 helpers, unpacks
  itself into `~/.local/share/stacklinux/appimage/` on the first run, and starts
  the launcher. The Android image (about 920 MB) is still a separate download.
  Without FUSE, run it with `--appimage-extract-and-run`.
- Fixed: the launcher looked for the viewer only in `build/`, so "open the
  game window" did nothing after `install.sh`, which put the viewer in `bin/`.
  It now finds the viewer in both places, and in the folder of the running app.
- Fixed: `install.sh` builds the viewer into `build/` and keeps a copy in
  `bin/`, so every script finds it.
- Fixed: the toolchain download always used Ubuntu 24.04 packages, which will
  not start on Ubuntu 22.04. It now takes the packages of the Ubuntu release it
  runs on.
- Fixed: the AppImage build now bundles every library QEMU and Xvfb need, and
  builds on Ubuntu 22.04, so the file runs on Debian 12 and newer.

## v0.1.8-beta

- The beta package now includes `CHANGELOG.md`, so you can read what changed
  in each version without looking at the commits.
- `check-release.sh` also checks that `CHANGELOG.md` has a section for the
  release the README points at, so a beta cannot ship without notes.
- CI packs the beta and runs its self test from the unpacked tarball, and
  `check-release.sh` keeps the README download honest.

## v0.1.7-beta

- `verify-beta.sh` warms up the display before it measures the frame rate,
  so the first slow frames do not skew the result.

## v0.1.6-beta

- The beta package now includes the sources its self test compiles. Before
  this, the package worked but its own check could not run.

## v0.1.5-beta

- The daemon writes bounded logs, and a new script collects a bug report
  with the logs and host details.
- Stale QEMU processes from an old instance are cleaned up on startup.

## v0.1.4-beta

- The daemon limits how many stream decoders run at the same time, so many
  instances do not eat all the CPU.

## v0.1.3-beta

- A QEMU boot now fails with a clear error when it runs past its overall
  time limit, instead of hanging.
- The `json.hpp` download retries and falls back to a second host.

## v0.1.2-beta

- The display stream recovers when ffmpeg exits or stalls. Before this, the
  window went black until the instance restarted.
- libndk: the QEMU system partition is writable and the native bridge is set
  in the ramdisk, so ARM apps can run on the Android 9 guest.
- `verify-beta.sh` takes `--cpus` and `--mem`. The defaults are 4 vCPU and
  4096 MB.
- Docs: ARM apps need an Android 11 guest for full support.

## v0.1.1-beta

- Display stream fix for ffmpeg 7.x: no `-fflags nobuffer`, and auto mode
  uses software decode. VAAPI is now opt-in.
- The daemon picks QEMU when Waydroid cannot start, instead of failing.
- New troubleshooting section in the README for slow display, backend and
  window problems.

## v0.1.0-beta

First public beta.

- QEMU backend: boot Android, start and stop instances, install an APK.
- Fast display: the daemon reads the scrcpy H.264 stream and the viewer
  blits it from shared memory. At 800x600 the stream runs at 79 to 80 fps
  and the viewer window at 48 to 53 fps.
- Every app can open in its own resizable desktop window, with saved size
  and position.
- Launcher: AndroidBox-inspired layout, smooth text, rounded cards, search,
  Start all and Stop all.
- Keymap editor inside the viewer, and desktop shortcuts for apps.
- ARM translation with libndk.
- One-command setup and APK install: `scripts/install.sh` and
  `scripts/add-app.sh`.
- `scripts/verify-beta.sh` checks a whole run in one command.
- Cloud boot check: the full path (install, boot, adb, scrcpy input, own
  window) passes on a runner with no KVM.
