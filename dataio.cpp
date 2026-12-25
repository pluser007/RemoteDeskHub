#include "dataio.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonValue>
#include <QFile>
#include <QFileInfo>
#include <QDateTime>
#include <QDir>
#include <QRegularExpression>
#include <QStandardPaths>

namespace DataIO {

static bool jsonBool(const QJsonObject &o, const char *key, bool def = false)
{
    if (!o.contains(key) || o.value(key).isNull()) return def;
    return o.value(key).toBool(def);
}

static int jsonInt(const QJsonObject &o, const char *key, int def = 0)
{
    if (!o.contains(key) || o.value(key).isNull()) return def;
    if (o.value(key).isString()) {
        bool ok = false;
        int v = o.value(key).toString().trimmed().toInt(&ok);
        return ok ? v : def;
    }
    return o.value(key).toInt(def);
}

static QString jsonStr(const QJsonObject &o, const char *key, const QString &def = QString())
{
    if (!o.contains(key) || o.value(key).isNull()) return def;
    return o.value(key).toVariant().toString();
}

static QStringList jsonStringList(const QJsonValue &v)
{
    QStringList out;
    if (v.isArray()) {
        for (const QJsonValue &e : v.toArray()) {
            QString s = e.toVariant().toString().trimmed();
            if (!s.isEmpty()) out << s;
        }
    } else if (v.isString()) {
        for (const QString &s : v.toString().split(QRegularExpression("[,;，；]"), QString::SkipEmptyParts)) {
            QString t = s.trimmed();
            if (!t.isEmpty()) out << t;
        }
    }
    return out;
}

// ---------- 1Remote JSON ----------

QJsonObject to1Remote(const Session &s)
{
    const QString proto = protocolName(s.protocol);
    const bool full = s.rdpAutoFullScreen || s.fullScreen;

    QJsonObject o;
    o["IsAdministrativePurposes"] = false;
    o["Domain"] = s.domain;
    o["LoadBalanceInfo"] = "";
    o["RdpFullScreenFlag"] = 1;
    o["IsConnWithFullScreen"] = full;
    o["IsFullScreenWithConnectionBar"] = true;
    o["IsPinTheConnectionBarByDefault"] = false;
    o["RdpWindowResizeMode"] = 0;
    o["RdpWidth"] = s.width > 0 ? s.width : 1280;
    o["RdpHeight"] = s.height > 0 ? s.height : 800;
    o["IsScaleFactorFollowSystem"] = (s.rdpDesktopScale == 100);
    o["ScaleFactorCustomValue"] = s.rdpDesktopScale > 0 ? s.rdpDesktopScale : 100;
    o["DisplayPerformance"] = 0;
    o["EnableClipboard"] = true;
    o["EnableDiskDrives"] = false;
    o["EnableRedirectDrivesPlugIn"] = false;
    o["EnableRedirectCameras"] = false;
    o["EnableKeyCombinations"] = true;
    o["AudioRedirectionMode"] = 0;
    o["AudioQualityMode"] = 0;
    o["EnableAudioCapture"] = false;
    o["EnablePorts"] = false;
    o["EnablePrinters"] = false;
    o["EnableSmartCardsAndWinHello"] = false;
    o["MstscModeEnabled"] = false;
    o["RdpFileAdditionalSettings"] = "";
    o["RdpControlAdditionalSettings"] = "";
    o["GatewayMode"] = 2;
    o["GatewayBypassForLocalAddress"] = true;
    o["GatewayHostName"] = "";
    o["GatewayLogonMethod"] = 0;
    o["GatewayUserName"] = "";
    o["GatewayPassword"] = "";
    o["UserName"] = s.username;
    o["AskPasswordWhenConnect"] = false;
    o["Password"] = s.password;
    o["UsePrivateKeyForConnect"] = !s.keyFile.isEmpty();
    o["PrivateKey"] = s.keyFile;
    o["Address"] = s.host;
    o["Port"] = QString::number(s.port);
    o["AlternateCredentials"] = QJsonArray();
    o["IsPingBeforeConnect"] = true;
    o["IsAutoAlternateAddressSwitching"] = true;
    o["Protocol"] = proto;
    o["ClassVersion"] = proto + ".V1";
    o["DisplayName"] = s.name;
    o["AlwaysOpenInNewTabWindow"] = false;
    QJsonArray tags;
    for (const QString &t : jsonStringList(s.tags)) tags.append(t);
    o["Tags"] = tags;
    o["IconBase64"] = "";
    o["ColorHex"] = "#00000000";
    o["CommandBeforeConnected"] = "";
    o["HideCommandBeforeConnectedWindow"] = false;
    o["CommandAfterDisconnected"] = "";
    o["Note"] = s.notes;
    o["SelectedRunnerName"] = "";
    // Extra field ignored by 1Remote, preserves grouping in a round-trip import.
    o["Group"] = s.group.isEmpty() ? "默认分组" : s.group;
    o["RdpAdaptWindow"] = s.rdpAdaptWindow;
    return o;
}

bool from1Remote(const QJsonObject &o, Session *out)
{
    if (!out) return false;
    const QString proto = jsonStr(o, "Protocol", "RDP").trimmed().toUpper();
    if (proto != "RDP" && proto != "VNC" && proto != "SSH")
        return false; // unsupported 1Remote protocol (e.g. SFTP / Telnet)

    Session s;
    s.name = jsonStr(o, "DisplayName", jsonStr(o, "Name")).trimmed();
    if (s.name.isEmpty()) s.name = jsonStr(o, "Address", "未命名连接");
    s.protocol = protocolFromName(proto);
    s.host = jsonStr(o, "Address", jsonStr(o, "Host")).trimmed();
    s.port = jsonInt(o, "Port", s.defaultPort());
    s.username = jsonStr(o, "UserName", jsonStr(o, "Username"));
    s.password = jsonStr(o, "Password");
    s.domain = jsonStr(o, "Domain");
    s.keyFile = jsonStr(o, "PrivateKey");

    int w = jsonInt(o, "RdpWidth", 0);
    int h = jsonInt(o, "RdpHeight", 0);
    s.width = w > 0 ? w : 1280;
    s.height = h > 0 ? h : 800;
    s.colorDepth = 32;

    const bool followSystem = jsonBool(o, "IsScaleFactorFollowSystem", true);
    int scale = jsonInt(o, "ScaleFactorCustomValue", 100);
    if (followSystem || scale <= 0) scale = 100;
    if (scale != 100 && scale != 125 && scale != 150 && scale != 200 && scale != 250 && scale != 300)
        scale = 100;
    s.rdpDesktopScale = scale;

    const bool full = jsonBool(o, "IsConnWithFullScreen", false);
    s.fullScreen = full;
    s.rdpAutoFullScreen = full;
    s.rdpAdaptWindow = jsonBool(o, "RdpAdaptWindow", false);

    QStringList tags = jsonStringList(o.value("Tags"));
    s.tags = tags.join(", ");
    s.notes = jsonStr(o, "Note", jsonStr(o, "Notes"));
    s.group = jsonStr(o, "Group", jsonStr(o, "GroupName", "默认分组")).trimmed();
    if (s.group.isEmpty()) s.group = "默认分组";

    if (!s.isValid()) return false;
    *out = s;
    return true;
}

bool export1Remote(const QList<Session> &sessions, const QString &filePath, QString *error)
{
    QJsonArray arr;
    for (const Session &s : sessions) arr.append(to1Remote(s));
    return writeJsonDoc(filePath, QJsonDocument(arr), error);
}

bool import1Remote(const QString &filePath, QList<Session> *out, QString *error)
{
    QJsonDocument doc;
    if (!readJsonDoc(filePath, &doc, error)) return false;
    QJsonArray arr;
    if (doc.isArray()) {
        arr = doc.array();
    } else if (doc.isObject()) {
        const QJsonObject root = doc.object();
        for (const char *k : {"Connections", "Sessions", "Items", "Data"})
            if (root.value(k).isArray()) { arr = root.value(k).toArray(); break; }
    }
    if (arr.isEmpty()) {
        if (error) *error = "文件中没有找到连接数组";
        return false;
    }
    if (out) out->clear();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        Session s;
        if (from1Remote(v.toObject(), &s) && out) out->append(s);
    }
    return true;
}

// ---------- RemoteDeskHub full backup ----------

QJsonObject toBackupObject(const Session &s)
{
    QJsonObject o;
    o["name"] = s.name;
    o["protocol"] = protocolName(s.protocol);
    o["host"] = s.host;
    o["port"] = s.port;
    o["username"] = s.username;
    o["password"] = s.password;
    o["group"] = s.group;
    o["tags"] = s.tags;
    o["notes"] = s.notes;
    o["width"] = s.width;
    o["height"] = s.height;
    o["colorDepth"] = s.colorDepth;
    o["fullScreen"] = s.fullScreen;
    o["sshTunnel"] = s.sshTunnel;
    o["sshTunnelPort"] = s.sshTunnelPort;
    o["vncPassword"] = s.vncPassword;
    o["vncEncoding"] = s.vncEncoding;
    o["vncCompressLevel"] = s.vncCompressLevel;
    o["vncQualityLevel"] = s.vncQualityLevel;
    o["vncCursorMode"] = s.vncCursorMode;
    o["domain"] = s.domain;
    o["rdpAdaptWindow"] = s.rdpAdaptWindow;
    o["rdpAutoFullScreen"] = s.rdpAutoFullScreen;
    o["rdpDesktopScale"] = s.rdpDesktopScale;
    o["keyFile"] = s.keyFile;
    if (s.createdAt.isValid()) o["createdAt"] = s.createdAt.toString(Qt::ISODate);
    if (s.updatedAt.isValid()) o["updatedAt"] = s.updatedAt.toString(Qt::ISODate);
    return o;
}

bool fromBackupObject(const QJsonObject &o, Session *out)
{
    if (!out) return false;
    Session s;
    s.name = jsonStr(o, "name").trimmed();
    s.protocol = protocolFromName(jsonStr(o, "protocol", "SSH"));
    s.host = jsonStr(o, "host").trimmed();
    s.port = jsonInt(o, "port", s.defaultPort());
    s.username = jsonStr(o, "username");
    s.password = jsonStr(o, "password");
    s.group = jsonStr(o, "group", "默认分组");
    s.tags = jsonStr(o, "tags");
    s.notes = jsonStr(o, "notes");
    s.width = jsonInt(o, "width", 1280);
    s.height = jsonInt(o, "height", 800);
    s.colorDepth = jsonInt(o, "colorDepth", 32);
    s.fullScreen = jsonBool(o, "fullScreen");
    s.sshTunnel = jsonBool(o, "sshTunnel");
    s.sshTunnelPort = jsonInt(o, "sshTunnelPort", 22);
    s.vncPassword = jsonStr(o, "vncPassword");
    s.vncEncoding = jsonInt(o, "vncEncoding", 0);
    s.vncCompressLevel = o.contains("vncCompressLevel") ? jsonInt(o, "vncCompressLevel", -1) : -1;
    s.vncQualityLevel = o.contains("vncQualityLevel") ? jsonInt(o, "vncQualityLevel", -1) : -1;
    s.vncCursorMode = qBound(0, jsonInt(o, "vncCursorMode", 1), 2);
    s.domain = jsonStr(o, "domain");
    s.rdpAdaptWindow = jsonBool(o, "rdpAdaptWindow");
    s.rdpAutoFullScreen = jsonBool(o, "rdpAutoFullScreen");
    s.rdpDesktopScale = jsonInt(o, "rdpDesktopScale", 100);
    if (s.rdpDesktopScale <= 0) s.rdpDesktopScale = 100;
    s.keyFile = jsonStr(o, "keyFile");
    s.createdAt = QDateTime::fromString(jsonStr(o, "createdAt"), Qt::ISODate);
    s.updatedAt = QDateTime::fromString(jsonStr(o, "updatedAt"), Qt::ISODate);
    if (!s.isValid()) return false;
    *out = s;
    return true;
}

bool exportBackup(const QList<Session> &sessions, const QString &filePath, QString *error)
{
    QJsonArray arr;
    for (const Session &s : sessions) arr.append(toBackupObject(s));
    QJsonObject root;
    root["format"] = "RemoteDeskHubBackup";
    root["version"] = 1;
    root["app"] = "RemoteDeskHub";
    root["createdAt"] = QDateTime::currentDateTime().toString(Qt::ISODate);
    root["count"] = sessions.size();
    root["sessions"] = arr;
    return writeJsonDoc(filePath, QJsonDocument(root), error);
}

bool importBackup(const QString &filePath, QList<Session> *out, QString *error)
{
    QJsonDocument doc;
    if (!readJsonDoc(filePath, &doc, error)) return false;
    const QString fmt = doc.isObject() ? doc.object().value("format").toString() : QString();
    if (fmt != "RemoteDeskHubBackup" && fmt != "RemoteHubBackup") {
        if (error) *error = "不是有效的 RemoteDeskHub 备份文件";
        return false;
    }
    const QJsonArray arr = doc.object().value("sessions").toArray();
    if (out) out->clear();
    for (const QJsonValue &v : arr) {
        if (!v.isObject()) continue;
        Session s;
        if (fromBackupObject(v.toObject(), &s) && out) out->append(s);
    }
    return true;
}

// ---------- helpers ----------

QString identityOf(const Session &s)
{
    return QString("%1|%2|%3|%4").arg(protocolName(s.protocol), s.name.trimmed().toLower(),
                                      s.host.trimmed().toLower()).arg(s.port);
}

QString defaultBackupFileName()
{
    return "RemoteDeskHub-backup-" + QDateTime::currentDateTime().toString("yyyyMMdd-HHmmss") + ".json";
}

bool readJsonDoc(const QString &filePath, QJsonDocument *doc, QString *error)
{
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (error) *error = "无法打开文件：" + f.errorString();
        return false;
    }
    QByteArray data = f.readAll();
    // Strip UTF-8 BOM (1Remote exports include one)
    if (data.size() >= 3 && (uchar)data[0] == 0xEF && (uchar)data[1] == 0xBB && (uchar)data[2] == 0xBF)
        data.remove(0, 3);
    QJsonParseError pe;
    *doc = QJsonDocument::fromJson(data, &pe);
    if (pe.error != QJsonParseError::NoError) {
        if (error) *error = "JSON 解析失败：" + pe.errorString();
        return false;
    }
    return true;
}

bool writeJsonDoc(const QString &filePath, const QJsonDocument &doc, QString *error)
{
    QFileInfo fi(filePath);
    if (fi.dir().exists() == false && !QDir().mkpath(fi.absolutePath())) {
        if (error) *error = "无法创建目标目录";
        return false;
    }
    QFile f(filePath);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        if (error) *error = "无法写入文件：" + f.errorString();
        return false;
    }
    if (f.write(doc.toJson(QJsonDocument::Indented)) < 0) {
        if (error) *error = "写入失败：" + f.errorString();
        return false;
    }
    return true;
}

} // namespace DataIO
