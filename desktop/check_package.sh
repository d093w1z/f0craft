#!/bin/sh
# Starts the packed application where nothing of ours is installed: run as root in a bare Debian.
#   docker run --rm -v "$PWD:/work" debian:trixie-slim /work/desktop/check_package.sh /work/F0Craft.AppImage
set -eu
export DEBIAN_FRONTEND=noninteractive
# What every desktop has, and AppImages leave to it.
apt-get update -qq && apt-get install -y -qq xvfb xauth fonts-dejavu-core libfontconfig1 libfreetype6 libharfbuzz0b libfribidi0 libgpg-error0 libcom-err2 libasound2t64 > /dev/null
APPIMAGE_EXTRACT_AND_RUN=1 timeout 60 xvfb-run -a -s "-screen 0 1920x1080x24" "$1" --silent --check /tmp/window.png | tee /tmp/said
grep -q "frames a second" /tmp/said && test -s /tmp/window.png
