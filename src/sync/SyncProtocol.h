// Drahtformat des Abgleichs: nach dem TLS-Handshake wechseln beide Seiten JSON-Nachrichten mit
// vorangestellter Länge (4 Byte, Big Endian); Dateiinhalte folgen als rohe Bytes.
//
//   hello      {op, proto, app, device, host}        -> {ok, proto, app, device, host}
//   list       {op}                                   -> {ok, databases:[{name, current}]}
//   open       {op, db}                               -> {ok}            (Ordnername, wählt die Datenbank)
//   inventory  {op}        -> beliebig viele {progress, done, total}, dann {ok, docs:[…]}
//   get        {op, name}  -> {ok, size, mtime}, <size Bytes>, {sha256}
//   put        {op, name, size, mtime, replace} -> {ok}; dann <size Bytes>, {op:"put_end", sha256} -> {ok}
//   rename     {op, name, to}                         -> {ok, txt}       (Hauptdatei + Begleit-TXT)
//   trash      {op, name, companion_only}             -> {ok}            (in den Papierkorb)
//   done       {op, snapshot:[{hash, name, peer_name}]} -> {ok}          (Stand sichern, Liste neu laden)
//   ping       {op}                                   -> {ok}
// Fehler: {ok:false, error:"Text", code:"…"}.
#pragma once

#include <QByteArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtEndian>

namespace jv::sync {

inline constexpr quint32 kMaxMessageSize = 256u * 1024 * 1024;
inline constexpr qint64 kChunkSize = 256 * 1024;
inline constexpr qint64 kMaxBuffered = 4 * 1024 * 1024;

inline QByteArray frameMessage(const QJsonObject &message)
{
    const QByteArray json = QJsonDocument(message).toJson(QJsonDocument::Compact);
    QByteArray out(4, Qt::Uninitialized);
    qToBigEndian<quint32>(quint32(json.size()), out.data());
    return out + json;
}

inline QString opKey() { return QStringLiteral("op"); }

} // namespace jv::sync
