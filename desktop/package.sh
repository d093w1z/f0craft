#!/bin/sh
# Packs a built desktop application as an AppImage: one file that runs without installing anything.
#   desktop/package.sh BUILD_FOLDER OUT.AppImage
set -eu
here=$(cd "$(dirname "$0")" && pwd) build=$(cd "$1" && pwd) out=$(realpath "$2")
dir=$build/AppDir tool=$build/linuxdeploy.AppImage
rm -rf "${dir:?}" && mkdir -p "$dir"
[ -f "$tool" ] || {
  curl -fsSL --retry 5 --retry-all-errors --speed-limit 1000 --speed-time 20 -C - -o "$tool.part" https://github.com/linuxdeploy/linuxdeploy/releases/download/continuous/linuxdeploy-x86_64.AppImage
  mv "$tool.part" "$tool"
}
chmod +x "$tool"
cp "$here/../ui/public/favicon.svg" "$build/f0craft.svg"
printf '[Desktop Entry]\nType=Application\nName=F0Craft\nExec=f0craft-desktop\nIcon=f0craft\nCategories=AudioVideo;Audio;Music;\n' > "$build/f0craft.desktop"
strip -o "$build/stripped" "$build/f0craft-desktop"
mkdir -p "$dir/usr/bin" && mv "$build/stripped" "$dir/usr/bin/f0craft-desktop"
cd "$build"
export APPIMAGE_EXTRACT_AND_RUN=1 LDAI_OUTPUT="$out"  # no FUSE on build machines
"$tool" --appdir "$dir" -d "$build/f0craft.desktop" -i "$build/f0craft.svg" --output appimage
ls -lh "$out"
