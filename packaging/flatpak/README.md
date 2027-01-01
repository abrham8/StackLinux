# StackLinux Flatpak (draft)

`io.github.abrham8.StackLinux.yml` is a draft Flatpak manifest for StackLinux.
It takes the files from the released `.deb` of the current beta, so it needs no
rebuild of the app.

**Status: not built or tested yet.** Nobody has run `flatpak-builder` on this
manifest. Treat it as a starting point, not a working package.

## Build it

You need `flatpak-builder` and the `org.freedesktop.Sdk` 24.08 runtime:

```bash
flatpak-builder --user --install --force-clean build-dir \
  packaging/flatpak/io.github.abrham8.StackLinux.yml
flatpak run io.github.abrham8.StackLinux
```

## What it does

1. It fetches `StackLinux-<version>-amd64.deb` from the GitHub release.
2. It unpacks the app tree into `/app/stacklinux`.
3. It installs the launcher as `/app/bin/stacklinux` and points it at
   `/app/stacklinux`, because `/opt/stacklinux` is where the `.deb` puts it.
4. It installs the desktop entry and the icon under the app id
   `io.github.abrham8.StackLinux`.

The Android image is not in the package. The app downloads it on first run,
the same as every other package.

## Update for a new beta

Change two lines in the manifest: the `url` and the `sha256` of the `.deb`.
Both are in `README.md` under the download list.

## Open questions for a real package

- Does QEMU get `/dev/kvm` inside the sandbox with `--device=all`? The host
  needs the `org.freedesktop.Platform` runtime and a readable `/dev/kvm`.
- The launcher listens on `127.0.0.1:19400`. Loops back inside the sandbox, so
  other apps on the host cannot talk to the daemon. That is fine for the
  launcher in the same sandbox.
- Logs and the app data land in `~/.var/app/io.github.abrham8.StackLinux/data/stacklinux/`.
  The README paths that say `~/.local/share/stacklinux` do not apply inside
  Flatpak.
- A Flathub submission needs a review and a build that does not fetch a `.deb`,
  for example a build from the source tree. That is a later step.
