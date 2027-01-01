# StackLinux Snap (draft)

`snapcraft.yaml` is a draft Snap recipe for StackLinux. It takes the files from
the released `.deb` of the current beta, so it needs no rebuild of the app.

**Status: not built or tested yet.** Nobody has run `snapcraft` on this file.

## Build it

You need `snapcraft` (installed with `sudo snap install snapcraft --classic`):

```bash
cd snap
snapcraft pack
sudo snap install --classic --dangerous stacklinux_0.1.20-beta_amd64.snap
stacklinux
```

## What it does

1. It fetches `StackLinux-<version>-amd64.deb` from the GitHub release and
   unpacks it.
2. It moves the app tree from `opt/stacklinux` to `stacklinux` inside the snap.
3. It patches the launcher so it reads `$SNAP/stacklinux` and copies the tree
   to `$SNAP_USER_DATA/package` on first run.
4. It keeps the desktop entry and the icon.

## Why classic confinement

StackLinux runs QEMU. It needs `/dev/kvm`, an X11 window and APK files from the
home folder. The strict confinement interfaces do not give a bundled QEMU that.
Classic confinement needs a manual review before the Snap Store accepts it, so
the first step is a local `--dangerous` install, not a store upload.

## Update for a new beta

Change `version`, `source` and `source-checksum` in `snapcraft.yaml`. The url
and the SHA-256 of the `.deb` are in `README.md` under the download list.

## Open questions for a real snap

- Does the launcher find QEMU after the copy to `$SNAP_USER_DATA/package`? The
  tree carries `.toolchain/env.sh`, which sets the paths. Check it with
  `stacklinux host-check`.
- The daemon listens on `127.0.0.1:19400`. Inside a snap that is the host
  loopback, so the launcher and the daemon talk as usual.
- A store upload needs the classic review and a build on the Snap Store
  machines, which must fetch the `.deb` during the build.
