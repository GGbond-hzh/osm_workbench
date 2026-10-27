#include "databasetable.h"

#include <QtCore/qjsonarray.h>
#include <QtCore/qjsondocument.h>
#include <QtCore/qjsonobject.h>
#include <QtCore/qdir.h>
#include <QMimeData>

namespace app {

namespace {

constexpr int kJsonVersion = 1;

QString jsonString(const QJsonObject &object, const char *key)
{
    const QJsonValue value = object.value(QLatin1String(key));
    return value.isString() ? value.toString() : QString();
}

} // namespace

QString DatabaseTable::displayName() const
{
    return schema.isEmpty() ? name : schema + QLatin1Char('.') + name;
}

QString DatabaseTable::sourceText() const
{
    if (providerKey == QLatin1String("sqlite"))
        return QStringLiteral("sqlite:///%1").arg(QDir::toNativeSeparators(path));
    const QString hostText = host.isEmpty() ? QStringLiteral("localhost") : host;
    return QStringLiteral("postgresql://%1:%2/%3")
        .arg(hostText)
        .arg(port)
        .arg(database);
}

QString DatabaseTable::layerId() const
{
    // 可读且稳定：同一张表同一几何列 → 同一个 id（重复导入覆盖）。
    const QString source = providerKey == QLatin1String("sqlite") ? path : sourceText();
    return QStringLiteral("db:%1|%2|%3|%4")
        .arg(providerKey, source, displayName(), geometryColumn);
}

QByteArray DatabaseTable::toJson() const
{
    QJsonObject object;
    object.insert(QStringLiteral("version"), kJsonVersion);
    object.insert(QStringLiteral("providerKey"), providerKey);
    object.insert(QStringLiteral("host"), host);
    object.insert(QStringLiteral("port"), port);
    object.insert(QStringLiteral("database"), database);
    object.insert(QStringLiteral("userName"), userName);
    object.insert(QStringLiteral("password"), password);
    object.insert(QStringLiteral("path"), path);
    object.insert(QStringLiteral("schema"), schema);
    object.insert(QStringLiteral("name"), name);
    object.insert(QStringLiteral("geometryColumn"), geometryColumn);
    object.insert(QStringLiteral("keyColumn"), keyColumn);
    object.insert(QStringLiteral("spatial"), spatial);
    object.insert(QStringLiteral("wkbTypeName"), wkbTypeName);
    object.insert(QStringLiteral("crsAuthId"), crsAuthId);
    object.insert(QStringLiteral("issue"), issue);
    return QJsonDocument(object).toJson(QJsonDocument::Compact);
}

bool DatabaseTable::fromJson(const QByteArray &json, DatabaseTable *table, QString *error)
{
    if (error)
        error->clear();
    if (!table) {
        if (error)
            *error = QStringLiteral("输出参数为空");
        return false;
    }
    if (json.isEmpty()) {
        if (error)
            *error = QStringLiteral("拖放载荷为空");
        return false;
    }

    QJsonParseError parseError;
    const QJsonDocument document = QJsonDocument::fromJson(json, &parseError);
    if (parseError.error != QJsonParseError::NoError || !document.isObject()) {
        if (error)
            *error = QStringLiteral("拖放载荷不是合法的 JSON：%1").arg(parseError.errorString());
        return false;
    }
    const QJsonObject object = document.object();
    if (object.value(QStringLiteral("version")).toInt() != kJsonVersion) {
        if (error)
            *error = QStringLiteral("拖放载荷版本不受支持");
        return false;
    }

    DatabaseTable parsed;
    parsed.providerKey = jsonString(object, "providerKey");
    parsed.host = jsonString(object, "host");
    parsed.port = object.value(QStringLiteral("port")).toInt(5432);
    parsed.database = jsonString(object, "database");
    parsed.userName = jsonString(object, "userName");
    parsed.password = jsonString(object, "password");
    parsed.path = jsonString(object, "path");
    parsed.schema = jsonString(object, "schema");
    parsed.name = jsonString(object, "name");
    parsed.geometryColumn = jsonString(object, "geometryColumn");
    parsed.keyColumn = jsonString(object, "keyColumn");
    parsed.spatial = object.value(QStringLiteral("spatial")).toBool(true);
    parsed.wkbTypeName = jsonString(object, "wkbTypeName");
    parsed.crsAuthId = jsonString(object, "crsAuthId");
    parsed.issue = jsonString(object, "issue");

    if (parsed.providerKey.isEmpty() || parsed.name.isEmpty()) {
        if (error)
            *error = QStringLiteral("拖放载荷缺少数据源类型或表名");
        return false;
    }
    if (parsed.providerKey == QLatin1String("sqlite") && parsed.path.isEmpty()) {
        if (error)
            *error = QStringLiteral("拖放载荷缺少 SQLite 文件路径");
        return false;
    }

    *table = parsed;
    return true;
}

QMimeData *createDatabaseTableMimeData(const DatabaseTable &table)
{
    if (table.providerKey.isEmpty() || table.name.isEmpty())
        return nullptr;
    auto *mime = new QMimeData;
    mime->setData(QString::fromLatin1(kDatabaseTableMimeType), table.toJson());
    return mime;
}

bool isDatabaseTableMime(const QMimeData *mime)
{
    return mime && mime->hasFormat(QString::fromLatin1(kDatabaseTableMimeType));
}

bool databaseTableFromMimeData(const QMimeData *mime, DatabaseTable *table)
{
    if (!isDatabaseTableMime(mime))
        return false;
    return DatabaseTable::fromJson(
        mime->data(QString::fromLatin1(kDatabaseTableMimeType)), table);
}

core::DataSourceURI dataSourceUri(const DatabaseTable &table)
{
    QUrl url;
    if (table.providerKey == QLatin1String("sqlite")) {
        url = QUrl::fromLocalFile(table.path);
        url.setScheme(QStringLiteral("sqlite"));
    } else {
        url.setScheme(QStringLiteral("postgresql"));
        url.setHost(table.host);
        url.setPort(table.port);
        url.setPath(QLatin1Char('/') + table.database);
        if (!table.userName.isEmpty())
            url.setUserName(table.userName);
        if (!table.password.isEmpty())
            url.setPassword(table.password);
    }
    core::DataSourceURI uri(url.toString(QUrl::FullyEncoded));
    if (!table.name.isEmpty())
        uri.setParam(QStringLiteral("layer"), table.name);
    if (!table.schema.isEmpty())
        uri.setParam(QStringLiteral("schema"), table.schema);
    if (!table.geometryColumn.isEmpty())
        uri.setParam(QStringLiteral("geometry"), table.geometryColumn);
    if (!table.keyColumn.isEmpty())
        uri.setParam(QStringLiteral("key"), table.keyColumn);
    return uri;
}

} // namespace app
