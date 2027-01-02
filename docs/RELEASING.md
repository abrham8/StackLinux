# How to put out a new StackLinux beta

This is the order that works. Do the steps in this order and the Build check
stays green.

Every release is a beta. The tag looks like `v0.1.25-beta`, and it sits on
`main`.

## 1. Make the code ready

1. Merge your work into `main`. Open PRs first, so CI runs before the release.
2. Bump the version string. Check every place that names it:
   - `launcher/` and `daemon/` version output
   - `packaging/` recipes (deb, rpm, Arch, flatpak, snap)
   - `README.md`
3. Add a CHANGELOG entry. The heading must be exactly `## v0.1.25-beta`, with
   the tag and no date. `scripts/check-release.sh` matches that heading word for
   word, so a date there makes the check fail.
4. Push `main` and wait for the Build check to pass.

## 2. Build the files

Dispatch these workflows from the new commit on `main`. Use `workflow_dispatch`
with no extra input where you can.

- `Linux packages` makes the `.deb`, the `.rpm` and the Arch tarball with its
  `PKGBUILD`.
- `AppImage` makes the `.AppImage`.
- `Attach beta tarball` makes the small `stacklinux-beta-<date>.tar.gz`.

Write down the run ids. You need them in step 3.

## 3. Make the release

1. Create the release for the tag as a prerelease. GitHub creates the tag on
   `main` for you.
2. Run `Attach Linux packages` and `Attach AppImage` with the run id and the
   tag. The release must end up with six files:

   | File | Example name |
   | --- | --- |
   | AppImage | `StackLinux-v0.1.25-beta-x86_64.AppImage` |
   | deb | `StackLinux-v0.1.25-beta-amd64.deb` |
   | rpm | `StackLinux-v0.1.25-beta-1.x86_64.rpm` |
   | Arch build file | `PKGBUILD` |
   | Arch tarball | `stacklinux-v0.1.25-beta-x86_64.tar.gz` |
   | beta tarball | `stacklinux-beta-<date>.tar.gz` |

   Upload `PKGBUILD` from the command line or with the attach workflow. The
   GitHub web upload refuses a file with that name.

3. Get the size and the SHA-256 of every file. `scripts/check-release.sh` needs
   them, and the README must list them.

## 4. Update the files that name the download

Do all four of these in one commit. This is the step that broke the Build check
before.

1. `README.md`: the tag, the file names, the sizes and the SHA-256 values.
2. Run the pin script. It writes the new `.deb` url and its SHA-256 into the
   Flatpak manifest and the Snap recipe, and the Snap version too:

   ```sh
   bash scripts/bump-package-pins.sh v0.1.25-beta --dry-run   # look first
   bash scripts/bump-package-pins.sh v0.1.25-beta             # write and check
   ```

   It runs `scripts/test-flatpak.sh` and `scripts/test-snap.sh` for you.

## 5. Check everything

One command runs the three steps in order and stops at the first one that
fails:

```sh
bash scripts/pre-release.sh                  # build, smoke test, release check
bash scripts/pre-release.sh --dry-run        # print the steps, run none
```

You can also run the steps by hand:

```sh
bash scripts/check-release.sh v0.1.25-beta   # downloads the beta tarball, 18 checks
bash scripts/check-release.sh --dry-run      # README only, no network
```

Then dispatch `Package install check` with the tag. It installs the released
files on three systems:

- the `.deb` on Ubuntu 22.04
- the `.rpm` in Fedora 40
- the Arch package in a clean Arch container

All three jobs must pass. Do not mark the release good before they do.

## Facts learned the hard way

- **Arch needs `libselinux.so.1` bundled.** The coreutils in `.toolchain/sys/bin`
  link it. Debian and Fedora have the library, Arch does not. v0.1.24-beta
  bundles it; keep it bundled.
- **The Flatpak and Snap recipes point at a real `.deb`.** If they name an old
  one, the Build check fails. The pin script (step 4) fixes that.
- **A missing `PKGBUILD` upload is not a problem.** Use the attach workflow or
  `gh release upload`.
- **A failed release check can be a stale document.** `PROJECT_STATUS.md` and the
  README must speak about the new beta, not the old one.
- **The beta tarball has `README.md` but no `docs/`.** The README links to
  pictures and pages in `docs/`, so a check that reads those links must print
  `SKIP` when `docs/` is missing. Otherwise the packed beta smoke test fails on
  links that are fine in the repo.
- **`continue-on-error` hides a broken job.** Do not put it back on the install
  jobs.
- **A script test also runs inside the beta tarball.** The Build check unpacks the
  beta tarball and runs the self test there. The tarball carries `scripts/` but
  not `packaging/` or `snap/`, so a test that reads those files must print
  `SKIP` and exit 0 when they are missing. `scripts/test-bump-package-pins.sh`
  does this. If it does not, the Build check fails at "Packaged beta smoke
  test".

## After the release

- Tell the testers what changed, in one or two lines.
- Update `PROJECT_STATUS.md`: what works now, what the checks proved, what is
  next.
- Keep the Flatpak and Snap packages as drafts until someone decides to publish
  them.
