// Speicherorte, Begleit-TXT-Zuordnung, Zeitstempel und das Öffnen externer Ziele.
#pragma once

#include <QJsonObject>
#include <QProcessEnvironment>
#include <QString>
#include <QStringList>
#include <optional>

namespace jv {

QString configDir();
QString configFile();
QString defaultTagsFile();
QString undoCacheDir();
QString resourcePath(const QString &relative);   // mitgelieferte Dateien neben dem Programm

QString sanitizeDbTagName(const QString &name);
QString dbSpecificTagsFile(const QString &docDir);
QString activeTagsFile(const QString &docDir);

// "<datei>.<ext>.txt" (aktuell) und "<datei>.txt" (Altbestand)
QStringList txtPathCandidates(const QString &origPath);
QString primaryTxtPath(const QString &origPath);
QString findExistingTxtPath(const QString &origPath);   // vorhandener Kandidat, sonst der primäre
QStringList existingAssociatedTxtPaths(const QString &origPath);

std::optional<double> addedTimestamp(const QString &path);
std::optional<double> editedTimestamp(const QString &path);
QString formatDocumentTimestamp(std::optional<double> timestamp);   // yy-MM-dd

QJsonObject loadConfig();
void saveConfig(const QJsonObject &config);

QProcessEnvironment cleanExternalEnvironment();
bool openPath(const QString &path);
bool openExternalUrl(const QString &url);
bool revealInFileManager(const QString &path);
QString findExecutable(const QString &name);   // gebündelt neben dem Programm, sonst PATH

} // namespace jv
