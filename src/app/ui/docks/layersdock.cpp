#include "layersdock.h"
#include "appcontroller.h"
#include "browser/browserdrag.h"
#include "ui/featurecatalog.h"
#include "ui/formatutils.h"
#include "ui/icons.h"
#include "ui/thememanager.h"
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QHeaderView>
#include <QMimeData>
#include <QHBoxLayout>
#include <QMenu>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace app {
namespace {
constexpr int kIdRole = Qt::UserRole;
constexpr int kElementRole = Qt::UserRole + 1;
constexpr int kVectorRole = Qt::UserRole + 3;   // 该项是数据库图层

QString itemId(QTreeWidgetItem *item)
{
    if (!item)
        return {};
    return (item->parent() ? item->parent() : item)->data(0, kIdRole).toString();
}

QString geometryIconKey(const QString &geometryType)
{
    if (geometryType.contains(QLatin1String("Point")))
        return QStringLiteral("browser-point");
    if (geometryType.contains(QLatin1String("LineString")))
        return QStringLiteral("browser-line");
    if (geometryType.contains(QLatin1String("Polygon")))
        return QStringLiteral("browser-polygon");
    return QStringLiteral("browser-geometry");
}
}

LayersDock::LayersDock(AppController *ctrl, QWidget *parent)
    : QDockWidget(tr("图层"), parent), m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("LayersDock"));
    setAllowedAreas(Qt::AllDockWidgetAreas);
    setAcceptDrops(true);
    auto *container = new QWidget(this);
    auto *layout = new QVBoxLayout(container);
    layout->setContentsMargins(4, 4, 4, 4);
    auto *buttons = new QHBoxLayout;
    m_add = new QToolButton(container);
    m_add->setText(tr("添加…"));
    m_add->setToolTip(tr("添加一个或多个文件，逐个解析并叠加显示"));
    m_add->setObjectName(QStringLiteral("AddFileLayers"));
    m_remove = new QToolButton(container);
    m_remove->setText(tr("移除"));
    m_remove->setToolTip(tr("从当前地图移除选中的文件，源文件不会被删除"));
    m_remove->setObjectName(QStringLiteral("RemoveFileLayer"));
    m_fit = new QToolButton(container);
    m_fit->setText(tr("定位"));
    m_fit->setToolTip(tr("缩放到选中文件的范围（也可双击文件名）"));
    m_export = new QToolButton(container);
    m_export->setText(tr("导出"));
    m_export->setToolTip(tr("把选中的重投影图层导出为 CSV / OSMX / JSON"));
    m_export->setObjectName(QStringLiteral("ExportLayer"));
    buttons->addWidget(m_add);
    buttons->addWidget(m_remove);
    buttons->addWidget(m_fit);
    buttons->addWidget(m_export);
    buttons->addStretch();
    layout->addLayout(buttons);
    m_tree = new QTreeWidget(container);
    m_tree->setObjectName(QStringLiteral("FileLayerTree"));
    m_tree->setColumnCount(2);
    m_tree->setHeaderLabels({tr("图层 / 要素类型"), tr("状态 / 要素数")});
    m_tree->setIconSize(QSize(16, 16));
    m_tree->setUniformRowHeights(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    m_tree->header()->setStretchLastSection(false);
    layout->addWidget(m_tree);
    setWidget(container);
    // 只让停靠面板本身接收拖放，事件从子控件冒泡到 LayersDock。
    container->setAcceptDrops(false);
    m_tree->setAcceptDrops(false);
    m_tree->viewport()->setAcceptDrops(false);
    connect(m_add, &QToolButton::clicked, this, &LayersDock::addFilesRequested);
    connect(m_remove, &QToolButton::clicked, this, [this] {
        auto *current = m_tree->currentItem();
        const auto id = itemId(current);
        if (isVectorItem(current)) {
            m_ctrl->removeVectorLayer(id);
            return;
        }
        if (m_ctrl->editing()||m_ctrl->hasUnsavedEdits(id)) emit removeLayerRequested(id);
        else m_ctrl->removeFileLayer(id);
    });
    connect(m_export, &QToolButton::clicked, this, [this] {
        auto *current = m_tree->currentItem();
        const auto id = itemId(current);
        if (isVectorItem(current) && m_ctrl->vectorLayerHasData(id))
            emit exportLayerRequested(id);
    });
    connect(m_fit, &QToolButton::clicked, this, [this] {
        emit fitLayerRequested(itemId(m_tree->currentItem()));
    });
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem *item) {
        emit fitLayerRequested(itemId(item));
    });
    connect(m_tree, &QTreeWidget::itemChanged, this, &LayersDock::onItemChanged);
    connect(m_tree, &QTreeWidget::currentItemChanged, this, [this](QTreeWidgetItem *item) {
        if (m_updating)
            return;
        // 数据库图层不是「活动文件」：它没有解析/编辑语义，选中只影响按钮状态。
        if (isVectorItem(item)) {
            updateButtons();
            return;
        }
        const auto id = itemId(item);
        if (!id.isEmpty() && !m_ctrl->activateLayer(id))
            refreshSelection();
        updateButtons();
    });
    connect(m_tree, &QWidget::customContextMenuRequested, this, [this](const QPoint &position) {
        auto *item = m_tree->itemAt(position);
        if (!item)
            return;
        const auto id = itemId(item);
        m_tree->setCurrentItem(item);
        QMenu menu(this);
        menu.setToolTipsVisible(true);
        auto *properties = menu.addAction(tr("属性…"));
        menu.addSeparator();
        auto *fit = menu.addAction(tr("缩放到此图层"));

        // ---- 导出子菜单：只针对当前右键的图层 ------------------------------
        // 工具箱里的「格式与导出」已整体迁移到这里：文件图层导出 OSMX/JSON/
        // 导航数据，重投影图层导出 CSV/OSMX/JSON；规划中的格式与格式说明也
        // 保留在同一位置，点击由功能目录统一弹说明。
        const bool vector = isVectorItem(item);
        const bool busy = m_ctrl->busy();
        bool derived = false;
        bool vectorHasData = false;
        if (vector) {
            for (const auto &layer : m_ctrl->vectorLayers()) {
                if (layer.id != id)
                    continue;
                derived = layer.derived;
                vectorHasData = layer.data != nullptr;
                break;
            }
        }
        const bool fileLayer = !vector;
        const bool fileReady = fileLayer && m_ctrl->fileLayerExportable(id);

        QMenu *exportMenu = menu.addMenu(tr("导出"));
        exportMenu->setToolTipsVisible(true);
        const auto addFormat = [&](QMenu *menu, const QString &text, const QString &format,
                                   bool enabled) {
            auto *action = menu->addAction(text);
            action->setData(format);
            action->setEnabled(enabled);
            connect(action, &QAction::triggered, this, [this, id, format] {
                emit exportLayerFormatRequested(id, format);
            });
        };
        const auto addFeature = [&](const QString &featureId, bool planned) {
            const auto *spec = FeatureCatalog::find(featureId);
            if (!spec)
                return;
            auto *action = exportMenu->addAction(
                planned ? spec->title + tr("（规划中）") : spec->title);
            action->setData(featureId);
            action->setToolTip(spec->summary);
            connect(action, &QAction::triggered, this, [this, featureId] {
                emit featureRequested(featureId);
            });
        };

        if (fileLayer) {
            addFormat(exportMenu, tr("导出为 OSMX…"), QStringLiteral("osmx"), fileReady && !busy);
            addFormat(exportMenu, tr("导出为 JSON…"), QStringLiteral("json"), fileReady && !busy);
            addFormat(exportMenu, tr("标准化导航数据导出…"), QStringLiteral("osmnav"), fileReady && !busy);
            addFormat(exportMenu, tr("导出为 GeoJSON…"), QStringLiteral("geojson"), fileReady && !busy);
            // 数据库类格式再收一层，和「文件 → 导出到数据库」保持同一结构
            QMenu *databaseMenu = exportMenu->addMenu(tr("数据库"));
            databaseMenu->setToolTipsVisible(true);
            addFormat(databaseMenu, tr("空间 SQLite…"), QStringLiteral("sqlite"), fileReady && !busy);
            addFormat(databaseMenu, tr("PostgreSQL / PostGIS…"), QStringLiteral("postgis"),
                      fileReady && !busy);
            exportMenu->addSeparator();
            addFeature(QStringLiteral("job3.format.spec"), false);
            exportMenu->addSeparator();
            addFeature(QStringLiteral("job3.export.custom"), true);
            if (!fileReady) {
                auto *hint = exportMenu->addAction(tr("该文件图层尚未成功解析，解析后再导出"));
                hint->setEnabled(false);
            }
        } else if (derived) {
            addFormat(exportMenu, tr("CSV 点表…"), QStringLiteral("csv"), vectorHasData && !busy);
            addFormat(exportMenu, tr("OSMX 中间格式…"), QStringLiteral("osmx"), vectorHasData && !busy);
            addFormat(exportMenu, tr("JSON 调试导出…"), QStringLiteral("json"), vectorHasData && !busy);
            exportMenu->addSeparator();
            addFeature(QStringLiteral("job3.export.custom"), true);
            if (!vectorHasData) {
                auto *hint = exportMenu->addAction(tr("该图层没有可导出的内存数据"));
                hint->setEnabled(false);
            }
        } else {
            auto *hint = exportMenu->addAction(tr("数据库图层为只读快照，不能直接导出"));
            hint->setEnabled(false);
            exportMenu->setToolTip(tr("请从数据库端导出源数据；本程序只保存显示快照"));
        }

        auto *up = menu.addAction(tr("上移图层"));
        auto *down = menu.addAction(tr("下移图层"));
        menu.addSeparator();
        auto *remove = menu.addAction(tr("移除图层"));
        up->setEnabled(!busy);
        down->setEnabled(!busy);
        remove->setEnabled(!busy);
        const auto *selected = menu.exec(m_tree->viewport()->mapToGlobal(position));
        if (selected == properties) emit layerPropertiesRequested(id);
        if (selected == fit) emit fitLayerRequested(id);
        if (selected == up) {
            if (vector) m_ctrl->moveVectorLayer(id, 1);
            else m_ctrl->moveFileLayer(id, 1);
        }
        if (selected == down) {
            if (vector) m_ctrl->moveVectorLayer(id, -1);
            else m_ctrl->moveFileLayer(id, -1);
        }
        if (selected == remove) {
            if (vector) m_ctrl->removeVectorLayer(id);
            else if (m_ctrl->editing()||m_ctrl->hasUnsavedEdits(id)) emit removeLayerRequested(id);
            else m_ctrl->removeFileLayer(id);
        }
    });
    // Rebuild after the checkbox/editor event finishes, preserving expansion and
    // scroll state. Never destroy a tree item inside its own itemChanged event.
    connect(ctrl, &AppController::layersChanged, this, &LayersDock::refreshTree, Qt::QueuedConnection);
    connect(ctrl, &AppController::activeLayerChanged, this, &LayersDock::refreshSelection);
    connect(ctrl, &AppController::busyChanged, this, &LayersDock::updateButtons);
    connect(ctrl, &AppController::busyChanged, this, &LayersDock::refreshTree, Qt::QueuedConnection);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, &LayersDock::refreshTree);
    refreshTree();
}

bool LayersDock::isVectorItem(QTreeWidgetItem *item) const
{
    return item && !item->parent() && item->data(0, kVectorRole).toBool();
}

void LayersDock::onItemChanged(QTreeWidgetItem *item, int column)
{
    if (m_updating || column != 0)
        return;
    const bool visible = item->checkState(0) == Qt::Checked;
    const QString id = itemId(item);
    if (isVectorItem(item))
        m_ctrl->setVectorLayerVisible(id, visible);
    else if (item->parent())
        m_ctrl->setFileLayerElementVisible(id, item->data(0, Qt::UserRole + 1).toInt(), visible);
    else
        m_ctrl->setFileLayerVisible(id, visible);
}

void LayersDock::refreshTree()
{
    const auto *previousItem = m_tree->currentItem();
    const auto previousId = itemId(m_tree->currentItem());
    const int previousElement = previousItem && previousItem->parent() ? previousItem->data(0, kElementRole).toInt() : -1;
    QHash<QString, bool> expanded;
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        auto *item = m_tree->topLevelItem(i);
        expanded.insert(itemId(item), item->isExpanded());
    }
    const int scroll = m_tree->verticalScrollBar()->value();
    const QSignalBlocker blocker(m_tree);
    m_updating = true;
    m_tree->clear();
    const auto &files = m_ctrl->fileLayers();
    const auto &vectors = m_ctrl->vectorLayers();
    const auto &theme = ThemeManager::instance().theme();
    const QString titles[] = {tr("节点 Node"), tr("路径 Way"), tr("关系 Relation")};
    const QColor colors[] = {theme.blue, theme.green, theme.yellow};
    // Top row is painted last, as in common GIS layer lists. 数据库图层画在
    // 文件图层之上（见 AppController::visibleMapLayers），所以它们排在列表最上面。
    for (qsizetype i = vectors.size(); i-- > 0;) {
        const auto &layer = vectors[i];
        auto *root = new QTreeWidgetItem(m_tree);
        root->setData(0, kIdRole, layer.id);
        root->setData(0, kVectorRole, true);
        root->setText(0, layer.name);
        QString tip = layer.source;
        if (!layer.geometryType.isEmpty())
            tip += "\n" + tr("几何类型：%1").arg(layer.geometryType);
        if (!layer.crsAuthId.isEmpty())
            tip += "\n" + tr("坐标系：%1").arg(layer.crsAuthId);
        tip += "\n" + tr("要素数：%1").arg(formatCount(layer.featureCount));
        tip += "\n"
               + (layer.derived ? tr("重投影生成的只读内存图层；右键「导出图层…」可写盘，关闭即移除")
                                : layer.navigation ? tr("导航文件的只读图层；重新打开 .osmnav 即可刷新")
                                                   : tr("数据库图层为只读快照，重新导入即可刷新"));
        root->setToolTip(0, tip);
        root->setCheckState(0, layer.visible ? Qt::Checked : Qt::Unchecked);
        const QColor color = layer.geometryType.contains(QLatin1String("Point")) ? theme.blue
                           : layer.geometryType.contains(QLatin1String("LineString")) ? theme.green
                                                                                     : theme.yellow;
        root->setIcon(0, makeIcon(geometryIconKey(layer.geometryType), color, 16));
        root->setText(1, formatCount(layer.featureCount));
        root->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        root->setFlags(root->flags() & ~Qt::ItemIsDropEnabled);
    }
    for (qsizetype i = files.size(); i-- > 0;) {
        const auto &file = files[i];
        auto *root = new QTreeWidgetItem(m_tree);
        root->setData(0, Qt::UserRole, file.id);
        root->setText(0, QFileInfo(file.path).fileName());
        root->setIcon(0, makeIcon(QStringLiteral("browser-osm"), theme.accent, 16));
        root->setToolTip(0, file.path + (file.error.isEmpty() ? QString() : "\n" + file.error));
        root->setCheckState(0, file.visible ? Qt::Checked : Qt::Unchecked);
        const bool parsing = file.id == m_ctrl->activeLayerId() && m_ctrl->parsing();
        const QString state = parsing ? tr("正在解析")
            : !file.error.isEmpty() ? tr("解析失败")
            : file.unsaved ? tr("未导出编辑")
            : file.modified ? tr("已编辑")
            : file.data ? tr("已解析") : tr("待解析");
        root->setData(1, Qt::UserRole, state);
        root->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        root->setForeground(1, parsing ? theme.blue : !file.error.isEmpty() ? theme.red
                               : file.unsaved ? theme.yellow : theme.text2);
        const qint64 counts[] = {file.data ? file.data->summaryNodeCount : 0,
                                 file.data ? file.data->summaryWayCount : 0,
                                 file.data ? file.data->summaryRelationCount : 0};
        for (int type = 0; type < 3; ++type) {
            auto *child = new QTreeWidgetItem(root);
            child->setText(0, titles[type]);
            child->setForeground(0, colors[type]);
            const QString iconKeys[] = {QStringLiteral("browser-point"), QStringLiteral("browser-line"), QStringLiteral("browser-geometry")};
            child->setIcon(0, makeIcon(iconKeys[type], colors[type], 16));
            child->setData(0, kElementRole, type);
            child->setCheckState(0, file.elements & (1 << type) ? Qt::Checked : Qt::Unchecked);
            child->setText(1, file.data ? formatCount(counts[type]) : QStringLiteral("--"));
            child->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
        }
        root->setExpanded(expanded.value(file.id, true));
    }
    for (int i = 0; i < m_tree->topLevelItemCount() && !previousId.isEmpty(); ++i) {
        auto *root = m_tree->topLevelItem(i);
        if (itemId(root) == previousId) {
            m_tree->setCurrentItem(previousElement >= 0 && previousElement < root->childCount()
                                   ? root->child(previousElement) : root);
            break;
        }
    }
    m_updating = false;
    refreshSelection();
    m_tree->verticalScrollBar()->setValue(scroll);
    updateButtons();
}

void LayersDock::refreshSelection()
{
    const QSignalBlocker blocker(m_tree);
    for (int i = 0; i < m_tree->topLevelItemCount(); ++i) {
        auto *item = m_tree->topLevelItem(i);
        const bool active = itemId(item) == m_ctrl->activeLayerId();
        auto font = item->font(0);
        font.setBold(active);
        item->setFont(0, font);
        const auto state = item->data(1, Qt::UserRole).toString();
        if (!state.isEmpty()) {
            item->setText(1, active ? tr("当前 · %1").arg(state) : state);
            item->setToolTip(1, active ? tr("当前操作图层 · %1").arg(state) : state);
        }
        if (active && !isVectorItem(m_tree->currentItem()) && itemId(m_tree->currentItem()) != itemId(item))
            m_tree->setCurrentItem(item);
    }
    updateButtons();
}

void LayersDock::updateButtons()
{
    auto *current = m_tree->currentItem();
    const bool hasId = !itemId(current).isEmpty() || !m_ctrl->activeLayerId().isEmpty();
    m_add->setEnabled(!m_ctrl->busy());
    m_remove->setEnabled(!m_ctrl->busy() && hasId);
    m_fit->setEnabled(hasId);
    const bool exportable = isVectorItem(current) && m_ctrl->vectorLayerHasData(itemId(current));
    m_export->setEnabled(exportable && !m_ctrl->busy());
}

void LayersDock::dragEnterEvent(QDragEnterEvent *event)
{
    app::DatabaseTable table;
    if (databaseTableFromMimeData(event->mimeData(), &table)
        || !browserFileFromMimeData(event->mimeData()).isEmpty())
        event->acceptProposedAction();
    else
        event->ignore();
}

void LayersDock::dropEvent(QDropEvent *event)
{
    app::DatabaseTable table;
    if (databaseTableFromMimeData(event->mimeData(), &table)) {
        event->acceptProposedAction();
        emit databaseTableDropped(table);
        return;
    }
    const QString path = browserFileFromMimeData(event->mimeData());
    if (path.isEmpty()) {
        event->ignore();
        return;
    }
    event->acceptProposedAction();
    emit browserFileDropped(path);
}
} // namespace app
