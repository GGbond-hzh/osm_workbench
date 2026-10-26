#pragma once

#include "browser/browsersettings.h"
#include "browser/browserworker.h"

#include <QtCore/QHash>
#include <QtCore/QPoint>
#include <QtCore/QString>
#include <QtCore/QVector>
#include <QtWidgets/QDockWidget>

QT_BEGIN_NAMESPACE
class QThread;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

namespace app {

class BrowserTree;

class BrowserDock : public QDockWidget
{
    Q_OBJECT

public:
    explicit BrowserDock(QWidget *parent = nullptr,
                         const QString &settingsFile = QString());
    ~BrowserDock() override;

    void addSqliteDatabase(const QString &path);

signals:
    void errorOccurred(const QString &message);
    void infoOccurred(const QString &message);

    // 内部异步请求：BrowserDock → BrowserWorker
    void postgresListRequested(quint64 requestId,
                               const app::PostgresCatalogRequest &request);
    void sqliteListRequested(quint64 requestId,
                             const app::SqliteCatalogRequest &request);
    void tableMetadataRequested(quint64 requestId,
                                const app::TableMetadataRequest &request);

private:
    friend class BrowserTree;

    enum class NodeKind {
        Drive,
        Folder,
        OsmFile,
        SqliteFile,
        PostgresRoot,
        PostgresConnection,
        Schema,
        Table,
        Field,
        Info,
        Placeholder,
        Error
    };

    struct NodeData {
        NodeKind kind = NodeKind::Placeholder;
        QString iconKey;
        QString path;
        QString providerKey;
        QString connectionId;
        QString schema;
        QString layer;
        QString geometryColumn;
        QString keyColumn;
        core::DataProviderLayerInfo layerInfo;
        bool loaded = false;
        bool loading = false;
        bool missing = false;
    };

    void buildTree();
    void populatePostgresRoot();
    void populateSqliteRoot();
    void refreshIcons();

    void onItemExpanded(QTreeWidgetItem *item);
    void onItemDoubleClicked(QTreeWidgetItem *item, int column);
    void showContextMenu(const QPoint &position);

    void loadFolder(QTreeWidgetItem *item, const QString &path);
    void reloadFolder(QTreeWidgetItem *item);
    void startSqliteCatalog(QTreeWidgetItem *item, const QString &path);
    void reloadSqliteCatalog(QTreeWidgetItem *item);
    void startPostgresCatalog(QTreeWidgetItem *item,
                              const PostgresConnectionProfile &profile,
                              const QString &password);
    void refreshPostgresConnection(QTreeWidgetItem *item);
    void startTableMetadata(QTreeWidgetItem *item);
    void reloadTableMetadata(QTreeWidgetItem *item);

    void onPostgresLayersListed(quint64 requestId,
                                const QVector<core::DataProviderLayerInfo> &layers,
                                const QString &error);
    void onSqliteLayersListed(quint64 requestId,
                              const QVector<core::DataProviderLayerInfo> &layers,
                              const QString &error);
    void onTableMetadataLoaded(quint64 requestId,
                               const core::DataProviderLayerInfo &layer,
                               const app::BrowserTableMetadata &metadata);

    void createPostgresConnection();
    void editPostgresConnection(QTreeWidgetItem *item);
    void removePostgresConnection(QTreeWidgetItem *item);
    void addSqliteWithDialog();
    void removeSqliteEntry(QTreeWidgetItem *item);

    QTreeWidgetItem *makeItem(QTreeWidgetItem *parent, const QString &text,
                              const QString &iconKey, NodeKind kind,
                              const NodeData &data = NodeData());
    void clearChildren(QTreeWidgetItem *item);
    void forgetSubtree(QTreeWidgetItem *item);
    void addPlaceholder(QTreeWidgetItem *item);
    void addInfoChild(QTreeWidgetItem *item, const QString &message);
    void addErrorChild(QTreeWidgetItem *item, const QString &message);
    void applyIcon(QTreeWidgetItem *item);
    void applyTableTooltip(QTreeWidgetItem *item,
                           const core::DataProviderLayerInfo &layer);
    QString tableText(const core::DataProviderLayerInfo &layer,
                      const QHash<QString, int> &geometryCounts) const;

    bool findProfile(const QString &id, PostgresConnectionProfile *profile) const;
    QTreeWidgetItem *parentConnectionItem(QTreeWidgetItem *item) const;
    QTreeWidgetItem *topLevelItem(NodeKind kind) const;
    void addLayersUnderConnection(QTreeWidgetItem *item,
                                  const QVector<core::DataProviderLayerInfo> &layers);
    void addLayersUnderSqlite(QTreeWidgetItem *item,
                              const QVector<core::DataProviderLayerInfo> &layers);
    bool promptPassword(const PostgresConnectionProfile &profile, QString *password);
    void dropPendingFor(QTreeWidgetItem *item);
    void clearPending();

    BrowserSettings mSettings;
    BrowserTree *mTree = nullptr;
    BrowserWorker *mWorker = nullptr;
    QThread *mThread = nullptr;
    QHash<QTreeWidgetItem *, NodeData> mNodes;
    QHash<quint64, QTreeWidgetItem *> mPending;
    QHash<quint64, QString> mPendingPasswords;
    QHash<QString, QString> mPasswords;
    quint64 mNextRequestId = 1;
};

} // namespace app
