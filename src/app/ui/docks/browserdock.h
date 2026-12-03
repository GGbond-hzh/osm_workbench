#pragma once

#include "browser/browsersettings.h"
#include "browser/browserworker.h"
#include "databasetable.h"
#include "vectorlayers.h"

#include <QtCore/QHash>
#include <QtCore/QPoint>
#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>
#include <QtWidgets/QDockWidget>

QT_BEGIN_NAMESPACE
class QThread;
class QTreeWidget;
class QTreeWidgetItem;
QT_END_NAMESPACE

namespace core { class DataProviderRegistry; }

namespace app {

class BrowserTree;

class BrowserDock : public QDockWidget
{
    Q_OBJECT

public:
    /** registry 不能为空：由 MainWindow 传入 AppController 持有的那一份。
     *  这里不给默认值，避免调用方漏传后退化成全局单例。 */
    BrowserDock(QWidget *parent,
                const QString &settingsFile,
                core::DataProviderRegistry *registry);
    ~BrowserDock() override;

    void addSqliteDatabase(const QString &path);

    /**
     * 把一张数据库表导入地图图层：先做「能不能导入」的校验（不支持直接弹窗
     * 说明原因），再交给 worker 线程读取，完成后发 vectorLayerReady()。
     * 右键菜单先发 importTableRequested() 让主窗口确认，拖放则由主窗口直接调用，
     * 两条路径最终都落到这里，保证口径一致。
     */
    /**
     * 开始把一张表读成图层。
     * @return 请求号；0 表示没有开始（表不支持、正在读取同一张表等）。
     *         调用方可以拿它和 vectorLayerReady() 里的 VectorLayerResult::requestId
     *         对账，避免把并发的结果张冠李戴。
     */
    quint64 importTable(const app::DatabaseTable &table);

    /**
     * 表格节点的右键菜单项文本（顺序与 showContextMenu 完全一致）。
     * 供单元测试断言「浮窗里有导入/建表/执行 SQL」，界面本身不使用。
     */
    QStringList contextMenuActionTexts(QTreeWidgetItem *item) const;

signals:
    void errorOccurred(const QString &message);
    void infoOccurred(const QString &message);
    /** 数据库表已读取完成（成功或失败，失败原因在 result.error）。 */
    void vectorLayerReady(const app::VectorLayerResult &result);
    /** 右键「导入到图层」：由主窗口确认后回调 importTable()。 */
    void importTableRequested(const app::DatabaseTable &table);

    // 内部异步请求：BrowserDock → BrowserWorker
    void postgresListRequested(quint64 requestId,
                               const app::PostgresCatalogRequest &request);
    void sqliteListRequested(quint64 requestId,
                             const app::SqliteCatalogRequest &request);
    void tableMetadataRequested(quint64 requestId,
                                const app::TableMetadataRequest &request);
    void vectorTableRequested(quint64 requestId, const app::DatabaseTable &table);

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

    // ---- 数据库表导入 / SQL / 建表 ----
    bool tableFromItem(QTreeWidgetItem *item, app::DatabaseTable *table) const;
    quint64 startVectorImport(const app::DatabaseTable &table);
    void onVectorTableLoaded(quint64 requestId, const app::VectorLayerResult &result);
    void openSqlConsole(const app::DatabaseTable &target, QTreeWidgetItem *item);
    void openNewTableDialog(const app::DatabaseTable &target, QTreeWidgetItem *item);
    void reloadCatalogFor(QTreeWidgetItem *item);
    QTreeWidgetItem *catalogNodeFor(QTreeWidgetItem *item) const;
    QString geometryIconKey(const core::DataProviderLayerInfo &layer) const;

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
    core::DataProviderRegistry *mRegistry = nullptr;
    QHash<QTreeWidgetItem *, NodeData> mNodes;
    QHash<quint64, QTreeWidgetItem *> mPending;
    QHash<quint64, QString> mPendingPasswords;
    QHash<quint64, QString> mPendingVectorImports;   // requestId → 表名（防重复点击）
    QHash<QString, QString> mPasswords;
    quint64 mNextRequestId = 1;
};

} // namespace app
