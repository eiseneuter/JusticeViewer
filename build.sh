#!/bin/sh
# Entwicklungs-Build auf dem eigenen Rechner:  ./build.sh  [Debug|Release]
set -e
cd "$(dirname "$0")"
TYPE="${1:-Release}"
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE="$TYPE"
cmake --build build
echo "Fertig: $(pwd)/build/JusticeViewer"
