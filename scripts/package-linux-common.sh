#!/bin/bash
# package-linux-common.sh - helpers shared by the Linux package scripts.
#
# Sourced by package-deb.sh, package-rpm.sh and package-arch.sh. It holds the
# version rule, the /usr/bin/stacklinux launcher and the desktop entry, so all
# three packages behave the same.

# The version comes from the first "## vX" heading in CHANGELOG.md, the same
# rule scripts/package-appimage.sh uses.
linux_version() {
  local root="$1" version
  version="$(sed -n 's/^## v\([^ ]*\).*/v\1/p' "$root/CHANGELOG.md" 2>/dev/null | head -1)"
  [ -n "$version" ] || version="v$(date +%Y%m%d)"
  printf '%s\n' "$version"
}

# A package version without the leading "v" and with "~" in place of "-",
# which is what dpkg and rpm sort correctly for a beta.
linux_plain_version() {
  printf '%s\n' "${1#v}" | tr '-' '~'
}

# The Android image must stay out of every package: the app downloads it on
# first use, like the AppImage and the tarball.
linux_refuse_image() {
  local tree="$1"
  if [ -e "$tree/data/system/sysdisk.img" ]; then
    printf '[package] FAIL: the staged tree holds the Android image; drop data/system before packing\n' >&2
    exit 1
  fi
}

# Write the launcher. It does what the AppImage AppRun does: on first run it
# copies /opt/stacklinux to a folder the user can write, then runs from there.
# /opt/stacklinux belongs to root, and the app writes logs and data next to
# the scripts.
write_stacklinux_launcher() {
  local out="$1" version="$2"
  mkdir -p "$(dirname "$out")"
  cat > "$out" <<EOF
#!/bin/bash
# StackLinux package entry point. /opt/stacklinux is read-only for the user,
# so the real files are copied to the user data folder on first run.
set -e
APP="/opt/stacklinux"
VERSION="$version"
DATA="\${STACKLINUX_PKG_DIR:-\${XDG_DATA_HOME:-\$HOME/.local/share}/stacklinux/package/\$VERSION}"
if [ ! -f "\$DATA/.ready" ]; then
  echo "StackLinux \$VERSION: first run, copying into \$DATA ..."
  rm -rf "\$DATA.tmp"
  mkdir -p "\$DATA.tmp"
  cp -a "\$APP/." "\$DATA.tmp/"
  rm -rf "\$DATA"
  mv "\$DATA.tmp" "\$DATA"
  : > "\$DATA/.ready"
fi
cd "\$DATA"
# shellcheck disable=SC1091
[ -f "\$DATA/.toolchain/env.sh" ] && . "\$DATA/.toolchain/env.sh"
mkdir -p "\$DATA/logs" "\$DATA/data"
export SL_HOME="\${SL_HOME:-\$DATA/data}"

CMD="\${1:-launcher}"
case "\$CMD" in
  daemon)
    shift
    exec bash bin/stacklinuxd --port "\${SL_PORT:-19400}" --home "\$SL_HOME" "\$@"
    ;;
  verify)
    shift
    exec bash scripts/verify-beta.sh "\$@"
    ;;
  host-check)
    shift
    exec bash scripts/check-host.sh "\$@"
    ;;
  shell)
    shift
    exec "\$@"
    ;;
  launcher)
    shift
    if ! curl -fsS -m 2 "http://127.0.0.1:\${SL_PORT:-19400}/api/status" >/dev/null 2>&1; then
      STACKLINUXD_BIN="\$DATA/build/stacklinuxd" nohup bash bin/stacklinuxd --port "\${SL_PORT:-19400}" --home "\$SL_HOME" \\
        >> "\$DATA/logs/daemon.out" 2>&1 &
      for i in \$(seq 1 20); do
        curl -fsS -m 1 "http://127.0.0.1:\${SL_PORT:-19400}/api/status" >/dev/null 2>&1 && break
        sleep 0.5
      done
    fi
    exec build/stacklinux-launcher "\$@"
    ;;
  *)
    echo "usage: \$0 [launcher | daemon | verify | host-check | shell CMD ...]" >&2
    exit 2
    ;;
esac
EOF
  chmod 755 "$out"
}

write_stacklinux_desktop() {
  local out="$1"
  mkdir -p "$(dirname "$out")"
  cat > "$out" <<'EOF'
[Desktop Entry]
Type=Application
Name=StackLinux
Comment=Android games and apps on your Linux desktop
Exec=stacklinux
Icon=stacklinux
Terminal=false
Categories=Game;Emulator;
EOF
}
