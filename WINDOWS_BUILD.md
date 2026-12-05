# JusticeViewer unter Windows bauen und paketieren

Ziel: ein lauffähiger Ordner `JusticeViewer-Windows` (exe plus Beidateien) für Windows 10 und 11, 64 Bit, daraus optional ein Installer. Der Quelltext ist für Linux und Windows derselbe. Unter Windows wurde er erstmals im Dezember 2026 gebaut und geprüft (MSVC 14.50 aus den Build Tools 2026, Qt 6.8.3, qpdf 12.4 und OpenSSL 3 aus vcpkg); was dabei auffiel, steht unten unter „Stand der Windows-Fassung“.

Der kurze Weg, wenn die Voraussetzungen installiert sind:

```
powershell -ExecutionPolicy Bypass -File packaging\windows\build-package.ps1 -Installer
```

Das Skript kompiliert, stellt `dist\JusticeViewer-Windows` zusammen, prüft auf fehlende DLLs und baut mit `-Installer` daraus `dist\JusticeViewer-Setup-<Version>.exe` (Inno Setup 6, Vorlage `packaging\windows\JusticeViewer.iss`). Die Abschnitte unten beschreiben dieselben Schritte von Hand.

## Was das Programm ist

Dokumentenverwaltung in C++17 mit Qt 6 Widgets. Module: Widgets, Pdf, PrintSupport, Concurrent, Network. Dazu die Bibliothek qpdf (PDF teilen, zusammenfügen, drehen) und das externe Programm `tesseract` für die Texterkennung. Aufbau:

- `src/core` – Dateien, Konfiguration, Texterkennung, PDF-Werkzeuge
- `src/pdf` – PDF-Ansicht und Vorschau
- `src/ui` – Bauteile, Dialoge, Farbschema (`Theme`)
- `src/app` – Hauptfenster, Undo, Drucken
- `src/sync` – Abgleich der Datenbank zwischen zwei Rechnern im Heimnetz

## Voraussetzungen

1. **Visual Studio Build Tools 2022 oder neuer** mit „Desktopentwicklung mit C++“ (MSVC, Windows-SDK), dazu CMake und Ninja. Die Qt-Pakete `msvc2022_64` passen auch zu neueren MSVC-Fassungen.
2. **Qt 6.5 oder neuer für MSVC 64 Bit, mit dem Zusatzmodul Qt PDF.** Am einfachsten mit aqtinstall:
   ```
   pip install aqtinstall
   aqt install-qt windows desktop 6.8.3 win64_msvc2022_64 -m qtpdf qtimageformats -O C:\Qt
   ```
   `qtimageformats` liefert die Bildformate WebP und TIFF, die das Programm anzeigt und umwandelt. Heißt ein Modul in der gewählten Version anders, zeigt `aqt list-qt windows desktop --modules 6.8.3 win64_msvc2022_64` die Namen.
3. **qpdf über vcpkg** (bringt zlib und libjpeg mit, die qpdf braucht):
   ```
   git clone https://github.com/microsoft/vcpkg C:\vcpkg
   C:\vcpkg\bootstrap-vcpkg.bat
   C:\vcpkg\vcpkg install qpdf:x64-windows
   ```
   `CMakeLists.txt` nimmt ein installiertes qpdf über `find_package(qpdf CONFIG)`; nur wenn keines gefunden wird, lädt es den Quelltext, und das scheitert unter Windows ohne zlib und libjpeg.
4. **OpenSSL 3 (64 Bit)** – der Sync verschlüsselt mit TLS und vorab geteiltem Schlüssel; das kann nur Qts OpenSSL-Unterbau, nicht der Windows-eigene (Schannel). Gebraucht werden `libssl-3-x64.dll` und `libcrypto-3-x64.dll` neben der exe. Quelle: `vcpkg install openssl:x64-windows` oder das OpenSSL-Paket des Qt-Installers.
5. **Tesseract** (UB-Mannheim-Installer, 64 Bit) mit den Sprachdaten `deu ita ron eng fra spa ell ukr rus chi_sim nld pol tur hun ces por`. Fehlen der installierten Fassung Sprachen, genügt es, die `.traineddata`-Dateien (tessdata_fast) in einen Ordner zu laden und ihn dem Skript mit `-ExtraTessdata <ordner>` zu nennen. Fehlt eine Sprache im Paket, scheitert jede Texterkennung.
6. **Inno Setup 6** für den Installer (lässt sich ohne Administratorrechte nur für den Benutzer installieren).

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

- die qpdf-DLL samt Abhängigkeiten aus `C:\vcpkg\installed\x64-windows\bin` (qpdf, zlib, jpeg; die zlib-DLL heißt je nach vcpkg-Stand `zlib1.dll` oder `libz.dll`),
- die MSVC-Laufzeit-DLLs (`msvcp140*.dll`, `vcruntime140*.dll`) aus `%VCToolsRedistDir%\x64\Microsoft.VC*.CRT` neben die exe – das Skript ruft windeployqt deshalb mit `--no-compiler-runtime` auf, statt `vc_redist.x64.exe` beizulegen,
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
6. Sync: Einrichtung öffnen, Kennwort setzen, Firewall-Schritt (Windows fragt selbst nach bzw. der Knopf trägt die Regel mit Administrator-Rückfrage ein). Der Windows-Teil dieses Schritts kompiliert, wurde aber noch nie ausgeführt.

## Hilfen für den Test

- Umgebungsvariable `JV_PRINT_TO_FILE=C:\pfad\aus.pdf` leitet jeden Druck in eine Datei um.
- `JV_TEST_SCRIPT=<datei>` spielt Zeilen ab: `wait 500`, `click x y`, `rclick x y`, `dclick x y`, `key Ctrl+Z`, `text abc`, `drop x y pfad`, `resize w h`, `maximize`, `shot pfad.png`, `quit`. Damit lassen sich Bildschirmfotos ohne Handarbeit erzeugen.
- Konfiguration und Undo-Zwischenspeicher liegen im Ordner, den `configDir()` in `src/core/Paths.cpp` liefert – unter Windows `%LOCALAPPDATA%\JusticeViewer`. **Dort kann die echte Konfiguration mit der echten Datenbank liegen.** Für Tests deshalb `LOCALAPPDATA` auf einen Testordner umbiegen und dort eine `JusticeViewer\config.json` mit `doc_dir` und `export_dir` auf Testordner anlegen.
- Zwei Instanzen auf einem Rechner gleichen sich ab, wenn beide mit `JV_SYNC_BIND_LOCAL=1`, eigenem `LOCALAPPDATA` und verschiedenen `JV_SYNC_PORT`/`JV_SYNC_DISCOVERY_PORT` laufen; im Sync-Dialog dann `127.0.0.1:<Port der anderen>` eintragen. So fragt auch die Windows-Firewall nicht nach.
- `JV_PRINT_TO_FILE` wirkt nur auf Drucke ohne Dialog (Strg+Umschalt+P und die Druckerliste), nicht auf Strg+P.

## Stand der Windows-Fassung

Behoben beim ersten Windows-Bau:

- `src/ui/Widgets.cpp`: `QPen pen(QColor(...));` las MSVC als Funktionsdeklaration.
- `src/pdf/PdfView.cpp`: `QPdfDocument::close()` lässt eine über `load(Pfad)` geöffnete Datei offen. Unter Windows ließ sich ein einmal angezeigtes PDF deshalb weder umbenennen noch löschen; die Ansicht öffnet und schließt die Datei dort jetzt selbst.
- `src/app/MainWindow.cpp`: Beim Einklappen der Vorschau aus dem maximierten Fenster lag die Titelleiste 8 Pixel über dem Bildschirmrand.
- `src/sync/SyncFirewall.cpp`: Der erhöhte Aufruf nimmt ausdrücklich die `cmd.exe` aus dem Systemordner.

Geprüft (Windows 11, nur mit Testdateien): Punkte 1 bis 5 der Liste oben, Drehen von PDF-Seiten, die Sync-Einrichtung bis zum Firewall-Schritt sowie ein vollständiger Abgleich zwischen zwei Instanzen auf demselben Rechner.

Noch nie ausgeführt: der Firewall-Knopf (erhöhtes `netsh`, UAC-Rückfrage), die Rückfrage der Windows-Firewall beim ersten Lauschen und der Abgleich zwischen zwei wirklichen Rechnern; ebenso die Umwandlung über LibreOffice und der Druck über den Druckdialog.

## Regeln für Änderungen

- Verhalten und Aussehen unter Linux nicht verändern; Windows-Besonderheiten hinter `#ifdef Q_OS_WIN`.
- Kommentare im Quelltext deutsch, Texte der Oberfläche englisch.
- Farben nur über die Rollen in `src/ui/Theme.h`, nie fest verdrahten.
- Behobene Windows-Fehler in einem eigenen Zweig committen und pushen, damit sie auf den Linux-Stand zurückfließen können.
