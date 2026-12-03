#include "ui/docks/browserdock.h"

#include "browser/browserdrag.h"
#include "browser/browserfiletypes.h"
#include "io/provider/DataProviderRegistry.h"
#include "ui/dialogs/newtabledialog.h"
#include "ui/dialogs/postgresconnectiondialog.h"
#include "ui/dialogs/sqlconsoledialog.h"
#include "ui/icons.h"
#include "ui/thememanager.h"

#include <QAbstractItemView>
#include <QAction>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QIcon>
#include <QInputDialog>
#include <QLineEdit>
#include <QMap>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QStorageInfo>
#include <QThread>
#include <QTreeWidget>

#include <algorithm>
#include <utility>

namespace app {

namespace {

QString normalizedPath(const QString &path)
{
    return QDir::cleanPath(QFileInfo(QDir::fromNativeSeparators(path)).absoluteFilePath());
}

QString endpointText(const PostgresConnectionProfile &profile)
{
    return QStringLiteral("%1@%2:%3/%4")
        .arg(profile.userName, profile.host)
        .arg(profile.port)
        .arg(profile.database);
}

bool isPostgresProviderKey(const QString &key)
{
    return key == QLatin1String("postgresql") || key == QLatin1String("postgres");
}

} // namespace

class BrowserTree : public QTreeWidget
{
public:
    explicit BrowserTree(BrowserDock *dock, QWidget *parent = nullptr)
        : QTreeWidget(parent)
        , mDock(dock)
    {
    }

protected:
    QMimeData *mimeData(const QList<QTreeWidgetItem *> &items) const override
    {
        if (items.size() != 1)
            return nullptr;
        const BrowserDock::NodeData data = mDock->mNodes.value(items.first());
        if (data.kind == BrowserDock::NodeKind::OsmFile && !data.path.isEmpty())
            return createBrowserFileMimeData(data.path);
        // 表格节点拖出去 = 「把这张表画到地图上」；不支持的表由接收方弹窗说明。
        if (data.kind == BrowserDock::NodeKind::Table) {
            app::DatabaseTable table;
            if (mDock->tableFromItem(items.first(), &table))
                return createDatabaseTableMimeData(table);
        }
        return nullptr;
    }

private:
    BrowserDock *mDock = nullptr;
};

BrowserDock::BrowserDock(QWidget *parent, const QString &settingsFile,
                         core::DataProviderRegistry *registry)
    : QDockWidget(tr("数据源"), parent)
    , mSettings(settingsFile)
    , mRegistry(registry)
{
    setObjectName(QStringLiteral("BrowserDock"));
    setAccessibleName(tr("数据源"));
    toggleViewAction()->setToolTip(tr("查看本机文件与数据库连接"));
    setAllowedAreas(Qt::AllDockWidgetAreas);
    setMinimumWidth(200);

    mTree = new BrowserTree(this, this);
    mTree->setObjectName(QStringLiteral("BrowserTree"));
    mTree->setHeaderHidden(true);
    mTree->setUniformRowHeights(true);
    mTree->setFrameShape(QFrame::NoFrame);
    mTree->setSelectionMode(QAbstractItemView::SingleSelection);
    mTree->setContextMenuPolicy(Qt::CustomContextMenu);
    mTree->setExpandsOnDoubleClick(true);
    mTree->setDragEnabled(true);
    mTree->setDragDropMode(QAbstractItemView::DragOnly);
    mTree->setDefaultDropAction(Qt::CopyAction);
    setWidget(mTree);

    connect(mTree, &QTreeWidget::itemExpanded, this, &BrowserDock::onItemExpanded);
    connect(mTree, &QTreeWidget::itemDoubleClicked, this, &BrowserDock::onItemDoubleClicked);
    connect(mTree, &QWidget::customContextMenuRequested, this, &BrowserDock::showContextMenu);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this,
            &BrowserDock::refreshIcons);

    // 注册表由 AppController 持有并已注册好内置 Provider/Catalog（构造顺序保证：
    // MainWindow 拿到的 controller 早已构造完成），这里只把指针交给 worker。
    mThread = new QThread(this);
    mWorker = new BrowserWorker;
    mWorker->setProviderRegistry(mRegistry);
    mWorker->moveToThread(mThread);
    connect(mThread, &QThread::finished, mWorker, &QObject::deleteLater);
    connect(this, &BrowserDock::postgresListRequested, mWorker,
            &BrowserWorker::listPostgres, Qt::QueuedConnection);
    connect(this, &BrowserDock::sqliteListRequested, mWorker,
            &BrowserWorker::listSqlite, Qt::QueuedConnection);
    connect(this, &BrowserDock::tableMetadataRequested, mWorker,
            &BrowserWorker::loadTableMetadata, Qt::QueuedConnection);
    connect(this, &BrowserDock::vectorTableRequested, mWorker,
            &BrowserWorker::loadVectorTable, Qt::QueuedConnection);
    connect(mWorker, &BrowserWorker::postgresLayersListed, this,
            &BrowserDock::onPostgresLayersListed, Qt::QueuedConnection);
    connect(mWorker, &BrowserWorker::sqliteLayersListed, this,
            &BrowserDock::onSqliteLayersListed, Qt::QueuedConnection);
    connect(mWorker, &BrowserWorker::tableMetadataLoaded, this,
            &BrowserDock::onTableMetadataLoaded, Qt::QueuedConnection);
    connect(mWorker, &BrowserWorker::vectorTableLoaded, this,
            &BrowserDock::onVectorTableLoaded, Qt::QueuedConnection);
    mThread->start();

    buildTree();
}

BrowserDock::~BrowserDock()
{
    if (mWorker)
        disconnect(mWorker, nullptr, this, nullptr);
    if (mThread) {
        mThread->quit();
        mThread->wait();
    }
}

QTreeWidgetItem *BrowserDock::makeItem(QTreeWidgetItem *parent, const QString &text,
                                       const QString &iconKey, NodeKind kind,
                                       const NodeData &data)
{
    auto *item = new QTreeWidgetItem;
    item->setText(0, text);
    NodeData copy = data;
    copy.kind = kind;
    copy.iconKey = iconKey;
    mNodes.insert(item, copy);
    if (parent)
        parent->addChild(item);
    else
        mTree->addTopLevelItem(item);
    applyIcon(item);
    return item;
}

void BrowserDock::clearChildren(QTreeWidgetItem *item)
{
    if (!item)
        return;
    const QList<QTreeWidgetItem *> children = item->takeChildren();
    for (QTreeWidgetItem *child : children) {
        forgetSubtree(child);
        delete child;
    }
}

void BrowserDock::forgetSubtree(QTreeWidgetItem *item)
{
    if (!item)
        return;
    for (int i = item->childCount() - 1; i >= 0; --i)
        forgetSubtree(item->child(i));
    mNodes.remove(item);
    for (auto it = mPending.begin(); it != mPending.end();) {
        if (it.value() == item) {
            mPendingPasswords.remove(it.key());
            it = mPending.erase(it);
        } else {
            ++it;
        }
    }
}

void BrowserDock::addPlaceholder(QTreeWidgetItem *item)
{
    NodeData data;
    data.kind = NodeKind::Placeholder;
    QTreeWidgetItem *placeholder =
        makeItem(item, tr("正在加载…"), QString(), NodeKind::Placeholder, data);
    placeholder->setFlags(placeholder->flags() & ~Qt::ItemIsEnabled);
}

void BrowserDock::addInfoChild(QTreeWidgetItem *item, const QString &message)
{
    NodeData data;
    data.kind = NodeKind::Info;
    QTreeWidgetItem *child =
        makeItem(item, message, QString(), NodeKind::Info, data);
    child->setFlags(child->flags() & ~Qt::ItemIsEnabled);
    child->setToolTip(0, message);
}

void BrowserDock::addErrorChild(QTreeWidgetItem *item, const QString &message)
{
    NodeData data;
    data.kind = NodeKind::Error;
    QTreeWidgetItem *child =
        makeItem(item, message, QStringLiteral("browser-error"), NodeKind::Error, data);
    child->setFlags(child->flags() & ~Qt::ItemIsEnabled);
    child->setToolTip(0, message);
}

void BrowserDock::applyIcon(QTreeWidgetItem *item)
{
    if (!item)
        return;
    const auto it = mNodes.constFind(item);
    if (it == mNodes.constEnd())
        return;
    if (it->iconKey.isEmpty()) {
        item->setIcon(0, QIcon());
        return;
    }

    const Theme &theme = ThemeManager::instance().theme();
    QColor color = theme.text0;
    if (it->kind == NodeKind::Error || it->iconKey == QLatin1String("browser-error"))
        color = theme.red;
    else if (it->kind == NodeKind::Info || it->kind == NodeKind::Placeholder)
        color = theme.text3;
    item->setIcon(0, makeIcon(it->iconKey, color, 16));
}

void BrowserDock::refreshIcons()
{
    for (auto it = mNodes.constBegin(); it != mNodes.constEnd(); ++it)
        applyIcon(it.key());
}

QTreeWidgetItem *BrowserDock::topLevelItem(NodeKind kind) const
{
    for (int i = 0; i < mTree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = mTree->topLevelItem(i);
        if (mNodes.value(item).kind == kind)
            return item;
    }
    return nullptr;
}

void BrowserDock::buildTree()
{
    mTree->clear();
    mNodes.clear();
    clearPending();

    const QList<QStorageInfo> volumes = QStorageInfo::mountedVolumes();
    QStringList driveRoots;
    for (const QStorageInfo &volume : volumes) {
        if (!volume.isValid() || !volume.isReady())
            continue;
        const QString root = QDir::cleanPath(volume.rootPath());
        if (root.isEmpty() || driveRoots.contains(root, Qt::CaseInsensitive))
            continue;
        driveRoots.append(root);
    }
    if (driveRoots.isEmpty()) {
        for (const QFileInfo &drive : QDir::drives()) {
            const QString root = QDir::cleanPath(drive.absoluteFilePath());
            if (!driveRoots.contains(root, Qt::CaseInsensitive))
                driveRoots.append(root);
        }
    }
    std::sort(driveRoots.begin(), driveRoots.end(),
              [](const QString &lhs, const QString &rhs) {
                  return lhs.compare(rhs, Qt::CaseInsensitive) < 0;
              });

    for (const QString &root : std::as_const(driveRoots)) {
        QString label = QDir::toNativeSeparators(root);
        for (const QStorageInfo &volume : volumes) {
            if (!volume.isValid() || !volume.isReady())
                continue;
            if (QDir::cleanPath(volume.rootPath()).compare(root, Qt::CaseInsensitive) != 0)
                continue;
            const QString name = volume.displayName().trimmed();
            if (!name.isEmpty() && name.compare(root, Qt::CaseInsensitive) != 0
                && name.compare(QDir::toNativeSeparators(root), Qt::CaseInsensitive) != 0) {
                label = QStringLiteral("%1 (%2)").arg(label, name);
            }
            break;
        }
        NodeData data;
        data.kind = NodeKind::Drive;
        data.path = root;
        QTreeWidgetItem *drive =
            makeItem(nullptr, label, QStringLiteral("browser-drive"), NodeKind::Drive, data);
        addPlaceholder(drive);
    }

    NodeData postgresData;
    postgresData.kind = NodeKind::PostgresRoot;
    makeItem(nullptr, tr("PostgreSQL"), QStringLiteral("browser-postgres"),
             NodeKind::PostgresRoot, postgresData);

    NodeData sqliteData;
    sqliteData.kind = NodeKind::SqliteFile;
    sqliteData.providerKey = QStringLiteral("sqlite");
    makeItem(nullptr, tr("SQLite"), QStringLiteral("browser-sqlite"),
             NodeKind::SqliteFile, sqliteData);

    populatePostgresRoot();
    populateSqliteRoot();
}

void BrowserDock::populatePostgresRoot()
{
    QTreeWidgetItem *root = topLevelItem(NodeKind::PostgresRoot);
    if (!root)
        return;
    clearChildren(root);
    for (const PostgresConnectionProfile &profile : mSettings.postgresProfiles()) {
        NodeData data;
        data.kind = NodeKind::PostgresConnection;
        data.providerKey = QStringLiteral("postgresql");
        data.connectionId = profile.id;
        QTreeWidgetItem *item =
            makeItem(root, profile.name, QStringLiteral("browser-postgres"),
                     NodeKind::PostgresConnection, data);
        item->setToolTip(0, endpointText(profile));
        addPlaceholder(item);
    }
}

void BrowserDock::populateSqliteRoot()
{
    QTreeWidgetItem *root = topLevelItem(NodeKind::SqliteFile);
    if (!root || !mNodes.value(root).path.isEmpty())
        return;
    clearChildren(root);

    for (const QString &path : mSettings.recentSqlitePaths()) {
        const QFileInfo info(path);
        const bool missing = !info.exists() || !info.isFile();
        NodeData data;
        data.kind = NodeKind::SqliteFile;
        data.providerKey = QStringLiteral("sqlite");
        data.path = path;
        data.loaded = missing;
        data.missing = missing;
        QTreeWidgetItem *item = makeItem(
            root, missing ? tr("%1（文件不存在）").arg(path) : path,
            missing ? QStringLiteral("browser-error") : QStringLiteral("browser-sqlite"),
            NodeKind::SqliteFile, data);
        item->setToolTip(0, path);
        if (!missing)
            addPlaceholder(item);
    }
}

void BrowserDock::onItemExpanded(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    const NodeData data = mNodes.value(item);
    switch (data.kind) {
    case NodeKind::Drive:
    case NodeKind::Folder:
        loadFolder(item, data.path);
        break;
    case NodeKind::SqliteFile:
        if (!data.path.isEmpty())
            startSqliteCatalog(item, data.path);
        break;
    case NodeKind::PostgresConnection:
        if (!data.loading && !data.loaded)
            refreshPostgresConnection(item);
        break;
    case NodeKind::Table:
        startTableMetadata(item);
        break;
    default:
        break;
    }
}

void BrowserDock::onItemDoubleClicked(QTreeWidgetItem *item, int column)
{
    if (!item || column != 0)
        return;
    const NodeData data = mNodes.value(item);
    if (data.kind == NodeKind::SqliteFile && !data.path.isEmpty()) {
        const QString path = data.path; // addSqliteDatabase 可能插入节点
        addSqliteDatabase(path);
    }
}

void BrowserDock::loadFolder(QTreeWidgetItem *item, const QString &path)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.loaded)
        return;

    data.loading = true;
    mNodes.insert(item, data);
    clearChildren(item);

    const QDir dir(path);
    if (!dir.exists() || !dir.isReadable()) {
        addErrorChild(item, tr("无法读取目录: %1").arg(QDir::toNativeSeparators(path)));
        data = mNodes.value(item);
        data.loading = false;
        data.loaded = true;
        mNodes.insert(item, data);
        return;
    }

    const QFileInfoList entries = dir.entryInfoList(
        QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot, QDir::Name | QDir::IgnoreCase);

    for (const QFileInfo &entry : entries) {
        if (!entry.isDir())
            continue;
        NodeData childData;
        childData.kind = NodeKind::Folder;
        childData.path = entry.absoluteFilePath();
        QTreeWidgetItem *child =
            makeItem(item, entry.fileName(), QStringLiteral("browser-folder"),
                     NodeKind::Folder, childData);
        addPlaceholder(child);
    }
    for (const QFileInfo &entry : entries) {
        if (!entry.isFile())
            continue;
        const QString absolute = normalizedPath(entry.absoluteFilePath());
        if (isOsmMapFile(absolute)) {
            NodeData childData;
            childData.kind = NodeKind::OsmFile;
            childData.path = absolute;
            QTreeWidgetItem *child = makeItem(
                item, entry.fileName(), QStringLiteral("browser-osm"),
                NodeKind::OsmFile, childData);
            child->setToolTip(0, absolute);
        } else if (isSqliteDatabaseFile(absolute)) {
            NodeData childData;
            childData.kind = NodeKind::SqliteFile;
            childData.providerKey = QStringLiteral("sqlite");
            childData.path = absolute;
            makeItem(item, entry.fileName(), QStringLiteral("browser-sqlite"),
                     NodeKind::SqliteFile, childData);
        }
    }

    data = mNodes.value(item);
    data.loading = false;
    data.loaded = true;
    mNodes.insert(item, data);
}

void BrowserDock::reloadFolder(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.path.isEmpty())
        return;
    clearChildren(item);
    data.loaded = false;
    data.loading = false;
    mNodes.insert(item, data);
    addPlaceholder(item);
    if (item->isExpanded())
        loadFolder(item, data.path);
}

void BrowserDock::dropPendingFor(QTreeWidgetItem *item)
{
    for (auto it = mPending.begin(); it != mPending.end();) {
        if (it.value() == item) {
            mPendingPasswords.remove(it.key());
            it = mPending.erase(it);
        } else {
            ++it;
        }
    }
}

void BrowserDock::clearPending()
{
    mPending.clear();
    mPendingPasswords.clear();
}

void BrowserDock::startSqliteCatalog(QTreeWidgetItem *item, const QString &path)
{
    if (!item || !mNodes.contains(item) || path.isEmpty())
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.loaded)
        return;

    dropPendingFor(item);
    data.loading = true;
    mNodes.insert(item, data);
    clearChildren(item);
    addPlaceholder(item);

    const quint64 requestId = mNextRequestId++;
    mPending.insert(requestId, item);
    SqliteCatalogRequest request;
    request.path = path;
    emit sqliteListRequested(requestId, request);
}

void BrowserDock::reloadSqliteCatalog(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.path.isEmpty())
        return;
    data.loaded = false;
    mNodes.insert(item, data);
    startSqliteCatalog(item, data.path);
}

void BrowserDock::startPostgresCatalog(QTreeWidgetItem *item,
                                       const PostgresConnectionProfile &profile,
                                       const QString &password)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading)
        return;

    dropPendingFor(item);
    data.loading = true;
    data.loaded = false;
    data.providerKey = QStringLiteral("postgresql");
    data.connectionId = profile.id;
    mNodes.insert(item, data);
    clearChildren(item);
    addPlaceholder(item);

    const quint64 requestId = mNextRequestId++;
    mPending.insert(requestId, item);
    mPendingPasswords.insert(requestId, password);
    PostgresCatalogRequest request;
    request.host = profile.host;
    request.port = profile.port;
    request.database = profile.database;
    request.userName = profile.userName;
    request.password = password;
    emit postgresListRequested(requestId, request);
}

bool BrowserDock::promptPassword(const PostgresConnectionProfile &profile,
                                 QString *password)
{
    bool ok = false;
    const QString text = QInputDialog::getText(
        this, tr("PostgreSQL 密码"),
        tr("请输入连接“%1”的密码。\n%2@%3:%4/%5")
            .arg(profile.name, profile.userName, profile.host)
            .arg(profile.port)
            .arg(profile.database),
        QLineEdit::Password, QString(), &ok);
    if (!ok)
        return false;
    if (password)
        *password = text;
    return true;
}

void BrowserDock::refreshPostgresConnection(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading)
        return;

    PostgresConnectionProfile profile;
    if (!findProfile(data.connectionId, &profile)) {
        const QString message = tr("连接配置不存在");
        clearChildren(item);
        addErrorChild(item, message);
        data.loaded = true;
        mNodes.insert(item, data);
        emit errorOccurred(message);
        return;
    }

    QString password;
    if (mPasswords.contains(profile.id)) {
        password = mPasswords.value(profile.id);
    } else if (!promptPassword(profile, &password)) {
        clearChildren(item);
        data.loaded = false;
        data.loading = false;
        mNodes.insert(item, data);
        item->setExpanded(false);
        return;
    }
    startPostgresCatalog(item, profile, password);
}

void BrowserDock::onPostgresLayersListed(
    quint64 requestId, const QVector<core::DataProviderLayerInfo> &layers,
    const QString &error)
{
    const auto pending = mPending.find(requestId);
    if (pending == mPending.end())
        return;
    QTreeWidgetItem *item = pending.value();
    mPending.erase(pending);
    const QString password = mPendingPasswords.take(requestId);

    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    data.loading = false;

    if (!error.isEmpty()) {
        data.loaded = false;
        mNodes.insert(item, data);
        mPasswords.remove(data.connectionId);
        clearChildren(item);
        addErrorChild(item, error);
        emit errorOccurred(error);
        return;
    }

    data.loaded = true;
    mNodes.insert(item, data);
    if (!data.connectionId.isEmpty())
        mPasswords.insert(data.connectionId, password);
    clearChildren(item);
    addLayersUnderConnection(item, layers);
    if (layers.isEmpty())
        addInfoChild(item, tr("没有可浏览的空间表"));
}

void BrowserDock::onSqliteLayersListed(
    quint64 requestId, const QVector<core::DataProviderLayerInfo> &layers,
    const QString &error)
{
    const auto pending = mPending.find(requestId);
    if (pending == mPending.end())
        return;
    QTreeWidgetItem *item = pending.value();
    mPending.erase(pending);

    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    data.loading = false;
    clearChildren(item);

    if (!error.isEmpty()) {
        data.loaded = false;
        mNodes.insert(item, data);
        addErrorChild(item, error);
        emit errorOccurred(error);
        return;
    }

    data.loaded = true;
    mNodes.insert(item, data);
    if (layers.isEmpty())
        addInfoChild(item, tr("没有可浏览的空间表"));
    else
        addLayersUnderSqlite(item, layers);
}

QString BrowserDock::tableText(const core::DataProviderLayerInfo &layer,
                               const QHash<QString, int> &geometryCounts) const
{
    return geometryCounts.value(layer.name, 1) > 1
        ? QStringLiteral("%1 [%2]").arg(layer.name, layer.geometryColumn)
        : layer.name;
}

void BrowserDock::applyTableTooltip(QTreeWidgetItem *item,
                                    const core::DataProviderLayerInfo &layer)
{
    QStringList lines;
    if (!layer.schema.isEmpty())
        lines.append(tr("schema: %1").arg(layer.schema));
    if (!layer.spatial) {
        lines.append(tr("普通属性表（没有几何列，不能导入地图）"));
        if (!layer.keyColumn.isEmpty())
            lines.append(tr("key: %1").arg(layer.keyColumn));
        item->setToolTip(0, lines.join(QStringLiteral("\n")));
        return;
    }
    lines.append(tr("几何列: %1").arg(layer.geometryColumn));
    lines.append(tr("几何类型: %1").arg(core::wkbTypeName(layer.wkbType)));
    lines.append(tr("CRS: %1").arg(
        layer.crs.isValid() ? layer.crs.authId() : tr("未知")));
    lines.append(tr("key: %1").arg(
        layer.keyColumn.isEmpty() ? tr("无") : layer.keyColumn));
    if (!layer.issue.isEmpty())
        lines.append(tr("issue: %1").arg(layer.issue));
    item->setToolTip(0, lines.join(QStringLiteral("\n")));
}

QString BrowserDock::geometryIconKey(const core::DataProviderLayerInfo &layer) const
{
    if (!layer.spatial)
        return QStringLiteral("browser-table");
    switch (layer.wkbType) {
    case core::WkbType::Point:
    case core::WkbType::MultiPoint:
        return QStringLiteral("browser-point");
    case core::WkbType::LineString:
    case core::WkbType::MultiLineString:
        return QStringLiteral("browser-line");
    case core::WkbType::Polygon:
    case core::WkbType::MultiPolygon:
        return QStringLiteral("browser-polygon");
    case core::WkbType::GeometryCollection:
    case core::WkbType::Unknown:
        break;
    }
    return QStringLiteral("browser-geometry");
}

void BrowserDock::addLayersUnderConnection(
    QTreeWidgetItem *item, const QVector<core::DataProviderLayerInfo> &layers)
{
    const NodeData parentData = mNodes.value(item);
    QMap<QString, QVector<core::DataProviderLayerInfo>> bySchema;
    for (const core::DataProviderLayerInfo &layer : layers)
        bySchema[layer.schema].append(layer);

    for (auto schemaIt = bySchema.constBegin(); schemaIt != bySchema.constEnd(); ++schemaIt) {
        const QString schemaName = schemaIt.key();
        NodeData schemaData;
        schemaData.kind = NodeKind::Schema;
        schemaData.providerKey = QStringLiteral("postgresql");
        schemaData.connectionId = parentData.connectionId;
        schemaData.schema = schemaName;
        schemaData.loaded = true;
        QTreeWidgetItem *schemaItem = makeItem(
            item, schemaName.isEmpty() ? tr("(无 schema)") : schemaName,
            QStringLiteral("browser-schema"), NodeKind::Schema, schemaData);

        const QVector<core::DataProviderLayerInfo> &schemaLayers = schemaIt.value();
        QHash<QString, int> geometryCounts;
        for (const core::DataProviderLayerInfo &layer : schemaLayers)
            geometryCounts[layer.name] += 1;

        for (const core::DataProviderLayerInfo &layer : schemaLayers) {
            NodeData tableData;
            tableData.kind = NodeKind::Table;
            tableData.providerKey = QStringLiteral("postgresql");
            tableData.connectionId = parentData.connectionId;
            tableData.schema = layer.schema;
            tableData.layer = layer.name;
            tableData.geometryColumn = layer.geometryColumn;
            tableData.keyColumn = layer.keyColumn;
            tableData.layerInfo = layer;
            QTreeWidgetItem *tableItem = makeItem(
                schemaItem, tableText(layer, geometryCounts),
                geometryIconKey(layer), NodeKind::Table, tableData);
            applyTableTooltip(tableItem, layer);
            if (!layer.issue.isEmpty()) {
                addErrorChild(tableItem, layer.issue);
                NodeData loaded = mNodes.value(tableItem);
                loaded.loaded = true;
                mNodes.insert(tableItem, loaded);
            } else {
                addPlaceholder(tableItem);
            }
        }
    }
}

void BrowserDock::addLayersUnderSqlite(
    QTreeWidgetItem *item, const QVector<core::DataProviderLayerInfo> &layers)
{
    const NodeData parentData = mNodes.value(item);
    QHash<QString, int> geometryCounts;
    for (const core::DataProviderLayerInfo &layer : layers)
        geometryCounts[layer.name] += 1;

    for (const core::DataProviderLayerInfo &layer : layers) {
        NodeData tableData;
        tableData.kind = NodeKind::Table;
        tableData.providerKey = QStringLiteral("sqlite");
        tableData.path = parentData.path;
        tableData.schema = layer.schema;
        tableData.layer = layer.name;
        tableData.geometryColumn = layer.geometryColumn;
        tableData.keyColumn = layer.keyColumn;
        tableData.layerInfo = layer;
        QTreeWidgetItem *tableItem = makeItem(
            item, tableText(layer, geometryCounts), geometryIconKey(layer),
            NodeKind::Table, tableData);
        applyTableTooltip(tableItem, layer);
        if (!layer.issue.isEmpty()) {
            addErrorChild(tableItem, layer.issue);
            NodeData loaded = mNodes.value(tableItem);
            loaded.loaded = true;
            mNodes.insert(tableItem, loaded);
        } else {
            addPlaceholder(tableItem);
        }
    }
}

void BrowserDock::startTableMetadata(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading || data.loaded)
        return;

    if (!data.layerInfo.issue.isEmpty()) {
        data.loaded = true;
        mNodes.insert(item, data);
        if (item->childCount() == 0)
            addErrorChild(item, data.layerInfo.issue);
        return;
    }

    TableMetadataRequest request;
    request.providerKey = data.providerKey;
    request.schema = data.schema;
    request.layer = data.layer;
    request.geometryColumn = data.geometryColumn;
    request.keyColumn = data.keyColumn;

    if (isPostgresProviderKey(data.providerKey)) {
        PostgresConnectionProfile profile;
        if (!findProfile(data.connectionId, &profile)) {
            const QString message = tr("连接配置不存在");
            clearChildren(item);
            addErrorChild(item, message);
            data.loaded = true;
            data.loading = false;
            mNodes.insert(item, data);
            emit errorOccurred(message);
            return;
        }
        request.host = profile.host;
        request.port = profile.port;
        request.database = profile.database;
        request.userName = profile.userName;
        request.password = mPasswords.value(data.connectionId);
    } else if (data.providerKey == QLatin1String("sqlite")) {
        request.path = data.path;
    }

    dropPendingFor(item);
    data.loading = true;
    mNodes.insert(item, data);
    clearChildren(item);
    addPlaceholder(item);

    const quint64 requestId = mNextRequestId++;
    mPending.insert(requestId, item);
    emit tableMetadataRequested(requestId, request);
}

void BrowserDock::reloadTableMetadata(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    if (data.loading)
        return;
    data.loaded = false;
    mNodes.insert(item, data);
    startTableMetadata(item);
}

void BrowserDock::onTableMetadataLoaded(
    quint64 requestId, const core::DataProviderLayerInfo &layer,
    const BrowserTableMetadata &metadata)
{
    const auto pending = mPending.find(requestId);
    if (pending == mPending.end())
        return;
    QTreeWidgetItem *item = pending.value();
    mPending.erase(pending);

    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    data.loading = false;
    data.loaded = true;
    data.layerInfo = layer;
    mNodes.insert(item, data);
    clearChildren(item);
    applyTableTooltip(item, layer);

    if (!metadata.error.isEmpty()) {
        addErrorChild(item, metadata.error);
        emit errorOccurred(metadata.error);
        return;
    }

    const QString typeName = metadata.wkbTypeName.isEmpty()
        ? QStringLiteral("Unknown")
        : metadata.wkbTypeName;
    const QString crsName = metadata.crsAuthId.isEmpty()
        ? tr("未知 CRS")
        : metadata.crsAuthId;

    NodeData fieldData;
    fieldData.kind = NodeKind::Field;
    makeItem(item, tr("geom : %1 (%2)").arg(typeName, crsName),
             QStringLiteral("browser-geometry"), NodeKind::Field, fieldData);

    fieldData = NodeData();
    fieldData.kind = NodeKind::Field;
    makeItem(item, tr("key : %1").arg(
                 layer.keyColumn.isEmpty() ? tr("无") : layer.keyColumn),
             QStringLiteral("browser-key"), NodeKind::Field, fieldData);

    for (const BrowserField &field : metadata.fields) {
        NodeData attributeData;
        attributeData.kind = NodeKind::Field;
        makeItem(item, QStringLiteral("%1 : %2").arg(field.name, field.typeName),
                 QStringLiteral("browser-field"), NodeKind::Field, attributeData);
    }
}

namespace {

QStringList tableMenuTexts()
{
    // 单一来源：右键菜单与 contextMenuActionTexts() 都读这里，避免文案漂移。
    return { QCoreApplication::translate("app::BrowserDock", "导入到图层"),
             QCoreApplication::translate("app::BrowserDock", "新建表格…"),
             QCoreApplication::translate("app::BrowserDock", "执行 SQL…"),
             QCoreApplication::translate("app::BrowserDock", "刷新") };
}

QStringList databaseMenuTexts()
{
    return { QCoreApplication::translate("app::BrowserDock", "新建表格…"),
             QCoreApplication::translate("app::BrowserDock", "执行 SQL…"),
             QCoreApplication::translate("app::BrowserDock", "刷新") };
}

} // namespace

bool BrowserDock::tableFromItem(QTreeWidgetItem *item, app::DatabaseTable *table) const
{
    if (!item || !table || !mNodes.contains(item))
        return false;
    const NodeData data = mNodes.value(item);
    if (data.kind != NodeKind::Table && data.kind != NodeKind::Schema
        && data.kind != NodeKind::PostgresConnection && data.kind != NodeKind::SqliteFile) {
        return false;
    }

    app::DatabaseTable result;
    result.providerKey = data.providerKey;
    result.schema = data.schema;
    if (isPostgresProviderKey(data.providerKey)) {
        PostgresConnectionProfile profile;
        if (!findProfile(data.connectionId, &profile))
            return false;
        result.host = profile.host;
        result.port = profile.port;
        result.database = profile.database;
        result.userName = profile.userName;
        result.password = mPasswords.value(data.connectionId);
    } else if (data.providerKey == QLatin1String("sqlite")) {
        result.path = data.path;
        if (result.path.isEmpty())
            return false;
    } else {
        return false;
    }

    if (data.kind == NodeKind::Table) {
        result.name = data.layer;
        result.geometryColumn = data.geometryColumn;
        result.keyColumn = data.keyColumn;
        result.spatial = data.layerInfo.spatial;
        result.wkbTypeName = core::wkbTypeName(data.layerInfo.wkbType);
        result.crsAuthId = data.layerInfo.crs.authId();
        result.issue = data.layerInfo.issue;
    }
    *table = result;
    return true;
}

quint64 BrowserDock::importTable(const app::DatabaseTable &table)
{
    if (table.providerKey.isEmpty() || table.name.isEmpty()) {
        QMessageBox::warning(this, tr("无法导入"), tr("没有选中可导入的数据库表。"));
        return 0;
    }

    const QString reason = app::unsupportedTableReason(table);
    if (!reason.isEmpty()) {
        QMessageBox::warning(this, tr("无法导入该表"), reason);
        emit errorOccurred(tr("「%1」不能作为图层导入").arg(table.displayName()));
        return 0;
    }

    if (mPendingVectorImports.values().contains(table.layerId())) {
        emit infoOccurred(tr("「%1」正在读取，请稍候").arg(table.displayName()));
        return 0;
    }
    return startVectorImport(table);
}

quint64 BrowserDock::startVectorImport(const app::DatabaseTable &table)
{
    const quint64 requestId = mNextRequestId++;
    mPendingVectorImports.insert(requestId, table.layerId());
    emit infoOccurred(tr("正在读取表「%1」…").arg(table.displayName()));
    emit vectorTableRequested(requestId, table);
    return requestId;
}

void BrowserDock::onVectorTableLoaded(quint64 requestId,
                                      const app::VectorLayerResult &result)
{
    if (!mPendingVectorImports.contains(requestId))
        return;
    mPendingVectorImports.remove(requestId);

    if (!result.error.isEmpty()) {
        emit errorOccurred(tr("导入「%1」失败").arg(
            result.displayName.isEmpty() ? tr("数据库表") : result.displayName));
        QMessageBox::warning(this, tr("导入失败"), result.error);
        return;
    }
    if (!result.warning.isEmpty())
        emit infoOccurred(result.warning);
    // 把请求号补进结果：主窗口在「打开工程恢复多个图层」时要靠它认领结果
    app::VectorLayerResult tagged = result;
    tagged.requestId = requestId;
    emit vectorLayerReady(tagged);
}

bool BrowserDock::findProfile(const QString &id,
                              PostgresConnectionProfile *profile) const
{
    if (!profile)
        return false;
    for (const PostgresConnectionProfile &candidate : mSettings.postgresProfiles()) {
        if (candidate.id == id) {
            *profile = candidate;
            return true;
        }
    }
    return false;
}

QTreeWidgetItem *BrowserDock::parentConnectionItem(QTreeWidgetItem *item) const
{
    for (QTreeWidgetItem *current = item; current; current = current->parent()) {
        if (mNodes.value(current).kind == NodeKind::PostgresConnection)
            return current;
    }
    return nullptr;
}

void BrowserDock::createPostgresConnection()
{
    PostgresConnectionDialog dialog(mSettings, nullptr, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const PostgresConnectionProfile profile = dialog.profile();
    if (!mSettings.savePostgresProfile(profile)) {
        emit errorOccurred(tr("保存连接配置失败：%1").arg(profile.name));
        return;
    }
    emit infoOccurred(tr("已保存 PostgreSQL 连接：%1").arg(profile.name));

    populatePostgresRoot();
    QTreeWidgetItem *root = topLevelItem(NodeKind::PostgresRoot);
    if (!root)
        return;
    root->setExpanded(true);
    for (int i = 0; i < root->childCount(); ++i) {
        QTreeWidgetItem *item = root->child(i);
        if (mNodes.value(item).connectionId != profile.id)
            continue;
        startPostgresCatalog(item, profile, dialog.password());
        item->setExpanded(true);
        mTree->setCurrentItem(item);
        break;
    }
}

void BrowserDock::editPostgresConnection(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    NodeData data = mNodes.value(item);
    PostgresConnectionProfile existing;
    if (!findProfile(data.connectionId, &existing)) {
        emit errorOccurred(tr("连接配置不存在"));
        return;
    }

    PostgresConnectionDialog dialog(mSettings, &existing, this);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const PostgresConnectionProfile updated = dialog.profile();
    const bool endpointChanged = updated.host != existing.host
        || updated.port != existing.port
        || updated.database != existing.database
        || updated.userName != existing.userName;
    if (!mSettings.savePostgresProfile(updated)) {
        emit errorOccurred(tr("保存连接配置失败：%1").arg(updated.name));
        return;
    }

    if (endpointChanged)
        mPasswords.remove(existing.id);
    if (!dialog.password().isEmpty())
        mPasswords.insert(existing.id, dialog.password());
    emit infoOccurred(tr("已更新 PostgreSQL 连接：%1").arg(updated.name));
    populatePostgresRoot();
}

void BrowserDock::removePostgresConnection(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    const NodeData data = mNodes.value(item);
    PostgresConnectionProfile profile;
    const QString label = findProfile(data.connectionId, &profile)
        ? profile.name
        : data.connectionId;
    const QMessageBox::StandardButton answer = QMessageBox::question(
        this, tr("移除连接"),
        tr("确定移除连接“%1”吗？\n只会删除保存的连接配置，不会删除数据库。").arg(label),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer != QMessageBox::Yes)
        return;

    if (!mSettings.removePostgresProfile(data.connectionId)) {
        emit errorOccurred(tr("移除连接配置失败：%1").arg(label));
        return;
    }
    mPasswords.remove(data.connectionId);
    emit infoOccurred(tr("已移除 PostgreSQL 连接：%1（数据库未被删除）").arg(label));
    populatePostgresRoot();
}

void BrowserDock::addSqliteWithDialog()
{
    const QString path = QFileDialog::getOpenFileName(
        this, tr("添加 SQLite 数据库"), QString(),
        tr("SQLite 数据库 (*.sqlite *.sqlite3 *.db);;所有文件 (*)"));
    if (!path.isEmpty())
        addSqliteDatabase(path);
}

void BrowserDock::removeSqliteEntry(QTreeWidgetItem *item)
{
    if (!item || !mNodes.contains(item))
        return;
    const NodeData data = mNodes.value(item);
    if (data.path.isEmpty())
        return;
    mSettings.removeRecentSqlitePath(data.path);
    populateSqliteRoot();
}

void BrowserDock::addSqliteDatabase(const QString &path)
{
    if (path.trimmed().isEmpty())
        return;
    const QFileInfo info(QDir::fromNativeSeparators(path));
    if (!info.exists() || !info.isFile()) {
        emit errorOccurred(tr("文件不存在: %1").arg(QDir::toNativeSeparators(path)));
        return;
    }

    const QString absolute = normalizedPath(path);
    mSettings.addRecentSqlitePath(absolute);

    QTreeWidgetItem *root = topLevelItem(NodeKind::SqliteFile);
    if (!root || !mNodes.value(root).path.isEmpty())
        return;

    QTreeWidgetItem *existing = nullptr;
    for (int i = 0; i < root->childCount(); ++i) {
        QTreeWidgetItem *child = root->child(i);
        if (mNodes.value(child).path.compare(absolute, Qt::CaseInsensitive) == 0) {
            existing = child;
            break;
        }
    }

    if (existing) {
        const int index = root->indexOfChild(existing);
        if (index > 0) {
            QTreeWidgetItem *taken = root->takeChild(index);
            root->insertChild(0, taken);
        }

        NodeData data = mNodes.value(existing);
        if (data.missing) {
            clearChildren(existing);
            NodeData refreshed;
            refreshed.kind = NodeKind::SqliteFile;
            refreshed.iconKey = QStringLiteral("browser-sqlite");
            refreshed.providerKey = QStringLiteral("sqlite");
            refreshed.path = absolute;
            data = refreshed;
            mNodes.insert(existing, data);
            existing->setText(0, absolute);
            applyIcon(existing);
        }

        root->setExpanded(true);
        existing->setExpanded(true);
        const NodeData current = mNodes.value(existing);
        if (!current.loaded && !current.loading)
            startSqliteCatalog(existing, absolute);
        mTree->setCurrentItem(existing);
        return;
    }

    NodeData data;
    data.kind = NodeKind::SqliteFile;
    data.providerKey = QStringLiteral("sqlite");
    data.path = absolute;
    QTreeWidgetItem *item = makeItem(root, absolute, QStringLiteral("browser-sqlite"),
                                     NodeKind::SqliteFile, data);
    item->setToolTip(0, absolute);
    const int appendedIndex = root->indexOfChild(item);
    if (appendedIndex > 0) {
        QTreeWidgetItem *taken = root->takeChild(appendedIndex);
        root->insertChild(0, taken);
    }
    root->setExpanded(true);
    item->setExpanded(true);
    // 不依赖 setExpanded() 是否同步触发 itemExpanded：显式启动目录查询。
    // 若信号已先触发，startSqliteCatalog() 的 loading 守卫会忽略第二次调用。
    startSqliteCatalog(item, absolute);
    mTree->setCurrentItem(item);
}

QTreeWidgetItem *BrowserDock::catalogNodeFor(QTreeWidgetItem *item) const
{
    // 目录刷新只会重建子节点，容器节点本身稳定，所以对话框回调必须捕获容器，
    // 而不是会被 reloadSqliteCatalog() 删掉的表格节点。
    for (QTreeWidgetItem *current = item; current; current = current->parent()) {
        const NodeData data = mNodes.value(current);
        if (data.kind == NodeKind::PostgresConnection)
            return current;
        if (data.kind == NodeKind::SqliteFile && !data.path.isEmpty())
            return current;
    }
    return nullptr;
}

void BrowserDock::reloadCatalogFor(QTreeWidgetItem *item)
{
    QTreeWidgetItem *node = catalogNodeFor(item);
    if (!node || !mNodes.contains(node))
        return;
    const NodeData data = mNodes.value(node);
    if (data.kind == NodeKind::SqliteFile) {
        reloadSqliteCatalog(node);
        if (node->isExpanded())
            node->setExpanded(true);
        return;
    }
    // PostgreSQL：有缓存密码就直接重连，没有则走原有的展开流程（会提示密码）
    if (mPasswords.contains(data.connectionId)) {
        PostgresConnectionProfile profile;
        if (findProfile(data.connectionId, &profile))
            startPostgresCatalog(node, profile, mPasswords.value(data.connectionId));
    } else {
        refreshPostgresConnection(node);
    }
}

void BrowserDock::openSqlConsole(const app::DatabaseTable &target, QTreeWidgetItem *item)
{
    QTreeWidgetItem *catalog = catalogNodeFor(item);
    SqlConsoleDialog dialog(target, this);
    connect(&dialog, &SqlConsoleDialog::schemaChanged, this,
            [this, catalog] { reloadCatalogFor(catalog); });
    dialog.exec();
    // 表结构可能已变（DDL），关闭后统一刷一次，保证树是最新的。
    reloadCatalogFor(catalog);
}

void BrowserDock::openNewTableDialog(const app::DatabaseTable &target, QTreeWidgetItem *item)
{
    QTreeWidgetItem *catalog = catalogNodeFor(item);
    NewTableDialog dialog(target, this);
    connect(&dialog, &NewTableDialog::schemaChanged, this,
            [this, catalog] { reloadCatalogFor(catalog); });
    if (dialog.exec() == QDialog::Accepted)
        reloadCatalogFor(catalog);
}

QStringList BrowserDock::contextMenuActionTexts(QTreeWidgetItem *item) const
{
    if (!item || !mNodes.contains(item))
        return {};
    const NodeKind kind = mNodes.value(item).kind;
    if (kind == NodeKind::Table)
        return tableMenuTexts();
    if (kind == NodeKind::Schema || kind == NodeKind::PostgresConnection
        || kind == NodeKind::SqliteFile) {
        return databaseMenuTexts();
    }
    return {};
}

void BrowserDock::showContextMenu(const QPoint &position)
{
    QTreeWidgetItem *item = mTree->itemAt(position);
    if (!item)
        return;
    mTree->setCurrentItem(item);
    const NodeData data = mNodes.value(item);
    QMenu menu(this);
    const QPoint global = mTree->viewport()->mapToGlobal(position);

    switch (data.kind) {
    case NodeKind::Drive:
    case NodeKind::Folder: {
        QAction *refresh = menu.addAction(tr("刷新"));
        if (menu.exec(global) == refresh)
            reloadFolder(item);
        break;
    }
    case NodeKind::PostgresRoot: {
        QAction *create = menu.addAction(tr("新建连接…"));
        QAction *refresh = menu.addAction(tr("刷新"));
        QAction *selected = menu.exec(global);
        if (selected == create)
            createPostgresConnection();
        else if (selected == refresh)
            populatePostgresRoot();
        break;
    }
    case NodeKind::PostgresConnection: {
        const QStringList dbTexts = databaseMenuTexts();
        QAction *newTable = menu.addAction(dbTexts.at(0));
        QAction *sql = menu.addAction(dbTexts.at(1));
        menu.addSeparator();
        QAction *refresh = menu.addAction(dbTexts.at(2));
        QAction *edit = menu.addAction(tr("编辑连接…"));
        menu.addSeparator();
        QAction *remove = menu.addAction(tr("移除连接"));
        QAction *selected = menu.exec(global);
        app::DatabaseTable target;
        const bool hasTarget = tableFromItem(item, &target);
        if (selected == newTable && hasTarget)
            openNewTableDialog(target, item);
        else if (selected == sql && hasTarget)
            openSqlConsole(target, item);
        else if (selected == refresh)
            refreshPostgresConnection(item);
        else if (selected == edit)
            editPostgresConnection(item);
        else if (selected == remove)
            removePostgresConnection(item);
        break;
    }
    case NodeKind::Schema: {
        const QStringList dbTexts = databaseMenuTexts();
        QAction *newTable = menu.addAction(dbTexts.at(0));
        QAction *sql = menu.addAction(dbTexts.at(1));
        QAction *refresh = menu.addAction(dbTexts.at(2));
        QAction *selected = menu.exec(global);
        app::DatabaseTable target;
        const bool hasTarget = tableFromItem(item, &target);
        if (selected == newTable && hasTarget)
            openNewTableDialog(target, item);
        else if (selected == sql && hasTarget)
            openSqlConsole(target, item);
        else if (selected == refresh) {
            QTreeWidgetItem *connection = parentConnectionItem(item);
            if (connection)
                refreshPostgresConnection(connection);
        }
        break;
    }
    case NodeKind::Table: {
        const QStringList texts = tableMenuTexts();
        QAction *import = menu.addAction(texts.at(0));
        QAction *newTable = menu.addAction(texts.at(1));
        QAction *sql = menu.addAction(texts.at(2));
        menu.addSeparator();
        QAction *refresh = menu.addAction(texts.at(3));
        QAction *selected = menu.exec(global);
        app::DatabaseTable table;
        const bool hasTable = tableFromItem(item, &table);
        if (selected == import && hasTable)
            // 交给主窗口确认后再真正导入（拖放路径不确认，见 MainWindow）。
            emit importTableRequested(table);
        else if (selected == newTable && hasTable)
            openNewTableDialog(table, item);
        else if (selected == sql && hasTable)
            openSqlConsole(table, item);
        else if (selected == refresh)
            reloadTableMetadata(item);
        break;
    }
    case NodeKind::SqliteFile: {
        if (data.path.isEmpty()) {
            QAction *add = menu.addAction(tr("添加数据库…"));
            QAction *refresh = menu.addAction(tr("刷新"));
            QAction *selected = menu.exec(global);
            if (selected == add)
                addSqliteWithDialog();
            else if (selected == refresh)
                populateSqliteRoot();
        } else {
            const QStringList dbTexts = databaseMenuTexts();
            QAction *newTable = menu.addAction(dbTexts.at(0));
            QAction *sql = menu.addAction(dbTexts.at(1));
            QAction *refresh = menu.addAction(dbTexts.at(2));
            QAction *remove = nullptr;
            QTreeWidgetItem *parent = item->parent();
            // 只有 SQLite 根源列表中的条目才提供“从列表移除”；
            // 目录树里发现的数据库文件只刷新，避免误导为删除文件。
            if (parent && mNodes.value(parent).kind == NodeKind::SqliteFile
                && mNodes.value(parent).path.isEmpty()) {
                menu.addSeparator();
                remove = menu.addAction(tr("从列表移除"));
            }
            QAction *selected = menu.exec(global);
            app::DatabaseTable target;
            const bool hasTarget = tableFromItem(item, &target);
            if (selected == newTable && hasTarget)
                openNewTableDialog(target, item);
            else if (selected == sql && hasTarget)
                openSqlConsole(target, item);
            else if (selected == refresh)
                reloadSqliteCatalog(item);
            else if (remove && selected == remove)
                removeSqliteEntry(item);
        }
        break;
    }
    default:
        break;
    }
}

} // namespace app
