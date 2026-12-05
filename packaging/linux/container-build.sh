#!/bin/bash
# Läuft IM Container (siehe build-appimage.sh): kompiliert, stellt das AppDir
# zusammen und schnürt daraus das AppImage.
#   /src  Quelltext (nur lesbar)   /work  Zwischenstände   /out  Ergebnis
set -euo pipefail

QT=${QT_DIR:-/opt/qt}
SSL=${OPENSSL_DIR:-/opt/openssl}
BUILD=/work/build
APPDIR=/work/AppDir
LANGS="deu ita ron eng fra spa ell ukr rus chi_sim nld pol tur hun ces por"
TESSDATA_SRC=/usr/share/tesseract-ocr/4.00/tessdata

# --- 1. Kompilieren (qpdf lädt CMake als Quelltext nach und bindet es statisch ein)
cmake -S /src -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$QT"
cmake --build "$BUILD"

# --- 2. AppDir von Grund auf neu
rm -rf "$APPDIR"
mkdir -p "$APPDIR"/usr/{bin,lib,plugins} "$APPDIR"/usr/share/justiceviewer/tessdata
cp "$BUILD/JusticeViewer" "$APPDIR/usr/bin/"
strip "$APPDIR/usr/bin/JusticeViewer"

# Qt findet seine Plugins über diese Datei (relativ zum Programm).
printf '[Paths]\nPrefix = ..\nPlugins = plugins\n' > "$APPDIR/usr/bin/qt.conf"

# Texterkennung: Programm nach usr/bin (dort sucht findExecutable), Sprachdaten
# nach usr/share/justiceviewer/tessdata (dort sucht resourcePath("tessdata")).
cp /usr/bin/tesseract "$APPDIR/usr/bin/"
for l in $LANGS; do cp "$TESSDATA_SRC/$l.traineddata" "$APPDIR/usr/share/justiceviewer/tessdata/"; done

# Qt-Plugins, deren Abhängigkeiten linuxdeploy vollständig mit einsammeln soll.
plugin() {  # plugin <art> <datei>...
    local kind=$1; shift
    mkdir -p "$APPDIR/usr/plugins/$kind"
    for f in "$@"; do cp "$QT/plugins/$kind/$f" "$APPDIR/usr/plugins/$kind/"; done
}
plugin platforms libqxcb.so libqoffscreen.so libqminimal.so
plugin xcbglintegrations libqxcb-glx-integration.so libqxcb-egl-integration.so
plugin platforminputcontexts libcomposeplatforminputcontextplugin.so libibusplatforminputcontextplugin.so
plugin platformthemes libqxdgdesktopportal.so
plugin tls libqopensslbackend.so libqcertonlybackend.so
plugin iconengines libqsvgicon.so
mkdir -p "$APPDIR/usr/plugins/imageformats"
cp "$QT"/plugins/imageformats/*.so "$APPDIR/usr/plugins/imageformats/"

# Desktop-Eintrag und Symbol (linuxdeploy verlangt eine Standardgröße, das Original hat 400 px)
mkdir -p /work/meta
cat > /work/meta/JusticeViewer.desktop <<'DESKTOP'
[Desktop Entry]
Type=Application
Name=JusticeViewer
Comment=Document management with OCR and PDF tools
Exec=JusticeViewer
Icon=JusticeViewer
Categories=Office;
Terminal=false
StartupWMClass=JusticeViewer
DESKTOP
python3 -c "
from PIL import Image
Image.open('/src/resources/icon.png').resize((256, 256), Image.LANCZOS).save('/work/meta/JusticeViewer.png')"

# --- 3. Abhängigkeiten einsammeln, RPATH setzen ($ORIGIN – ohne LD_LIBRARY_PATH,
#        denn Fremdprogramme wie tesseract startet JusticeViewer mit bereinigter Umgebung)
export LD_LIBRARY_PATH="$QT/lib:$SSL/lib"
export NO_STRIP=1   # das strip in linuxdeploy ist älter als manche Bibliothek
deps=()
for d in "$APPDIR"/usr/plugins/*/; do deps+=(--deploy-deps-only "$d"); done
linuxdeploy --appdir "$APPDIR" \
    --executable "$APPDIR/usr/bin/JusticeViewer" \
    --executable "$APPDIR/usr/bin/tesseract" \
    --library "$SSL/lib/libssl.so.3" --library "$SSL/lib/libcrypto.so.3" \
    "${deps[@]}" \
    --desktop-file /work/meta/JusticeViewer.desktop --icon-file /work/meta/JusticeViewer.png

# --- 4. Teile, die mit Bibliotheken des Zielrechners arbeiten sollen und deshalb
#        OHNE ihre Fremd-Abhängigkeiten ins Paket kommen:
#        - Druck-Plugin: libcups.so.2 des Rechners (passt zu dessen CUPS-Dienst)
#        - Wayland: libwayland-* des Rechners (muss zu dessen Mesa/EGL passen)
#        Die offiziellen Qt-Plugins tragen bereits RUNPATH $ORIGIN/../../lib.
qtlib() {  # kopiert eine Qt-Bibliothek samt ihrer Qt-Abhängigkeiten nach usr/lib
    local so=$1 real
    [ -e "$APPDIR/usr/lib/$so" ] && return 0
    real=$(readlink -f "$QT/lib/$so")
    cp "$real" "$APPDIR/usr/lib/$so"
    needs "$APPDIR/usr/lib/$so"
}
needs() {
    local n
    for n in $(objdump -p "$1" | awk '$1=="NEEDED" && $2 ~ /^libQt6/ {print $2}'); do qtlib "$n"; done
}
bare_plugin() {  # bare_plugin <art> [datei...]  (ohne Dateien: alle)
    local kind=$1 f; shift
    mkdir -p "$APPDIR/usr/plugins/$kind"
    [ $# -gt 0 ] || set -- $(cd "$QT/plugins/$kind" && ls *.so)
    for f in "$@"; do
        cp "$QT/plugins/$kind/$f" "$APPDIR/usr/plugins/$kind/"
        needs "$APPDIR/usr/plugins/$kind/$f"
    done
}
bare_plugin printsupport libcupsprintersupport.so
bare_plugin platforms libqwayland-egl.so libqwayland-generic.so
bare_plugin wayland-shell-integration
bare_plugin wayland-decoration-client
bare_plugin wayland-graphics-integration-client

# --- 4b. Startskript statt Verweis: libOpenGL.so.0 verlangt Qt, sie fehlt aber auf manchen
#         Rechnern (unter Ubuntu das Paket libopengl0). Sie liegt deshalb als Reserve bei und
#         wird nur benutzt, wenn der Rechner keine eigene hat. Der Ordner enthält nichts
#         anderes, der Suchpfad schadet also auch Fremdprogrammen nicht.
mkdir -p "$APPDIR/usr/lib-fallback"
cp -L /usr/lib/x86_64-linux-gnu/libOpenGL.so.0 "$APPDIR/usr/lib-fallback/libOpenGL.so.0"
rm -f "$APPDIR/AppRun"
cat > "$APPDIR/AppRun" <<'APPRUN'
#!/bin/sh
HERE="$(dirname "$(readlink -f "$0")")"
found=
for d in /usr/lib/x86_64-linux-gnu /lib/x86_64-linux-gnu /usr/lib64 /lib64 /usr/lib /lib; do
    [ -e "$d/libOpenGL.so.0" ] && found=1 && break
done
if [ -z "$found" ]; then
    LD_LIBRARY_PATH="$HERE/usr/lib-fallback${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
    export LD_LIBRARY_PATH
fi
exec "$HERE/usr/bin/JusticeViewer" "$@"
APPRUN
chmod +x "$APPDIR/AppRun"

# --- 5. Prüfen: nichts im Paket darf eine neuere glibc als 2.31 verlangen
worst=$(find "$APPDIR" -type f ! -name AppRun \( -name '*.so*' -o -perm -u+x \) -exec objdump -T {} + 2>/dev/null \
        | grep -o 'GLIBC_[0-9.]*' | sort -uV | tail -1)
echo "Höchste verlangte glibc-Version: $worst"
[ "$(printf '%s\nGLIBC_2.31\n' "$worst" | sort -V | tail -1)" = "GLIBC_2.31" ] \
    || { echo "FEHLER: braucht mehr als glibc 2.31" >&2; exit 1; }

# --- 6. AppImage schnüren (appimagetool direkt; ein zweiter linuxdeploy-Lauf würde
#        die in Schritt 4 bewusst weggelassenen Bibliotheken doch noch einsammeln)
OUTPUT=JusticeViewer-x86_64.AppImage
# Aktualisierungsangabe: verweist auf die .zsync-Datei des jeweils neuesten GitHub-Release;
# appimagetool legt die passende .zsync-Datei neben das AppImage.
UPDATE="gh-releases-zsync|eiseneuter|JusticeViewer|latest|JusticeViewer-x86_64.AppImage.zsync"
( cd /work && rm -f "$OUTPUT" "$OUTPUT.zsync" \
  && ARCH=x86_64 appimagetool --no-appstream --runtime-file /opt/appimage-runtime-x86_64 \
       -u "$UPDATE" "$APPDIR" "$OUTPUT" )
# Erst unter anderem Namen ablegen und dann umbenennen: so klappt es auch, wenn das alte gerade läuft.
cp "/work/$OUTPUT" "/out/.$OUTPUT.neu" && mv "/out/.$OUTPUT.neu" "/out/$OUTPUT"
cp "/work/$OUTPUT.zsync" /out/
echo "Fertig: /out/$OUTPUT"
