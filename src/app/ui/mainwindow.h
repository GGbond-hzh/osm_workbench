// ============================================================================
// mainwindow.h —— 主窗口：仿 merkaartor 的桌面 GIS 布局
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：装配整个界面外壳——菜单栏、工具栏、停靠面板、中央地图画布、状态栏；
//       把 AppController 的信号接到界面更新；承载全部功能动作的分发。
// 思路：菜单/工具栏/路线图/规划对话框全部由 FeatureCatalog 驱动，主窗口只
//       维护「id → QAction」与「id → 处理器」两张映射表：
//         · 已实现的功能在 registerHandlers() 里注册一个 std::function；
//         · 未实现的（规划中）功能点击后弹出 PlannedFeatureDialog。
//       因此新增功能只需改功能目录 + 注册处理器，界面代码不用动。
//       布局与主题经 QSettings 持久化；停靠面板/工具栏都设了唯一 objectName，
//       这是 saveState/restoreState 生效的前提。
// 调用：main.cpp 创建后 show()。
// ============================================================================

#pragma once

#include <QHash>
#include <QJsonObject>
#include <QList>
#include "plugin/dockhost.h"
#include <QMainWindow>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include "data/osm/osmdata.h"
#include "databasetable.h"
#include "featuresearch.h"
#include "io/format/projectfile.h"
#include "ui/theme.h"

#include <functional>
#include <memory>

QT_BEGIN_NAMESPACE
class QAction;
class QDockWidget;
class QLabel;
class QMenu;
class QProgressBar;
class QToolBar;
QT_END_NAMESPACE

class AppController;

namespace app {

enum class EventKind;
struct DatabaseTable;
struct VectorLayerResult;

class EventLogDock;
class EditorDock;
class UserManualDialog;
class ShortcutsDialog;
class FeatureInfoDock;
class AttributeDock;
class AllChecksDock;
class BrowserDock;
class CoordinateDock;
class LayersDock;
class MapCanvasWidget;
class OverviewDock;
class PresetBar;
class PropertiesDock;
class QualityDashboardDock;
class RoadmapDock;
class SearchBar;
class TagDistributionDock;
class TopologyDock;
class ToolboxDock;
class TaskProgressWidget;
class WorkbenchAgent;
class McpControlServer;
class McpApprovalDialog;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(AppController *ctrl, QWidget *parent = nullptr,
                        const QList<core::plugin::DockHost::Contribution> &plugins = {});
    ~MainWindow() override;
    MapCanvasWidget *mapCanvas() const { return m_canvas; }

    // 命令行/文件关联入口：添加文件图层，在后台解析并叠加显示。
    // 传入 .osmwp 时按工程文件打开（双击工程文件即走这里）。
    void openFileFromCommandLine(const QString &path);
    // 打开工程文件（供 main.cpp 的位置参数与拖放复用）；失败时已弹过提示
    bool openProject(const QString &path);
    // 工作台工具注册表（MCP 后端）；界面上的入口在「设置 → MCP 服务…」
    const WorkbenchAgent *workbenchAgent() const { return m_workbenchAgent.get(); }

protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private slots:
    // ---- 控制器信号 ----
    void onBusyChanged();
    void onProgressChanged();
    void onFilePathChanged();
    void onParseFinished();
    void onParseFailed(const QString &message);
    void onExportFinished(const QString &path, double elapsedMs, qint64 nodes, qint64 ways,
                          qint64 relations, int workspaceLayers);
    void onExportFailed(const QString &message);
    void onStatsChanged();
    void onBoundsChanged();
    void onLayersChanged();
    void onThemeChanged();
    void onTopologyFinished();
    void onTopologyFailed(const QString &message);
    // 一键自动清洗：完成后刷新拓扑面板（显示清洗后的剩余问题）并给出修复统计
    void onAutoCleanFinished();
    void onAutoCleanFailed(const QString &message);
    // 双击问题清单某一行：把画布定位到该问题点
    void onIssueActivated(double lon, double lat, const QString &label);
    // 重投影图层：进度/完成/失败由控制器回报，转发给坐标面板并记日志
    void onReprojectProgress(int percent);
    void onReprojectFinished(const QString &layerId, const QString &name, qint64 nodes,
                             qint64 ways, double elapsedMs, qint64 peakMemoryBytes);
    void onReprojectFailed(const QString &message);
    // 内存图层导出（CSV / OSMX / JSON）
    void onVectorLayerExportProgress(int percent);
    void onVectorLayerExportFinished(const QString &path, qint64 nodes, qint64 ways,
                                     qint64 relations, double elapsedMs, qint64 peakMemoryBytes);
    void onVectorLayerExportFailed(const QString &message);

    // ---- 功能分发 ----
    void triggerFeature(const QString &id);

    void openRecentFile();
    void resetLayout();
    void toggleFullScreen();

private:
    // 构建阶段
    void registerHandlers();
    void buildActions();
    void buildMenus();
    void buildToolBars();
    void buildDocks();
    void arrangeComponentDocks();
    void buildStatusBar();
    void connectController();
    void refreshIcons();
    void updateActionStates();
    // 属性栏与编辑面板之间的单向同步：编辑面板是草稿的唯一持有者，属性栏是
    // 它的视图。所有事件（换要素、应用、撤销、开始/停止编辑）都调这一个函数。
    void refreshPresetBar();
    // 点绘制工具前先让属性栏与工具几何对齐；当前地物不支持该几何时自动切到
    // 对应的兜底地物（一般点/线/面），并把该地物设为新建要素的播种模板。
    void preparePresetForTool(int kind, bool area);
    // 「新建地物」：几何由属性栏当前地物决定（水体→面、河流→线），新建草稿并把
    // 画布切到对应绘制工具。原来三个「新增节点/路线/区域」按钮就是在替用户做
    // 这个判断，现在判断交给地物本身。
    void startNewFeature();
    /** 明确指定几何新建（按钮小箭头里的点/线/区域）。没走「地物→几何」推断，
     *  是因为属性栏为「无」时根本推不出几何。 */
    void startNewFeatureFor(int kind, bool area);

    // ---- 查找要素（Ctrl+F）----
    // 查找栏只是输入与翻页的壳，结果集与当前下标都在主窗口：这样「谁拥有结果」
    // 只有一处，翻页与工具栏/菜单动作也不会各自算一份。
    void showFindBar();
    void runFind(const QString &query);
    void navigateFind(int delta);
    /** 定位第 index 条命中：选中要素 + 把视野缩放过去。越界会被取模处理。 */
    void jumpToFindHit(int index);
    void clearFindResults();

    void updateWindowTitle();

    // 已实现功能的处理器（在 registerHandlers() 中登记）
    void actNewWorkspace();
    // 新建空白 OSM 文件并立即作为新的文件图层加载（文件 → 新建 OSM 文件（图层）…）
    void actNewOsmLayer();
    void actOpenFile();
    void actBatchProcess();
    void actOpenNavigation();
    // ---- 工程文件（.osmwp）----
    void actOpenProject();
    bool actSaveProject();          // 有工程路径则直接保存；没有则转「另存为」
    bool actSaveProjectAs();
    void actRegisterProjectAssociation();
    bool saveProjectTo(const QString &projectPath);
    // ---- 图层属性（符号系统）----
    // 组装对话框需要的信息 → 显示属性对话框 → 用户确认后把样式交给控制器。
    void openLayerProperties(const QString &id);
    // 工程有未保存改动时问「保存/不保存/取消」；返回 false 表示用户取消了当前操作
    bool maybeSaveProject();
    void markProjectDirty();
    // 批量解析结束后把选中图层切回工程里记录的那个（解析过程中控制器会逐个
    // 设成"正在解析的文件"）
    void activateProjectLayer();

    // ---- 工程里的数据库图层 ----
    // 工程只存连接参数、不存密码，所以打开工程时要先让用户补密码；验证通过
    // 后逐张表重新连库读取（Browser 的读取是异步的，一次只跑一张）。
    struct PendingDbLayer
    {
        DatabaseTable table;   ///< 已填入本次输入的密码
        QString id;            ///< VectorLayer 的 id（DatabaseTable::layerId）
        QString name;          ///< schema.table，仅用于状态提示
        bool visible = true;
        QJsonObject styleJson; ///< 工程里保存的样式（可能为空 = 默认样式）
    };

    /**
     * 弹「连接数据库」对话框收集密码并验证（每台库真连一次）。
     * @return false = 用户取消或验证失败；此时调用方必须放弃打开工程，
     *         当前工作区保持原样。
     */
    bool promptDatabaseConnections(const QString &projectPath,
                                   const QVector<const osm::project::Layer *> &dbLayers,
                                   QHash<QString, QString> *passwords);
    /** 由工程条目 + 密码还原出一张表引用；失败返回 false 并写明原因。 */
    static bool databaseTableFromLayer(const QString &projectPath,
                                       const osm::project::Layer &layer,
                                       const QString &password, DatabaseTable *table,
                                       QString *error);
    /** 开始（或继续）恢复队列里的下一张表；队列空则收尾。 */
    void startNextDatabaseRestore();
    /** 文件与数据库图层都恢复完才真正结束「打开工程」流程。 */
    void finishProjectRestore();
    /** 放弃进行中的数据库恢复（新建/关闭工作区、再次打开工程前调用）。 */
    void cancelDatabaseRestore();
    void actCloseFile();
    void actParse();
    void actCancel();
    void actExport(const QString &format); // "osmx" | "json" | "osmnav" | 空=对话框选择
    // 右键图层导出：format 是 osmx/json/osmnav/csv 或 job3.* 的规划/说明条目
    void actExportLayer(const QString &layerId, const QString &format);
    // 统一导出入口：layerIds 为空 = 左侧勾选的全部文件图层；否则只导出这些 id
    void exportFileLayers(const QStringList &layerIds, const QString &format);
    // ---- 地图编辑（菜单 / 快捷键 / 画布右键菜单共用的处理器）----
    void actCopyFeature();
    void actCutFeature();
    void actPasteFeature();
    void actDeleteFeature();
    // 删除前确认：文案按要素类型说明实际影响；返回 false 表示用户取消
    bool confirmDeleteFeature(int type, qint64 id);
    // 画布右键菜单：编辑动作 + 缩放动作，QAction 直接取自菜单栏那一批
    void showMapContextMenu(const QPoint &globalPos);
    void actToggleTheme();
    // 视图 → 主题：跟随系统 / 浅色 / 深色
    void actSetTheme(ThemeMode mode);
    void actZoomIn();
    void actZoomOut();
    void actZoomFit();
    // 视图 → 定位到经纬度…：给地图设定视野中心与范围（新建空白图层也用它确定编辑区域）
    void actGoToLocation();
    // 空白图层的默认编辑范围：优先用最近一次有数据（或定位过）的地图中心，
    // 否则用默认城市坐标与约 400 米的显示范围（WGS84 经纬度）。
    osm::Bounds defaultBlankEditBounds() const;
    void actShowRoadmap();
    void actShowNavigationFormatInfo();
    void actShowManual();
    // 帮助 → 操作引导：随时重播首次启动的六步浮层
    void actShowGuide();
    // 帮助 → 生成用户手册：选择目录后导出 Markdown/HTML/Word 与功能清单
    void actGenerateManual();
    // 真正创建引导浮层（首次显示与帮助菜单共用）
    void showGuideOverlay();
    // 拓扑检查：which = "dangling" | "isolated" | "duplicate"。有缓存则直接切
    // 标签页，无缓存才起后台任务（三项一次算完并缓存，见 AppController::runTopology）
    void actTopology(const QString &which);
    // 坐标工具：kind 0 = 基准面转换，1 = 投影转换（工具箱两个独立工具）
    void actCoordinateTool(int kind = 0);
    void actAttributes(int type);
    void actAllChecks();
    // 一键自动清洗：确认策略后起后台任务（检查 → 清洗 → 复检），结果写进工作区
    void actAutoClean();
    // 把问题清单导出成 CSV（面板底部按钮与作业要求的「数据质量报告」共用）
    void actExportIssues();
    void actShowShortcuts();
    void actShowPluginManager();
    void actShowAbout();

    // 辅助
    void loadFile(const QString &path);
    void loadFiles(const QStringList &paths);
    bool addFilesInternal(const QStringList &paths, bool confirmLargeFile);
    void confirmBrowserFileDrop(const QString &path);
    // 数据库表格（来自 Browser 右键菜单或拖放）导入的统一入口：忙碌/编辑拦截 →
    // 不支持数据的警告弹窗 →（askFirst 时）确认框 → 交给 BrowserDock 后台读取。
    // 拖放路径不弹确认框，落下即导入（仿 QGIS 的直接显示）。
    void importDatabaseTable(const DatabaseTable &table, bool askFirst);
    // 后台导入完成：成功则登记成数据库图层并缩放到其范围，失败弹窗告警。
    void onVectorLayerReady(const VectorLayerResult &result);
    void refreshTopologyView();
    osm::Bounds m_workspaceBounds;
    void addEvent(const QString &message, EventKind kind);
    // 「重投影图层…」：选输入图层与目标坐标系，结果作为内存图层加入左侧列表。
    // preferredCrs 用于工具箱两个入口预选目标（GCJ02 / EPSG:3857）
    void actReprojectLayer(int kind = 0, const QString &preferredCrs = QString());
    // 直接对某图层执行重投影（图层属性对话框的「重投影为新图层」也走这里）
    void startReprojection(const QString &layerId, const QString &crsAuthId);
    // 图层列表右键「导出图层…」：选目标文件后交给控制器的后台任务
    void actExportVectorLayer(const QString &layerId);
    void actExportVectorLayerAs(const QString &layerId, const QString &format);
    void setStatusText(const QString &text, const QString &colorName);
    // 非阻塞信息/警告：写事件日志 + 状态栏，不弹模态框
    void notifyInfo(const QString &message);
    void notifyWarning(const QString &message);
    // 阻塞性错误：统一弹框，附“下一步”提示与「查看事件日志」按钮
    void showErrorNotice(const QString &title, const QString &message);
    void addRecentFile(const QString &path);
    void rebuildRecentMenu();
    void readSettings();
    void writeSettings();

    void showMcpSettings();
    void showNextMcpApproval();
    void onMcpApprovalFinished(const QString &requestId);

    AppController *m_ctrl = nullptr;

    // MCP 接入：工具引擎 + 本机控制端点 + 视图操作确认框
    std::unique_ptr<WorkbenchAgent> m_workbenchAgent;
    McpControlServer *m_mcpServer = nullptr;
    McpApprovalDialog *m_mcpApprovalDialog = nullptr;
    QList<QJsonObject> m_mcpApprovals;
    QString m_mcpCurrentApproval;

    QHash<QString, QAction *> m_actions;                    // id -> 唯一 QAction
    QHash<QString, std::function<void()>> m_handlers;       // id -> 已实现功能的处理器
    QHash<QString, QToolBar *> m_toolbars;                  // 工具栏分组 -> 工具栏
    QHash<QString, QMenu *> m_toolSubMenus;                 // 工具菜单的子菜单
    QHash<QString, QDockWidget *> m_docks;                  // objectName -> 停靠面板

    // 停靠面板
    MapCanvasWidget *m_canvas = nullptr;
    EditorDock *m_editorDock = nullptr;
    PresetBar *m_presetBar = nullptr;
    // 画布右上角的查找栏（画布的子控件），以及它的结果集与当前下标。
    SearchBar *m_searchBar = nullptr;
    QVector<FeatureHit> m_findHits;
    int m_findIndex = -1;
    bool confirmDiscardEdits(const QString &id = {});
    FeatureInfoDock *m_featureInfoDock = nullptr;
    AttributeDock *m_attributeDock = nullptr;
    AllChecksDock *m_allChecksDock = nullptr;
    QualityDashboardDock *m_qualityDashboardDock = nullptr;
    int m_attributeRequestedType = 0;
    OverviewDock *m_overviewDock = nullptr;
    TagDistributionDock *m_tagsDock = nullptr;
    PropertiesDock *m_propertiesDock = nullptr;
    EventLogDock *m_eventDock = nullptr;
    BrowserDock *m_browserDock = nullptr;
    LayersDock *m_layersDock = nullptr;
    CoordinateDock *m_coordinateDock = nullptr;
    RoadmapDock *m_roadmapDock = nullptr;
    TopologyDock *m_topologyDock = nullptr;
    ToolboxDock *m_toolboxDock = nullptr;
    QList<QDockWidget *> m_pluginDocks;
    TaskProgressWidget *m_taskProgress = nullptr;

    // 状态栏
    QWidget *m_statusDot = nullptr; // StatusDot，具体类型定义在 .cpp 内
    QLabel *m_statusLabel = nullptr;
    QLabel *m_fileLabel = nullptr;

    // 手册/快捷键对话框同时只开一个；用户关掉后 QPointer 自动变空
    QPointer<UserManualDialog> m_manualDialog;
    QPointer<ShortcutsDialog> m_shortcutsDialog;
    bool m_guideShown = false;

    QMenu *m_recentMenu = nullptr;
    QStringList m_recentFiles;
    static constexpr int kMaxRecentFiles = 8;
    // 右键菜单打开期间的粘贴落点：菜单里的「粘贴」落在右键处，而不是菜单
    // 弹出后鼠标所在的面板位置；菜单关闭即失效。
    bool m_contextPasteAnchor = false;
    double m_contextPasteLon = 0.0;
    double m_contextPasteLat = 0.0;

    // ---- 工程文件状态 ----
    // m_projectPath 为空 = 还没把当前工作区存成工程（此时不提示「工程未保存」，
    // 避免临时看看数据的用户每次退出都被问一次）
    QString m_projectPath;
    bool m_projectDirty = false;
    // 打开工程期间为真：控制器在批量加载过程中会多次发 layersChanged（含全部
    // 文件解析完的那一次），这些不是用户改动，不能把工程标脏
    bool m_projectRestorePending = false;
    // 打开工程时待激活的图层（绝对路径）；批量解析结束后才生效
    QString m_projectActiveLayerPath;
    QHash<QString, osm::qa::QualityOptions> m_projectQualityOptions;

    // ---- 打开工程时恢复数据库图层用 ----
    QVector<PendingDbLayer> m_pendingDbRestores;
    // 连接键 → 本次运行内验证过的密码：同一台库重复打开工程时预填，
    // 仍然会弹出对话框让用户确认（不静默连库）
    QHash<QString, QString> m_dbPasswords;
    int m_dbRestoreIndex = 0;
    bool m_dbRestoreRunning = false;
    // 正在等结果的那次 Browser 请求号；0 = 没有在等
    quint64 m_dbRestoreRequestId = 0;
    // 已取消的恢复请求：结果晚到时直接丢掉，别把图层塞进新的工作区
    QSet<quint64> m_ignoredDbRequests;
    // 恢复过程中丢了数据源（文件缺失 / 数据库连不上）：工程要标脏，
    // 下次保存才会把失效条目清掉
    bool m_projectRestoreLost = false;
    QStringList m_dbRestoreErrors;

    // 默认停靠宽度只在「首次显示且没有恢复过布局」时应用一次：
    // resizeDocks() 在 show() 之前调用会被随后的窗口尺寸分配冲掉，
    // 而在 show() 之后无条件调用又会覆盖用户保存的布局。
    bool m_defaultDockSizesPending = true;
    void applyDefaultDockSizes();
};

} // namespace app
