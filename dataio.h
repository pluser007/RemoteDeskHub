#ifndef DATAIO_H
#define DATAIO_H

#include "session.h"
#include <QJsonObject>
#include <QString>

// Data interchange with 1Remote (JSON) and full backup/restore.
namespace DataIO {

// ---------- 1Remote JSON ----------
// 1Remote exports a JSON array of connection objects (e.g. RDP.V1 / VNC.V1 / SSH.V1).
QJsonObject to1Remote(const Session &s);
bool from1Remote(const QJsonObject &o, Session *out);
bool export1Remote(const QList<Session> &sessions, const QString &filePath, QString *error = nullptr);
bool import1Remote(const QString &filePath, QList<Session> *out, QString *error = nullptr);

// ---------- RemoteDeskHub full backup ----------
// A machine-independent JSON document containing every session field in plaintext
// (credentials are re-encrypted by SessionStore on restore).
QJsonObject toBackupObject(const Session &s);
bool fromBackupObject(const QJsonObject &o, Session *out);
bool exportBackup(const QList<Session> &sessions, const QString &filePath, QString *error = nullptr);
bool importBackup(const QString &filePath, QList<Session> *out, QString *error = nullptr);

// ---------- helpers ----------
QString identityOf(const Session &s);           // duplicate detection key
QString defaultBackupFileName();                // timestamped file name
bool readJsonDoc(const QString &filePath, QJsonDocument *doc, QString *error);
bool writeJsonDoc(const QString &filePath, const QJsonDocument &doc, QString *error);

} // namespace DataIO

#endif // DATAIO_H
