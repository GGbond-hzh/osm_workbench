#pragma once

#include "io/provider/DataProviderCatalog.h"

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

namespace app {

class BrowserWorker : public QObject
{
    Q_OBJECT

public:
    explicit BrowserWorker(QObject *parent = nullptr);

public slots:
    void listPostgres(quint64 requestId, const PostgresCatalogRequest &request);
    void listSqlite(quint64 requestId, const SqliteCatalogRequest &request);
    void loadTableMetadata(quint64 requestId, const TableMetadataRequest &request);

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
};

} // namespace app
