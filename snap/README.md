# StackLinux Snap

`snapcraft.yaml` is the Snap recipe for StackLinux. It takes the files from the released `.deb` of the current beta, so it needs
no rebuild of the app. The `.deb` download is checked against its `sha256`.

For a new beta, run `bash scripts/bump-package-pins.sh <tag>` from the repo
root. It writes the url and the SHA-256 in both `snapcraft.yaml` and the
Flatpak manifest, then runs the two recipe checks.

The package is not published yet. It is built locally or in the
`packages-extra.yml` workflow.

## Build it

You need `snapcraft` (installed with `sudo snap install snapcraft --classic`):

```bash
snapcraft pack --destructive-mode
sudo snap install --classic --dangerous stacklinux_0.1.20-beta_amd64.snap
stacklinux
```

## What it does

1. It fetches `StackLinux-<version>-amd64.deb` from the GitHub release and
   checks the SHA-256.
2. It moves the app tree from `opt/stacklinux` to `stacklinux` inside the snap.
3. It patches the wrapper so it reads `$SNAP/stacklinux` and copies the tree
   to `$SNAP_USER_DATA/package` on first run.
4. It keeps the desktop entry and the icon.

## Why classic confinement

StackLinux runs QEMU. It needs `/dev/kvm`, an X11 window and APK files from the
home folder. The strict confinement interfaces do not give a bundled QEMU that.
Classic confinement needs a manual review before the Snap Store accepts it, so
the first step is a local `--dangerous` install, not a store upload.

## Update for a new beta

Run this from the repo root, with the tag of the new beta:

```bash
bash scripts/bump-package-pins.sh v0.1.25-beta
```

It writes `version`, `source` and `source-checksum` in `snapcraft.yaml`, writes
the same url and SHA-256 into the Flatpak manifest, and then runs
`scripts/test-snap.sh` and `scripts/test-flatpak.sh`. Add `--dry-run` to see the
edits first. The url and the SHA-256 of the `.deb` are also in `README.md` under
the download list.

## Open questions for a real snap

- Does the launcher find QEMU after the copy to `$SNAP_USER_DATA/package`? The
  tree carries `.toolchain/env.sh`, which sets the paths. Check it with
  `stacklinux host-check`.
- The daemon listens on `127.0.0.1:19400`. Inside a classic snap that is the
  host loopback, so the launcher and the daemon talk as usual.
- A store upload needs the classic review and a build on the Snap Store
  machines, which must fetch the `.deb` during the build.
