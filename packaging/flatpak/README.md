# StackLinux Flatpak

`io.github.abrham8.StackLinux.yml` is the Flatpak manifest for StackLinux.
It takes the files from the released `.deb` of the current beta, so it needs
no rebuild of the app. The `.deb` download is checked against its `sha256`.

For a new beta, run `bash scripts/bump-package-pins.sh <tag>` from the repo
root. It writes the url and the SHA-256 in both this manifest and
`snap/snapcraft.yaml`, then runs the two recipe checks.

The package is not published yet. It is built locally or in the
`packages-extra.yml` workflow.

## Build it

You need `flatpak-builder` and the `org.freedesktop.Platform` and
`org.freedesktop.Sdk` 24.08 runtimes (from Flathub):

```bash
flatpak-builder --disable-rofiles-fuse --repo=/tmp/repo --force-clean \
  /tmp/build packaging/flatpak/io.github.abrham8.StackLinux.yml
flatpak build-bundle /tmp/repo stacklinux.flatpak io.github.abrham8.StackLinux
flatpak install --user stacklinux.flatpak
flatpak run io.github.abrham8.StackLinux
```

## What it does

1. It fetches `StackLinux-<version>-amd64.deb` from the GitHub release and
   checks the SHA-256.
2. It unpacks the app tree into `/app/stacklinux`.
3. It installs the launcher as `/app/bin/stacklinux` and points it at
   `/app/stacklinux`, because `/opt/stacklinux` is where the `.deb` puts it.
   The launcher binary stays in the app tree.
4. It installs the desktop entry and the icon under the app id
   `io.github.abrham8.StackLinux`.

The Android image is not in the package. The app downloads it on first run,
the same as every other package.

## Update for a new beta

Change two lines in the manifest: the `url` and the `sha256` of the `.deb`.
Both are in `README.md` under the download list.

## Notes for a real package

- `--device=all` lets QEMU open `/dev/kvm` when the host allows it. Without it
  QEMU runs in software.
- The launcher listens on `127.0.0.1:19400`. That is inside the sandbox, so the
  launcher and the daemon talk as usual.
- Logs and the app data land in `~/.var/app/io.github.abrham8.StackLinux/data/stacklinux/`.
  The README paths that say `~/.local/share/stacklinux` do not apply inside
  Flatpak.
- A Flathub submission needs a review and a build that does not fetch a `.deb`,
  for example a build from the source tree. That is a later step.
