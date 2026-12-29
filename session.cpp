#include "session.h"

#include <QSqlQuery>
#include <QSqlError>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>
#include <QCryptographicHash>
#include <QUuid>
#include <QDebug>

#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/crypto.h>

QString protocolName(Protocol p)
{
    switch (p) {
    case Protocol::SSH: return "SSH";
    case Protocol::VNC: return "VNC";
    case Protocol::RDP: return "RDP";
    }
    return "SSH";
}

Protocol protocolFromName(const QString &s)
{
    QString t = s.trimmed().toUpper();
    if (t == "VNC") return Protocol::VNC;
    if (t == "RDP") return Protocol::RDP;
    return Protocol::SSH;
}

int Session::defaultPort() const
{
    switch (protocol) {
    case Protocol::SSH: return 22;
    case Protocol::VNC: return 5900;
    case Protocol::RDP: return 3389;
    }
    return 22;
}

bool Session::isValid() const
{
    return !name.trimmed().isEmpty() && !host.trimmed().isEmpty() && port > 0 && port <= 65535;
}

// ---------- AES-256-CBC encryption for stored credentials ----------

static QByteArray deriveKey()
{
    // Derive a stable key from machine-id + home directory + a public
    // application salt so credentials are not stored in cleartext on disk.
    // The salt is intentionally fixed (not a secret) and kept for backward
    // compatibility with sessions encrypted by earlier releases.
    QByteArray seed = "RemoteHub-UOS-LoongArch-Key-v1";
    QFile f("/etc/machine-id");
    if (f.open(QIODevice::ReadOnly)) {
        seed += f.readAll().trimmed();
    }
    seed += QStandardPaths::writableLocation(QStandardPaths::HomeLocation).toUtf8();
    return QCryptographicHash::hash(seed, QCryptographicHash::Sha256); // 32 bytes
}

QString SessionStore::encrypt(const QString &plain)
{
    if (plain.isEmpty()) return QString();
    QByteArray key = deriveKey();
    unsigned char iv[16];
    RAND_bytes(iv, sizeof(iv));
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return QString();
    QByteArray in = plain.toUtf8();
    QByteArray out(in.size() + EVP_MAX_BLOCK_LENGTH, '\0');
    int len1 = 0, len2 = 0;
    EVP_EncryptInit_ex(ctx, EVP_aes_256_cbc(), nullptr,
                       reinterpret_cast<const unsigned char *>(key.constData()), iv);
    EVP_EncryptUpdate(ctx, reinterpret_cast<unsigned char *>(out.data()), &len1,
                      reinterpret_cast<const unsigned char *>(in.constData()), in.size());
    EVP_EncryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(out.data()) + len1, &len2);
    EVP_CIPHER_CTX_free(ctx);
    out.resize(len1 + len2);
    QByteArray blob;
    blob.append(reinterpret_cast<const char *>(iv), 16);
    blob.append(out);
    return "AES1:" + QString::fromLatin1(blob.toBase64());
}

QString SessionStore::decrypt(const QString &cipher)
{
    if (cipher.isEmpty()) return QString();
    if (!cipher.startsWith("AES1:")) return cipher; // legacy plaintext
    QByteArray blob = QByteArray::fromBase64(cipher.mid(5).toLatin1());
    if (blob.size() < 32) return QString();
    QByteArray key = deriveKey();
    const unsigned char *iv = reinterpret_cast<const unsigned char *>(blob.constData());
    const unsigned char *in = reinterpret_cast<const unsigned char *>(blob.constData() + 16);
    int inLen = blob.size() - 16;
    EVP_CIPHER_CTX *ctx = EVP_CIPHER_CTX_new();
    if (!ctx) return QString();
    QByteArray out(inLen + EVP_MAX_BLOCK_LENGTH, '\0');
    int len1 = 0, len2 = 0;
    EVP_DecryptInit_ex(ctx, EVP_aes_256_cbc(), nullptr,
                       reinterpret_cast<const unsigned char *>(key.constData()), iv);
    EVP_DecryptUpdate(ctx, reinterpret_cast<unsigned char *>(out.data()), &len1, in, inLen);
    int ok = EVP_DecryptFinal_ex(ctx, reinterpret_cast<unsigned char *>(out.data()) + len1, &len2);
    EVP_CIPHER_CTX_free(ctx);
    if (ok != 1) return QString();
    out.resize(len1 + len2);
    return QString::fromUtf8(out);
}

// ---------- SessionStore ----------

SessionStore &SessionStore::instance()
{
    static SessionStore s;
    return s;
}

SessionStore::SessionStore()
{
    init();
}

QSqlDatabase SessionStore::db() const
{
    return QSqlDatabase::database("remotedeskhub_db");
}

void SessionStore::init()
{
    QString dir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
    QDir().mkpath(dir);
    QString path = dir + "/sessions.db";

    // Migrate data from the previous "RemoteHub" name so existing sessions,
    // credentials and automatic snapshots survive the rename.
    if (!QFileInfo::exists(path)) {
        const QString oldDir = QDir::homePath() + "/.local/share/RemoteHub/RemoteHub";
        if (QFileInfo::exists(oldDir + "/sessions.db")) {
            const QStringList suffix = {"", "-wal", "-shm"};
            for (const QString &s : suffix) {
                if (QFileInfo::exists(oldDir + "/sessions.db" + s))
                    QFile::copy(oldDir + "/sessions.db" + s, path + s);
            }
            if (QDir(oldDir + "/auto-backups").exists()) {
                QDir().mkpath(dir + "/auto-backups");
                const QStringList snaps = QDir(oldDir + "/auto-backups").entryList(QDir::Files);
                for (const QString &snap : snaps)
                    QFile::copy(oldDir + "/auto-backups/" + snap, dir + "/auto-backups/" + snap);
            }
        }
    }

    QSqlDatabase d = QSqlDatabase::addDatabase("QSQLITE", "remotedeskhub_db");
    d.setDatabaseName(path);
    if (!d.open()) {
        qWarning() << "Cannot open database:" << d.lastError().text();
        return;
    }
    QSqlQuery q(d);
    q.exec("PRAGMA journal_mode=WAL;");
    q.exec("CREATE TABLE IF NOT EXISTS sessions ("
           "id INTEGER PRIMARY KEY AUTOINCREMENT,"
           "name TEXT NOT NULL,"
           "protocol TEXT NOT NULL,"
           "host TEXT NOT NULL,"
           "port INTEGER NOT NULL,"
           "username TEXT,"
           "password TEXT,"
           "\"group\" TEXT,"
           "tags TEXT,"
           "notes TEXT,"
           "width INTEGER DEFAULT 1280,"
           "height INTEGER DEFAULT 800,"
           "color_depth INTEGER DEFAULT 32,"
           "full_screen INTEGER DEFAULT 0,"
           "ssh_tunnel INTEGER DEFAULT 0,"
           "ssh_tunnel_port INTEGER DEFAULT 22,"
           "vnc_password TEXT,"
           "vnc_encoding INTEGER DEFAULT 0,"
           "vnc_compress_level INTEGER DEFAULT -1,"
           "vnc_quality_level INTEGER DEFAULT -1,"
           "vnc_cursor_mode INTEGER DEFAULT 1,"
           "domain TEXT,"
           "rdp_adapt_window INTEGER DEFAULT 0,"
           "rdp_auto_fullscreen INTEGER DEFAULT 0,"
           "rdp_desktop_scale INTEGER DEFAULT 100,"
           "key_file TEXT,"
           "created_at TEXT,"
           "updated_at TEXT);");
    q.exec("CREATE TABLE IF NOT EXISTS history ("
           "session_id INTEGER PRIMARY KEY,"
           "name TEXT NOT NULL,"
           "protocol TEXT NOT NULL,"
           "host TEXT NOT NULL,"
           "port INTEGER NOT NULL,"
           "username TEXT,"
           "password TEXT,"
           "connected_at TEXT NOT NULL);");
    q.exec("CREATE TABLE IF NOT EXISTS groups (name TEXT PRIMARY KEY);");
    q.exec("INSERT OR IGNORE INTO groups (name) VALUES ('默认分组');");

    // Migrate existing databases created before the RDP display options existed
    QStringList existing;
    if (q.exec("PRAGMA table_info(sessions);")) {
        while (q.next()) existing << q.value("name").toString();
    }
    struct Migration { const char *name; const char *sql; };
    const Migration migrations[] = {
        {"rdp_adapt_window", "ALTER TABLE sessions ADD COLUMN rdp_adapt_window INTEGER DEFAULT 0;"},
        {"rdp_auto_fullscreen", "ALTER TABLE sessions ADD COLUMN rdp_auto_fullscreen INTEGER DEFAULT 0;"},
        {"rdp_desktop_scale", "ALTER TABLE sessions ADD COLUMN rdp_desktop_scale INTEGER DEFAULT 100;"},
        {"vnc_password", "ALTER TABLE sessions ADD COLUMN vnc_password TEXT;"},
        {"vnc_encoding", "ALTER TABLE sessions ADD COLUMN vnc_encoding INTEGER DEFAULT 0;"},
        {"vnc_compress_level", "ALTER TABLE sessions ADD COLUMN vnc_compress_level INTEGER DEFAULT -1;"},
        {"vnc_quality_level", "ALTER TABLE sessions ADD COLUMN vnc_quality_level INTEGER DEFAULT -1;"},
        {"vnc_cursor_mode", "ALTER TABLE sessions ADD COLUMN vnc_cursor_mode INTEGER DEFAULT 1;"},
    };
    for (const Migration &m : migrations) {
        if (!existing.contains(m.name)) q.exec(m.sql);
    }
    // v1.0.3: switch the default VNC cursor mode to "local cursor".
    // One-time migration of legacy sessions that were created with the old
    // default (0 = server cursor) so they pick up the new default immediately,
    // without overriding any choice made after upgrading.
    int schemaVer = 0;
    if (q.exec("PRAGMA user_version;") && q.next()) schemaVer = q.value(0).toInt();
    if (schemaVer < 3) {
        q.exec("UPDATE sessions SET vnc_cursor_mode = 1 WHERE vnc_cursor_mode = 0;");
        q.exec("PRAGMA user_version = 3;");
    }
    // v1.0.4: keep schema version in step; never rewrite saved desktop scales.
    if (schemaVer < 4) {
        q.exec("PRAGMA user_version = 4;");
    }
    QStringList historyCols;
    if (q.exec("PRAGMA table_info(history);")) {
        while (q.next()) historyCols << q.value("name").toString();
    }
    if (!historyCols.contains("password"))
        q.exec("ALTER TABLE history ADD COLUMN password TEXT;");

    // Seed the groups table with all groups referenced by existing sessions.
    QSqlQuery sq(d);
    if (sq.exec("SELECT DISTINCT \"group\" FROM sessions")) {
        while (sq.next()) {
            QString g = sq.value(0).toString().trimmed();
            if (g.isEmpty()) continue;
            QSqlQuery ig(d);
            ig.prepare("INSERT OR IGNORE INTO groups (name) VALUES (?)");
            ig.addBindValue(g);
            ig.exec();
        }
    }
}

QList<Session> SessionStore::all() const
{
    QList<Session> list;
    QSqlQuery q(db());
    if (!q.exec("SELECT * FROM sessions ORDER BY \"group\", name")) return list;
    while (q.next()) {
        Session s;
        s.id = q.value("id").toInt();
        s.name = q.value("name").toString();
        s.protocol = protocolFromName(q.value("protocol").toString());
        s.host = q.value("host").toString();
        s.port = q.value("port").toInt();
        s.username = q.value("username").toString();
        s.password = decrypt(q.value("password").toString());
        s.group = q.value("group").toString();
        s.tags = q.value("tags").toString();
        s.notes = q.value("notes").toString();
        s.width = q.value("width").toInt();
        s.height = q.value("height").toInt();
        s.colorDepth = q.value("color_depth").toInt();
        s.fullScreen = q.value("full_screen").toBool();
        s.sshTunnel = q.value("ssh_tunnel").toBool();
        s.sshTunnelPort = q.value("ssh_tunnel_port").toInt();
        s.vncPassword = decrypt(q.value("vnc_password").toString());
        s.vncEncoding = q.value("vnc_encoding").toInt();
        s.vncCompressLevel = q.value("vnc_compress_level").isNull() ? -1 : q.value("vnc_compress_level").toInt();
        s.vncQualityLevel = q.value("vnc_quality_level").isNull() ? -1 : q.value("vnc_quality_level").toInt();
        s.vncCursorMode = q.value("vnc_cursor_mode").isNull()
                          ? 1 : qBound(0, q.value("vnc_cursor_mode").toInt(), 2);
        s.domain = q.value("domain").toString();
        s.rdpAdaptWindow = q.value("rdp_adapt_window").toBool();
        s.rdpAutoFullScreen = q.value("rdp_auto_fullscreen").toBool();
        int scale = q.value("rdp_desktop_scale").toInt();
        s.rdpDesktopScale = scale > 0 ? scale : 100;
        s.keyFile = q.value("key_file").toString();
        s.createdAt = QDateTime::fromString(q.value("created_at").toString(), Qt::ISODate);
        s.updatedAt = QDateTime::fromString(q.value("updated_at").toString(), Qt::ISODate);
        list.append(s);
    }
    return list;
}

Session SessionStore::get(int id) const
{
    for (const Session &s : all())
        if (s.id == id) return s;
    return Session();
}

bool SessionStore::add(Session &s)
{
    QSqlQuery q(db());
    q.prepare("INSERT INTO sessions (name,protocol,host,port,username,password,\"group\",tags,notes,"
              "width,height,color_depth,full_screen,ssh_tunnel,ssh_tunnel_port,"
              "vnc_password,vnc_encoding,vnc_compress_level,vnc_quality_level,vnc_cursor_mode,domain,"
              "rdp_adapt_window,rdp_auto_fullscreen,rdp_desktop_scale,key_file,"
              "created_at,updated_at) VALUES (?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?,?)");
    q.addBindValue(s.name);
    q.addBindValue(protocolName(s.protocol));
    q.addBindValue(s.host);
    q.addBindValue(s.port);
    q.addBindValue(s.username);
    q.addBindValue(encrypt(s.password));
    q.addBindValue(s.group);
    q.addBindValue(s.tags);
    q.addBindValue(s.notes);
    q.addBindValue(s.width);
    q.addBindValue(s.height);
    q.addBindValue(s.colorDepth);
    q.addBindValue(s.fullScreen ? 1 : 0);
    q.addBindValue(s.sshTunnel ? 1 : 0);
    q.addBindValue(s.sshTunnelPort);
    q.addBindValue(encrypt(s.vncPassword));
    q.addBindValue(s.vncEncoding);
    q.addBindValue(s.vncCompressLevel);
    q.addBindValue(s.vncQualityLevel);
    q.addBindValue(s.vncCursorMode);
    q.addBindValue(s.domain);
    q.addBindValue(s.rdpAdaptWindow ? 1 : 0);
    q.addBindValue(s.rdpAutoFullScreen ? 1 : 0);
    q.addBindValue(s.rdpDesktopScale > 0 ? s.rdpDesktopScale : 100);
    q.addBindValue(s.keyFile);
    QString now = QDateTime::currentDateTime().toString(Qt::ISODate);
    q.addBindValue(now);
    q.addBindValue(now);
    if (!q.exec()) { qWarning() << q.lastError(); return false; }
    s.id = q.lastInsertId().toInt();
    QString g = s.group.trimmed();
    if (g.isEmpty()) g = "默认分组";
    addGroup(g);
    return true;
}

bool SessionStore::update(const Session &s)
{
    QSqlQuery q(db());
    q.prepare("UPDATE sessions SET name=?,protocol=?,host=?,port=?,username=?,password=?,"
              "\"group\"=?,tags=?,notes=?,width=?,height=?,color_depth=?,full_screen=?,"
              "ssh_tunnel=?,ssh_tunnel_port=?,vnc_password=?,vnc_encoding=?,"
              "vnc_compress_level=?,vnc_quality_level=?,vnc_cursor_mode=?,domain=?,rdp_adapt_window=?,"
              "rdp_auto_fullscreen=?,rdp_desktop_scale=?,key_file=?,updated_at=? WHERE id=?");
    q.addBindValue(s.name);
    q.addBindValue(protocolName(s.protocol));
    q.addBindValue(s.host);
    q.addBindValue(s.port);
    q.addBindValue(s.username);
    q.addBindValue(encrypt(s.password));
    q.addBindValue(s.group);
    q.addBindValue(s.tags);
    q.addBindValue(s.notes);
    q.addBindValue(s.width);
    q.addBindValue(s.height);
    q.addBindValue(s.colorDepth);
    q.addBindValue(s.fullScreen ? 1 : 0);
    q.addBindValue(s.sshTunnel ? 1 : 0);
    q.addBindValue(s.sshTunnelPort);
    q.addBindValue(encrypt(s.vncPassword));
    q.addBindValue(s.vncEncoding);
    q.addBindValue(s.vncCompressLevel);
    q.addBindValue(s.vncQualityLevel);
    q.addBindValue(s.vncCursorMode);
    q.addBindValue(s.domain);
    q.addBindValue(s.rdpAdaptWindow ? 1 : 0);
    q.addBindValue(s.rdpAutoFullScreen ? 1 : 0);
    q.addBindValue(s.rdpDesktopScale > 0 ? s.rdpDesktopScale : 100);
    q.addBindValue(s.keyFile);
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    q.addBindValue(s.id);
    if (!q.exec()) return false;
    QString g = s.group.trimmed();
    if (g.isEmpty()) g = "默认分组";
    addGroup(g);
    return true;
}

bool SessionStore::remove(int id)
{
    QSqlQuery q(db());
    q.prepare("DELETE FROM sessions WHERE id=?");
    q.addBindValue(id);
    return q.exec();
}

QStringList SessionStore::groups() const
{
    QStringList list;
    QSqlQuery q(db());
    if (q.exec("SELECT name FROM groups ORDER BY name")) {
        while (q.next()) {
            QString g = q.value(0).toString().trimmed();
            if (!g.isEmpty()) list << g;
        }
    }
    if (!list.contains("默认分组")) list.prepend("默认分组");
    else {
        list.removeAll("默认分组");
        list.prepend("默认分组");
    }
    return list;
}

bool SessionStore::addGroup(const QString &name)
{
    QString g = name.trimmed();
    if (g.isEmpty()) return false;
    QSqlQuery q(db());
    q.prepare("INSERT OR IGNORE INTO groups (name) VALUES (?)");
    q.addBindValue(g);
    return q.exec();
}

bool SessionStore::removeGroup(const QString &name)
{
    QString g = name.trimmed();
    if (g.isEmpty() || g == "默认分组") return false;
    QSqlQuery q(db());
    q.prepare("DELETE FROM groups WHERE name=?");
    q.addBindValue(g);
    return q.exec();
}

void SessionStore::recordConnection(const Session &s)
{
    int key = s.id;
    if (key <= 0) {
        // Quick connections are not saved as sessions: derive a stable negative
        // key from protocol+host+port so they still appear in history (and can
        // be reconnected from the history snapshot, credentials included).
        QString k = QString("quick:%1:%2:%3").arg(protocolName(s.protocol), s.host).arg(s.port);
        key = -1 - (int)(qHash(k) & 0x7fffffff);
    }
    QSqlQuery q(db());
    q.prepare("INSERT OR REPLACE INTO history "
              "(session_id,name,protocol,host,port,username,password,connected_at) "
              "VALUES (?,?,?,?,?,?,?,?)");
    q.addBindValue(key);
    q.addBindValue(s.name.isEmpty() ? s.host : s.name);
    q.addBindValue(protocolName(s.protocol));
    q.addBindValue(s.host);
    q.addBindValue(s.port);
    q.addBindValue(s.username);
    q.addBindValue(encrypt(s.password));
    q.addBindValue(QDateTime::currentDateTime().toString(Qt::ISODate));
    if (!q.exec()) return;
    // Keep only the 10 most recently connected sessions
    q.exec("DELETE FROM history WHERE session_id NOT IN "
           "(SELECT session_id FROM history ORDER BY connected_at DESC LIMIT 10)");
}

QList<ConnectionHistory> SessionStore::history(int limit) const
{
    QList<ConnectionHistory> list;
    QSqlQuery q(db());
    q.prepare("SELECT session_id,name,protocol,host,port,username,password,connected_at "
              "FROM history ORDER BY connected_at DESC LIMIT ?");
    q.addBindValue(limit);
    if (!q.exec()) return list;
    while (q.next()) {
        ConnectionHistory h;
        h.sessionId = q.value("session_id").toInt();
        h.name = q.value("name").toString();
        h.protocol = q.value("protocol").toString();
        h.host = q.value("host").toString();
        h.port = q.value("port").toInt();
        h.username = q.value("username").toString();
        h.password = decrypt(q.value("password").toString());
        h.connectedAt = QDateTime::fromString(q.value("connected_at").toString(), Qt::ISODate);
        list.append(h);
    }
    return list;
}

void SessionStore::clearHistory()
{
    QSqlQuery q(db());
    q.exec("DELETE FROM history");
}
