#pragma once

#include "databasetable.h"
#include "io/provider/DataProviderCatalog.h"
#include "vectorlayers.h"

#include <QtCore/QObject>
#include <QtCore/QString>
#include <QtCore/QVector>

namespace app {

struct PostgresCatalogRequest
{
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString password;
};

struct SqliteCatalogRequest
{
    QString path;
};

struct TableMetadataRequest
{
    QString providerKey;
    QString host;
    int port = 5432;
    QString database;
    QString userName;
    QString password;
    QString path;
    QString schema;
    QString layer;
    QString geometryColumn;
    QString keyColumn;
};

struct BrowserField
{
    QString name;
    QString typeName;
};

struct BrowserTableMetadata
{
    QVector<BrowserField> fields;
    QString wkbTypeName;
    QString crsAuthId;
    QString error;
};

} // namespace app

Q_DECLARE_METATYPE(app::PostgresCatalogRequest)
Q_DECLARE_METATYPE(app::SqliteCatalogRequest)
Q_DECLARE_METATYPE(app::TableMetadataRequest)
Q_DECLARE_METATYPE(app::BrowserTableMetadata)

namespace core { class DataProviderRegistry; }

namespace app {

class BrowserWorker : public QObject
{
    Q_OBJECT

public:
    explicit BrowserWorker(QObject *parent = nullptr);

    /**
     * 注入数据源注册表（不能为空）。
     *
     * 必须在 moveToThread 之前调用：注册表归 AppController 所有，只在启动阶段
     * 被写入；worker 运行期只调用 contains/createProvider/createCatalog 这些
     * const 方法，因此跨线程读是安全的。这里刻意不提供默认值，也不回退到
     * DataProviderRegistry::instance()——回退会让"注册表所有权唯一"这件事
     * 在插件场景下悄悄失效。
     */
    void setProviderRegistry(core::DataProviderRegistry *registry);

public slots:
    void listPostgres(quint64 requestId, const PostgresCatalogRequest &request);
    void listSqlite(quint64 requestId, const SqliteCatalogRequest &request);
    void loadTableMetadata(quint64 requestId, const TableMetadataRequest &request);
    /** 读取整张表并构造显示场景；结果里同时带失败原因与提示。 */
    void loadVectorTable(quint64 requestId, const app::DatabaseTable &table);

signals:
    void postgresLayersListed(quint64 requestId,
                              const QVector<core::DataProviderLayerInfo> &layers,
                              const QString &error);
    void sqliteLayersListed(quint64 requestId,
                            const QVector<core::DataProviderLayerInfo> &layers,
                            const QString &error);
    void tableMetadataLoaded(quint64 requestId,
                             const core::DataProviderLayerInfo &layer,
                             const app::BrowserTableMetadata &metadata);
    void vectorTableLoaded(quint64 requestId, const app::VectorLayerResult &result);

private:
    /** 注册表缺失时的统一失败文案；返回 false 表示调用方应立即中止。 */
    bool requireRegistry(QString *error) const;

    core::DataProviderRegistry *m_registry = nullptr;
};

} // namespace app
