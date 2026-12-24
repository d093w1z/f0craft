# Publishing a version

A tag such as `v1.2.3` publishes one version of everything (`.github/workflows/release.yml`), after the tests:

- the phone app, as an APK on the repository's **Releases** page, with its checksum;
- the desktop app for Linux, as an AppImage (`F0Craft-1.2.3-x86_64.AppImage`) with the same checksum file; it is built,
  tested and started on a clean Debian first, and takes its version from the tag. The app tells its user, once a day
  at most, that a newer version exists (a request to GitHub's releases, nothing about the user; Setup turns it off);
- the desktop app for Windows, as an installer (`F0Craft-1.2.3-setup.exe`);
- the source of the version (`f0craft-source-1.2.3.tar.gz`), made first and the same way each time;
- the server, as `ghcr.io/d093w1z/f0craft-server:1.2.3` and `:latest`.

```sh
git tag v1.2.3 && git push origin v1.2.3
```

If a test fails nothing is published: fix it, delete the tag (`git push origin :v1.2.3`) and tag again.

## Once, before the first version

**1. The app's key.** Android installs an update only if it is signed with the same key as the app it
replaces. Keep a copy of the key and its password somewhere safe: without them no update can ever be
published, and everybody has to remove the app first. To make one:

```sh
mkdir -m 700 ~/.config/f0craft-release && cd ~/.config/f0craft-release && umask 077
openssl rand -hex 24 | tr -d '\n' > password
keytool -genkeypair -keystore android-key.p12 -storetype PKCS12 -storepass:file password \
  -alias f0craft -keyalg RSA -keysize 4096 -validity 20000 -dname CN=F0Craft
base64 -w0 android-key.p12 > android-key.base64
```

**2. Its two secrets on GitHub:** repository, Settings, Secrets and variables, Actions, New repository secret.

| Name | Value |
| :-- | :-- |
| `ANDROID_KEY` | what is in `android-key.base64` |
| `ANDROID_KEY_PASSWORD` | what is in `password` |

**3. After the first version,** the server's image is private. Make it public so that servers can fetch it
without a login: your profile, Packages, f0craft-server, Package settings, Change visibility.

## What the desktop app fetches

Without a Python part on the computer, the app fetches one itself: uv, then the version's source, each
checked against its SHA-256 and size. The source's three values come from the release (`source` job). uv's
are pinned in `desktop/CMakeLists.txt`, one file per system: a tar.gz for Linux, a zip for Windows. To move
uv to another version, take both files from its release page on GitHub, put their URLs, SHA-256 sums
(`sha256sum`) and sizes in bytes (`stat -c %s`) there, and check that `uv sync --frozen` still works with it.
A build can set other ones with `-DF0CRAFT_UV_URL=… -DF0CRAFT_UV_SHA256=… -DF0CRAFT_UV_SIZE=…`.

## Good to know

- An app put on a phone over USB has another key than a published one. Connect it to a server first, so
  that songs and takes are kept, then remove it and install the published one. Takes without a song, the
  sound of takes, and the measured delay are lost with it.
- The version's three numbers go up to 999 each. A phone only updates to a higher one.
- The app contains aubio and the image Essentia, which are free software under the GPL and AGPL: whoever
  gets them must be able to get the source of all of it, under a licence that fits.
