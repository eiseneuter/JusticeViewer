# JusticeViewer unter Windows bauen und paketieren

Ziel: ein lauffähiger Ordner `JusticeViewer-Windows` (exe plus Beidateien) für Windows 10 und 11, 64 Bit, daraus optional ein Installer. Der Quelltext ist für Linux und Windows derselbe; unter Windows wurde er bisher **noch nie kompiliert**. Mit Kompilierfehlern in den `#ifdef Q_OS_WIN`-Zweigen ist zu rechnen – beheben, ohne das Verhalten unter Linux zu ändern.

## Was das Programm ist

Dokumentenverwaltung in C++17 mit Qt 6 Widgets. Module: Widgets, Pdf, PrintSupport, Concurrent, Network. Dazu die Bibliothek qpdf (PDF teilen, zusammenfügen, drehen) und das externe Programm `tesseract` für die Texterkennung. Aufbau:

- `src/core` – Dateien, Konfiguration, Texterkennung, PDF-Werkzeuge
- `src/pdf` – PDF-Ansicht und Vorschau
- `src/ui` – Bauteile, Dialoge, Farbschema (`Theme`)
- `src/app` – Hauptfenster, Undo, Drucken
- `src/sync` – Abgleich der Datenbank zwischen zwei Rechnern im Heimnetz

## Voraussetzungen

1. **Visual Studio 2022 Build Tools** mit „Desktopentwicklung mit C++“ (MSVC, Windows-SDK), dazu CMake und Ninja.
2. **Qt 6.5 oder neuer für MSVC 64 Bit, mit dem Zusatzmodul Qt PDF.** Am einfachsten mit aqtinstall:
   ```
   pip install aqtinstall
   aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -m qtpdf -O C:\Qt
   ```
   Heißt das Modul in der gewählten Version anders, zeigt `aqt list-qt windows desktop --modules 6.8.3 win64_msvc2022_64` die Namen.
3. **qpdf über vcpkg** (bringt zlib und libjpeg mit, die qpdf braucht):
   ```
   git clone https://github.com/microsoft/vcpkg C:\vcpkg
   C:\vcpkg\bootstrap-vcpkg.bat
   C:\vcpkg\vcpkg install qpdf:x64-windows
   ```
   `CMakeLists.txt` nimmt ein installiertes qpdf über `find_package(qpdf CONFIG)`; nur wenn keines gefunden wird, lädt es den Quelltext, und das scheitert unter Windows ohne zlib und libjpeg.
4. **OpenSSL 3 (64 Bit)** – der Sync verschlüsselt mit TLS und vorab geteiltem Schlüssel; das kann nur Qts OpenSSL-Unterbau, nicht der Windows-eigene (Schannel). Gebraucht werden `libssl-3-x64.dll` und `libcrypto-3-x64.dll` neben der exe. Quelle: `vcpkg install openssl:x64-windows` oder das OpenSSL-Paket des Qt-Installers.
5. **Tesseract** (UB-Mannheim-Installer, 64 Bit) mit den Sprachdaten `deu ita ron eng fra spa ell ukr rus chi_sim nld pol tur hun ces por`.

## Bauen

In einer „x64 Native Tools“-Eingabeaufforderung, im Ordner des Projekts:

```
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release ^
  -DCMAKE_PREFIX_PATH=C:\Qt\6.8.3\msvc2022_64 ^
  -DCMAKE_TOOLCHAIN_FILE=C:\vcpkg\scripts\buildsystems\vcpkg.cmake
cmake --build build
```

Ergebnis: `build\JusticeViewer.exe`.

## Paket zusammenstellen

```
mkdir dist\JusticeViewer-Windows
copy build\JusticeViewer.exe dist\JusticeViewer-Windows\
C:\Qt\6.8.3\msvc2022_64\bin\windeployqt.exe --release --no-translations dist\JusticeViewer-Windows\JusticeViewer.exe
```

Danach von Hand ergänzen:

- die qpdf-DLL samt Abhängigkeiten aus `C:\vcpkg\installed\x64-windows\bin` (qpdf, zlib, jpeg),
- `libssl-3-x64.dll` und `libcrypto-3-x64.dll`,
- prüfen, dass `dist\JusticeViewer-Windows\tls\qopensslbackend.dll` vorhanden ist (sonst aus `<Qt>\plugins\tls` kopieren),
- den kompletten Tesseract-Ordner als `dist\JusticeViewer-Windows\Tesseract-OCR\` (mit `tesseract.exe` und `tessdata`). Das Programm sucht `tesseract` zuerst neben der exe, dann in `Tesseract-OCR`, dann in `tools`, zuletzt im PATH.

Optional daraus einen Installer bauen (Inno Setup) – die exe allein reicht nicht, sie braucht die Beidateien.

## Prüfen

Niemals mit echten Dokumenten testen. Einen leeren Testordner als Datenbank wählen („Set DB“) und ein paar unverfängliche PDFs, Bilder und Textdateien hineinziehen.

1. Start, Liste, PDF-Vorschau, Textansicht (F3), Vorschau einklappen (F4, auch aus maximiertem Fenster).
2. Import per Ziehen und Ablegen, Scan (Texterkennung), Umbenennen (F2), Löschen in den Papierkorb, Rückgängig (Strg+Z).
3. PDF umwandeln, teilen, zusammenfügen; Export.
4. Helles und dunkles Design umschalten (Sonne/Mond-Knopf, das Programm startet neu).
5. Drucken nur in eine Datei („Microsoft Print to PDF“).
6. Sync: Einrichtung öffnen, Kennwort setzen, Firewall-Schritt (Windows fragt selbst nach bzw. der Knopf trägt die Regel mit Administrator-Rückfrage ein). Der Windows-Teil dieses Schritts wurde bisher nie kompiliert oder ausgeführt.

## Hilfen für den Test

- Umgebungsvariable `JV_PRINT_TO_FILE=C:\pfad\aus.pdf` leitet jeden Druck in eine Datei um.
- `JV_TEST_SCRIPT=<datei>` spielt Zeilen ab: `wait 500`, `click x y`, `rclick x y`, `dclick x y`, `key Ctrl+Z`, `text abc`, `drop x y pfad`, `resize w h`, `maximize`, `shot pfad.png`, `quit`. Damit lassen sich Bildschirmfotos ohne Handarbeit erzeugen.
- Konfiguration und Undo-Zwischenspeicher liegen im Ordner, den `configDir()` in `src/core/Paths.cpp` liefert.

## Regeln für Änderungen

- Verhalten und Aussehen unter Linux nicht verändern; Windows-Besonderheiten hinter `#ifdef Q_OS_WIN`.
- Kommentare im Quelltext deutsch, Texte der Oberfläche englisch.
- Farben nur über die Rollen in `src/ui/Theme.h`, nie fest verdrahten.
- Behobene Windows-Fehler in einem eigenen Zweig committen und pushen, damit sie auf den Linux-Stand zurückfließen können.
