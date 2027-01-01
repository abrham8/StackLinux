#!/bin/bash
# prune-toolchain-libs.sh - keep older bundled libraries from breaking the host.
#
# The bundled toolchain puts its library folder on LD_LIBRARY_PATH, so every
# program started after that loads the bundled copy instead of the host copy.
# For base libraries that is wrong: a jammy libssl.so.3 has no OPENSSL_3.2.0,
# so the host's own curl then fails on a newer system. Remove the base
# libraries from the bundle. Newer hosts have their own copy, and a bundled
# program that needs one finds the host copy through the default loader path.
#
# Half a chain is worse than none: a new host libgnutls.so.30 with the older
# bundled libhogweed.so.6 fails with "undefined symbol ... HOGWEED_6". So the
# whole crypto/TLS chain goes, and the host set stays together.
#
# Usage: bash scripts/prune-toolchain-libs.sh [SYS_PREFIX]
#   SYS_PREFIX defaults to ${STACKLINUX_SYS:-<root>/.toolchain/sys}

set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
SYS="${1:-${STACKLINUX_SYS:-$ROOT/.toolchain/sys}}"

[ -d "$SYS" ] || { echo "prune-toolchain-libs: no sys tree at $SYS"; exit 0; }

# Base libraries the host must own: crypto, TLS, init/system glue, compression,
# text and XML.
PRUNE=(
  libssl.so.*      libcrypto.so.*   libssl3.so
  libgnutls.so.*   libgcrypt.so.*   libgpg-error.so.*
  libhogweed.so.*  libnettle.so.*   libgmp.so.*
  libtasn1.so.*    libidn2.so.*     libunistring.so.*  libp11-kit.so.*
  libsystemd.so.*  libudev.so.*     libblkid.so.*    libmount.so.*
  # libselinux.so.1 stays in the bundle: the bundled coreutils (mkdir, chmod,
  # chown) link it, and Arch Linux has no libselinux package at all (only the
  # AUR). Debian and Fedora ship it, so the old packages listed it as a system
  # dependency and broke on Arch. A bundled copy makes every package the same.
  libacl.so.*      libattr.so.*     libcap.so.*
  libpcre2-8.so.*  libpcreposix.so.*
  libxml2.so.*     libzstd.so.*     liblz4.so.*
  libffi.so.*      libz.so.*
  libstdc++.so.*   libgcc_s.so.*
)

removed=0
for dir in "$SYS"/usr/lib/x86_64-linux-gnu "$SYS"/lib/x86_64-linux-gnu "$SYS"/usr/lib "$SYS"/lib; do
  [ -d "$dir" ] || continue
  for pattern in "${PRUNE[@]}"; do
    for file in "$dir"/$pattern; do
      [ -e "$file" ] || [ -L "$file" ] || continue
      rm -f "$file"
      removed=$((removed + 1))
    done
  done
done

# A pruned library can leave a symlink with no target behind.
for dir in "$SYS"/usr/lib/x86_64-linux-gnu "$SYS"/lib/x86_64-linux-gnu "$SYS"/usr/lib "$SYS"/lib; do
  [ -d "$dir" ] || continue
  find "$dir" -maxdepth 1 -xtype l -delete 2>/dev/null || true
done

printf 'prune-toolchain-libs: removed %s bundled base libraries from %s\n' "$removed" "$SYS"
