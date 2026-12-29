#!/usr/bin/env bash
# Guest app check for .github/workflows/boot-check.yml.
# The workflow step only calls this file: GitHub rejects a step run block
# longer than about 21000 characters ("Exceeded max expression length").
# Inputs come from the environment: APK_URL, APK_PACKAGE, BOOT_URL,
# STACKLINUX_APP_WAIT_MINUTES.
set -u
set -u
# The step has a 55 min limit, and a step that runs to its limit is killed
# before the screenshot and the app state are written. Keep a budget here
# too, so the slow parts stop early and the important logs always land.
STARTED="$(date +%s)"
BUDGET_MIN="${STACKLINUX_APP_BUDGET_MINUTES:-45}"
case "$BUDGET_MIN" in ''|*[!0-9]*) BUDGET_MIN=45 ;; esac
DEADLINE=$(( STARTED + BUDGET_MIN * 60 ))
budget_left() { echo $(( DEADLINE - $(date +%s) )); }
over_budget() { [ "$(date +%s)" -ge "$DEADLINE" ]; }
echo "time budget: ${BUDGET_MIN} min from $(date -u +%H:%M:%S)"
export PATH="$PWD/.toolchain/android-platform-tools/platform-tools:$PATH"
PORT="$(python3 -c 'import json; print(json.load(open("logs/instance-input.json"))["instance"]["adb_port"])' 2>/dev/null || echo 15557)"
SERIAL="127.0.0.1:$PORT"
adb connect "$SERIAL" >/dev/null 2>&1 || true
adb -s "$SERIAL" wait-for-device || true

# The host adb link can drop on a slow guest and stay "device offline"
# until the host side reconnects. The daemon owns the adb recovery sequence
# (reconnect offline, kill-server, start-server, connect, forward) and logs
# each step with the adb-recover: prefix. Use that same recovery here.
adb_state() { timeout 15 adb -s "$SERIAL" get-state 2>/dev/null | tr -d '\r'; }
adb_healthy() {
  [ "$(timeout 8 adb -s "$SERIAL" get-state 2>/dev/null | tr -d '\r')" = "device" ] || return 1
  timeout 8 adb -s "$SERIAL" shell true >/dev/null 2>&1
}
adb_recover() {
  mkdir -p logs
  echo "adb-recover: call daemon recovery for beta"
  local response=""
  response="$(curl -fsS -m 120 -X POST http://127.0.0.1:19400/api/instances/beta/adb-recover 2>&1)" || response=""
  echo "adb-recover: daemon response: ${response:-<none>}" | tee -a logs/adb-recover.txt
  if echo "$response" | grep -q '"ok":true'; then
    return 0
  fi
  echo "adb-recover: daemon recovery did not restore the link"
  return 1
}

# The guest framework can restart on a slow machine. Wait until the
# package service answers before an install, otherwise adb only says
# "Can't find service: package" and the run tells us nothing.
echo "--- host memory"
free -m || true
echo "--- waiting for the guest package service"
UP=no
for i in $(seq 1 36); do
  SVC="$(adb -s "$SERIAL" shell service check package 2>/dev/null | tr -d '\r')"
  BOOT="$(adb -s "$SERIAL" shell getprop sys.boot_completed 2>/dev/null | tr -d '\r')"
  echo "try $i: service=$SVC boot_completed=$BOOT"
  if echo "$SVC" | grep -q 'found'; then UP=yes; break; fi
  sleep 5
done
echo "framework_up=$UP" | tee logs/app-framework.txt
adb -s "$SERIAL" shell cat /proc/meminfo 2>/dev/null | head -5 | tee logs/app-meminfo-before.txt || true
adb -s "$SERIAL" shell dmesg 2>/dev/null | grep -iE 'oom|out of memory|watchdog|killed process' | tail -20 > logs/app-dmesg-before.txt || true
adb -s "$SERIAL" shell dmesg > logs/app-dmesg-before-full.txt 2>/dev/null || true

# The first boot of a fresh data image still runs setup, dexopt and
# index jobs. On a TCG guest that load can trip the kernel watchdog
# and Android then restarts system_server under the install. Mark the
# guest as set up, stop the setup apps, and wait until it is quiet.
echo "--- quieting the guest before the install"
adb -s "$SERIAL" shell settings put global device_provisioned 1 || true
adb -s "$SERIAL" shell settings put secure user_setup_complete 1 || true
adb -s "$SERIAL" shell pm disable-user --user 0 com.google.android.setupwizard || true
adb -s "$SERIAL" shell am force-stop com.google.android.setupwizard || true
adb -s "$SERIAL" shell am force-stop com.android.vending || true
adb -s "$SERIAL" shell am force-stop com.google.android.gms || true
adb -s "$SERIAL" shell settings put system screen_off_timeout 1800000 || true
echo "--- waiting for the guest to be idle"
for i in $(seq 1 30); do
  LOAD="$(adb -s "$SERIAL" shell cat /proc/loadavg 2>/dev/null | tr -d '\r')"
  ONE="$(echo "$LOAD" | awk '{print $1}')"
  echo "load try $i: $LOAD"
  if [ -n "$ONE" ] && awk "BEGIN{exit !($ONE < 3.0)}"; then break; fi
  sleep 10
done

# Keep a live log from here on. A logcat -d after the death only
# shows the new system_server and hides the line that killed it.
adb -s "$SERIAL" logcat -b all -v threadtime > logs/app-live-logcat.txt 2>&1 &
LOGCAT_PID=$!

mkdir -p app
echo "downloading $APK_URL"
if ! curl -fSL --retry 3 --retry-all-errors -o app/download "$APK_URL"; then
  echo "download failed: $APK_URL"
  exit 1
fi
ls -l app/download || true
file app/download || true

# An XAPK or APKS file is a zip of one base APK and its split APKs.
if unzip -l app/download >/dev/null 2>&1 && unzip -l app/download | grep -q '\.apk'; then
  echo "archive with APKs inside: installing them together"
  mkdir -p app/x
  (cd app/x && unzip -o -q ../download)
  APKS="$(find app/x -name '*.apk' | sort | tr '\n' ' ')"
  echo "apks: $APKS"
  for attempt in 1 2; do
    if ! adb_healthy; then
      echo "adb-recover: adb shell is gone before install-multiple; recovering once"
      adb_recover || true
    fi
    timeout 600 adb -s "$SERIAL" install-multiple -r -t $APKS 2>&1 | tee logs/app-install.txt || true
    if grep -qi '^Success' logs/app-install.txt; then break; fi
    if [ "$attempt" = 1 ] && ! over_budget; then adb_recover || true; fi
  done
else
  # adb only installs a file whose name ends in .apk
  cp app/download app/app.apk
  for i in $(seq 1 10); do
    echo "install try $i"
    if over_budget; then
      echo "time budget reached; no more install tries" | tee logs/app-install.txt
      break
    fi
    RECOVERED=0
    if ! adb_healthy; then
      echo "adb-recover: adb shell is gone before install try $i; recovering once"
      adb_recover || true
      RECOVERED=1
    fi
    timeout 600 adb -s "$SERIAL" install -r -t app/app.apk 2>&1 | tee "logs/app-install-$i.txt" || true
    cp "logs/app-install-$i.txt" logs/app-install.txt
    if grep -qi '^Success' logs/app-install.txt; then break; fi
    # "device offline" is a host-side link fault, not a guest fault. A timed
    # out or empty install gives the same signal, so recover on that too.
    if [ "$RECOVERED" = 0 ] && ! over_budget && { grep -qi 'offline' logs/app-install.txt || [ ! -s logs/app-install.txt ] || ! adb_healthy; }; then
      echo "adb-recover: install try $i lost the shell; recovering once"
      adb_recover || true
    fi
    SVC="$(adb -s "$SERIAL" shell service check package 2>/dev/null | tr -d '\r')"
    echo "package service after try $i: $SVC"
    # Let a restarted framework come back before the next try.
    n=0
    while [ $n -lt 12 ] && ! echo "$SVC" | grep -q 'found'; do
      sleep 10
      n=$((n + 1))
      SVC="$(adb -s "$SERIAL" shell service check package 2>/dev/null | tr -d '\r')"
      echo "  waiting for framework ($n): $SVC"
    done
    sleep 10
  done
fi
cat logs/app-install.txt || true
adb -s "$SERIAL" shell cat /proc/meminfo 2>/dev/null | head -5 > logs/app-meminfo-after.txt || true
adb -s "$SERIAL" shell dmesg 2>/dev/null | grep -iE 'oom|out of memory|watchdog|killed process' | tail -20 > logs/app-dmesg-after.txt || true
adb -s "$SERIAL" shell logcat -d -b crash 2>/dev/null | head -40 > logs/app-crash-buffer.txt || true

PKG="$APK_PACKAGE"
if [ -z "$PKG" ]; then
  BASE="$(find app -name '*.apk' | head -1)"
  PKG="$(python3 -c 'import re,sys; d=open(sys.argv[1],"rb").read(); c=[x.decode() for x in re.findall(rb"(?:[a-z][a-z0-9_]*\.){2,}[A-Za-z_][A-Za-z0-9_]*", d) if b"android" in x]; print(c[0] if c else "")' "$BASE" 2>/dev/null || true)"
fi
echo "package: ${PKG:-unknown}" | tee logs/app-package.txt
if [ -z "$PKG" ]; then
  echo "could not tell the package name; pass apk_package"
  adb -s "$SERIAL" shell pm list packages -3 | tee logs/app-packages.txt || true
  kill "$LOGCAT_PID" 2>/dev/null || true
  exit 1
fi

# Keep the live logcat running through the launch, so a crash on
# start lands in logs/app-live-logcat.txt. Launch the way the
# launcher does: resolve the entry activity, then am start.
PRE_LAUNCH_STATE="$(adb_state)"
if [ "$PRE_LAUNCH_STATE" != "device" ]; then
  echo "adb state before launch: ${PRE_LAUNCH_STATE:-none}, recovering"
  adb_recover || true
fi
COMP="$(adb -s "$SERIAL" shell cmd package resolve-activity --brief "$PKG" 2>/dev/null | tr -d '\r' | tail -1)"
echo "launcher component: $COMP" | tee logs/app-launch.txt
# The pid of the app, or an empty string. Termux installed as an arm64-v8a
# APK runs through Houdini, and in run 121 `pidof` and `ps -A` both returned
# nothing while the process was up and drawing, so ask the activity manager
# as a last resort.
app_pid() {
  local p
  p="$(adb -s "$SERIAL" shell pidof "$PKG" 2>/dev/null | tr -d '\r')"
  if [ -z "$p" ]; then
    p="$(adb -s "$SERIAL" shell ps -A -o PID,NAME 2>/dev/null | tr -d '\r' | awk -v pkg="$PKG" '$2 == pkg { print $1; exit }')"
  fi
  if [ -z "$p" ]; then
    p="$(adb -s "$SERIAL" shell dumpsys activity processes 2>/dev/null | tr -d '\r' | grep -o "[0-9][0-9]*:$PKG/" | head -1 | cut -d: -f1)"
  fi
  printf '%s' "$p"
}

: > logs/app-pid.txt
for try in 1 2; do
  echo "launch try $try" | tee -a logs/app-launch.txt
  # am start -W waits for the first frame. An app that dies during
  # launch never reports back, so the command hung for 30 minutes and
  # the run failed on the step timeout instead of on the app.
  if echo "$COMP" | grep -q '/'; then
    timeout 90 adb -s "$SERIAL" shell am start -W -n "$COMP" 2>&1 | tee -a logs/app-launch.txt || echo "am start timed out or failed" | tee -a logs/app-launch.txt
  else
    timeout 90 adb -s "$SERIAL" shell monkey -p "$PKG" -c android.intent.category.LAUNCHER 1 2>&1 | tee -a logs/app-launch.txt || echo "monkey timed out or failed" | tee -a logs/app-launch.txt
  fi
  PID=""
  for i in $(seq 1 12); do
    sleep 5
    PID="$(app_pid)"
    echo "pid poll $i: ${PID:-none}" | tee -a logs/app-launch.txt
    if [ -n "$PID" ]; then break; fi
  done
  echo "$PID" > logs/app-pid.txt
  if [ -n "$PID" ]; then break; fi
  echo "no process after launch try $try" >> logs/app-launch.txt
done
echo "pid: $(cat logs/app-pid.txt)"
# Why an ARM library can be refused: record the guest's ABI view.
adb -s "$SERIAL" shell "getprop | grep -iE 'isa|native.bridge|abilist'" > logs/app-abi.txt 2>/dev/null || true
adb -s "$SERIAL" shell dumpsys package "$PKG" 2>/dev/null | grep -iE 'primaryCpuAbi|secondaryCpuAbi|codePath|legacyNativeLibraryDir|nativeLibraryDir' >> logs/app-abi.txt || true
adb -s "$SERIAL" shell ls -l "/data/app/$(adb -s "$SERIAL" shell pm path "$PKG" 2>/dev/null | tr -d '\r' | sed -n 's#package:\(.*\)/base.apk#\1#p')/lib" >> logs/app-abi.txt 2>/dev/null || true
cat logs/app-abi.txt || true
# A pid that dies seconds later is not a running app.
if [ -s logs/app-pid.txt ]; then
  for i in 1 2 3 4; do
    sleep 3
    NOW="$(app_pid)"
    echo "alive check $i: ${NOW:-none}" | tee -a logs/app-launch.txt
    if [ -z "$NOW" ]; then break; fi
  done
fi
adb -s "$SERIAL" shell ps -A 2>/dev/null > logs/app-ps.txt || true
grep -i "${PKG}" logs/app-ps.txt | tee -a logs/app-launch.txt || true
adb -s "$SERIAL" shell dumpsys activity activities > logs/app-activity.txt 2>/dev/null || true
# Proof that the app process runs through the ARM layer. Do it now,
# before any waiting: the app's own libraries load at startup, so the
# proof does not need the app to be set up first. /proc/<pid>/maps of
# another app is not readable by the shell user, so ask as the app's
# own user (the debug APK allows run-as).
APID="$(cat logs/app-pid.txt)"
# A shell-user read of /proc/<app pid>/maps gives nothing (permission
# denied), and a run-as sh says nothing about the ARM layer. The real
# proof comes later, on the pushed arm64 bash. Only record the app pid
# here, so the log has no empty sections.
{
  echo "=== app pid at launch: ${APID:-none}"
} | tee logs/app-arm-proof.txt || true
# Termux downloads its bootstrap inside the guest, and on a guest with
# no KVM that download is very slow (56 KB after 25 min in run 42).
# Take the same zip on the host and push it into the app instead, so
# the shell is ready in a minute.
BOOT_URL="$BOOT_URL"
PREFIX_OK=no
if [ "$PKG" = "com.termux" ] && [ -n "$BOOT_URL" ] && ! over_budget; then
  echo "pushing the termux bootstrap from the host" | tee -a logs/app-bootstrap.txt
  # Termux deletes its older bootstrap release tags, so a pinned URL can
  # turn into a 404 days later (run 65). Keep "latest" as a fallback.
  BOOT_FALLBACK="https://github.com/termux/termux-packages/releases/latest/download/bootstrap-aarch64.zip"
  if ! timeout 300 curl -fsSL "$BOOT_URL" -o /tmp/termux-bootstrap.zip; then
    echo "bootstrap URL failed, trying $BOOT_FALLBACK" | tee -a logs/app-bootstrap.txt
    if timeout 300 curl -fsSL "$BOOT_FALLBACK" -o /tmp/termux-bootstrap.zip; then
      BOOT_URL="$BOOT_FALLBACK"
      echo "bootstrap from the latest termux release" | tee -a logs/app-bootstrap.txt
    fi
  fi
  if [ -s /tmp/termux-bootstrap.zip ]; then
    ls -l /tmp/termux-bootstrap.zip | tee -a logs/app-bootstrap.txt
    # The zip holds the Termux prefix itself (bin, usr, var and
    # SYMLINKS.txt). The guest tar is toybox tar and reads no gzip
    # and no zip, so unpack here and push one plain tar. The guest tar
    # may not create links either, so the tar holds only real files
    # and folders and the links are made in the guest with ln -s.
    rm -rf /tmp/prefix && mkdir -p /tmp/prefix
    unzip -q /tmp/termux-bootstrap.zip -d /tmp/prefix 2>&1 | tee -a logs/app-bootstrap.txt || true
    : > /tmp/prefix-links.txt
    LINKS=0
    if [ -f /tmp/prefix/SYMLINKS.txt ]; then
      while IFS= read -r line; do
        T="${line%%←*}"
        N="${line#*←}"
        N="${N#./}"
        [ -n "$N" ] || continue
        mkdir -p "$(dirname "/tmp/prefix/$N")"
        printf './%s←%s\n' "$N" "$T" >> /tmp/prefix-links.txt
        LINKS=$((LINKS + 1))
      done < /tmp/prefix/SYMLINKS.txt
    fi
    echo "symlinks listed: $LINKS" | tee -a logs/app-bootstrap.txt
    ls /tmp/prefix/bin/bash 2>&1 | tee -a logs/app-bootstrap.txt || true
    # --no-recursion is required: find already lists every path, and
    # without it tar walks each listed folder again, so every file
    # lands in the archive several times and the extra copies are
    # stored as hard links that point at themselves. The guest tar
    # then fails on them (`can't link x -> x`).
    ( cd /tmp/prefix && find . \( -type f -o -type d \) -print | tar --no-recursion -cf /tmp/termux-prefix.tar -T - ) 2>&1 | tee -a logs/app-bootstrap.txt || true
    ls -l /tmp/termux-prefix.tar /tmp/prefix-links.txt | tee -a logs/app-bootstrap.txt || true
    # One script does the whole unpack as the app user. Passing the
    # commands through `run-as ... sh -c '...'` does not work: the
    # device shell re-splits the words, so only the first command runs.
    cat > /tmp/unpack-prefix.sh <<'UNPACK'
#!/system/bin/sh
cd /data/data/com.termux/files || exit 1
rm -rf usr
mkdir -p usr
cd usr || exit 1
# The tar holds the host owner (uid 1001) and the guest tar tries to
# chown every entry to it. As the app user that chown is refused, so
# tar prints one error per file and exits 2 even though the files
# landed (run 47: 120M on disk, bin/bash there). Do not stop on the
# exit code. Use --no-same-owner when the tar knows it, then fall back
# to a plain extract, and judge only by what is on disk.
tar xf /data/local/tmp/termux-prefix.tar --no-same-owner >/dev/null 2>&1 || true
if [ ! -f /data/data/com.termux/files/usr/bin/login ]; then
  tar xf /data/local/tmp/termux-prefix.tar 2>&1 | tail -3
fi
echo "files unpacked: $(find . -type f | wc -l)"
if [ -f /data/local/tmp/termux-prefix-links.txt ]; then
  n=0
  while IFS= read -r line; do
    N="${line%%←*}"
    T="${line#*←}"
    [ -n "$N" ] || continue
    ln -sfn "$T" "$N"
    n=$((n + 1))
  done < /data/local/tmp/termux-prefix-links.txt
  echo "links made: $n"
fi
ls -l bin/login bin/bash bin/sh 2>&1
test -x /data/data/com.termux/files/usr/bin/bash && [ -f /data/data/com.termux/files/usr/bin/login ] && echo PREFIX_READY
UNPACK
    adb -s "$SERIAL" shell am force-stop com.termux >/dev/null 2>&1 || true
    sleep 2
    if timeout 600 adb -s "$SERIAL" push /tmp/termux-prefix.tar /data/local/tmp/termux-prefix.tar 2>&1 | tee -a logs/app-bootstrap.txt; then
      # Push each file to its exact name: `adb push a b dir/` keeps
      # the source names, so the links list arrived as
      # /data/local/tmp/prefix-links.txt and the script found nothing.
      timeout 60 adb -s "$SERIAL" push /tmp/unpack-prefix.sh /data/local/tmp/unpack-prefix.sh 2>&1 | tee -a logs/app-bootstrap.txt || true
      timeout 60 adb -s "$SERIAL" push /tmp/prefix-links.txt /data/local/tmp/termux-prefix-links.txt 2>&1 | tee -a logs/app-bootstrap.txt || true
      timeout 60 adb -s "$SERIAL" shell chmod 644 /data/local/tmp/termux-prefix.tar /data/local/tmp/unpack-prefix.sh /data/local/tmp/termux-prefix-links.txt 2>&1 | tee -a logs/app-bootstrap.txt || true
      echo "unpacking as the app user" | tee -a logs/app-bootstrap.txt
      timeout 900 adb -s "$SERIAL" shell run-as com.termux sh /data/local/tmp/unpack-prefix.sh 2>&1 | tail -20 | tee -a logs/app-bootstrap.txt || true
    fi
  else
    echo "could not download the bootstrap from $BOOT_URL" | tee -a logs/app-bootstrap.txt
  fi
  # bin/sh is one of the links the unpack makes, so this also proves the
  # link step ran (a bare bash is there but unusable without the links).
  if timeout 60 adb -s "$SERIAL" shell run-as com.termux test -x /data/data/com.termux/files/usr/bin/sh 2>/dev/null; then
    echo "termux prefix ready from the pushed bootstrap" | tee -a logs/app-bootstrap.txt
    PREFIX_OK=yes
    # The real ARM proof: run the arm64 bash from the prefix as the
    # app's own user and look at that process's maps. A toybox sh run
    # through run-as says nothing about the ARM layer.
    # Run only bash builtins here. In run 48 the proof said bash-ok and
    # then failed on uname and grep with "libaeabi_map.so has unexpected
    # e_machine", because the app's first run was still installing
    # coreutils while the proof ran. Use $MACHTYPE for the machine type
    # and read the maps file with a builtin loop, and retry bash while
    # the first run setup is still busy.
    cat > /tmp/armproof.sh <<'ARMPROOF'
#!/system/bin/sh
# Run 50: count any houdini map, not just libhoudini.
# The prefix is /data/data/com.termux/files/usr, so name it in full.
# Run 49 cd'd to .../files and then ran ./bin/bash, which is not there.
PREFIX=/data/data/com.termux/files/usr
export PREFIX
cd "$PREFIX" || exit 1
BASH="$PREFIX/bin/bash"
ls -l "$BASH"
i=1
while [ $i -le 6 ]; do
  if "$BASH" -c 'echo bash-ok; echo machtype: ${MACHTYPE:-none}; echo hosttype: ${HOSTTYPE:-none}'; then
    break
  fi
  echo "bash try $i failed"
  i=$((i + 1))
  sleep 20
done
# In run 50 the count was 0 only because it matched libhoudini. The
# audit log shows the ARM bash started through /system/bin/houdini64,
# so match any houdini file and show the first five map lines.
"$BASH" -c 'n=0; s=0; while IFS= read -r l; do case "$l" in *houdini*) n=$((n + 1)); if [ $s -lt 5 ]; then echo "$l"; s=$((s + 1)); fi;; esac; done < /proc/self/maps; echo houdini_in_bash: $n'
ARMPROOF
    adb -s "$SERIAL" push /tmp/armproof.sh /data/local/tmp/armproof.sh >/dev/null 2>&1 || true
    echo "=== arm bash proof" >> logs/app-arm-proof.txt
    timeout 120 adb -s "$SERIAL" shell run-as com.termux sh /data/local/tmp/armproof.sh 2>&1 | tee -a logs/app-arm-proof.txt || true
  fi
  echo "prefix size:" | tee -a logs/app-bootstrap.txt || true
  timeout 60 adb -s "$SERIAL" shell run-as com.termux du -sh /data/data/com.termux/files 2>&1 | tee -a logs/app-bootstrap.txt || true
  # Start the app again so it opens a shell on the prefix that is there.
  adb -s "$SERIAL" shell am force-stop com.termux >/dev/null 2>&1 || true
  sleep 3
  timeout 90 adb -s "$SERIAL" shell am start -n "$COMP" >/dev/null 2>&1 || true
  sleep 10
  # Let the app's first run finish, then prove the ARM shell again on
  # a quiet device, with coreutils fully installed this time.
  sleep 45
  echo "=== arm bash proof after relaunch" >> logs/app-arm-proof.txt
  timeout 180 adb -s "$SERIAL" shell run-as com.termux sh /data/local/tmp/armproof.sh 2>&1 | tee -a logs/app-arm-proof.txt || true
fi
# The cloud runner has no GPU, so the first frame can take a while and
# screencap can come back all black. Wait as long as the dispatch asks,
# then take up to 8 shots 20 s apart and keep the brightest one.
# A guest with no default home app puts the "Select a Home app"
# dialog on top of the app window, and the shots then show the
# chooser instead of the app. Pick a home app when the image has one.
HOME_COMP="$(adb -s "$SERIAL" shell cmd package resolve-activity --brief -a android.intent.action.MAIN -c android.intent.category.HOME 2>/dev/null | tr -d '\r' | tail -1)"
echo "home component: ${HOME_COMP:-none}" | tee -a logs/app-bootstrap.txt
# The resolver is not a home app and set-home-activity refuses it
# ("cannot be home on user 0"), so only set a real component.
if echo "$HOME_COMP" | grep -q '/' && ! echo "$HOME_COMP" | grep -q 'ResolverActivity'; then
  timeout 60 adb -s "$SERIAL" shell cmd package set-home-activity "$HOME_COMP" 2>&1 | tee -a logs/app-bootstrap.txt || true
fi
WAIT_MIN="${STACKLINUX_APP_WAIT_MINUTES:-0}"
case "$WAIT_MIN" in ''|*[!0-9]*) WAIT_MIN=0 ;; esac
if [ "$PREFIX_OK" = yes ]; then WAIT_MIN=0; fi
LEFT_MIN=$(( $(budget_left) / 60 ))
if [ "$LEFT_MIN" -lt "$WAIT_MIN" ]; then
  echo "budget: waiting $LEFT_MIN min instead of $WAIT_MIN"
  WAIT_MIN="$LEFT_MIN"
fi
if [ "$WAIT_MIN" -gt 0 ]; then
  echo "waiting up to $WAIT_MIN min for the app to draw and for the first run setup to end"
  # Termux finishes its bootstrap after the window is up, and the
  # prefix appears only when it is done. Poll for it, and also keep
  # polling until the screen is lit, so a slow guest is not cut short.
  WAIT_END=$(( $(date +%s) + WAIT_MIN * 60 ))
  # The shell user cannot read the app's private data, so every
  # /data/data check came back "Permission denied" even when the
  # prefix was there. The debug APK allows run-as, so ask as the
  # app's own user instead.
  while [ "$(date +%s)" -lt "$WAIT_END" ]; do
    if adb -s "$SERIAL" shell run-as com.termux test -x /data/data/com.termux/files/usr/bin/bash 2>/dev/null; then
      echo "termux prefix ready" | tee -a logs/app-bootstrap.txt
      break
    fi
    FOCUS="$(adb -s "$SERIAL" shell dumpsys window 2>/dev/null | tr -d '\r' | sed -n 's/.*mCurrentFocus=//p' | head -1)"
    echo "waiting: no termux prefix yet $(date -u +%H:%M:%S) focus=${FOCUS:-none}" >> logs/app-bootstrap.txt
    if ! echo "$FOCUS" | grep -q "$PKG"; then
      adb -s "$SERIAL" shell input keyevent KEYCODE_BACK >/dev/null 2>&1 || true
      timeout 60 adb -s "$SERIAL" shell am start -n "$COMP" >/dev/null 2>&1 || true
    fi
    sleep 20
  done
  adb -s "$SERIAL" shell run-as com.termux ls -l /data/data/com.termux/files/usr/bin/bash 2>&1 | tee -a logs/app-bootstrap.txt || true
  adb -s "$SERIAL" shell run-as com.termux du -sh files 2>&1 | tee -a logs/app-bootstrap.txt || true
fi
BEST=0
SHOT_START=$(date +%s)
for shot in 1 2 3 4 5 6 7 8; do
  # Keep the whole step inside its own time limit even when the guest
  # is slow: 20 s between shots and at most 8 shots.
  if [ $(( $(date +%s) - SHOT_START )) -ge 300 ]; then
    echo "stopping the shots after 5 min" | tee -a logs/app-screen.txt
    break
  fi
  sleep 20
  # Keep the app on top: a dialog or the launcher can take the focus
  # while the bootstrap runs, and the shot would show that instead.
  FOCUS="$(adb -s "$SERIAL" shell dumpsys window 2>/dev/null | tr -d '\r' | sed -n 's/.*mCurrentFocus=//p' | head -1)"
  if ! echo "$FOCUS" | grep -q "$PKG"; then
    echo "shot $shot: focus was ${FOCUS:-none}, re-showing the app" >> logs/app-bootstrap.txt
    adb -s "$SERIAL" shell input keyevent KEYCODE_BACK >/dev/null 2>&1 || true
    timeout 60 adb -s "$SERIAL" shell am start -n "$COMP" >/dev/null 2>&1 || true
    sleep 5
  fi
  # screencap can hang on a loaded guest, so bound every call.
  if timeout 90 adb -s "$SERIAL" exec-out screencap -p > "logs/app-screen-${shot}.png" 2>/dev/null && [ -s "logs/app-screen-${shot}.png" ]; then
    MEAN="$(convert "logs/app-screen-${shot}.png" -colorspace Gray -format '%[fx:mean]' info: 2>/dev/null || echo 0)"
    echo "app screen shot $shot mean brightness: $MEAN" | tee -a logs/app-screen.txt
    if awk -v a="$MEAN" -v b="$BEST" 'BEGIN{exit !(a>b)}'; then
      BEST="$MEAN"
      cp "logs/app-screen-${shot}.png" logs/app-screen.png
    fi
    # A lit screen means the app drew; no need for the rest.
    if awk -v a="$MEAN" 'BEGIN{exit !(a>0.45)}'; then
      echo "screen is lit at shot $shot; stopping early" | tee -a logs/app-screen.txt
      break
    fi
  else
    echo "app screen shot $shot failed"
  fi
done
echo "best app screen brightness: $BEST"
# A lit screen means the app drew, so stop early next time.
# A full logcat dump on a slow guest can run for minutes, so every
# dump is bounded. The live capture already holds the whole run.
if [ "$(budget_left)" -gt 180 ]; then
  timeout 240 adb -s "$SERIAL" shell logcat -d -t 4000 2>/dev/null | grep -iE "$PKG|UnsatisfiedLink|nativebridge|FATAL EXCEPTION|beginning of crash|AndroidRuntime" | tail -120 > logs/app-logcat.txt || true
  cat logs/app-logcat.txt || true
  # Houdini says why it does or does not start in these lines.
  timeout 240 adb -s "$SERIAL" shell logcat -d -t 4000 2>/dev/null | grep -iE "houdini|nativebridge|binfmt" | tail -80 > logs/app-houdini-log.txt || true
  cat logs/app-houdini-log.txt || true
fi
kill "$LOGCAT_PID" 2>/dev/null || true
if [ "$(budget_left)" -gt 120 ]; then
  timeout 240 adb -s "$SERIAL" shell dmesg 2>/dev/null | tail -400 > logs/app-dmesg-after-full.txt || true
fi
adb -s "$SERIAL" shell ls -l /data/tombstones > logs/app-tombstones.txt 2>/dev/null || true
for t in $(adb -s "$SERIAL" shell ls /data/tombstones 2>/dev/null | tr -d '\r' | tail -3); do
  echo "=== $t ===" >> logs/app-tombstones.txt
  adb -s "$SERIAL" shell cat "/data/tombstones/$t" >> logs/app-tombstones.txt 2>/dev/null || true
done
grep -q "$PKG" logs/app-ps.txt 2>/dev/null && APP_UP=yes || APP_UP=no
if [ ! -s logs/app-pid.txt ] || [ "$APP_UP" = no ]; then
  tail -300 logs/app-live-logcat.txt > logs/app-logcat-all.txt 2>/dev/null || true
  adb -s "$SERIAL" shell dmesg 2>/dev/null | tail -60 > logs/app-dmesg.txt || true
  echo "the app is not running after the launch tries; see logs/app-logcat-all.txt"
  grep -iE 'watchdog|system_server|Fatal signal|lowmemorykiller' logs/app-logcat-all.txt | tail -20 || true
  grep -iE 'FATAL EXCEPTION|UnsatisfiedLinkError|has died' logs/app-logcat-all.txt | tail -20 || true
  grep -iE 'FATAL EXCEPTION|UnsatisfiedLinkError|has died' logs/app-logcat-full.txt 2>/dev/null | tail -20 || true
  grep -iE 'houdini|nativebridge' logs/app-logcat-full.txt 2>/dev/null | tail -20 || true
  exit 1
fi
echo "the app is running" | tee -a logs/app-launch.txt
