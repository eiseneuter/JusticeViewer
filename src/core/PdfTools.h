// PDF-Werkzeuge: Zusammenfügen, Seiten herauslösen, Drehen (qpdf) und das
// Umwandeln von Text-, Bild- und Office-Dateien nach PDF.
#pragma once

#include <QHash>
#include <QList>
#include <QString>
#include <QStringList>

namespace jv::pdftools {

// Alle Funktionen liefern true bei Erfolg; sonst steht der Grund in *error.

// Seiten (1-basiert, Reihenfolge und Wiederholungen erlaubt) in eine neue Datei schreiben.
bool extractPages(const QString &input, const QList<int> &pages1Based, const QString &output, QString *error = nullptr);

// Mehrere PDFs hintereinander in eine neue Datei schreiben.
bool merge(const QStringList &inputs, const QString &output, QString *error = nullptr);

// Seiten dauerhaft drehen: Seite (0-basiert) -> Vierteldrehungen im Uhrzeigersinn.
// Die Datei wird an Ort und Stelle überschrieben.
bool rotatePages(const QString &path, const QHash<int, int> &quarterTurns, QString *error = nullptr);

bool isDirectTextFile(const QString &path);   // txt md csv log json xml html …
bool isConvertibleImage(const QString &path); // jpg png gif bmp webp tif …
bool isOfficeFile(const QString &path);       // doc docx odt ods xls xlsx ppt pptx odp odg
bool isPdfConvertible(const QString &path);

QString findOfficeConverter();                // soffice / libreoffice, leer wenn nicht vorhanden

bool textFileToPdf(const QString &source, const QString &output, QString *error = nullptr);
bool imageFileToPdf(const QString &source, const QString &output, QString *error = nullptr);
bool officeFileToPdf(const QString &source, const QString &output, QString *error = nullptr);
bool convertToPdf(const QString &source, const QString &output, QString *error = nullptr);

// Inhalt von "from" nach "to" kopieren, ohne "to" neu anzulegen (Erstellzeit bleibt erhalten).
bool overwriteInPlace(const QString &from, const QString &to, QString *error = nullptr);

} // namespace jv::pdftools
