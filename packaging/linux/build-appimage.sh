#!/bin/sh
# Baut das Linux-AppImage:  packaging/linux/build-appimage.sh
# Braucht nur Docker. Ergebnis: dist/JusticeViewer-x86_64.AppImage
# (läuft ab glibc 2.31, also Ubuntu 20.04 und alles Neuere).
# Zwischenstände liegen in build_appimage/ (oder in $JV_APPIMAGE_WORK).
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
CPP="$(cd "$HERE/../.." && pwd)"
WORK="${JV_APPIMAGE_WORK:-$CPP/build_appimage}"
IMAGE=justiceviewer-appimage-build

docker build -t "$IMAGE" "$HERE"
mkdir -p "$WORK" "$CPP/dist"
docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp \
    -v "$CPP":/src:ro -v "$WORK":/work -v "$CPP/dist":/out \
    "$IMAGE" /src/packaging/linux/container-build.sh
echo "Fertig: $CPP/dist/JusticeViewer-x86_64.AppImage"
