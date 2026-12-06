#include "browser/browserworker.h"

#include "io/provider/DataProvider.h"
#include "io/provider/DataSourceURI.h"
#include "io/provider/DataProviderRegistry.h"

#include <QUrl>

namespace app {

namespace {

core::DataSourceURI makePostgresUri(const QString &host, int port, const QString &database,
                                    const QString &userName, const QString &password)
{
    QUrl url;
    url.setScheme(QStringLiteral("postgresql"));
    url.setHost(host);
    url.setPort(port);
    url.setPath(QLatin1Char('/') + database);
    if (!userName.isEmpty())
        url.setUserName(userName);
    if (!password.isEmpty())
        url.setPassword(password);
    return core::DataSourceURI(url.toString(QUrl::FullyEncoded));
}

core::DataSourceURI makeSqliteUri(const QString &path)
{
    QUrl url = QUrl::fromLocalFile(path);
    url.setScheme(QStringLiteral("sqlite"));
    return core::DataSourceURI(url.toString(QUrl::FullyEncoded));
}

bool isPostgresProviderKey(const QString &key)
{
    return key == QLatin1String("postgresql") || key == QLatin1String("postgres");
}

core::DataProviderLayerInfo layerFromRequest(const TableMetadataRequest &request)
{
    core::DataProviderLayerInfo layer;
    layer.schema = request.schema;
    layer.name = request.layer;
    layer.geometryColumn = request.geometryColumn;
    layer.keyColumn = request.keyColumn;
    return layer;
}

} // namespace

BrowserWorker::BrowserWorker(QObject *parent)
    : QObject(parent)
{
    qRegisterMetaType<core::DataProviderLayerInfo>();
    qRegisterMetaType<QVector<core::DataProviderLayerInfo>>();
    qRegisterMetaType<PostgresCatalogRequest>();
    qRegisterMetaType<SqliteCatalogRequest>();
    qRegisterMetaType<TableMetadataRequest>();
    qRegisterMetaType<BrowserTableMetadata>();
    qRegisterMetaType<app::DatabaseTable>();
    qRegisterMetaType<app::VectorLayerResult>();
}

void BrowserWorker::setProviderRegistry(core::DataProviderRegistry *registry)
{
    m_registry = registry;
}

bool BrowserWorker::requireRegistry(QString *error) const
{
    if (m_registry)
        return true;
    if (error)
        *error = QStringLiteral("数据源注册表未初始化");
    return false;
}

void BrowserWorker::listPostgres(quint64 requestId,
                                 const PostgresCatalogRequest &request)
{
    QVector<core::DataProviderLayerInfo> layers;
    QString error;
    if (!requireRegistry(&error)) {
        emit postgresLayersListed(requestId, layers, error);
        return;
    }
    const core::DataSourceURI uri = makePostgresUri(
        request.host, request.port, request.database, request.userName, request.password);
    const auto catalog = m_registry->createCatalog(uri, &error);
    if (catalog && !catalog->listLayers(&layers, &error))
        layers.clear();
    emit postgresLayersListed(requestId, layers, error);
}

void BrowserWorker::listSqlite(quint64 requestId,
                               const SqliteCatalogRequest &request)
{
    QVector<core::DataProviderLayerInfo> layers;
    QString error;
    if (!requireRegistry(&error)) {
        emit sqliteLayersListed(requestId, layers, error);
        return;
    }
    const core::DataSourceURI uri = makeSqliteUri(request.path);
    const auto catalog = m_registry->createCatalog(uri, &error);
    if (catalog && !catalog->listLayers(&layers, &error))
        layers.clear();
    emit sqliteLayersListed(requestId, layers, error);
}

void BrowserWorker::loadTableMetadata(quint64 requestId,
                                      const TableMetadataRequest &request)
{
    core::DataProviderLayerInfo layer = layerFromRequest(request);
    BrowserTableMetadata metadata;

    const QString providerKey = request.providerKey.trimmed().toLower();
    QString registryError;
    if (!requireRegistry(&registryError)) {
        metadata.error = registryError;
        emit tableMetadataLoaded(requestId, layer, metadata);
        return;
    }
    const core::DataProviderRegistry &registry = *m_registry;
    if (!registry.contains(providerKey)) {
        metadata.error = QStringLiteral("未知的数据源类型: %1").arg(providerKey);
        emit tableMetadataLoaded(requestId, layer, metadata);
        return;
    }

    core::DataSourceURI uri;
    if (isPostgresProviderKey(providerKey)) {
        uri = makePostgresUri(request.host, request.port, request.database,
                              request.userName, request.password);
        if (!request.schema.isEmpty())
            uri.setParam(QStringLiteral("schema"), request.schema);
    } else if (providerKey == QLatin1String("sqlite")) {
        uri = makeSqliteUri(request.path);
    } else {
        metadata.error = QStringLiteral("未知的数据源类型: %1").arg(providerKey);
        emit tableMetadataLoaded(requestId, layer, metadata);
        return;
    }

    uri.setParam(QStringLiteral("layer"), request.layer);
    if (!request.geometryColumn.isEmpty())
        uri.setParam(QStringLiteral("geometry"), request.geometryColumn);
    if (!request.keyColumn.isEmpty())
        uri.setParam(QStringLiteral("key"), request.keyColumn);

    QString error;
    const auto provider = registry.createProvider(uri, &error);
    if (!provider) {
        metadata.error = error;
        emit tableMetadataLoaded(requestId, layer, metadata);
        return;
    }

    const core::Fields fields = provider->fields();
    for (int i = 0; i < fields.count(); ++i) {
        BrowserField field;
        field.name = fields.at(i).name();
        field.typeName = core::fieldTypeName(fields.at(i).type());
        metadata.fields.append(field);
    }
    metadata.wkbTypeName = core::wkbTypeName(provider->wkbType());
    metadata.crsAuthId = provider->crs().authId();
    layer.wkbType = provider->wkbType();
    layer.crs = provider->crs();
    provider->close();

    emit tableMetadataLoaded(requestId, layer, metadata);
}

void BrowserWorker::loadVectorTable(quint64 requestId, const app::DatabaseTable &table)
{
    QString registryError;
    if (!requireRegistry(&registryError)) {
        app::VectorLayerResult failed;
        failed.table = table;
        failed.error = registryError;
        emit vectorTableLoaded(requestId, failed);
        return;
    }

    app::VectorLayerResult result = app::buildVectorLayer(table, *m_registry);
    // 结果会被图层长期持有（保存工程时要用它写连接参数），所以先把密码摘掉：
    // 密码只在本进程内存里留一份（sessionPassword），用来让插件在同一会话里
    // 重新读取这张表；工程文件与日志里都不会出现它。
    app::DatabaseTable source = table;
    source.password.clear();
    result.table = source;
    result.sessionPassword = table.password;
    emit vectorTableLoaded(requestId, result);
}

} // namespace app
