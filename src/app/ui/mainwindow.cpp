// ============================================================================
// mainwindow.cpp —— 主窗口实现
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：装配菜单栏、工具栏、停靠面板、中央地图画布与状态栏；把控制器信号接
//       到界面刷新；分发全部功能动作。
// 思路：菜单/工具栏/路线图/规划对话框共用 FeatureCatalog：
//         1. buildActions() 为目录中每个功能建唯一 QAction（id 存在 setData）
//         2. buildMenus()/buildToolBars() 把同一个 action 对象放进菜单与工具栏，
//            因此启用/勾选状态天然同步，不会出现两处状态不一致
//         3. triggerFeature() 是唯一入口：已实现→查处理器表，规划中→弹说明框
//       布局与主题全部经 QSettings 持久化；除功能目录外，本文件不硬编码任何
//       功能清单（分隔符位置除外，见 kToolbarSeparators）。
// 调用：main.cpp 创建并 show()。
// ============================================================================

#include "mainwindow.h"
#include "browser/browsersettings.h"
#include "ui/dialogs/postgresconnectiondialog.h"
#include <QInputDialog>

#include "appcontroller.h"
#include "algo/qa/topologycheck.h"
#include "osmfileutil.h"
#include "browser/browserfiletypes.h"
#include "databasetable.h"
#include "fileassociation.h"
#include "io/format/projectfile.h"
#include "io/provider/SqlSession.h"
#include "vectorlayers.h"
#include "data/geometry/CrsCatalog.h"
#include "ui/dialogs/databaseconnectdialog.h"
#include "ui/dialogs/batchprocessdialog.h"
#include "ui/dialogs/datacomparisondialog.h"
#include "ui/dialogs/layerpropertiesdialog.h"
#include "ui/dialogs/pluginmanagerdialog.h"
#include "ui/dialogs/reprojectdialog.h"
#include "ui/dialogs/shortcutsdialog.h"
#include "ui/dialogs/usermanualdialog.h"
#include "ui/docks/coordinatedock.h"
#include "ui/docks/eventlogdock.h"
#include "ui/docks/featureinfodock.h"
#include "ui/dialogs/mcpapprovaldialog.h"
#include "ui/dialogs/mcpsettingsdialog.h"
#include "ui/dialogs/newosmfiledialog.h"
#include "agent/mcpcontrolserver.h"
#include "agent/workbenchagent.h"
#include "ui/docks/editordock.h"
#include "ui/docks/attributedock.h"
#include "ui/docks/allchecksdock.h"
#include "ui/docks/browserdock.h"
#include "ui/docks/layersdock.h"
#include "ui/docks/overviewdock.h"
#include "ui/docks/propertiesdock.h"
#include "ui/docks/qualitydashboarddock.h"
#include "ui/docks/roadmapdock.h"
#include "ui/docks/tagdistributiondock.h"
#include "ui/docks/topologydock.h"
#include "ui/docks/toolboxdock.h"
#include "ui/widgets/componenttoolbar.h"
#include "ui/widgets/toolboxlauncher.h"
#include "ui/widgets/taskprogresswidget.h"
#include "ui/actionregistry.h"
#include "ui/featurecatalog.h"
#include "ui/formatutils.h"
#include "ui/icons.h"
#include "ui/plannedfeaturedialog.h"
#include "ui/shortcutregistry.h"
#include "ui/thememanager.h"
#include "ui/usermanual.h"
#include "ui/widgets/guideoverlay.h"
#include "ui/widgets/mapcanvaswidget.h"
#include "ui/widgets/presetbar.h"
#include "ui/widgets/searchbar.h"
#include "preset/presetcatalog.h"

#include <QAction>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QCursor>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QVBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QMenuBar>
#include <QScreen>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QSaveFile>
#include <QSet>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>

#include <utility>
#include <algorithm>
#include <limits>

namespace app {

namespace {

// 一台数据库连接的唯一键：同一台库上的多张表共享一次密码输入。
// 刻意不含密码（不进任何持久化结构）与表名（同一台库上的表共用连接）。
QString databaseConnectionKey(const osm::project::DatabaseSource &source)
{
    return QStringLiteral("%1|%2|%3|%4|%5")
        .arg(source.provider, source.host)
        .arg(source.port)
        .arg(source.database, source.userName);
}

// 当前活动图层的文件图层记录。数据库/矢量图层没有 OsmData，也不是文件图层，
// 查找与图层相关操作都用这个函数取「能用场景的那一层」。
const FileLayer *activeFileLayer(const AppController &ctrl)
{
    const QString id = ctrl.activeLayerId();
    if (id.isEmpty())
        return nullptr;
    for (const auto &file : ctrl.fileLayers()) {
        if (file.id == id)
            return &file;
    }
    return nullptr;
}

// 布局状态版本号：布局结构有破坏性变更时递增，可让旧设置自动失效。
// 5：旧布局里可能存着「坐标转换」面板的浮窗状态，而 readSettings() 里那段
//    事后补救已经删除（它会在 restoreState() 之后重复停靠，触发 Qt 内部崩溃）。
//    递增版本让这批旧布局一次性作废，改用 buildDocks() 的默认布局。
constexpr int kLayoutStateVersion = 5;
// 超过该体积的文件在解析前弹确认框（10 MB）
constexpr qint64 kLargeFileConfirmBytes = 10 * 1024 * 1024;
// Browser 拖放的「文件较大」提示阈值（200 MiB）。仅用于 confirmBrowserFileDrop，
// 不复用菜单/资源管理器入口的 10 MB 确认阈值。
constexpr qint64 kBrowserDropLargeFileBytes = 200LL * 1024 * 1024;

// 画布标注每类问题最多取多少个点。报告明细本身已有 20000 条的上限，但两万个
// 标注在省级范围下既画不动也看不清，所以按类型再各取一段（每类都是从 id 最小
// 的那批开始取，同一文件每次取到的是同一批点）。孤立节点与重复节点排在悬挂边
// 之后，若只给总上限，悬挂边一多就会把它们整类挤掉——图例上显示 0 而实际有
// 三千多组，那才是真的误导。
constexpr int kMarkerBudgetPerType = 1000;

// 窗口最小尺寸。由各部分的最小宽度反推：
//   左侧工具栏 ~88 + 图层面板 200 + 画布 260 + 右侧内容 340 + 导航约104 + 分隔条
// 这个值同时要能被停靠面板的 minimumWidth 容纳——窗口最小值小于面板最小值之和
// 时，QMainWindow 不会自动放大窗口，而是让面板溢出到窗口边框之外。
constexpr int kMinimumWidth = 900;
constexpr int kMinimumHeight = 520;

// 状态栏左侧的状态圆点：空闲灰、忙碌钴蓝、成功绿、失败红
class StatusDot : public QWidget
{
public:
    explicit StatusDot(QWidget *parent = nullptr)
        : QWidget(parent)
    {
        setFixedSize(14, 14);
        connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
                this, qOverload<>(&QWidget::update));
    }

    void setState(const QColor &color, bool busy)
    {
        m_color = color;
        m_busy = busy;
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const QColor c = m_color.isValid() ? m_color : ThemeManager::instance().theme().text3;
        const QPointF center(width() / 2.0, height() / 2.0);
        if (m_busy) {
            QColor halo = c;
            halo.setAlpha(64);
            p.setPen(Qt::NoPen);
            p.setBrush(halo);
            p.drawEllipse(center, 6.5, 6.5);
        }
        p.setPen(Qt::NoPen);
        p.setBrush(c);
        p.drawEllipse(center, 4.2, 4.2);
    }

private:
    QColor m_color;
    bool m_busy = false;
};

// 统一的消息框构造。Qt 的静态便捷函数（QMessageBox::question/information/…）
// 用的是 Qt 自带翻译，而 qtbase_zh_CN.qm 并非每个 Qt 安装包都附带（本机就没有），
// 按钮会显示成英文的 OK / Cancel / Yes / No。这些辅助函数自建按钮并给出中文
// 文案，行为与主题都不依赖 Qt 翻译是否安装。
QString uiText(const char *source)
{
    return QCoreApplication::translate("MainWindow", source);
}

void showNotice(QWidget *parent, QMessageBox::Icon icon, const QString &title,
                const QString &text, bool richText = false)
{
    QMessageBox box(parent);
    box.setIcon(icon);
    box.setWindowTitle(title);
    box.setTextFormat(richText ? Qt::RichText : Qt::PlainText);
    box.setText(text);
    box.addButton(uiText("确定"), QMessageBox::AcceptRole);
    box.exec();
}

// 错误文案的“下一步”建议。按关键字覆盖最常见的失败：文件/权限/磁盘/数据库/
// 格式。匹配不上时给一个通用建议，至少告诉用户日志在哪里。
QString errorHint(const QString &message)
{
    const QString text = message.toLower();
    if (text.contains(QStringLiteral("no such file")) || message.contains(QStringLiteral("不存在"))
        || message.contains(QStringLiteral("找不到"))) {
        return QCoreApplication::translate(
            "MainWindow", "请确认文件仍然存在、未被移动，且路径中的中文/空格完整；"
                          "若来自工程，请重新指定数据源。");
    }
    if (text.contains(QStringLiteral("permission")) || text.contains(QStringLiteral("access is denied"))
        || message.contains(QStringLiteral("拒绝访问")) || message.contains(QStringLiteral("没有权限"))) {
        return QCoreApplication::translate(
            "MainWindow", "目标文件可能正被其他程序占用，或当前用户没有写权限。"
                          "关闭占用程序，或换一个有写权限的目录后重试。");
    }
    if (text.contains(QStringLiteral("no space")) || message.contains(QStringLiteral("磁盘"))
        || message.contains(QStringLiteral("空间不足"))) {
        return QCoreApplication::translate(
            "MainWindow", "磁盘剩余空间不足。清理目标磁盘或改写到其他磁盘后重试。");
    }
    if (text.contains(QStringLiteral("connection")) || text.contains(QStringLiteral("driver"))
        || text.contains(QStringLiteral("password"))
        || message.contains(QStringLiteral("连接")) || message.contains(QStringLiteral("密码"))
        || message.contains(QStringLiteral("认证"))) {
        return QCoreApplication::translate(
            "MainWindow", "检查数据库服务是否启动、地址/端口/账号密码是否正确；"
                          "PostgreSQL 还需可加载 libpq，SQLite 空间表需要 SpatiaLite。");
    }
    if (text.contains(QStringLiteral("unsupported")) || text.contains(QStringLiteral("format"))
        || message.contains(QStringLiteral("格式")) || message.contains(QStringLiteral("不支持"))) {
        return QCoreApplication::translate(
            "MainWindow", "确认文件扩展名与实际内容一致；必要时先用 OSM 工具转换为 "
                          ".osm / .pbf / .osmx 后再打开。");
    }
    return QCoreApplication::translate(
        "MainWindow", "可打开底部「事件日志」查看完整上下文；若问题持续，请附上日志和"
                      "复现步骤反馈。");
}

// 返回 true 表示用户选了肯定项
bool askConfirm(QWidget *parent, const QString &title, const QString &text,
                const QString &acceptText, const QString &rejectText)
{
    QMessageBox box(parent);
    box.setIcon(QMessageBox::Question);
    box.setWindowTitle(title);
    box.setTextFormat(Qt::PlainText);
    box.setText(text);
    QPushButton *accept = box.addButton(acceptText, QMessageBox::AcceptRole);
    box.addButton(rejectText.isEmpty() ? uiText("取消") : rejectText, QMessageBox::RejectRole);
    box.setDefaultButton(accept);
    box.setEscapeButton(box.buttons().last());
    box.exec();
    return box.clickedButton() == accept;
}

} // namespace

// ============================================================================
// 构造与析构
// ============================================================================

MainWindow::MainWindow(AppController *ctrl, QWidget *parent,
                       const QList<core::plugin::DockHost::Contribution> &plugins)
    : QMainWindow(parent)
    , m_ctrl(ctrl)
{
    setObjectName(QStringLiteral("MainWindow"));
    setWindowTitle(tr("OSM Workbench"));

    // 初始尺寸必须按屏幕可用区域收缩。字号默认按 DPI 放大，在高 DPI 的小屏
    // 上（例如 2560×1600 @200%，逻辑分辨率为 1280×800）写死的 1360×860 会
    // 超出屏幕，右侧停靠面板与状态栏直接被挤到显示器外。
    const QRect area = QGuiApplication::primaryScreen()
                           ? QGuiApplication::primaryScreen()->availableGeometry()
                           : QRect(0, 0, 1280, 800);
    const int wantedWidth = qBound(qMin(kMinimumWidth, area.width()), area.width() - 60, 1360);
    const int wantedHeight = qBound(qMin(kMinimumHeight, area.height()), area.height() - 60, 860);
    resize(wantedWidth, wantedHeight);
    setMinimumSize(qMin(kMinimumWidth, area.width()), qMin(kMinimumHeight, area.height()));
    setDockNestingEnabled(true);
    setAcceptDrops(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks
                   | QMainWindow::AllowTabbedDocks);

    ThemeManager::instance(); // 确保单例先于任何控件建立

    buildActions();
    for (const auto &plugin : plugins) {
        if (auto *dock = plugin.create(this)) {
            m_pluginDocks.append(dock);
            m_docks.insert(dock->objectName(), dock);
        }
    }
    buildDocks();     // 先建面板：菜单里的「面板」子菜单要用到它们
    buildToolBars();
    buildMenus();
    buildStatusBar();
    registerHandlers();
    connectController();
    readSettings();   // 恢复几何/布局/主题/最近文件（会覆盖默认可见性）
    refreshIcons();
    updateActionStates();
    updateWindowTitle();
    onProgressChanged();
}

MainWindow::~MainWindow() = default;

// ============================================================================
// 构建：动作、菜单、工具栏、面板、状态栏
// ============================================================================

void MainWindow::buildActions()
{
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        // 菜单里用完整名，工具栏按钮用短名（QToolButton 优先取 iconText）
        auto *action = new QAction(spec.title, this);
        action->setIconText(spec.toolbarLabel());
        action->setData(spec.id);
        if (!spec.shortcut.isEmpty())
            action->setShortcut(spec.shortcut);

        if (!spec.summary.isEmpty()) {
            action->setStatusTip(spec.summary);
            action->setToolTip(spec.summary);
        }
        if (spec.status == FeatureStatus::Planned) {
            // 规划中的功能：工具提示标注所属作业，避免用户把它当成故障
            const QString prefix = QStringLiteral("[%1 · %2]")
                                       .arg(tr("计划"), FeatureCatalog::jobShortTitle(spec.job));
            action->setToolTip(QStringLiteral("%1 %2").arg(prefix, spec.summary));
            action->setStatusTip(action->toolTip());
        }

        m_actions.insert(spec.id, action);
        const QString id = spec.id;
        connect(action, &QAction::triggered, this, [this, id] { triggerFeature(id); });
    }
    auto *mapTools = new QActionGroup(this);
    mapTools->setExclusive(true);
    for (const auto &id : {"tool.select", "tool.pan", "tool.zoomin", "tool.zoomout", "tool.node", "tool.road", "tool.area"}) {
        auto *action = m_actions.value(QString::fromLatin1(id));
        action->setCheckable(true);
        mapTools->addAction(action);
    }
    m_actions.value(QStringLiteral("tool.select"))->setChecked(true);
    // 功能目录一条记录只能存一个快捷键；重做再补一个更通用的 Ctrl+Shift+Z
    // （Windows 的 QKeySequence::Redo 是 Ctrl+Y），两处用的是同一个 QAction。
    if (auto *redo = m_actions.value(QStringLiteral("edit.redo"))) {
        QList<QKeySequence> keys{redo->shortcut()};
        const QKeySequence alternate(Qt::CTRL | Qt::SHIFT | Qt::Key_Z);
        if (!keys.contains(alternate)) keys.append(alternate);
        redo->setShortcuts(keys);
    }

    // 开发期防冲突：目录里两个功能用了同一个快捷键时，Qt 只会让其中一个
    // 生效且不报错，必须在启动时留下明确告警，测试也会检查这份清单。
    const QStringList duplicates = duplicateCatalogShortcuts();
    for (const QString &duplicate : duplicates)
        qWarning("功能目录存在重复快捷键：%s", qPrintable(duplicate));
}

void MainWindow::buildMenus()
{
    QMenuBar *bar = menuBar();

    // ---------------- 文件 ----------------
    QMenu *fileMenu = bar->addMenu(tr("文件"));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.new")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.new.osm")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.project.open")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.open")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.open.navigation")));
    m_recentMenu = fileMenu->addMenu(tr("最近打开"));
    rebuildRecentMenu();
    fileMenu->addSeparator();
    fileMenu->addAction(m_actions.value(QStringLiteral("file.project.save")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.project.saveas")));
    fileMenu->addSeparator();
    fileMenu->addAction(m_actions.value(QStringLiteral("file.parse")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.cancel")));
    fileMenu->addSeparator();
    fileMenu->addAction(m_actions.value(QStringLiteral("file.export.osmx")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.export.osm")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.export.json")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.export.normalized")));
    fileMenu->addAction(m_actions.value(QStringLiteral("job3.export.geojson")));
    auto *databaseMenu = fileMenu->addMenu(tr("导出到数据库"));
    databaseMenu->addAction(m_actions.value(QStringLiteral("job3.export.sqlite")));
    databaseMenu->addAction(tr("PostgreSQL / PostGIS…"), this, [this] { actExport(QStringLiteral("postgis")); });
    connect(m_ctrl, &AppController::spatialReport, this, [this](const QString &report) { addEvent(report, EventKind::Info); });
    fileMenu->addSeparator();
    fileMenu->addAction(m_actions.value(QStringLiteral("file.close")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.quit")));

    // ---------------- 编辑 ----------------
    QMenu *editMenu = bar->addMenu(tr("编辑"));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.session")));
    editMenu->addSeparator();
    editMenu->addAction(m_actions.value(QStringLiteral("edit.undo")));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.redo")));
    editMenu->addSeparator();
    editMenu->addAction(m_actions.value(QStringLiteral("edit.cut")));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.copy")));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.paste")));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.delete")));
    editMenu->addSeparator();
    editMenu->addAction(m_actions.value(QStringLiteral("edit.find")));
    auto *drawMenu = editMenu->addMenu(tr("绘制要素"));
    for (const auto &id : {"tool.node", "tool.road", "tool.area"})
        drawMenu->addAction(m_actions.value(QString::fromLatin1(id)));

    // ---------------- 视图 ----------------
    QMenu *viewMenu = bar->addMenu(tr("视图"));

    QMenu *themeMenu = viewMenu->addMenu(tr("主题"));
    themeMenu->setObjectName(QStringLiteral("ThemeMenu"));
    auto *themeGroup = new QActionGroup(themeMenu);
    themeGroup->setExclusive(true);
    const QList<QPair<QString, ThemeMode>> themeModes = {
        { QStringLiteral("view.theme.system"), ThemeMode::System },
        { QStringLiteral("view.theme.light"), ThemeMode::Light },
        { QStringLiteral("view.theme.dark"), ThemeMode::Dark },
    };
    QList<QAction *> themeActions;
    for (const auto &entry : themeModes) {
        QAction *action = m_actions.value(entry.first);
        if (!action)
            continue;
        action->setCheckable(true);
        themeGroup->addAction(action);
        themeMenu->addAction(action);
        themeActions.append(action);
    }
    themeMenu->addSeparator();
    themeMenu->addAction(m_actions.value(QStringLiteral("view.theme.toggle")));
    connect(themeMenu, &QMenu::aboutToShow, this, [this, themeMenu, themeActions] {
        const ThemeManager &manager = ThemeManager::instance();
        const ThemeMode mode = manager.mode();
        for (QAction *action : themeActions) {
            const QString id = action->data().toString();
            action->setChecked((id == QLatin1String("view.theme.system") && mode == ThemeMode::System)
                               || (id == QLatin1String("view.theme.light") && mode == ThemeMode::Light)
                               || (id == QLatin1String("view.theme.dark") && mode == ThemeMode::Dark));
        }
        QString current;
        if (mode == ThemeMode::System) {
            current = manager.effectiveMode() == ThemeMode::Dark
                          ? tr("主题（跟随系统：深色）")
                          : tr("主题（跟随系统：浅色）");
        } else {
            current = manager.effectiveMode() == ThemeMode::Dark ? tr("主题（当前：深色）")
                                                                 : tr("主题（当前：浅色）");
        }
        themeMenu->menuAction()->setText(current);
    });

    viewMenu->addSeparator();

    QMenu *toolbarMenu = viewMenu->addMenu(tr("工具栏"));
    for (auto it = m_toolbars.constBegin(); it != m_toolbars.constEnd(); ++it)
        toolbarMenu->addAction(it.value()->toggleViewAction());

    QMenu *dockMenu = viewMenu->addMenu(tr("面板"));
    const QStringList dockOrder = { QStringLiteral("ToolboxDock"), QStringLiteral("CoordinateDock"), QStringLiteral("BrowserDock"), QStringLiteral("LayersDock"), QStringLiteral("OverviewDock"),
                                    QStringLiteral("FeatureInfoDock"), QStringLiteral("EditorDock"),
                                    QStringLiteral("AttributeDock"),
                                    QStringLiteral("AllChecksDock"),
                                    QStringLiteral("QualityDashboardDock"),
                                    QStringLiteral("TagDistributionDock"),
                                    QStringLiteral("TopologyDock"),
                                    QStringLiteral("PropertiesDock"), QStringLiteral("EventLogDock"),
                                    QStringLiteral("RoadmapDock") };
    for (const QString &id : dockOrder) {
        if (QDockWidget *dock = m_docks.value(id))
            dockMenu->addAction(dock->toggleViewAction());
    }
    for (auto *dock : m_pluginDocks)
        dockMenu->addAction(dock->toggleViewAction());

    viewMenu->addSeparator();
    viewMenu->addAction(m_actions.value(QStringLiteral("tool.select")));
    viewMenu->addAction(m_actions.value(QStringLiteral("tool.pan")));
    viewMenu->addAction(m_actions.value(QStringLiteral("tool.zoomin")));
    viewMenu->addAction(m_actions.value(QStringLiteral("tool.zoomout")));
    viewMenu->addSeparator();
    viewMenu->addAction(m_actions.value(QStringLiteral("view.zoomin")));
    viewMenu->addAction(m_actions.value(QStringLiteral("view.zoomout")));
    viewMenu->addAction(m_actions.value(QStringLiteral("view.zoomfit")));
    viewMenu->addAction(m_actions.value(QStringLiteral("view.gotolocation")));
    viewMenu->addAction(m_actions.value(QStringLiteral("view.fullscreen")));
    viewMenu->addSeparator();
    viewMenu->addAction(m_actions.value(QStringLiteral("view.resetlayout")));

    // ---------------- 工具（完全由功能目录驱动） ----------------
    // 选取规则：menuPath 含 "/" 的条目都归「工具」，子菜单名取第一段之后的部分。
    // 这里刻意不去和 tr("工具") 比较——功能目录用的是 FeatureCatalog 的翻译
    // 上下文，本类是 MainWindow 的，两者的译文可能不同；按「是否多级路径」
    // 判定则不依赖任何字面量。
    QMenu *toolsMenu = bar->addMenu(tr("工具"));
    toolsMenu->addAction(m_toolboxDock->toggleViewAction());
    toolsMenu->addSeparator();
    QVector<QString> subOrder;
    QHash<QString, QVector<const FeatureSpec *>> grouped;

    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        if (spec.menu != FeatureMenu::Tools)   // 插件命令归「插件」菜单
            continue;
        const int slash = spec.menuPath.indexOf(QLatin1Char('/'));
        if (slash < 0)
            continue;
        const QString sub = spec.menuPath.mid(slash + 1);
        if (sub.isEmpty())
            continue;
        if (!grouped.contains(sub))
            subOrder.append(sub);
        grouped[sub].append(&spec);
    }
    bool firstGroup = true;
    for (const QString &sub : std::as_const(subOrder)) {
        if (!firstGroup)
            toolsMenu->addSeparator();
        firstGroup = false;
        QMenu *menu = toolsMenu->addMenu(sub);
        m_toolSubMenus.insert(sub, menu);
        for (const FeatureSpec *spec : grouped.value(sub)) {
            if (QAction *action = m_actions.value(spec->id))
                menu->addAction(action);
        }
    }
    if (subOrder.isEmpty())
        toolsMenu->setEnabled(false);

    // ---------------- 插件 ----------------
    // 固定项「管理并安装插件…」常驻；插件贡献的命令按 menuPath 第二段分子菜单。
    // 与 QGIS 的插件菜单一致：插件命令是"装上去的东西"，不和内置功能混在「工具」里，
    // 这样用户一眼就能分清哪些能力是程序自带的、哪些是后来装的。
    QMenu *pluginsMenu = bar->addMenu(tr("插件(&P)"));
    pluginsMenu->addAction(m_actions.value(QStringLiteral("plugin.manager")));
    pluginsMenu->addSeparator();

    QVector<QString> pluginSubOrder;
    QHash<QString, QVector<const FeatureSpec *>> pluginGroups;
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        if (spec.menu != FeatureMenu::Plugins)
            continue;
        const int slash = spec.menuPath.indexOf(QLatin1Char('/'));
        if (slash < 0)
            continue;   // 固定项已经单独放过，这里只处理插件带来的命令
        const QString sub = spec.menuPath.mid(slash + 1);
        if (sub.isEmpty())
            continue;
        if (!pluginGroups.contains(sub))
            pluginSubOrder.append(sub);
        pluginGroups[sub].append(&spec);
    }
    for (const QString &sub : std::as_const(pluginSubOrder)) {
        QMenu *menu = pluginsMenu->addMenu(sub);
        for (const FeatureSpec *spec : pluginGroups.value(sub)) {
            if (QAction *action = m_actions.value(spec->id))
                menu->addAction(action);
        }
    }
    if (pluginSubOrder.isEmpty()) {
        QAction *hint = pluginsMenu->addAction(tr("（未安装插件）"));
        hint->setEnabled(false);
    }

    // ---------------- 窗口 ----------------
    QMenu *windowMenu = bar->addMenu(tr("窗口"));
    QMenu *windowDockMenu = windowMenu->addMenu(tr("面板"));
    for (const QString &id : dockOrder) {
        if (QDockWidget *dock = m_docks.value(id))
            windowDockMenu->addAction(dock->toggleViewAction());
    }
    for (auto *dock : m_pluginDocks)
        windowDockMenu->addAction(dock->toggleViewAction());
    windowMenu->addSeparator();
    windowMenu->addAction(m_actions.value(QStringLiteral("view.resetlayout")));

    // ---------------- 设置 ----------------
    QMenu *settingsMenu = bar->addMenu(tr("设置"));
    settingsMenu->setObjectName(QStringLiteral("SettingsMenu"));
    auto *mcpSettings = settingsMenu->addAction(tr("MCP 服务…"));
    mcpSettings->setObjectName(QStringLiteral("actionMcpSettings"));
    mcpSettings->setStatusTip(tr("配置本机 MCP 接入（供 WorkBuddy 等客户端读取工作区、调整视图）"));
    connect(mcpSettings, &QAction::triggered, this, &MainWindow::showMcpSettings);

    // ---------------- 帮助 ----------------
    QMenu *helpMenu = bar->addMenu(tr("帮助"));
    helpMenu->setObjectName(QStringLiteral("HelpMenu"));
    helpMenu->addAction(m_actions.value(QStringLiteral("help.manual")));
    // 作业4 的操作引导与用户手册从工具箱「效率与配置」移到帮助菜单
    helpMenu->addAction(m_actions.value(QStringLiteral("job4.ux.guide")));
    helpMenu->addAction(m_actions.value(QStringLiteral("help.roadmap")));
    helpMenu->addAction(m_actions.value(QStringLiteral("help.shortcuts")));
    helpMenu->addAction(m_actions.value(QStringLiteral("job4.docs.manual")));
    helpMenu->addSeparator();
    helpMenu->addAction(m_actions.value(QStringLiteral("help.about")));
}

void MainWindow::showMcpSettings()
{
    McpSettingsDialog dialog(m_mcpServer, this);
    dialog.exec();
}

void MainWindow::showNextMcpApproval()
{
    if (!m_mcpCurrentApproval.isEmpty() || m_mcpApprovals.isEmpty() || !m_mcpServer) return;
    const QJsonObject request = m_mcpApprovals.takeFirst();
    m_mcpCurrentApproval = request.value("requestId").toString();
    if (!m_mcpApprovalDialog) {
        m_mcpApprovalDialog = new McpApprovalDialog(this);
        m_mcpApprovalDialog->setAnswerHandler([this](bool allow, bool remember) {
            const QString requestId = m_mcpCurrentApproval;
            if (requestId.isEmpty()) return;
            m_mcpCurrentApproval.clear();
            m_mcpServer->answerApproval(requestId, allow, remember);
            showNextMcpApproval();
        });
    }
    m_mcpApprovalDialog->request(request);
}

void MainWindow::onMcpApprovalFinished(const QString &requestId)
{
    // Timeout / disconnect / server-side refusal: dismiss the dialog if it is
    // still showing that request and drop it from the queue.
    if (m_mcpCurrentApproval == requestId) {
        m_mcpCurrentApproval.clear();
        if (m_mcpApprovalDialog) m_mcpApprovalDialog->dismiss();
    }
    for (int i = m_mcpApprovals.size() - 1; i >= 0; --i)
        if (m_mcpApprovals.at(i).value("requestId").toString() == requestId)
            m_mcpApprovals.removeAt(i);
    showNextMcpApproval();
}

void MainWindow::buildToolBars()
{
    // Processing and drawing tools live in the searchable toolbox.
    auto *bar = new QToolBar(tr("工作区"), this);
    bar->setObjectName(QStringLiteral("ToolBar_workspace"));
    bar->setMovable(true);
    bar->setIconSize(QSize(18, 18));
    bar->setToolButtonStyle(Qt::ToolButtonIconOnly);
    addToolBar(Qt::TopToolBarArea, bar);
    for (const auto &id : {"file.new", "file.open", "file.project.save", "file.export.choose"})
        bar->addAction(m_actions.value(QString::fromLatin1(id)));
    bar->addSeparator();
    for (const auto &id : {"tool.select", "tool.pan", "tool.zoomin", "tool.zoomout"})
        bar->addAction(m_actions.value(QString::fromLatin1(id)));
    bar->addAction(m_actions.value(QStringLiteral("view.zoomfit")));
    bar->addSeparator();
    auto *toolboxAction = m_toolboxDock->toggleViewAction();
    toolboxAction->setIconText(tr("工具箱"));
    const QList<QAction *> quickTools = {
        m_actions.value(QStringLiteral("job2.allchecks")),
        m_actions.value(QStringLiteral("job2.quality.score")),
        m_actions.value(QStringLiteral("job2.clean.auto")),
        m_actions.value(QStringLiteral("job4.batch.process"))
    };
    bar->addWidget(new ToolboxLauncher(toolboxAction, quickTools, bar));
    m_toolbars.insert(QStringLiteral("workspace"), bar);
    auto *components = new ComponentToolBar(tr("组件"), this);
    components->setMovable(true);
    components->setIconSize(QSize(18, 18));
    components->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    addToolBar(Qt::TopToolBarArea, components);
    for (const auto &id : {"OverviewDock", "QualityDashboardDock", "EditorDock", "AllChecksDock"}) {
        auto *action = findChild<QAction *>(QStringLiteral("OpenComponent_%1").arg(QString::fromLatin1(id)));
        if (action)
            components->addComponent(action);
    }
    m_toolbars.insert(QStringLiteral("components"), components);

    // ---- 地物属性栏 ----
    // 放在「组件」下面单独一行：绘制前后都在视线内，字段随地物变化。
    // 预设表是进程级静态数据，属性栏只拿指针，不拥有它。
    if (const QString presetError = preset::builtinCatalogError(); !presetError.isEmpty())
        addEvent(tr("地物预设未加载：%1").arg(presetError), EventKind::Warning);
    auto *presetBar = new QToolBar(tr("地物"), this);
    presetBar->setObjectName(QStringLiteral("ToolBar_presets"));
    presetBar->setMovable(true);
    presetBar->setIconSize(QSize(18, 18));
    presetBar->setToolButtonStyle(Qt::ToolButtonTextOnly);
    addToolBar(Qt::TopToolBarArea, presetBar);
    m_presetBar = new PresetBar(&preset::builtinCatalog(), presetBar);
    presetBar->addWidget(m_presetBar);
    m_toolbars.insert(QStringLiteral("presets"), presetBar);
    refreshPresetBar();

    // 插件工具栏：只在真的有插件命令时才建，否则会留一条空 toolbar。
    // 插件贡献的 action 带 toolbarGroup="plugin"，inToolbar() 为真。
    QVector<const FeatureSpec *> pluginTools;
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        if (spec.menu == FeatureMenu::Plugins && spec.inToolbar())
            pluginTools.append(&spec);
    }
    if (!pluginTools.isEmpty()) {
        auto *pluginBar = new QToolBar(tr("插件"), this);
        pluginBar->setObjectName(QStringLiteral("ToolBar_plugins"));
        pluginBar->setMovable(true);
        pluginBar->setIconSize(QSize(18, 18));
        pluginBar->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
        addToolBar(Qt::TopToolBarArea, pluginBar);
        for (const FeatureSpec *spec : pluginTools) {
            if (QAction *action = m_actions.value(spec->id)) {
                action->setIconText(spec->toolbarLabel());
                pluginBar->addAction(action);
            }
        }
        m_toolbars.insert(QStringLiteral("plugins"), pluginBar);
    }
}

void MainWindow::buildDocks()
{
    // ---- 中央：地图画布 ----
    m_canvas = new MapCanvasWidget(this);
    auto *workspace = new QWidget(this);
    workspace->setObjectName(QStringLiteral("MapWorkspace"));
    auto *workspaceLayout = new QVBoxLayout(workspace);
    workspaceLayout->setContentsMargins(0, 0, 0, 0);
    workspaceLayout->setSpacing(0);
    m_taskProgress = new TaskProgressWidget(m_actions.value(QStringLiteral("file.cancel")), workspace);
    workspaceLayout->addWidget(m_taskProgress);
    workspaceLayout->addWidget(m_canvas, 1);
    setCentralWidget(workspace);

    // 查找栏是画布的子控件，贴右上角浮动；这里只创建，显示由 Ctrl+F 触发。
    // 放在画布上而不是布局里：它是「按需出现」的浮层，占布局会挤地图。
    m_searchBar = new SearchBar(m_canvas);

    // ---- 左侧：Browser 在上，Layers 在下 ----
    m_browserDock = new BrowserDock(this, QString(), &m_ctrl->providerRegistry());
    addDockWidget(Qt::LeftDockWidgetArea, m_browserDock);
    m_layersDock = new LayersDock(m_ctrl, this);
    // 最小宽度是停靠面板宽度的「地板」：只靠 resizeDocks() 定宽并不可靠，
    // 窗口尺寸分配之后会被重新压缩，图层名会被省略成「节…」甚至全空。
    m_layersDock->setMinimumWidth(200);
    addDockWidget(Qt::LeftDockWidgetArea, m_layersDock);
    splitDockWidget(m_browserDock, m_layersDock, Qt::Vertical);

    // ---- 右侧：概览 / 标签分布 / 解析信息 / 事件日志 / 功能路线图（标签页堆叠）----
    m_overviewDock = new OverviewDock(m_ctrl, this);
    m_tagsDock = new TagDistributionDock(m_ctrl, this);
    m_propertiesDock = new PropertiesDock(m_ctrl, this);
    m_eventDock = new EventLogDock(this);
    m_roadmapDock = new RoadmapDock(this);
    m_topologyDock = new TopologyDock(m_ctrl, this);
    m_featureInfoDock = new FeatureInfoDock(m_canvas, this);
    m_editorDock = new EditorDock(m_ctrl, m_canvas, this);
    m_attributeDock = new AttributeDock(this);
    m_allChecksDock = new AllChecksDock(m_ctrl, this);
    m_qualityDashboardDock = new QualityDashboardDock(m_ctrl, this);
    m_coordinateDock = new CoordinateDock(this);

    // Independent components have their own show/hide action and docking state.
    const QList<QPair<QDockWidget *, QString>> components = {
        {m_overviewDock, tr("数据概览")}, {m_qualityDashboardDock, tr("质量评分")},
        {m_editorDock, tr("要素编辑")}, {m_allChecksDock, tr("检查结果")}
    };
    for (const auto &component : components) {
        auto *action = new QAction(component.second, this);
        action->setObjectName(QStringLiteral("OpenComponent_%1").arg(component.first->objectName()));
        action->setCheckable(true);
        action->setToolTip(tr("打开%1组件；可拖动停靠或独立浮动").arg(component.second));
        connect(action, &QAction::triggered, this, [dock = component.first](bool checked) {
            dock->setVisible(checked);
            if (checked) { dock->raise(); dock->activateWindow(); }
        });
        connect(component.first, &QDockWidget::visibilityChanged, action, &QAction::setChecked);
    }
    m_toolboxDock = new ToolboxDock(m_actions, this);
    // MCP 后端：工具引擎 + 本机控制端点（开关在「设置 → MCP 服务…」）
    m_workbenchAgent = std::make_unique<WorkbenchAgent>(m_ctrl, m_canvas, m_actions,
        [this](const QString &id) { triggerFeature(id); });
    m_mcpServer = new McpControlServer(*m_workbenchAgent, m_ctrl, this);
    m_mcpServer->setObjectName(QStringLiteral("McpControlServer"));
    connect(m_mcpServer,&McpControlServer::enableRequested,this,[this] {
        if (m_mcpServer->isRunning() || findChild<QDialog *>("McpSettingsDialog")) return;
        auto *box=new QMessageBox(QMessageBox::Question,tr("MCP 服务已关闭"),
            tr("有本机客户端尝试连接。是否开启 MCP？\n开启后，已认证的本机客户端可读取地图、编辑或删除地物、操作文件和调用插件。%1\n此次请求未执行，请在开启后重试。")
                .arg(QSettings().value("agent/mcpConfirmOperations",false).toBool()
                     ? tr("已启用逐次确认。") : tr("默认不再逐次确认。")),
            QMessageBox::NoButton,this);
        box->setObjectName("McpEnablePrompt");
        box->setAttribute(Qt::WA_DeleteOnClose);
        auto *enable=box->addButton(tr("开启 MCP"),QMessageBox::AcceptRole);
        box->setDefaultButton(box->addButton(tr("暂不开启"),QMessageBox::RejectRole));
        connect(m_mcpServer,&McpControlServer::runningChanged,box,[box](bool running){
            if (running) box->close();
        });
        connect(box,&QMessageBox::buttonClicked,this,[this,enable](QAbstractButton *button){
            if (button!=enable) return;
            if (m_mcpServer->start()) QSettings().setValue("agent/mcpEnabled",true);
            else showMcpSettings();
        });
        box->show();
    });
    connect(m_mcpServer, &McpControlServer::approvalRequested, this,
            [this](const QJsonObject &request) {
        m_mcpApprovals.append(request);
        showNextMcpApproval();
    });
    connect(m_mcpServer, &McpControlServer::approvalFinished, this,
            [this](const QString &requestId, bool) { onMcpApprovalFinished(requestId); });
    connect(m_mcpServer, &McpControlServer::auditLine, this, [this](const QString &line) {
        addEvent(QStringLiteral("MCP › ") + line, EventKind::Info);
    });
    if (QSettings().value("agent/mcpEnabled", false).toBool()) {
        if (!m_mcpServer->start()) {
            QSettings().setValue("agent/mcpEnabled", false);
            addEvent(tr("MCP 服务启动失败：本机端点被占用或运行时文件不可写"), EventKind::Warning);
        }
    }
    arrangeComponentDocks();

    for (QDockWidget *dock : { static_cast<QDockWidget *>(m_toolboxDock),
                               static_cast<QDockWidget *>(m_browserDock),
                               static_cast<QDockWidget *>(m_layersDock),
                               static_cast<QDockWidget *>(m_overviewDock),
                               static_cast<QDockWidget *>(m_tagsDock),
                               static_cast<QDockWidget *>(m_featureInfoDock),
                               static_cast<QDockWidget *>(m_editorDock),
                               static_cast<QDockWidget *>(m_attributeDock),
                               static_cast<QDockWidget *>(m_allChecksDock),
                               static_cast<QDockWidget *>(m_qualityDashboardDock),
                               static_cast<QDockWidget *>(m_topologyDock),
                               static_cast<QDockWidget *>(m_propertiesDock),
                               static_cast<QDockWidget *>(m_eventDock),
                               static_cast<QDockWidget *>(m_roadmapDock),
                               static_cast<QDockWidget *>(m_coordinateDock) }) {
        m_docks.insert(dock->objectName(), dock);
    }

    connect(m_browserDock, &BrowserDock::errorOccurred, this, [this](const QString &message) {
        addEvent(message, EventKind::Error);
        setStatusText(message, QStringLiteral("red"));
    });
    connect(m_browserDock, &BrowserDock::infoOccurred, this, [this](const QString &message) {
        addEvent(message, EventKind::Info);
        setStatusText(message, QString());
    });

    // 面板只负责展示与交互，动作（导出、定位）一律交给主窗口：文件对话框与
    // 事件日志都在这一层，面板重复实现一遍只会多出两份日志口径
    connect(m_allChecksDock, &AllChecksDock::runRequested, this, &MainWindow::actAllChecks);
    const auto recheckWorkspace = [this] {
        if (m_ctrl->busy() || !m_ctrl->hasStats()) return;
        if (m_editorDock->hasPendingChanges()) {
            m_editorDock->show(); m_editorDock->raise();
            setStatusText(tr("请先应用编辑表单中的修改，再复检。"), QStringLiteral("accent"));
            return;
        }
        m_topologyDock->clear(); m_attributeDock->setReport({}, {});
        m_allChecksDock->show(); m_allChecksDock->raise();
        m_ctrl->recheckAllChecks();
    };
    connect(m_topologyDock, &TopologyDock::recheckRequested, this, recheckWorkspace);
    connect(m_attributeDock, &AttributeDock::recheckRequested, this, recheckWorkspace);
    connect(m_editorDock, &EditorDock::recheckRequested, this, recheckWorkspace);
    connect(m_qualityDashboardDock, &QualityDashboardDock::cleanRequested,
            this, &MainWindow::actAutoClean);
    connect(m_qualityDashboardDock, &QualityDashboardDock::runChecksRequested, this, recheckWorkspace);
    connect(m_qualityDashboardDock, &QualityDashboardDock::focusFirstIssueRequested, this, [this] {
        if (const auto *topology = m_ctrl->topologyReport()) {
            for (const auto &issue : topology->dangling) {
                if (issue.confirmed) { onIssueActivated(issue.lon, issue.lat, tr("拓扑问题：路径 %1").arg(issue.id)); return; }
            }
            if (!topology->isolated.isEmpty()) {
                const auto &issue = topology->isolated.first();
                onIssueActivated(issue.lon, issue.lat, tr("孤立节点 %1").arg(issue.id)); return;
            }
            if (!topology->duplicates.isEmpty()) {
                const auto &issue = topology->duplicates.first();
                onIssueActivated(issue.lon, issue.lat, tr("重复节点组 %1").arg(issue.id)); return;
            }
            if (!topology->dangling.isEmpty()) {
                const auto &issue = topology->dangling.first();
                onIssueActivated(issue.lon, issue.lat, tr("待确认悬挂端点：路径 %1").arg(issue.id)); return;
            }
        }
        if (const auto attributes = m_ctrl->attributeReport()) {
            for (int type = 0; type < 3; ++type) {
                for (const auto &issue : attributes->details[size_t(type)]) {
                    if (issue.locationValid) {
                        onIssueActivated(issue.lon, issue.lat, tr("属性问题：路径 %1").arg(issue.wayId)); return;
                    }
                }
            }
        }
        addEvent(tr("当前检查明细没有可定位的问题点"), EventKind::Warning);
    });
    connect(m_allChecksDock, &AllChecksDock::detailsRequested, this, [this](int check) {
        if (check < 3) actTopology(check == 0 ? QStringLiteral("dangling") : check == 1 ? QStringLiteral("isolated") : QStringLiteral("duplicate"));
        else actAttributes(check - 3);
    });
    connect(m_attributeDock, &AttributeDock::issueActivated, this, &MainWindow::onIssueActivated);
    connect(m_topologyDock, &TopologyDock::exportRequested, this, &MainWindow::actExportIssues);
    connect(m_topologyDock, &TopologyDock::issueActivated, this,
            &MainWindow::onIssueActivated);
    const auto previewIssue = [this](double lon, double lat, const QString &label) {
        if (m_ctrl->activeLayerVisible())
            m_canvas->highlightIssue(lon, lat, label);
    };
    connect(m_topologyDock, &TopologyDock::issuePreviewRequested, this, previewIssue);
    connect(m_attributeDock, &AttributeDock::issuePreviewRequested, this, previewIssue);
    connect(m_topologyDock, &TopologyDock::issuePreviewCleared, m_canvas, &MapCanvasWidget::clearIssueHighlight);
    connect(m_attributeDock, &AttributeDock::issuePreviewCleared, m_canvas, &MapCanvasWidget::clearIssueHighlight);

    connect(m_ctrl, &AppController::editFailed, this, [this](const QString &message) {
        // 编辑失败通常是校验/引用约束导致的可恢复问题：记日志并给状态提示，
        // 不打断用户正在进行的表单操作
        notifyWarning(message);
    });
    connect(m_ctrl, &AppController::editingChanged, this, [this] { updateActionStates(); updateWindowTitle(); });
    connect(m_ctrl, &AppController::editedFeatureReady, m_canvas, &MapCanvasWidget::selectFeature);
    // 画布选择决定复制/剪切/删除能不能点，历史深度决定撤销/重做能不能点
    connect(m_canvas, &MapCanvasWidget::selectionChanged, this, &MainWindow::updateActionStates);
    connect(m_ctrl, &AppController::editHistoryChanged, this, &MainWindow::updateActionStates);
    connect(m_ctrl, &AppController::editClipboardChanged, this, &MainWindow::updateActionStates);
    connect(m_canvas, &MapCanvasWidget::contextMenuRequested, this, &MainWindow::showMapContextMenu);
    connect(m_ctrl, &AppController::editReverted, this, [this](const QString &label, bool undone) {
        // 与普通编辑一样：撤销/重做换掉的是整份数据，旧检测结果不再成立，
        // 画布上的选择也指向了已经不存在的几何，一并清掉。
        m_topologyDock->markStale(); m_attributeDock->markStale(); m_allChecksDock->refresh();
        m_canvas->clearIssueMarkers(); m_canvas->clearSelection();
        m_canvas->clearDraftGeometry(); // 撤销后没应用的草稿坐标也失效了
        addEvent(undone ? tr("已撤销：%1。旧检测结果已失效，请重新检测。").arg(label)
                        : tr("已重做：%1。旧检测结果已失效，请重新检测。").arg(label),
                 EventKind::Success);
        setStatusText(undone ? tr("已撤销一步编辑，可重做或继续编辑") : tr("已重做一步编辑"),
                      QStringLiteral("green"));
    });
    connect(m_ctrl, &AppController::editApplied, this, [this](int, qint64 id) {
        // 应用完成：画布上那条「已画完、尚未应用」的预览已被工作区里的真要素取代
        m_canvas->clearDraftGeometry();
        // 顺手退回箭头工具。留在区域/道路工具上，下一次点地图又被当成加点——
        // 这也是用户「以为在选中、其实在画」的来源之一。
        if (m_canvas->tool()==MapCanvasWidget::Tool::Node || m_canvas->tool()==MapCanvasWidget::Tool::Road
            || m_canvas->tool()==MapCanvasWidget::Tool::Area)
            m_canvas->setTool(MapCanvasWidget::Tool::Select);
        updateActionStates();
        m_topologyDock->markStale(); m_attributeDock->markStale(); m_allChecksDock->refresh();
        m_canvas->clearIssueMarkers();
        addEvent(tr("已应用要素 %1 的编辑；旧检测结果已失效，请重新检测。导出勾选图层将包含这些修改。").arg(id), EventKind::Success);
        setStatusText(tr("编辑已应用到工作区，请导出保存；需要时重新运行检测。"), QStringLiteral("green"));
    });
    connect(m_editorDock, &EditorDock::drawRequested, this, [this](int type, bool area) {
        const auto id = type==0 ? QStringLiteral("tool.node") : area ? QStringLiteral("tool.area") : QStringLiteral("tool.road");
        m_canvas->setTool(type==0 ? MapCanvasWidget::Tool::Node : area ? MapCanvasWidget::Tool::Area : MapCanvasWidget::Tool::Road);
        m_actions.value(id)->setChecked(true); m_canvas->setFocus();
    });
    connect(m_editorDock, &EditorDock::featureLoaded, this, &MainWindow::updateActionStates);
    connect(m_canvas, &MapCanvasWidget::drawingFinished, this,
            [this](int type, bool area, const QVector<QPointF> &points) {
                m_editorDock->setDraftGeometry(type, area, points);
                // 右键画完就摆在画布上：不用先点「应用」才看得见（「应用」才写工作区）。
                // 必须放在 setDraftGeometry() 之后——面板新建草稿时会清掉上一条预览。
                m_canvas->setDraftGeometry(type, area, points);
                refreshPresetBar();
            });
    connect(m_layersDock, &LayersDock::removeLayerRequested, this, [this](const QString &id) {
        if (confirmDiscardEdits(id)) m_ctrl->removeFileLayer(id, true);
    });
    connect(m_attributeDock, &AttributeDock::editFeatureRequested, m_editorDock, [this](int type,qint64 id) {m_editorDock->openFeature(type,id);});
    connect(m_topologyDock, &TopologyDock::editFeatureRequested, m_editorDock, [this](int type,qint64 id) {m_editorDock->openFeature(type,id);});
    connect(m_layersDock, &LayersDock::addFilesRequested, this, &MainWindow::actOpenFile);
    connect(m_layersDock, &LayersDock::layerPropertiesRequested, this,
            &MainWindow::openLayerProperties);
    connect(m_layersDock, &LayersDock::fitLayerRequested, this, [this](const QString &id) {
        for (const auto &file : m_ctrl->fileLayers()) {
            if (file.id == id && file.scene && file.scene->bounds.valid) {
                m_canvas->setBounds(file.scene->bounds);
                return;
            }
        }
        for (const auto &vector : m_ctrl->vectorLayers()) {
            if (vector.id == id && vector.scene && vector.scene->bounds.valid) {
                m_canvas->setBounds(vector.scene->bounds);
                return;
            }
        }
    });
    connect(m_canvas, &MapCanvasWidget::filesDropped, this, &MainWindow::loadFiles);
    connect(m_canvas, &MapCanvasWidget::browserFileDropped,
            this, &MainWindow::confirmBrowserFileDrop);
    connect(m_layersDock, &LayersDock::browserFileDropped,
            this, &MainWindow::confirmBrowserFileDrop);
    // 数据库表格：拖到画布/图层面板就立即导入（不弹确认框），拖来的通常是
    // 用户刚刚在 Browser 里挑中的表，再确认一遍只会碍事。
    connect(m_canvas, &MapCanvasWidget::databaseTableDropped, this,
            [this](const DatabaseTable &table) { importDatabaseTable(table, false); });
    connect(m_layersDock, &LayersDock::databaseTableDropped, this,
            [this](const DatabaseTable &table) { importDatabaseTable(table, false); });
    connect(m_browserDock, &BrowserDock::vectorLayerReady,
            this, &MainWindow::onVectorLayerReady);
    connect(m_browserDock, &BrowserDock::importTableRequested, this,
            [this](const DatabaseTable &table) { importDatabaseTable(table, true); });
    connect(m_canvas, &MapCanvasWidget::cursorMoved, this, [this](double lon, double lat) {
        Q_UNUSED(lon);
        Q_UNUSED(lat);
        // 经纬度已在画布左下角就地显示；此处预留状态栏联动
    });
    connect(m_coordinateDock, &CoordinateDock::reprojectRequested, this,
            [this](int kind) { actReprojectLayer(kind); });
    connect(m_layersDock, &LayersDock::exportLayerRequested, this,
            &MainWindow::actExportVectorLayer);
    // 右键导出子菜单：等 QMenu 关闭后再开保存/规划对话框
    connect(m_layersDock, &LayersDock::exportLayerFormatRequested, this,
            &MainWindow::actExportLayer, Qt::QueuedConnection);
    connect(m_layersDock, &LayersDock::featureRequested, this,
            &MainWindow::triggerFeature, Qt::QueuedConnection);
}

void MainWindow::buildStatusBar()
{
    auto *dot = new StatusDot(this);
    m_statusDot = dot;

    m_statusLabel = new QLabel(tr("就绪"), this);

    m_fileLabel = new QLabel(this);
    m_fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont mono = m_fileLabel->font();
    mono.setPointSizeF(qMax(6.0, mono.pointSizeF() * 0.95));
    m_fileLabel->setFont(mono);

    statusBar()->addWidget(m_statusDot);
    statusBar()->addWidget(m_statusLabel, 1);
    statusBar()->addPermanentWidget(m_fileLabel);

    setStatusText(tr("就绪"), QString());
}

void MainWindow::connectController()
{
    // 属性栏唯一的写入通道：EditorDock 实现 PresetTarget，标签表是唯一状态源。
    // 必须显式接上——少了这一行，选地物和填字段都只会改下拉、不会写标签。
    m_presetBar->setTarget(m_editorDock);
    // 地物属性栏的连接：必须等到 buildToolBars() 之后（m_presetBar 才存在），
    // 所以放在 connectController 而不是 buildDocks 里。
    connect(m_presetBar, &PresetBar::presetChosen, this, [this](const QString &id) {
        const auto *chosen = preset::builtinCatalog().byId(id);
        if (!chosen)
            return;
        m_editorDock->setPreset(chosen);
        if (m_editorDock->hasFeature())
            return; // 已有要素时几何是定死的，换地物只改标签，不动工具
        // 没有草稿时「选地物」等于「选几何」：把绘制工具切到它支持的类型
        const bool point = (chosen->geometry & preset::Point) != 0;
        const bool line = (chosen->geometry & preset::Line) != 0;
        const bool area = (chosen->geometry & preset::Area) != 0;
        const MapCanvasWidget::Tool tool = point && !line && !area ? MapCanvasWidget::Tool::Node
                                            : (area && !line) ? MapCanvasWidget::Tool::Area
                                                              : MapCanvasWidget::Tool::Road;
        m_canvas->setTool(tool);
        m_canvas->setFocus();
        updateActionStates();
    });
    connect(m_presetBar, &PresetBar::applyRequested, this, [this] { m_editorDock->applyChanges(); });
    connect(m_presetBar, &PresetBar::cancelRequested, this, [this] {
        if (!m_editorDock->canLeave())
            return;
        m_editorDock->finishSession();
        m_editorDock->setPreset(nullptr);
        m_canvas->clearSelection();
        m_presetBar->clearPreset(); // 取消 = 当前地物也一并放下，下次从「无」开始
        refreshPresetBar();
    });
    connect(m_editorDock, &EditorDock::createRequested, this, [this] { startNewFeature(); });
    // 按钮小箭头里直接点了「点 / 线 / 区域」：几何已经定了，不必再按地物推断。
    connect(m_editorDock, &EditorDock::createRequestedFor, this, &MainWindow::startNewFeatureFor);

    // ---- 查找栏（Ctrl+F）----
    // 查找栏只发「该查什么」「往哪翻」，结果集与当前下标都在主窗口，
    // 这样菜单动作、按钮、快捷键都不会各自算一份命中列表。
    connect(m_searchBar, &SearchBar::searchRequested, this, &MainWindow::runFind);
    connect(m_searchBar, &SearchBar::navigateRequested, this, &MainWindow::navigateFind);
    connect(m_searchBar, &SearchBar::closed, this, [this] {
        // 收起时要撤掉定位环，否则那个圈会一直挂在地图上，像是还有未完成的动作。
        m_canvas->clearIssueHighlight();
        m_canvas->setFocus();
    });
    // 点画布空白 = 不打算改刚才那条要素了。地物必须回到「无」：留着上一条的
    // 地物，下一次「应用」会把它的标签又写一遍，这正是用户说的「误改」。
    connect(m_canvas, &MapCanvasWidget::blankClicked, this, [this] {
        if (!m_ctrl->editing() || m_ctrl->busy())
            return;
        if (m_editorDock->hasPendingChanges())
            return; // 表单还没应用：先别把它的地物清掉，那是它自己的内容
        m_editorDock->finishSession();
        // 地物回到「无」必须让面板也知道，否则主按钮还按上一条地物的几何新建，
        // 又会画出一条用户没打算画的东西。
        m_editorDock->setPreset(nullptr);
        m_presetBar->clearPreset();
        updateActionStates();
    });
    connect(m_editorDock, &EditorDock::featureLoaded, this, &MainWindow::refreshPresetBar);
    connect(m_editorDock, &EditorDock::tagsEdited, this, &MainWindow::refreshPresetBar);
    connect(m_ctrl, &AppController::editingChanged, this, &MainWindow::refreshPresetBar);
    connect(m_ctrl, &AppController::busyChanged, this, &MainWindow::refreshPresetBar);
    connect(m_ctrl, &AppController::activeLayerChanged, this, &MainWindow::refreshPresetBar);

    connect(m_ctrl, &AppController::busyChanged, this, &MainWindow::onBusyChanged);
    const auto succeeded = [this] { m_taskProgress->finishTask(tr("任务处理完成"), true); };
    const auto failed = [this](const QString &) { m_taskProgress->finishTask(tr("任务已取消或未完成，请查看提示"), false); };
    connect(m_ctrl, &AppController::parseFinished, this, succeeded);
    connect(m_ctrl, &AppController::exportFinished, this, succeeded);
    connect(m_ctrl, &AppController::topologyFinished, this, succeeded);
    connect(m_ctrl, &AppController::attributesFinished, this, succeeded);
    connect(m_ctrl, &AppController::allChecksFinished, this, succeeded);
    connect(m_ctrl, &AppController::autoCleanFinished, this, succeeded);
    connect(m_ctrl, &AppController::parseFailed, this, failed);
    connect(m_ctrl, &AppController::exportFailed, this, failed);
    connect(m_ctrl, &AppController::topologyFailed, this, failed);
    connect(m_ctrl, &AppController::attributesFailed, this, failed);
    connect(m_ctrl, &AppController::allChecksFailed, this, failed);
    connect(m_ctrl, &AppController::autoCleanFailed, this, failed);
    connect(m_ctrl, &AppController::editFailed, this, failed);

    connect(m_ctrl, &AppController::progressChanged, this, &MainWindow::onProgressChanged);
    connect(m_ctrl, &AppController::filePathChanged, this, &MainWindow::onFilePathChanged);
    connect(m_ctrl, &AppController::statsChanged, this, &MainWindow::onStatsChanged);
    connect(m_ctrl, &AppController::layersChanged, this, &MainWindow::onLayersChanged);
    // 插件加了图层：先重绘（layersChanged 已处理），再缩放到它，否则结果在视野外
    connect(m_ctrl, &AppController::pluginLayerAdded, this, [this](const QString &) {
        m_canvas->fitToBounds();
    });
    // 图层集合变了（增删、显隐、要素开关、叠放顺序）就意味着工程文件该重写了
    connect(m_ctrl, &AppController::layersChanged, this, &MainWindow::markProjectDirty);
    connect(m_ctrl, &AppController::qualityOptionsChanged, this, &MainWindow::markProjectDirty);
    connect(m_ctrl, &AppController::filesLoadFinished, this, [this] {
        setStatusText(tr("文件图层加载完成"), QString());
        updateActionStates();
        // 工程打开时的收尾：切回工程里记录的选中图层；把"加载导致的变化"
        // 与"用户改动"区分开，避免刚打开就显示「工程未保存」。
        // 还有数据库图层在读取时 finishProjectRestore() 会自己等下去。
        finishProjectRestore();
    });
    connect(m_ctrl, &AppController::boundsChanged, this, &MainWindow::onBoundsChanged);
    connect(m_ctrl, &AppController::parseFinished, this, &MainWindow::onParseFinished);
    connect(m_ctrl, &AppController::parseFailed, this, &MainWindow::onParseFailed);
    connect(m_ctrl, &AppController::exportFinished, this, &MainWindow::onExportFinished);
    connect(m_ctrl, &AppController::exportFailed, this, &MainWindow::onExportFailed);
    connect(m_ctrl, &AppController::reprojectProgress, this,
            &MainWindow::onReprojectProgress);
    connect(m_ctrl, &AppController::navigationOpened, this,
            [this](const QString &layerId, qint64 roads, qint64 pois) {
        const auto &layers = m_ctrl->vectorLayers();
        const auto layer = std::find_if(layers.cbegin(), layers.cend(),
                                        [&layerId](const auto &item) { return item.id == layerId; });
        if (layer == layers.cend()) return;
        if (layer->scene->bounds.valid) m_canvas->setBounds(layer->scene->bounds);
        const auto message = tr("已打开导航文件 %1（道路 %2，POI %3）")
                                 .arg(layer->name, formatCount(roads), formatCount(pois));
        addEvent(message, EventKind::Success);
        setStatusText(message, QStringLiteral("green"));
    });
    connect(m_ctrl, &AppController::navigationOpenFailed, this, [this](const QString &error) {
        // 用户主动取消不是错误：只记日志，不弹框
        if (error == tr("已取消导航文件读取")) {
            addEvent(error, EventKind::Warning);
            setStatusText(error, QString());
            return;
        }
        showErrorNotice(tr("打开导航文件失败"), error);
    });
    connect(m_ctrl, &AppController::reprojectFinished, this,
            &MainWindow::onReprojectFinished);
    connect(m_ctrl, &AppController::reprojectFailed, this,
            &MainWindow::onReprojectFailed);
    connect(m_ctrl, &AppController::vectorLayerExportProgress, this,
            &MainWindow::onVectorLayerExportProgress);
    connect(m_ctrl, &AppController::vectorLayerExportFinished, this,
            &MainWindow::onVectorLayerExportFinished);
    connect(m_ctrl, &AppController::vectorLayerExportFailed, this,
            &MainWindow::onVectorLayerExportFailed);
    connect(m_ctrl, &AppController::topologyFinished, this, &MainWindow::onTopologyFinished);
    connect(m_ctrl, &AppController::attributesFinished, this, [this] {
        m_allChecksDock->refresh();
        m_attributeDock->setReport(m_ctrl->attributeReport(), m_ctrl->filePath(), m_ctrl->attributesElapsedMs());
        m_attributeDock->showType(static_cast<osm::qa::AttributeType>(m_attributeRequestedType));
        m_attributeDock->show(); m_attributeDock->raise();
        refreshTopologyView();
        const auto report = m_ctrl->attributeReport();
        if (report) addEvent(tr("属性分析完成：%1；名称问题 %2，等级建议 %3，单行待核实 %4。")
            .arg(m_ctrl->sourceFileName()).arg(report->counts[0]).arg(report->counts[1]).arg(report->counts[2]), EventKind::Success);
        setStatusText(tr("道路属性分析完成"), QStringLiteral("green")); updateActionStates();
    });
    connect(m_ctrl, &AppController::attributesFailed, this, [this](const QString &message) {
        m_attributeDock->setReport(m_ctrl->attributeReport(), m_ctrl->filePath(), m_ctrl->attributesElapsedMs());
        updateActionStates();
        showErrorNotice(tr("属性分析未完成"), message);
    });
    connect(m_ctrl, &AppController::topologyFailed, this, &MainWindow::onTopologyFailed);
    connect(m_ctrl, &AppController::autoCleanFinished, this, &MainWindow::onAutoCleanFinished);
    connect(m_ctrl, &AppController::autoCleanFailed, this, &MainWindow::onAutoCleanFailed);
    connect(m_ctrl, &AppController::allChecksFinished, this, [this] {
        refreshTopologyView();
        m_attributeDock->setReport(m_ctrl->attributeReport(), m_ctrl->filePath(), m_ctrl->attributesElapsedMs());
        m_allChecksDock->refresh(); m_allChecksDock->show(); m_allChecksDock->raise();
        addEvent(tr("一键六项检查完成：%1；结果已缓存，右侧可查看各项明细。").arg(m_ctrl->sourceFileName()), EventKind::Success);
        setStatusText(tr("六项检查完成"), QStringLiteral("green")); updateActionStates();
    });
    connect(m_ctrl, &AppController::allChecksFailed, this, [this](const QString &message) {
        m_allChecksDock->refresh();
        updateActionStates();
        showErrorNotice(tr("一键检查未完成"), message);
    });
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, &MainWindow::onThemeChanged);
}

void MainWindow::registerHandlers()
{
    // 约定：功能目录中标为 Implemented 的条目必须在此登记处理器，
    //       triggerFeature() 找不到处理器时会打印 qWarning 以便及早发现漏登记。
    m_handlers = {
        { QStringLiteral("edit.undo"), [this] { if (!m_editorDock->canLeave()) return; m_ctrl->undoEdit(); } },
        { QStringLiteral("edit.redo"), [this] { if (!m_editorDock->canLeave()) return; m_ctrl->redoEdit(); } },
        { QStringLiteral("edit.cut"), [this] { actCutFeature(); } },
        { QStringLiteral("edit.copy"), [this] { actCopyFeature(); } },
        { QStringLiteral("edit.paste"), [this] { if (!m_editorDock->canLeave()) return; actPasteFeature(); } },
        { QStringLiteral("edit.delete"), [this] { actDeleteFeature(); } },
        { QStringLiteral("edit.find"), [this] { showFindBar(); } },
        { QStringLiteral("job2.allchecks"), [this] { actAllChecks(); } },
        { QStringLiteral("job2.clean.auto"), [this] { actAutoClean(); } },
        { QStringLiteral("job2.quality.score"), [this] {
            m_qualityDashboardDock->show();
            m_qualityDashboardDock->raise();
            m_ctrl->runAllChecks();
        } },
        { QStringLiteral("job2.quality.dashboard"), [this] {
            m_qualityDashboardDock->refresh();
            m_qualityDashboardDock->show();
            m_qualityDashboardDock->raise();
            addEvent(tr("已打开数据质量可视化仪表盘"), EventKind::Info);
        } },
        { QStringLiteral("job2.attr.roadname"), [this] { actAttributes(0); } },
        { QStringLiteral("job2.attr.roadclass"), [this] { actAttributes(1); } },
        { QStringLiteral("job2.attr.oneway"), [this] { actAttributes(2); } },
        { QStringLiteral("job3.format.spec"), [this] { actShowNavigationFormatInfo(); } },
        { QStringLiteral("edit.session"), [this] {
            if (m_ctrl->editing()) {
                if (!m_editorDock->canLeave()) return;
                m_canvas->cancelDrawing(); m_ctrl->stopEditing(); m_editorDock->finishSession();
            } else {
                m_editorDock->show(); m_editorDock->raise();
                const auto selected=m_canvas->selectedElement();
                if (selected.valid()&&selected.layer<=2&&selected.fileId==m_ctrl->activeLayerId())
                    m_editorDock->openFeature(selected.layer,selected.id());
                else m_ctrl->beginEditing();
            }
        } },
        { QStringLiteral("tool.node"), [this] { if(!m_editorDock->canLeave()){updateActionStates();return;} preparePresetForTool(0,false); m_editorDock->newFeature(0); m_canvas->setTool(MapCanvasWidget::Tool::Node); } },
        { QStringLiteral("tool.road"), [this] { if(!m_editorDock->canLeave()){updateActionStates();return;} preparePresetForTool(1,false); m_editorDock->newFeature(1); m_canvas->setTool(MapCanvasWidget::Tool::Road); } },
        { QStringLiteral("tool.area"), [this] { if(!m_editorDock->canLeave()){updateActionStates();return;} preparePresetForTool(1,true); m_editorDock->newFeature(1,true); m_canvas->setTool(MapCanvasWidget::Tool::Area); } },
        { QStringLiteral("tool.select"), [this] { m_canvas->setTool(MapCanvasWidget::Tool::Select); } },
        { QStringLiteral("tool.pan"), [this] { m_canvas->setTool(MapCanvasWidget::Tool::Pan); } },
        { QStringLiteral("tool.zoomin"), [this] { m_canvas->setTool(MapCanvasWidget::Tool::ZoomIn); } },
        { QStringLiteral("tool.zoomout"), [this] { m_canvas->setTool(MapCanvasWidget::Tool::ZoomOut); } },
        { QStringLiteral("file.new"), [this] { actNewWorkspace(); } },
        { QStringLiteral("file.new.osm"), [this] { actNewOsmLayer(); } },
        { QStringLiteral("file.open"), [this] { actOpenFile(); } },
        { QStringLiteral("job4.batch.process"), [this] { actBatchProcess(); } },
        { QStringLiteral("job4.compare.diff"), [this] {
            QStringList files;
            for (const auto &layer : m_ctrl->fileLayers())
                files.append(layer.path);
            DataComparisonDialog dialog(files, this);
            dialog.exec();
        } },
        { QStringLiteral("file.open.navigation"), [this] { actOpenNavigation(); } },
        { QStringLiteral("file.project.open"), [this] { actOpenProject(); } },
        { QStringLiteral("file.project.save"), [this] { actSaveProject(); } },
        { QStringLiteral("file.project.saveas"), [this] { actSaveProjectAs(); } },
        { QStringLiteral("file.project.associate"), [this] { actRegisterProjectAssociation(); } },
        { QStringLiteral("file.close"), [this] { actCloseFile(); } },
        { QStringLiteral("file.parse"), [this] { actParse(); } },
        { QStringLiteral("file.cancel"), [this] { actCancel(); } },
        { QStringLiteral("file.export.choose"),
          [this] { actExport(QString()); } },           // 空 = 格式在对话框里选
        { QStringLiteral("file.export.osmx"),
          [this] { actExport(QStringLiteral("osmx")); } },
        { QStringLiteral("file.export.osm"),
          [this] { actExport(QStringLiteral("osm")); } },
        { QStringLiteral("file.export.json"),
          [this] { actExport(QStringLiteral("json")); } },
        { QStringLiteral("file.export.normalized"),
          [this] { actExport(QStringLiteral("osmnav")); } },
        { QStringLiteral("job3.export.geojson"), [this] { actExport(QStringLiteral("geojson")); } },
        { QStringLiteral("job3.export.sqlite"), [this] { actExport(QStringLiteral("sqlite")); } },
        { QStringLiteral("file.quit"), [this] { close(); } },
        { QStringLiteral("view.theme.system"), [this] { actSetTheme(ThemeMode::System); } },
        { QStringLiteral("view.theme.light"), [this] { actSetTheme(ThemeMode::Light); } },
        { QStringLiteral("view.theme.dark"), [this] { actSetTheme(ThemeMode::Dark); } },
        { QStringLiteral("view.theme.toggle"), [this] { actToggleTheme(); } },
        { QStringLiteral("view.zoomin"), [this] { actZoomIn(); } },
        { QStringLiteral("view.zoomout"), [this] { actZoomOut(); } },
        { QStringLiteral("view.zoomfit"), [this] { actZoomFit(); } },
        { QStringLiteral("view.gotolocation"), [this] { actGoToLocation(); } },
        { QStringLiteral("view.fullscreen"), [this] { toggleFullScreen(); } },
        { QStringLiteral("view.resetlayout"), [this] { resetLayout(); } },
        { QStringLiteral("job2.topology.dangling"),
          [this] { actTopology(QStringLiteral("dangling")); } },
        { QStringLiteral("job2.topology.isolated"),
          [this] { actTopology(QStringLiteral("isolated")); } },
        { QStringLiteral("job2.topology.duplicate"),
          [this] { actTopology(QStringLiteral("duplicate")); } },
        { QStringLiteral("job3.coord.convert"), [this] { actCoordinateTool(0); } },
        { QStringLiteral("job3.coord.projection"), [this] { actCoordinateTool(1); } },
        { QStringLiteral("help.manual"), [this] { actShowManual(); } },
        { QStringLiteral("job4.ux.guide"), [this] { actShowGuide(); } },
        { QStringLiteral("job4.docs.manual"), [this] { actGenerateManual(); } },
        { QStringLiteral("help.roadmap"), [this] { actShowRoadmap(); } },
        { QStringLiteral("help.shortcuts"), [this] { actShowShortcuts(); } },
        { QStringLiteral("plugin.manager"), [this] { actShowPluginManager(); } },
        { QStringLiteral("help.about"), [this] { actShowAbout(); } },
    };
}

// ============================================================================
// 功能分发
// ============================================================================

void MainWindow::triggerFeature(const QString &id)
{
    const FeatureSpec *spec = FeatureCatalog::find(id);
    if (!spec)
        return;

    if (spec->status == FeatureStatus::Implemented) {
        const auto it = m_handlers.constFind(id);
        if (it != m_handlers.constEnd()) {
            (*it)();
            return;
        }
        // 插件登记的功能不在本窗口的处理器表里：它们由插件在窗口构造之前
        // 注册，生命周期与进程一致，统一放在 ActionRegistry。两类处理器
        // 分开路由——内置的 lambda 捕获了 this，不能放进全局表（多窗口并存
        // 时会串场），见 actionregistry.h 的注释。
        if (const auto pluginHandler = ActionRegistry::instance().handler(id)) {
            pluginHandler();
            return;
        }
        // 目录标了「已实现」却没有处理器——属于开发期疏漏，明确报出来
        qWarning("功能 %s 标记为已实现，但未在 registerHandlers() 或插件中注册处理器",
                 qPrintable(id));
        return;
    }

    PlannedFeatureDialog dialog(*spec, this);
    dialog.exec();
}

// ============================================================================
// 已实现功能的处理器
// ============================================================================

bool MainWindow::confirmDiscardEdits(const QString &id)
{
    if (!m_editorDock->canLeave()) return false;
    if (!m_ctrl->hasUnsavedEdits(id)) return true;
    return askConfirm(this, tr("尚未导出的编辑"),
        tr("存在尚未导出的修改。关闭或移除会丢失这些修改。请返回后导出左侧勾选文件保存。\n仍然放弃修改吗？"),
        tr("放弃修改"), tr("返回"));
}
bool MainWindow::confirmDeleteFeature(int type, qint64 id)
{
    const QString what = type == 0 ? tr("节点") : type == 1 ? tr("路径") : tr("关系");
    const QString detail =
        type == 0 ? tr("该节点会从所有引用路径中移除，前后节点直接连接，闭合区域保持闭合。"
                       "若路径会失效，或节点仍是关系成员，将拒绝删除。")
      : type == 1 ? tr("路径会从工作区删除；只被它引用且没有标签的节点会一并清理，"
                       "其他路径也在用的节点保留。若路径仍是关系成员，将拒绝删除。")
                  : tr("关系会从工作区删除，其成员要素保持不变。若关系仍被上层关系引用，将拒绝删除。");
    // 删除按钮不设为默认按钮：回车/误触不该把要素删掉，只有明确点「删除」才执行。
    QMessageBox box(QMessageBox::Warning, tr("删除%1").arg(what),
                    tr("确定删除当前文件中的%1 %2？\n\n%3\n\n删除只应用到工作区，"
                       "导出左侧勾选文件后保存，源文件不会被覆盖。\n这一步可以在"
                       "“编辑 → 撤销”（Ctrl+Z）里撤回。")
                        .arg(what, QString::number(id), detail),
                    QMessageBox::NoButton, this);
    QPushButton *confirm = box.addButton(tr("删除%1").arg(what), QMessageBox::DestructiveRole);
    QPushButton *cancel = box.addButton(tr("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(cancel);
    box.setEscapeButton(cancel);
    box.exec();
    return box.clickedButton() == confirm;
}

void MainWindow::actCopyFeature()
{
    int type = -1;
    qint64 id = 0;
    const auto selected = m_canvas->selectedElement();
    if (selected.valid() && selected.fileId == m_ctrl->activeLayerId() && selected.layer <= 1) {
        type = selected.layer;
        id = selected.id();
    } else if (!m_editorDock->currentFeature(&type, &id)) {
        setStatusText(tr("请先用箭头工具选中要素，或在右侧编辑面板读取一个节点/路径，再复制。"), QString());
        return;
    }
    if (!m_ctrl->copyFeature(type, id)) return;
    const QString what = type == 0 ? tr("节点") : tr("路径");
    addEvent(tr("已复制%1 %2：可在地图上右键粘贴到鼠标处，或按 Ctrl+V 错位粘贴。")
                 .arg(what).arg(id), EventKind::Info);
    setStatusText(tr("已复制%1 %2").arg(what).arg(id), QString());
}

void MainWindow::actCutFeature()
{
    int type = -1;
    qint64 id = 0;
    const auto selected = m_canvas->selectedElement();
    if (selected.valid() && selected.fileId == m_ctrl->activeLayerId() && selected.layer <= 1) {
        type = selected.layer;
        id = selected.id();
    } else if (!m_editorDock->currentFeature(&type, &id)) {
        setStatusText(tr("请先用箭头工具选中要素，或在右侧编辑面板读取一个节点/路径，再剪切。"), QString());
        return;
    }
    if (!confirmDeleteFeature(type, id)) return;
    if (!m_ctrl->cutFeature(type, id)) return;
    addEvent(tr("已剪切%1 %2：粘贴（Ctrl+V 或右键菜单）会在新的位置创建副本。")
                 .arg(type == 0 ? tr("节点") : tr("路径")).arg(id), EventKind::Info);
}

void MainWindow::actPasteFeature()
{
    // 优先级：右键菜单里的「粘贴」落在右键处 → 鼠标停在画布上时落在鼠标处 →
    // 都没有（纯键盘操作）就按粘贴次数错位，避免正好盖住被复制的要素。
    double lon = 0, lat = 0;
    bool anchor = m_contextPasteAnchor;
    if (anchor) { lon = m_contextPasteLon; lat = m_contextPasteLat; }
    else anchor = m_canvas->underMouse() && m_canvas->cursorGeo(&lon, &lat);
    if (!m_ctrl->pasteFeature(anchor, lon, lat)) return;
    setStatusText(tr("正在把剪贴板中的要素粘贴到工作区…"), QString());
}

void MainWindow::actDeleteFeature()
{
    // 焦点在编辑面板的表格里时，Delete 多半是想删一行标签或成员，而不是删要素。
    // 表格本身不处理这个键，落到这里就直接忽略，别弹一个「删除要素」的确认框
    // 让人以为点错了地方。
    if (QWidget *focus = QApplication::focusWidget()) {
        if (focus->inherits("QTableWidget") && m_editorDock->isAncestorOf(focus)) return;
    }
    const auto selected = m_canvas->selectedElement();
    if (selected.valid() && selected.fileId == m_ctrl->activeLayerId()) {
        if (!confirmDeleteFeature(selected.layer, selected.id())) return;
        m_ctrl->removeFeature(selected.layer, selected.id());
        return;
    }
    // 画布上没有选中项时，退回编辑面板：「读取」过但没点选的节点也能删
    m_editorDock->deleteCurrentNode();
}

void MainWindow::showMapContextMenu(const QPoint &globalPos)
{
    // 记下右键落点：菜单打开时鼠标已经移到菜单上，只能靠画布记的坐标决定粘贴位置
    m_contextPasteAnchor = m_canvas->rightClickGeo(&m_contextPasteLon, &m_contextPasteLat);
    // 菜单项直接复用菜单栏的 QAction：快捷键提示、启用状态、文案都不必写第二遍。
    QMenu menu(this);
    if (m_ctrl->editing()) {
        menu.addAction(m_actions.value(QStringLiteral("edit.undo")));
        menu.addAction(m_actions.value(QStringLiteral("edit.redo")));
        menu.addSeparator();
        menu.addAction(m_actions.value(QStringLiteral("edit.cut")));
        menu.addAction(m_actions.value(QStringLiteral("edit.copy")));
        menu.addAction(m_actions.value(QStringLiteral("edit.paste")));
        menu.addAction(m_actions.value(QStringLiteral("edit.delete")));
        menu.addSeparator();
    }
    menu.addAction(m_actions.value(QStringLiteral("view.zoomin")));
    menu.addAction(m_actions.value(QStringLiteral("view.zoomout")));
    menu.addAction(m_actions.value(QStringLiteral("view.zoomfit")));
    if (m_canvas->tool() == MapCanvasWidget::Tool::Road
        || m_canvas->tool() == MapCanvasWidget::Tool::Area) {
        menu.addSeparator();
        QAction *cancel = menu.addAction(tr("取消当前绘制（Esc）"));
        connect(cancel, &QAction::triggered, this, [this] { m_canvas->cancelDrawing(); });
    }
    menu.exec(globalPos);
    m_contextPasteAnchor = false;
}

void MainWindow::actNewWorkspace()
{
    if (!maybeSaveProject()) return;
    if (!confirmDiscardEdits()) return;
    // 正在恢复数据库图层时新建工作区：把队列丢掉，别让旧工程的结果落到新工作区
    cancelDatabaseRestore();
    m_ctrl->clearWorkspace(true);
    m_editorDock->finishSession();
    m_eventDock->clearEvents();
    // 新建工作区 = 换一个工程：路径与状态都清掉，标题回到「OSM Workbench」
    m_projectPath.clear();
    m_projectDirty = false;
    m_projectRestorePending = false;
    m_projectActiveLayerPath.clear();
    m_projectQualityOptions.clear();
    addEvent(tr("已新建工作区"), EventKind::Info);
    setStatusText(tr("就绪"), QString());
    updateWindowTitle();
}

void MainWindow::actNewOsmLayer()
{
    if (m_ctrl->busy()) {
        notifyInfo(tr("请稍候：有任务正在运行，结束后再新建文件图层。"));
        return;
    }
    if (m_ctrl->editing()) {
        notifyWarning(tr("请先结束当前编辑会话，再新建 OSM 文件图层。"));
        return;
    }
    NewOsmFileDialog dialog(this);
    const QSettings settings;
    const QString current = m_ctrl->filePath();
    dialog.setDefaultDirectory(current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath());
    dialog.setInitialBounds(defaultBlankEditBounds());
    if (m_canvas->hasBounds())
        dialog.setCurrentViewBounds(m_canvas->viewBounds());
    dialog.setPreferredCrs(settings.value(QStringLiteral("view/editCrs"),
                                          QStringLiteral("EPSG:4326")).toString());
    if (dialog.exec() != QDialog::Accepted)
        return;

    QString path = dialog.filePath();
    if (QFileInfo(path).suffix().isEmpty()) path += QStringLiteral(".osm");
    if (QFileInfo(path).suffix().compare(QLatin1String("osm"), Qt::CaseInsensitive) != 0) {
        notifyWarning(tr("新建文件图层仅支持 .osm 后缀。"));
        return;
    }
    osm::Bounds bounds;
    QString boundsError;
    if (!dialog.wgs84Bounds(&bounds, &boundsError)) {
        notifyWarning(boundsError);
        return;
    }
    if (QFileInfo::exists(path)) {
        const auto answer = QMessageBox::question(
            this, tr("覆盖已有文件"),
            tr("文件「%1」已存在，是否用空白 OSM 文件覆盖它？").arg(QDir::toNativeSeparators(path)));
        if (answer != QMessageBox::Yes)
            return;
    }
    // 保存对话框已确认是否覆盖；这里允许在用户确认后写入空白内容。
    QString error;
    if (!writeBlankOsmFile(path, &error, true)) {
        showErrorNotice(tr("新建 OSM 文件失败"), error);
        return;
    }
    {
        QSettings saved;
        saved.setValue(QStringLiteral("view/editCrs"), dialog.crsAuthId());
    }
    // 用户选定的范围（已换算为 WGS84）成为空白图层的初始编辑范围。
    saveDefaultEditBounds(bounds);
    if (!m_ctrl->addFiles({path})) {
        notifyWarning(tr("无法把新文件加载为图层（可能正在编辑或有任务在运行）。"));
        return;
    }
    addEvent(tr("已新建 OSM 文件图层：%1；坐标系 %2，初始编辑范围经度 %3 ~ %4、纬度 %5 ~ %6")
                 .arg(QFileInfo(path).fileName(), dialog.crsAuthId())
                 .arg(bounds.minLon, 0, 'f', 6).arg(bounds.maxLon, 0, 'f', 6)
                 .arg(bounds.minLat, 0, 'f', 6).arg(bounds.maxLat, 0, 'f', 6),
             EventKind::Success);
    setStatusText(tr("已新建 OSM 文件：%1；开始编辑或绘制即可添加地物").arg(QFileInfo(path).fileName()),
                  QString());
}

void MainWindow::actOpenNavigation()
{
    const QString current = m_ctrl->filePath();
    const QString startDir = current.isEmpty() ? QDir::homePath() : QFileInfo(current).absolutePath();
    const auto path = QFileDialog::getOpenFileName(this, tr("打开导航文件"), startDir,
                                                   tr("导航文件 (*.osmnav)"));
    if (!path.isEmpty()) m_ctrl->openNavigation(path);
}

void MainWindow::actOpenFile()
{
    const QString current = m_ctrl->filePath();
    const QString startDir = current.isEmpty() ? QDir::homePath()
                                               : QFileInfo(current).absolutePath();
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, tr("添加 OSM 文件图层（可多选）"), startDir,
        tr("OSM 数据文件 (*.osm *.pbf *.osmx *.xml);;"
           "OSM XML (*.osm *.xml);;"
           "OSM PBF 二进制 (*.pbf);;"
           "OSMX 中间格式 (*.osmx);;"
           "所有文件 (*)"));
    if (!paths.isEmpty())
        loadFiles(paths);
}

void MainWindow::actBatchProcess()
{
    if (m_ctrl->busy()) {
        setStatusText(tr("请等待当前任务结束后再进行批量处理"), QStringLiteral("accent"));
        return;
    }
    QVector<BatchLayerInput> layers;
    for (const FileLayer &layer : m_ctrl->fileLayers()) {
        BatchLayerInput input;
        input.layerId = layer.id;
        input.displayName = QFileInfo(layer.path).fileName();
        input.sourcePath = layer.path;
        input.snapshot = layer.editedData;
        input.qualityOptions = layer.qualityOptions;
        input.hasUnsavedChanges = layer.unsaved;
        layers.append(std::move(input));
    }
    if (layers.isEmpty()) {
        notifyInfo(tr("批量处理：当前工作区没有文件图层。请先通过「打开 OSM 文件…」添加图层。"));
        return;
    }
    BatchProcessDialog dialog(layers, this);
    dialog.exec();
}

// ============================================================================
// 工程文件（.osmwp）—— 只存配置，不存数据
// ============================================================================
//
// 设计取舍：
//   · 工程文件记录「图层用了哪些源文件、顺序、显隐、要素开关、当前选中项」，
//     不记录任何要素内容；打开时按路径重新解析，所以文件只有几 KB，也不会
//     因为源数据更新而过期。
//   · 「保存工程」不等于「保存数据」：已应用的编辑属于数据，仍要走导出。若存在
//     未导出的编辑，保存工程后会在事件日志里明确提示，避免用户误以为已经存住了。
//   · 未保存提示只在「已经有一个工程路径」时才出现；临时打开几个文件看看数据
//     的用户不会每次退出都被问一次。

void MainWindow::markProjectDirty()
{
    if (m_projectRestorePending || m_projectPath.isEmpty() || m_projectDirty)
        return;
    m_projectDirty = true;
    updateWindowTitle();
}

void MainWindow::activateProjectLayer()
{
    if (m_projectActiveLayerPath.isEmpty())
        return;
    const QString path = m_projectActiveLayerPath;
    m_projectActiveLayerPath.clear();
    const QString id = m_ctrl->fileLayerId(path);
    if (!id.isEmpty())
        m_ctrl->activateLayer(id);
}

void MainWindow::actOpenProject()
{
    if (m_ctrl->busy()) {
        setStatusText(tr("正在解析，请稍后再打开工程"), QStringLiteral("accent"));
        return;
    }
    const QString startDir =
        !m_projectPath.isEmpty() ? QFileInfo(m_projectPath).absolutePath()
        : (m_ctrl->filePath().isEmpty() ? QDir::homePath()
                                        : QFileInfo(m_ctrl->filePath()).absolutePath());
    const QString path = QFileDialog::getOpenFileName(this, tr("打开工程"), startDir,
                                                     osm::project::projectFilter());
    if (!path.isEmpty())
        openProject(path);
}

bool MainWindow::openProject(const QString &path)
{
    if (m_ctrl->busy()) {
        setStatusText(tr("正在解析，请稍后再打开工程"), QStringLiteral("accent"));
        return false;
    }
    if (m_dbRestoreRunning) {
        setStatusText(tr("正在恢复数据库图层，请稍候再打开工程"), QStringLiteral("accent"));
        return false;
    }
    const QString absolute = QFileInfo(path).absoluteFilePath();

    const osm::project::LoadResult loaded = osm::project::read(absolute);
    if (!loaded.ok()) {
        showErrorNotice(tr("无法打开工程"), loaded.error);
        return false;
    }

    // 先把图层按来源分开：本地文件按路径定位，数据库图层要等用户补密码。
    struct ResolvedLayer
    {
        QString absolutePath;
        const osm::project::Layer *entry;
    };
    QVector<ResolvedLayer> resolved;
    QVector<const osm::project::Layer *> dbLayers;
    QStringList missing;
    for (const osm::project::Layer &layer : loaded.project.layers) {
        if (layer.isDatabase()) {
            dbLayers.append(&layer);
            continue;
        }
        QString attempted;
        const QString found = osm::project::resolveLayerPath(absolute, layer, &attempted);
        if (found.isEmpty())
            missing.append(attempted);
        else
            resolved.append({ found, &layer });
    }
    // 一个都定位不到的工程不该把用户手头的数据清掉。数据库图层只要参数还在就
    // 值得试一次重连，所以它们不算「定位失败」。
    if (!loaded.project.layers.isEmpty() && resolved.isEmpty() && dbLayers.isEmpty()) {
        QString text = tr("工程里记录的 %1 个数据源都找不到，当前工作区未做改动：\n")
                           .arg(loaded.project.layers.size());
        const int shown = qMin(int(missing.size()), 8);
        for (int i = 0; i < shown; ++i)
            text += QStringLiteral("\n%1").arg(missing.at(i));
        if (missing.size() > shown)
            text += tr("\n…另有 %1 个").arg(missing.size() - shown);
        showErrorNotice(tr("无法打开工程"), text);
        return false;
    }

    if (!maybeSaveProject())
        return false;
    if (!confirmDiscardEdits())
        return false;

    // 数据库图层必须先补密码、且验证能连上才继续。这一步刻意放在清空工作区
    // 之前：用户点取消就什么都没发生，不会出现「工程只开了一半」的状态。
    QHash<QString, QString> passwords;
    if (!dbLayers.isEmpty() && !promptDatabaseConnections(absolute, dbLayers, &passwords))
        return false;

    // 开始替换工作区：这之后的 layersChanged 都来自"加载"而不是"用户改动"
    m_projectRestorePending = true;
    m_projectRestoreLost = !missing.isEmpty();
    m_dbRestoreErrors.clear();

    m_ctrl->clearWorkspace(true);
    m_editorDock->finishSession();
    m_eventDock->clearEvents();

    QStringList paths;
    paths.reserve(resolved.size());
    for (const ResolvedLayer &item : std::as_const(resolved))
        paths.append(item.absolutePath);

    // 记下要恢复的选中图层：批量解析过程中控制器会把它改到"正在解析的文件"，
    // 所以要等 filesLoadFinished 之后再切回来
    m_projectActiveLayerPath.clear();
    if (!loaded.project.activeLayer.isEmpty()) {
        for (const ResolvedLayer &item : std::as_const(resolved)) {
            if (item.entry->key() == loaded.project.activeLayer) {
                m_projectActiveLayerPath = item.absolutePath;
                break;
            }
        }
    }

    m_projectQualityOptions.clear();
    for (const ResolvedLayer &item : std::as_const(resolved))
        m_projectQualityOptions.insert(item.absolutePath, item.entry->qualityOptions);

    if (!paths.isEmpty())
        m_ctrl->addFiles(paths);

    // 还原每个数据源的显隐与要素开关。控制器用规范化路径当图层 id，
    // fileLayerId() 走的是同一套规则，所以这里回查一定命中刚加进去的图层。
    for (const ResolvedLayer &item : std::as_const(resolved)) {
        const QString id = m_ctrl->fileLayerId(item.absolutePath);
        if (id.isEmpty())
            continue;
        m_ctrl->setFileLayerVisible(id, item.entry->visible);
        m_ctrl->setFileLayerElementVisible(id, 0, item.entry->nodes);
        m_ctrl->setFileLayerElementVisible(id, 1, item.entry->ways);
        m_ctrl->setFileLayerElementVisible(id, 2, item.entry->relations);
        // 样式与数据无关，解析完成前就能落位；空对象表示「没改过」，保持为空
        if (!item.entry->style.isEmpty())
            m_ctrl->setLayerStyle(id, app::LayerStyle::fromJson(item.entry->style));
    }

    // 数据库图层排队。先把"注定导入不了"的情况判掉：BrowserDock 遇到这类表会
    // 弹模态告警，而恢复是异步队列，一个弹框就能把队列卡在中间。
    QSet<QString> queuedIds;
    for (const osm::project::Layer *entry : std::as_const(dbLayers)) {
        PendingDbLayer pending;
        QString error;
        const QString password = passwords.value(databaseConnectionKey(entry->database));
        if (!databaseTableFromLayer(absolute, *entry, password, &pending.table, &error)) {
            m_projectRestoreLost = true;
            m_dbRestoreErrors.append(tr("「%1」：%2").arg(entry->database.table, error));
            continue;
        }
        const QString reason = app::unsupportedTableReason(pending.table);
        if (!reason.isEmpty()) {
            m_projectRestoreLost = true;
            m_dbRestoreErrors.append(tr("「%1」：%2").arg(entry->database.table, reason));
            continue;
        }
        pending.id = entry->id;
        pending.name = entry->database.schema.isEmpty()
                           ? entry->database.table
                           : entry->database.schema + QLatin1Char('.') + entry->database.table;
        pending.visible = entry->visible;
        pending.styleJson = entry->style;
        if (queuedIds.contains(pending.id))
            continue;
        queuedIds.insert(pending.id);
        m_pendingDbRestores.append(pending);
    }

    m_projectPath = absolute;
    m_projectDirty = m_projectRestoreLost;

    addRecentFile(absolute);
    addEvent(tr("已打开工程：%1（%2 个图层数据源）")
                 .arg(QFileInfo(absolute).fileName())
                 .arg(resolved.size() + dbLayers.size()),
             EventKind::Success);
    for (const QString &warning : loaded.warnings)
        addEvent(warning, EventKind::Warning);
    if (!missing.isEmpty()) {
        for (const QString &item : std::as_const(missing))
            addEvent(tr("工程数据源不存在，已跳过：%1").arg(item), EventKind::Warning);
        QString text = tr("以下 %1 个数据源找不到，已跳过：\n").arg(missing.size());
        const int shown = qMin(int(missing.size()), 8);
        for (int i = 0; i < shown; ++i)
            text += QStringLiteral("\n%1").arg(missing.at(i));
        if (missing.size() > shown)
            text += tr("\n…另有 %1 个").arg(missing.size() - shown);
        text += tr("\n\n如果现在保存工程，这些条目会从工程文件里被移除。");
        showNotice(this, QMessageBox::Warning, tr("部分数据源缺失"), text);
    }
    setStatusText(tr("已打开工程：%1").arg(QFileInfo(absolute).completeBaseName()), QString());
    updateWindowTitle();

    if (loaded.project.layers.isEmpty()) {
        // 空工程也是合法状态，但"界面什么都没变"容易被当成打不开，说明清楚
        notifyInfo(tr("工程为空：「%1」里没有记录任何数据源。"
                      "如果要保存当前工作区，请用「文件 → 保存工程」。")
                       .arg(QFileInfo(absolute).fileName()));
    }

    // 数据库图层逐张重连（异步）；本地文件为空或已在内存里时也要主动收尾
    if (!m_pendingDbRestores.isEmpty())
        startNextDatabaseRestore();
    else if (paths.isEmpty() || !m_ctrl->filesLoading())
        finishProjectRestore();
    return true;
}

bool MainWindow::databaseTableFromLayer(const QString &projectPath,
                                        const osm::project::Layer &layer, const QString &password,
                                        DatabaseTable *table, QString *error)
{
    if (error)
        error->clear();
    if (!table) {
        if (error)
            *error = tr("内部错误：输出参数为空");
        return false;
    }
    if (!layer.isDatabase() || !layer.database.isValid()) {
        if (error)
            *error = tr("工程里的数据库图层信息不完整（缺少 provider 或表名）");
        return false;
    }

    DatabaseTable result;
    result.providerKey = layer.database.provider;
    result.host = layer.database.host;
    result.port = layer.database.port;
    result.database = layer.database.database;
    result.userName = layer.database.userName;
    result.password = password;
    result.schema = layer.database.schema;
    result.name = layer.database.table;
    result.geometryColumn = layer.database.geometryColumn;
    result.keyColumn = layer.database.keyColumn;
    result.crsAuthId = layer.database.crsAuthId;

    if (layer.database.isSqlite()) {
        // SQLite 没有密码，但库文件可能被删/被挪：路径按与 OSM 文件相同的规则定位
        QString attempted;
        result.path = osm::project::resolveLayerPath(projectPath, layer, &attempted);
        if (result.path.isEmpty()) {
            if (error)
                *error = tr("SQLite 文件找不到：%1").arg(attempted);
            return false;
        }
    }

    *table = result;
    return true;
}

bool MainWindow::promptDatabaseConnections(const QString &projectPath,
                                           const QVector<const osm::project::Layer *> &dbLayers,
                                           QHash<QString, QString> *passwords)
{
    if (passwords)
        passwords->clear();

    struct Group
    {
        QString key;
        QString title;
        QStringList tables;
        osm::project::DatabaseSource source;
    };
    QVector<Group> groups;
    for (const osm::project::Layer *entry : dbLayers) {
        const osm::project::DatabaseSource &source = entry->database;
        if (!source.needsPassword())   // SQLite 没有密码这回事
            continue;
        const QString tableName = source.schema.isEmpty()
                                      ? source.table
                                      : source.schema + QLatin1Char('.') + source.table;
        const QString key = databaseConnectionKey(source);

        Group *group = nullptr;
        for (Group &candidate : groups) {
            if (candidate.key == key) {
                group = &candidate;
                break;
            }
        }
        if (group) {
            group->tables.append(tableName);
            continue;
        }

        Group created;
        created.key = key;
        created.source = source;
        created.title = QStringLiteral("%1://%2:%3/%4")
                            .arg(source.provider,
                                 source.host.isEmpty() ? QStringLiteral("localhost") : source.host)
                            .arg(source.port)
                            .arg(source.database);
        created.tables.append(tableName);
        groups.append(created);
    }
    if (groups.isEmpty())
        return true;

    DatabaseConnectDialog dialog(QFileInfo(projectPath).fileName(), this);
    for (const Group &group : std::as_const(groups)) {
        DatabaseConnectionPrompt prompt;
        prompt.key = group.key;
        prompt.title = group.title;
        prompt.detail = tr("用户：%1    涉及 %2 个图层：%3")
                            .arg(group.source.userName.isEmpty() ? tr("（未指定）")
                                                                 : group.source.userName)
                            .arg(group.tables.size())
                            .arg(group.tables.join(QStringLiteral("、")));
        prompt.password = m_dbPasswords.value(group.key);   // 本次运行验证过的密码
        dialog.addConnection(prompt);
    }

    // 验证：每台库真连一次（用该库的第一张表）。连不上就停在对话框里，
    // 而不是把工程打开成「一堆空图层」。
    dialog.setValidator([this, projectPath, dbLayers](
                            const QVector<DatabaseConnectionPrompt> &list) -> QString {
        QHash<QString, QString> byKey;
        for (const DatabaseConnectionPrompt &item : list)
            byKey.insert(item.key, item.password);

        QSet<QString> checked;
        for (const osm::project::Layer *entry : dbLayers) {
            if (!entry->database.needsPassword())
                continue;
            const QString key = databaseConnectionKey(entry->database);
            if (checked.contains(key))
                continue;
            checked.insert(key);

            DatabaseTable table;
            QString error;
            if (!databaseTableFromLayer(projectPath, *entry, byKey.value(key), &table, &error))
                return error;

            QString connectError;
            const auto session = core::SqlSession::open(app::dataSourceUri(table), &connectError);
            if (!session) {
                return tr("连接 %1 失败：%2")
                    .arg(table.sourceText(),
                         connectError.isEmpty() ? tr("未知原因") : connectError);
            }
            session->close();
        }
        return QString();
    });

    if (dialog.exec() != QDialog::Accepted)
        return false;

    if (passwords) {
        for (const DatabaseConnectionPrompt &item : dialog.connections()) {
            passwords->insert(item.key, item.password);
            m_dbPasswords.insert(item.key, item.password);
        }
    }
    return true;
}

void MainWindow::startNextDatabaseRestore()
{
    m_dbRestoreRunning = false;
    if (m_dbRestoreIndex >= m_pendingDbRestores.size()) {
        finishProjectRestore();
        return;
    }

    const PendingDbLayer &pending = m_pendingDbRestores.at(m_dbRestoreIndex);
    if (!m_browserDock) {
        m_projectRestoreLost = true;
        m_dbRestoreErrors.append(tr("「%1」：数据源面板不可用").arg(pending.name));
        ++m_dbRestoreIndex;
        startNextDatabaseRestore();   // 队列长度就是图层数，递归深度很小
        return;
    }

    setStatusText(tr("正在连接数据库读取「%1」…").arg(pending.name), QStringLiteral("accent"));
    m_dbRestoreRequestId = m_browserDock->importTable(pending.table);
    if (m_dbRestoreRequestId == 0) {
        // Browser 拒绝了这次读取（同一张表正在读、表不可用…），别让队列等一个
        // 永远不会来的结果
        m_projectRestoreLost = true;
        m_dbRestoreErrors.append(tr("「%1」：无法开始读取").arg(pending.name));
        ++m_dbRestoreIndex;
        startNextDatabaseRestore();
        return;
    }
    m_dbRestoreRunning = true;
}

void MainWindow::cancelDatabaseRestore()
{
    if (m_dbRestoreRunning && m_dbRestoreRequestId != 0)
        m_ignoredDbRequests.insert(m_dbRestoreRequestId);
    m_pendingDbRestores.clear();
    m_dbRestoreIndex = 0;
    m_dbRestoreRunning = false;
    m_dbRestoreRequestId = 0;
    m_dbRestoreErrors.clear();
}

void MainWindow::finishProjectRestore()
{
    if (!m_projectRestorePending)
        return;
    if (m_dbRestoreRunning || m_dbRestoreIndex < m_pendingDbRestores.size())
        return;                       // 还有库表在连
    if (m_ctrl->filesLoading())
        return;                       // 等 filesLoadFinished 再收尾

    for (auto it = m_projectQualityOptions.cbegin(); it != m_projectQualityOptions.cend(); ++it) {
        const auto id = m_ctrl->fileLayerId(it.key());
        QString error;
        if (!id.isEmpty() && !m_ctrl->setLayerQualityOptions(id, it.value(), &error)) {
            m_projectRestoreLost = true;
            addEvent(tr("未恢复图层评分参数：%1（%2）").arg(it.key(), error), EventKind::Warning);
        }
    }
    m_projectQualityOptions.clear();

    const int restored = m_dbRestoreIndex;
    m_pendingDbRestores.clear();
    m_dbRestoreIndex = 0;

    m_projectRestorePending = false;
    m_projectDirty = m_projectRestoreLost;
    activateProjectLayer();
    updateWindowTitle();
    updateActionStates();

    if (!m_dbRestoreErrors.isEmpty()) {
        QString text = tr("以下数据库图层未能恢复：\n");
        const int shown = qMin(int(m_dbRestoreErrors.size()), 8);
        for (int i = 0; i < shown; ++i)
            text += QStringLiteral("\n%1").arg(m_dbRestoreErrors.at(i));
        if (m_dbRestoreErrors.size() > shown)
            text += tr("\n…另有 %1 个").arg(m_dbRestoreErrors.size() - shown);
        text += tr("\n\n可以在数据源面板里重新导入这些表；现在保存工程会移除失效条目。");
        for (const QString &item : std::as_const(m_dbRestoreErrors))
            addEvent(item, EventKind::Warning);
        showNotice(this, QMessageBox::Warning, tr("部分数据源未恢复"), text);
    } else if (restored > 0) {
        addEvent(tr("已恢复 %1 个数据库图层").arg(restored), EventKind::Success);
        setStatusText(tr("已打开工程：%1").arg(QFileInfo(m_projectPath).completeBaseName()),
                      QStringLiteral("green"));
    }
}

bool MainWindow::actSaveProject()
{
    if (m_projectPath.isEmpty())
        return actSaveProjectAs();
    return saveProjectTo(m_projectPath);
}

bool MainWindow::actSaveProjectAs()
{
    const QString dir = !m_projectPath.isEmpty()
                            ? QFileInfo(m_projectPath).absolutePath()
                            : (m_ctrl->filePath().isEmpty()
                                   ? QDir::homePath()
                                   : QFileInfo(m_ctrl->filePath()).absolutePath());
    const QString suggested = QDir(dir).filePath(tr("未命名") + osm::project::projectSuffix());
    QString path = QFileDialog::getSaveFileName(this, tr("工程另存为"), suggested,
                                                osm::project::projectFilter());
    if (path.isEmpty())
        return false;
    // 静态 getSaveFileName 不会按过滤器补扩展名，这里补上；
    // 否则会存出一个没有后缀、"双击也打不开"的文件
    if (!osm::project::isProjectPath(path))
        path += osm::project::projectSuffix();
    return saveProjectTo(path);
}

// 图层属性：把「这个图层是什么、怎么画」摊开给用户。对话框只负责编辑样式，
// 落库（AppController::setLayerStyle）与工程标记未保存都在这里完成。
void MainWindow::openLayerProperties(const QString &id)
{
    if (!m_ctrl->hasLayer(id))
        return;
    app::LayerPropertiesInput input;
    input.id = id;
    input.name = m_ctrl->layerDisplayName(id);
    input.featureCount = m_ctrl->layerFeatureCount(id);
    input.style = m_ctrl->layerStyle(id);
    input.crsAuthId = QStringLiteral("EPSG:4326");

    for (const auto &layer : m_ctrl->fileLayers()) {
        if (layer.id != id)
            continue;
        input.kindText = tr("OSM 文件");
        input.sourceText = layer.path;
        input.elements = layer.elements;
        input.scene = layer.scene;
        input.geometryType = tr("点 / 线 / 面（按 OSM 标签分类绘制）");
        if (layer.scene) {
            input.bounds = layer.scene->bounds;
            // 字段页：OSM 的「字段」就是标签键，按出现次数排序比按字母排更有用
            QList<QPair<qint64, QString>> keys;
            keys.reserve(layer.scene->tagKeyCounts.size());
            for (auto it = layer.scene->tagKeyCounts.cbegin();
                 it != layer.scene->tagKeyCounts.cend(); ++it)
                keys.append({ it.value(), it.key() });
            std::sort(keys.begin(), keys.end(), [](const auto &a, const auto &b) {
                return a.first != b.first ? a.first > b.first : a.second < b.second;
            });
            const int shown = qMin<int>(80, int(keys.size()));
            for (int i = 0; i < shown; ++i) {
                input.fieldNames << keys.at(i).second;
                input.fieldDetails << tr("标签键，出现 %1 次")
                                          .arg(QLocale().toString(keys.at(i).first));
            }
        }
        break;
    }
    if (input.kindText.isEmpty()) {
        for (const auto &layer : m_ctrl->vectorLayers()) {
            if (layer.id != id)
                continue;
            input.kindText = tr("数据库表");
            input.sourceText = layer.source;
            input.databaseText = layer.source;
            input.geometryType = layer.geometryType;
            if (!layer.crsAuthId.isEmpty())
                input.crsAuthId = layer.crsAuthId;
            input.scene = layer.scene;
            if (layer.scene)
                input.bounds = layer.scene->bounds;
            const QString geometry = layer.sourceTable.geometryColumn.isEmpty()
                                         ? QStringLiteral("geom") : layer.sourceTable.geometryColumn;
            input.fieldNames << geometry;
            input.fieldDetails << tr("几何列（只读快照；重新导入即可刷新）");
            if (!layer.sourceTable.keyColumn.isEmpty()) {
                input.fieldNames << layer.sourceTable.keyColumn;
                input.fieldDetails << tr("主键列");
            }
            break;
        }
    }

    app::LayerPropertiesDialog dialog(input, ThemeManager::instance().mode() == ThemeMode::Dark,
                                      this);
    connect(&dialog, &app::LayerPropertiesDialog::styleApplied, this,
            [this, id](const app::LayerStyle &style) {
                if (!m_ctrl->setLayerStyle(id, style))
                    return;
                addEvent(tr("图层「%1」的符号系统已更新").arg(m_ctrl->layerDisplayName(id)),
                         EventKind::Success);
                setStatusText(tr("图层样式已应用"), QStringLiteral("green"));
            });
    dialog.exec();
}

bool MainWindow::saveProjectTo(const QString &projectPath)
{
    if (m_ctrl->busy()) {
        setStatusText(tr("正在解析，请稍后再保存工程"), QStringLiteral("accent"));
        return false;
    }

    osm::project::Project project;
    project.applicationVersion = QCoreApplication::applicationVersion();
    for (const app::FileLayer &layer : m_ctrl->fileLayers()) {
        osm::project::Layer entry = osm::project::makeLayer(
            projectPath, layer.path, layer.visible,
            (layer.elements & 1) != 0, (layer.elements & 2) != 0, (layer.elements & 4) != 0);
        entry.qualityOptions = layer.qualityOptions;
        // 样式是显示配置，工程文件里只存这一份；没改过的图层不写，保持工程可读
        if (layer.style)
            entry.style = layer.style->toJson();
        // activeLayer 存的是写入后的 path 文本（可能是相对路径），读回时按同一
        // 字段比对，工程文件被整体搬走也不会错位
        if (layer.id == m_ctrl->activeLayerId())
            project.activeLayer = entry.path;
        project.layers.append(entry);
    }

    // 数据库图层：写连接参数与表名（不写密码），打开工程时再让用户补密码
    int dbWritten = 0;
    int dbSkipped = 0;
    for (const app::VectorLayer &layer : m_ctrl->vectorLayers()) {
        // 重投影结果是本次会话的内存图层：写进工程只会得到一份过期的坐标，
        // 也不该被算作「来源不明的数据库图层」
        if (layer.derived)
            continue;
        if (layer.sourceTable.providerKey.isEmpty()) {
            ++dbSkipped;   // 来源不明（例如旧版本导入的）：写进去也打不开
            continue;
        }
        osm::project::DatabaseSource source;
        source.provider = layer.sourceTable.providerKey;
        source.host = layer.sourceTable.host;
        source.port = layer.sourceTable.port;
        source.database = layer.sourceTable.database;
        source.userName = layer.sourceTable.userName;
        source.schema = layer.sourceTable.schema;
        source.table = layer.sourceTable.name;
        source.geometryColumn = layer.sourceTable.geometryColumn;
        source.keyColumn = layer.sourceTable.keyColumn;
        source.crsAuthId = layer.sourceTable.crsAuthId.isEmpty() ? layer.crsAuthId
                                                                 : layer.sourceTable.crsAuthId;
        osm::project::Layer entry = osm::project::makeDatabaseLayer(
            projectPath, source, layer.id, layer.sourceTable.path, layer.visible);
        if (layer.style)
            entry.style = layer.style->toJson();
        project.layers.append(entry);
        ++dbWritten;
    }

    QString error;
    if (!osm::project::write(projectPath, project, &error)) {
        showErrorNotice(tr("保存工程失败"), error);
        return false;
    }

    m_projectPath = QFileInfo(projectPath).absoluteFilePath();
    m_projectDirty = false;
    m_projectRestorePending = false;
    addRecentFile(m_projectPath);
    updateWindowTitle();

    QString message = tr("已保存工程：%1（%2 个图层数据源，%3）")
                          .arg(QFileInfo(m_projectPath).fileName())
                          .arg(project.layers.size())
                          .arg(formatBytes(QFileInfo(m_projectPath).size()));
    if (dbWritten > 0) {
        // 说清楚"写了什么、没写什么"：连接参数在，密码不在
        message += tr("；其中 %1 个数据库图层只存连接参数（密码不落盘，打开时再输入）")
                       .arg(dbWritten);
    }
    if (dbSkipped > 0) {
        message += tr("；%1 个数据库图层来源未知，未写入").arg(dbSkipped);
    }
    int unsaved = 0;
    for (const app::FileLayer &layer : m_ctrl->fileLayers())
        if (layer.unsaved)
            ++unsaved;
    if (unsaved > 0) {
        message += tr("；%1 个图层有未导出的编辑——工程文件只存路径，要素修改请用导出保存")
                       .arg(unsaved);
    }
    addEvent(message, EventKind::Success);
    setStatusText(tr("工程已保存：%1").arg(QFileInfo(m_projectPath).completeBaseName()),
                  QStringLiteral("green"));
    return true;
}

bool MainWindow::maybeSaveProject()
{
    // 只有"已经有一个工程文件"时才问：没存过工程的临时工作区不打扰用户
    if (m_projectPath.isEmpty() || !m_projectDirty)
        return true;

    QMessageBox box(this);
    box.setIcon(QMessageBox::Warning);
    box.setWindowTitle(tr("工程尚未保存"));
    box.setTextFormat(Qt::PlainText);
    box.setText(tr("工程「%1」的图层配置有改动尚未保存。\n\n"
                   "工程文件只记录图层与数据源路径，不含要素数据。")
                    .arg(QFileInfo(m_projectPath).completeBaseName()));
    QPushButton *save = box.addButton(tr("保存"), QMessageBox::AcceptRole);
    box.addButton(tr("不保存"), QMessageBox::DestructiveRole);
    QPushButton *cancel = box.addButton(tr("取消"), QMessageBox::RejectRole);
    box.setDefaultButton(save);
    box.setEscapeButton(cancel);
    box.exec();

    if (box.clickedButton() == cancel)
        return false;
    if (box.clickedButton() == save)
        return actSaveProject();
    return true;
}

void MainWindow::actRegisterProjectAssociation()
{
    if (app::isProjectAssociationRegistered()) {
        const bool unregister = askConfirm(
            this, tr("文件关联已就绪"),
            tr("双击 .osmwp 已经由本程序打开：\n%1\n\n要取消这个关联吗？")
                .arg(app::projectOpenCommand()),
            tr("取消关联"), tr("保持关联"));
        if (!unregister)
            return;
        QString error;
        if (!app::unregisterProjectAssociation(&error)) {
            showErrorNotice(tr("取消关联失败"), error);
            return;
        }
        addEvent(tr("已取消 .osmwp 文件关联"), EventKind::Info);
        setStatusText(tr("已取消文件关联"), QString());
        return;
    }

    const bool go = askConfirm(
        this, tr("注册文件关联"),
        tr("将把 .osmwp 工程文件关联到：\n%1\n\n"
           "只写当前用户（HKEY_CURRENT_USER\\Software\\Classes），不需要管理员权限，"
           "不影响其他用户；之后在资源管理器双击 .osmwp 就能打开本程序。")
            .arg(app::projectOpenCommand()),
        tr("注册"), tr("取消"));
    if (!go)
        return;

    QString error;
    if (!app::registerProjectAssociation(&error)) {
        showErrorNotice(tr("注册失败"), error);
        return;
    }
    addEvent(tr("已注册 .osmwp 文件关联 → %1").arg(app::projectOpenCommand()),
             EventKind::Success);
    setStatusText(tr("已注册 .osmwp 文件关联"), QStringLiteral("green"));
}

void MainWindow::actCloseFile()
{
    if (m_ctrl->filePath().isEmpty())
        return;
    if (!confirmDiscardEdits(m_ctrl->activeLayerId())) return;
    m_ctrl->removeFileLayer(m_ctrl->activeLayerId(), true);
    m_editorDock->finishSession();
    addEvent(tr("已关闭当前文件"), EventKind::Info);
    setStatusText(tr("就绪"), QString());
}

void MainWindow::actParse()
{
    if (m_ctrl->filePath().isEmpty()) {
        actOpenFile();
        return;
    }

    // 大文件先确认：解析会吃掉与文件同量级甚至更多的内存
    const qint64 size = m_ctrl->fileSizeBytes();
    if (size > kLargeFileConfirmBytes) {
        const bool go = askConfirm(this, tr("解析大文件"),
                                   tr("当前文件约 %1。\n解析过程需要一次性读入全部要素，"
                                      "内存占用会明显上升，耗时也可能达到数十秒。\n\n是否继续？")
                                       .arg(formatBytes(size)),
                                   tr("继续解析"), tr("取消"));
        if (!go) {
            addEvent(tr("已取消大文件解析"), EventKind::Warning);
            return;
        }
    }

    addEvent(tr("开始解析：%1").arg(m_ctrl->sourceFileName()), EventKind::Info);
    m_ctrl->parse();
}

void MainWindow::actCancel()
{
    if (!m_ctrl->busy())
        return;
    m_ctrl->cancel();
    addEvent(tr("已请求取消当前操作…"), EventKind::Warning);
}

void MainWindow::actExport(const QString &format)
{
    exportFileLayers({}, format);
}

void MainWindow::actExportLayer(const QString &layerId, const QString &format)
{
    // 规划中的格式交给功能目录弹说明；已实现的 GeoJSON/SQLite 直接走单图层导出
    const auto *spec = FeatureCatalog::find(format);
    if (format == QStringLiteral("job3.format.spec")
        || (spec && spec->status == FeatureStatus::Planned)) {
        triggerFeature(format);
        return;
    }
    for (const auto &layer : m_ctrl->fileLayers()) {
        if (layer.id == layerId) {
            exportFileLayers({ layerId }, format);
            return;
        }
    }
    actExportVectorLayerAs(layerId, format);
}

void MainWindow::exportFileLayers(const QStringList &layerIds, const QString &format)
{
    if (m_editorDock->hasPendingChanges()) {
        m_editorDock->show(); m_editorDock->raise();
        notifyWarning(tr("导出前请先在右侧编辑面板点击“应用到工作区”，表单里还有未应用的内容。"));
        return;
    }

    const bool singleLayer = !layerIds.isEmpty();
    QStringList sources;
    if (singleLayer) {
        for (const auto &layer : m_ctrl->fileLayers()) {
            if (layer.id != layerIds.first())
                continue;
            if (!layer.data || !layer.error.isEmpty()) {
                notifyInfo(tr("无法导出：文件图层尚未成功解析（%1）。请先按 F5 重新解析。")
                               .arg(layer.path));
                return;
            }
            sources.append(layer.path);
            break;
        }
        if (sources.isEmpty()) {
            notifyInfo(tr("无法导出：找不到该图层，请刷新图层列表后重试。"));
            return;
        }
    } else {
        const bool spatial = format.isEmpty() || format == QStringLiteral("osmnav")
                             || format == QStringLiteral("geojson")
                             || format == QStringLiteral("sqlite")
                             || format == QStringLiteral("postgis");
        sources = spatial ? m_ctrl->spatialExportSources() : m_ctrl->checkedExportFiles();
        if (sources.isEmpty()) {
            notifyInfo(tr("尚无数据：请先在左侧勾选需要导出的文件图层。"));
            return;
        }

        // 清洗/编辑过的图层如果没勾选，导出里就不会包含它——用户看到的仍是源文件
        // 的内容，很容易误判成「清洗没生效」。先讲清楚再动手
        const auto skipped = m_ctrl->unexportedModifiedLayers();
        if (!skipped.isEmpty()) {
            const bool go = askConfirm(
                this, tr("有修改未勾选"),
                tr("以下图层含工作区修改（编辑或自动清洗结果），但没有勾选，不会被导出：\n%1\n\n"
                   "这些修改仍保留在工作区，勾选后重新导出即可。\n"
                   "是否继续导出当前勾选的 %2 个图层？")
                    .arg(skipped.join(QLatin1Char('\n')))
                    .arg(sources.size()),
                tr("继续导出"), tr("回去勾选"));
            if (!go)
                return;
        }
    }

    const auto confirmLayers = [this, &layerIds](bool database, osm::io::SpatialTarget *target,
                                                 bool derived) {
        QStringList rows;
        for (const auto &layer : m_ctrl->fileLayers()) {
            const bool included = layerIds.isEmpty() ? layer.visible : layerIds.contains(layer.id);
            if (included)
                rows << tr("%1 · EPSG:4326 · %2")
                            .arg(QFileInfo(layer.path).fileName(),
                                 layer.editedData ? tr("已应用工作区修改") : tr("源数据"));
        }
        if (derived && layerIds.isEmpty())
            for (const auto &layer : m_ctrl->vectorLayers())
                if (layer.derived && layer.data && layer.visible)
                    rows << layer.name + " · " + layer.crsAuthId;
        const QString summary = rows.join('\n');
        if (!database)
            return askConfirm(this, tr("确认导出图层"),
                              summary + tr("\n输出坐标系 EPSG:4326"), tr("导出"), tr("取消"));
        bool ok = false;
        const auto crs = QInputDialog::getItem(this, tr("空间库输出坐标系"),
                                               summary + tr("\n统一输出坐标系"),
                                               { "EPSG:4326", "EPSG:3857" }, 0, false, &ok);
        if (ok)
            target->srid = crs == QLatin1String("EPSG:3857") ? 3857 : 4326;
        return ok;
    };

    if (format == QLatin1String("postgis")) {
        BrowserSettings settings;
        PostgresConnectionDialog dialog(settings, nullptr, this);
        if (dialog.exec() != QDialog::Accepted)
            return;
        bool ok = false;
        const auto schema = QInputDialog::getText(this, tr("导出到 PostGIS"),
            tr("新建 schema 名称（已存在时停止导出）"), QLineEdit::Normal,
            QStringLiteral("osm_export"), &ok).trimmed();
        if (!ok || schema.isEmpty())
            return;
        const auto profile = dialog.profile();
        osm::io::SpatialTarget target;
        target.kind = osm::io::SpatialTarget::Postgis;
        target.host = profile.host; target.port = profile.port; target.database = profile.database;
        target.user = profile.userName; target.password = dialog.password(); target.schema = schema;
        if (confirmLayers(true, &target, !singleLayer))
            m_ctrl->exportSpatial(target, layerIds);
        return;
    }

    const bool chooseInDialog = format.isEmpty();
    QString filter;
    QString defaultSuffix;
    QString caption;
    if (chooseInDialog) {
        filter = tr("OSMX 二进制中间格式 (*.osmx);;OSM XML (*.osm);;JSON 调试文件 (*.json);;");
        filter += tr("标准化导航数据 (*.osmnav);;GeoJSON (*.geojson);;空间 SQLite (*.sqlite)");
        defaultSuffix = QStringLiteral("osmx");
        caption = tr("导出解析结果");
    } else if (format == QLatin1String("geojson") || format == QLatin1String("sqlite")) {
        defaultSuffix = format;
        filter = format == QLatin1String("geojson") ? tr("GeoJSON (*.geojson)")
                                                    : tr("空间 SQLite (*.sqlite)");
        caption = format == QLatin1String("geojson") ? tr("导出为 GeoJSON")
                                                     : tr("导出为空间 SQLite");
    } else if (format == QLatin1String("osmnav")) {
        filter = tr("标准化导航数据 (*.osmnav)");
        defaultSuffix = QStringLiteral("osmnav");
        caption = tr("导出为标准化导航数据");
    } else if (format == QLatin1String("osm")) {
        filter = tr("OSM XML (*.osm)");
        defaultSuffix = QStringLiteral("osm");
        caption = tr("导出为 OSM XML");
    } else if (format == QLatin1String("json")) {
        filter = tr("JSON 调试文件 (*.json)");
        defaultSuffix = QStringLiteral("json");
        caption = tr("导出为 JSON");
    } else {
        filter = tr("OSMX 二进制中间格式 (*.osmx)");
        defaultSuffix = QStringLiteral("osmx");
        caption = tr("导出为 OSMX");
    }

    caption = singleLayer
                  ? tr("导出图层「%1」").arg(QFileInfo(sources.first()).fileName())
                  : tr("导出左侧勾选的 %1 个文件图层（合并为一个文件）").arg(sources.size());
    const QFileInfo source(sources.first());
    const QString suggested = source.absolutePath() + QLatin1Char('/')
                              + (sources.size() > 1 ? QStringLiteral("merged_layers")
                                                    : source.completeBaseName())
                              + QLatin1Char('.') + defaultSuffix;

    QString selectedFilter;
    QString path = QFileDialog::getSaveFileName(this, caption, suggested, filter,
                                                &selectedFilter);
    if (path.isEmpty())
        return;

    // 最终写哪种格式，以用户实际敲进去的后缀为准；没写后缀时退回过滤器，再退
    // 回默认格式。口径与 ExportWorker 一致——那边也是按输出文件后缀分派。
    QString suffix = QFileInfo(path).suffix().toLower();
    const bool known = (suffix == QLatin1String("geojson") || suffix == QLatin1String("sqlite")
                        || suffix == QLatin1String("osmx") || suffix == QLatin1String("json")
                        || suffix == QLatin1String("osmnav") || suffix == QLatin1String("osm"));
    if (!known) {
        if (selectedFilter.contains(QLatin1String("*.geojson")))
            suffix = QStringLiteral("geojson");
        else if (selectedFilter.contains(QLatin1String("*.sqlite")))
            suffix = QStringLiteral("sqlite");
        else if (selectedFilter.contains(QLatin1String("osmnav"), Qt::CaseInsensitive))
            suffix = QStringLiteral("osmnav");
        else if (selectedFilter.contains(QLatin1String("*.osm)"), Qt::CaseInsensitive))
            suffix = QStringLiteral("osm");
        else if (selectedFilter.contains(QLatin1String("json"), Qt::CaseInsensitive))
            suffix = QStringLiteral("json");
        else
            suffix = defaultSuffix;
    }
    if (!path.endsWith(QLatin1Char('.') + suffix, Qt::CaseInsensitive))
        path += QLatin1Char('.') + suffix;

    const QString formatName = suffix == QLatin1String("geojson") || suffix == QLatin1String("sqlite")
                                   ? suffix
                                   : suffix == QLatin1String("osmnav") ? tr("标准化导航数据 .osmnav")
                                   : suffix == QLatin1String("osm") ? tr("OSM XML")
                                   : suffix == QLatin1String("json") ? tr("JSON") : tr("OSMX");
    addEvent(singleLayer
                 ? tr("导出图层「%1」为 %2 → %3")
                       .arg(QFileInfo(sources.first()).fileName(), formatName,
                            QFileInfo(path).fileName())
                 : tr("导出左侧勾选的 %1 个完整文件图层，合并为 %2 → %3")
                       .arg(sources.size()).arg(formatName, QFileInfo(path).fileName()),
             EventKind::Info);

    if (singleLayer) {
        // 单图层导出：geojson/sqlite 也由 ExportWorker 按后缀处理
        m_ctrl->exportLayerTo(layerIds.first(), QUrl::fromLocalFile(path));
    } else if (suffix == QLatin1String("sqlite")) {
        osm::io::SpatialTarget target;
        target.kind = osm::io::SpatialTarget::Spatialite;
        target.path = path;
        if (confirmLayers(true, &target, true))
            m_ctrl->exportSpatial(target);
    } else if ((suffix != QLatin1String("geojson") && suffix != QLatin1String("osmnav"))
               || confirmLayers(false, nullptr, layerIds.isEmpty())) {
        m_ctrl->exportTo(QUrl::fromLocalFile(path));
    }
}

void MainWindow::actToggleTheme()
{
    ThemeManager::instance().toggle();
    const bool dark = ThemeManager::instance().effectiveMode() == ThemeMode::Dark;
    const QString message = dark ? tr("已切换到深色主题") : tr("已切换到浅色主题");
    addEvent(message, EventKind::Info);
    setStatusText(message, QString());
}

void MainWindow::actSetTheme(ThemeMode mode)
{
    ThemeManager::instance().setMode(mode);
    QString message;
    switch (mode) {
    case ThemeMode::System:
        message = ThemeManager::instance().effectiveMode() == ThemeMode::Dark
                      ? tr("已切换为跟随系统主题（当前深色）")
                      : tr("已切换为跟随系统主题（当前浅色）");
        break;
    case ThemeMode::Light:
        message = tr("已切换到浅色主题");
        break;
    case ThemeMode::Dark:
        message = tr("已切换到深色主题");
        break;
    }
    addEvent(message, EventKind::Info);
    setStatusText(message, QString());
}

void MainWindow::actZoomIn()
{
    m_canvas->zoomIn();
}

void MainWindow::actZoomOut()
{
    m_canvas->zoomOut();
}

void MainWindow::actZoomFit()
{
    const auto bounds = m_ctrl->workspaceBounds(true);
    if (bounds.valid)
        m_canvas->setBounds(bounds);
    else
        m_canvas->fitToBounds();
}

osm::Bounds MainWindow::defaultBlankEditBounds() const
{
    const osm::Bounds saved = loadDefaultEditBounds();
    if (saved.valid)
        return saved;
    // 旧配置或首次运行：按保存的中心 + 跨度（米）构造。
    const QSettings settings;
    const double lon = qBound(-180.0, settings.value(QStringLiteral("view/editCenterLon"), 116.3974).toDouble(), 180.0);
    const double lat = qBound(-90.0, settings.value(QStringLiteral("view/editCenterLat"), 39.9093).toDouble(), 90.0);
    const double span = qBound(10.0, settings.value(QStringLiteral("view/editSpanMeters"), 400.0).toDouble(), 200000.0);
    return MapCanvasWidget::extentAround(lon, lat, span);
}

void MainWindow::actGoToLocation()
{
    double lon = 116.3974;
    double lat = 39.9093;
    double span = 400.0;
    {
        const QSettings settings;
        lon = settings.value(QStringLiteral("view/editCenterLon"), lon).toDouble();
        lat = settings.value(QStringLiteral("view/editCenterLat"), lat).toDouble();
        span = settings.value(QStringLiteral("view/editSpanMeters"), span).toDouble();
    }
    if (m_canvas->hasBounds()) {
        const osm::Bounds current = m_canvas->viewBounds();
        lon = qBound(-180.0, (current.minLon + current.maxLon) * 0.5, 180.0);
        lat = qBound(-90.0, (current.minLat + current.maxLat) * 0.5, 90.0);
        const double cosLat = qMax(0.05, std::cos(qDegreesToRadians(lat)));
        const double widthMeters = (current.maxLon - current.minLon) * 111320.0 * cosLat;
        if (widthMeters > 0.0)
            span = qBound(10.0, widthMeters, 200000.0);
    }

    QDialog dialog(this);
    dialog.setWindowTitle(tr("定位到经纬度"));
    auto *form = new QFormLayout(&dialog);
    auto *lonBox = new QDoubleSpinBox(&dialog);
    lonBox->setObjectName(QStringLiteral("GoToLon"));
    lonBox->setRange(-180.0, 180.0);
    lonBox->setDecimals(6);
    lonBox->setValue(lon);
    auto *latBox = new QDoubleSpinBox(&dialog);
    latBox->setObjectName(QStringLiteral("GoToLat"));
    latBox->setRange(-90.0, 90.0);
    latBox->setDecimals(6);
    latBox->setValue(lat);
    auto *spanBox = new QDoubleSpinBox(&dialog);
    spanBox->setObjectName(QStringLiteral("GoToSpan"));
    spanBox->setRange(10.0, 200000.0);
    spanBox->setDecimals(0);
    spanBox->setSuffix(tr(" 米"));
    spanBox->setValue(span);
    form->addRow(tr("经度（WGS84）"), lonBox);
    form->addRow(tr("纬度（WGS84）"), latBox);
    form->addRow(tr("显示范围"), spanBox);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    form->addRow(buttons);
    if (dialog.exec() != QDialog::Accepted)
        return;

    const double targetLon = lonBox->value();
    const double targetLat = latBox->value();
    const double targetSpan = spanBox->value();
    saveDefaultEditBounds(MapCanvasWidget::extentAround(targetLon, targetLat, targetSpan));
    m_canvas->setViewExtent(targetLon, targetLat, targetSpan);
    addEvent(tr("已定位到经度 %1、纬度 %2（显示范围 %3 米）")
                 .arg(targetLon, 0, 'f', 6).arg(targetLat, 0, 'f', 6).arg(targetSpan, 0, 'f', 0),
             EventKind::Info);
    setStatusText(tr("地图已定位到 %1, %2").arg(targetLon, 0, 'f', 6).arg(targetLat, 0, 'f', 6),
                  QString());
}

void MainWindow::actTopology(const QString &which)
{
    // 三个菜单命令的差别只有「看哪一页」。检查本身三项一起算、结果缓存在控制器
    // 里，因此第二次点命令不会重新解析——这正是「解析一次、三项全算」的落点。
    osm::qa::IssueType type = osm::qa::IssueType::DanglingEdge;
    if (which == QLatin1String("isolated"))
        type = osm::qa::IssueType::IsolatedNode;
    else if (which == QLatin1String("duplicate"))
        type = osm::qa::IssueType::DuplicateNode;

    if (!m_ctrl->hasStats()) {
        notifyInfo(tr("尚无数据：请先打开并解析一个文件（F5），再运行拓扑检查。"));
        return;
    }

    m_topologyDock->show();
    m_topologyDock->raise();

    if (m_ctrl->hasTopologyReport()) {
        m_topologyDock->showIssueType(type);
        addEvent(tr("已切换到已有的拓扑检查结果（无需重新解析）"), EventKind::Info);
        return;
    }

    if (m_ctrl->busy())
        return;

    addEvent(tr("开始拓扑检查：%1（完整读取并一次算完三项）").arg(m_ctrl->sourceFileName()),
             EventKind::Info);
    setStatusText(tr("正在做拓扑检查…"), QString());
    m_ctrl->runTopology();
}

void MainWindow::actCoordinateTool(int kind)
{
    // 工具箱/菜单双击即运行：打开面板并直接弹出对应工具的对话框。
    // 基准面工具预选 GCJ02，投影工具预选 EPSG:3857；没有可重投影的图层时
    // 由 actReprojectLayer 给出提示。
    m_coordinateDock->show();
    m_coordinateDock->raise();
    actReprojectLayer(kind, kind == 1 ? QStringLiteral("EPSG:3857")
                                      : QStringLiteral("GCJ02"));
}

void MainWindow::actAllChecks()
{
    if (m_ctrl->busy()) return;
    m_allChecksDock->show(); m_allChecksDock->raise();
    m_ctrl->runAllChecks();
}

void MainWindow::actAutoClean()
{
    if (m_ctrl->busy())
        return;
    if (!m_ctrl->hasStats()) {
        notifyInfo(tr("尚无数据：请先打开并解析一个文件（F5），再执行自动清洗。"));
        return;
    }
    // 编辑器里有未提交的改动时先拦住：自动清洗会在工作区数据上再落一层修改，
    // 两者叠在一起，用户很难判断某个要素是谁改的
    if (!m_editorDock->canLeave())
        return;

    // 清洗会真实改写数据，动手前把「改什么、不改什么」讲清楚——尤其是「待确认
    // 的合法尽头路不动」这一条，否则用户会以为清洗漏了一半问题
    const bool accepted = askConfirm(
        this, tr("一键自动清洗"),
        tr("将对当前文件图层执行三类自动修复：\n"
           "· 删除孤立节点：无标签、也不被任何路径或关系引用\n"
           "· 合并重复节点：保留组内最小 ID，其余节点的标签与引用并入保留节点\n"
           "· 吸附悬挂端点：只处理周边确实还有其他道路、却没接上的「确认断链」\n\n"
           "以下情况按策略保持原样：「待确认」的合法尽头路、非道路路径（河流、围栏等）、\n"
           "桥梁/隧道/分层道路的端点。\n\n"
           "清洗结果写入工作区，源文件不会被修改；导出左侧勾选的文件即可保存。\n\n"
           "是否开始清洗？"),
        tr("开始清洗"), tr("取消"));
    if (!accepted)
        return;

    // 表单里可能正读着一个即将被清洗删掉的节点：先收掉会话，避免提交到
    // 一个已经不存在（或已被合并）的 ID 上
    m_editorDock->finishSession();
    addEvent(tr("开始一键自动清洗：%1").arg(m_ctrl->sourceFileName()), EventKind::Info);
    setStatusText(tr("正在自动清洗…"), QString());
    m_ctrl->runAutoClean();
}

void MainWindow::actAttributes(int type)
{
    if (m_ctrl->busy()) return;
    if (!m_ctrl->hasStats()) {
        notifyInfo(tr("尚无数据：请先选中并成功解析一个文件图层。")); return;
    }
    m_attributeRequestedType = type;
    m_attributeDock->showType(static_cast<osm::qa::AttributeType>(type));
    m_attributeDock->show(); m_attributeDock->raise();
    if (m_ctrl->attributeReport()) {
        m_attributeDock->setReport(m_ctrl->attributeReport(), m_ctrl->filePath(), m_ctrl->attributesElapsedMs());
        setStatusText(tr("已显示当前文件的属性分析结果（已缓存）"), QString()); return;
    }
    m_attributeDock->showRunning(m_ctrl->sourceFileName());
    addEvent(tr("开始道路属性分析：%1（完整读取后一次完成三项检查，不修改源文件）").arg(m_ctrl->sourceFileName()), EventKind::Info);
    m_ctrl->runAttributes();
}

void MainWindow::actExportIssues()
{
    const osm::qa::TopologyReport *report = m_ctrl->topologyReport();
    if (!report) {
        notifyInfo(tr("尚无检查结果：请先运行一次拓扑检查，再导出问题清单。"));
        return;
    }

    const QFileInfo source(m_ctrl->filePath());
    const QString base = source.completeBaseName().isEmpty() ? QStringLiteral("topology")
                                                             : source.completeBaseName();
    const QString suggested = source.absolutePath() + QLatin1Char('/') + base
                              + QStringLiteral("_topology.csv");
    const QString path = QFileDialog::getSaveFileName(
        this, tr("导出拓扑问题清单"), suggested, tr("CSV 文件 (*.csv);;所有文件 (*)"));
    if (path.isEmpty())
        return;

    // QSaveFile：写一半失败（磁盘满、目标被 Excel 锁住）不会留下半截文件，
    // 而这个清单正是作业要交的「数据质量报告」素材，半截的比没有更糟
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        showErrorNotice(tr("导出失败"),
                        tr("无法写入文件：%1\n%2").arg(path, file.errorString()));
        return;
    }

    QString error;
    if (!osm::qa::writeIssueCsv(*report, file, &error) || !file.commit()) {
        if (error.isEmpty())
            error = file.errorString();
        showErrorNotice(tr("导出失败"), error);
        return;
    }

    addEvent(tr("问题清单已导出：%1").arg(QFileInfo(path).fileName()), EventKind::Success);
    setStatusText(tr("问题清单已导出"), QString("green"));
    if (report->truncated) {
        addEvent(tr("注意：明细超过上限已截断，导出的清单不含全部问题（计数仍为全量）"),
                 EventKind::Warning);
    }
}

void MainWindow::actShowRoadmap()
{
    if (m_roadmapDock->isHidden())
        m_roadmapDock->show();
    m_roadmapDock->raise();
    addEvent(tr("已打开功能路线图面板"), EventKind::Info);
}

void MainWindow::actShowNavigationFormatInfo()
{
    const QString text = tr(
        "<p><b>标准化导航数据格式 .osmnav v1 已实现。</b></p>"
        "<p>文件由 256 字节定长头、元数据、路网记录、POI 记录、"
        "ID 偏移索引和名称倒排索引组成，坐标固定为 EPSG:4326、经度在前。</p>"
        "<p><b>桌面界面</b>：使用「文件 → 导出为 .osmnav（自定义导航格式）…」，"
        "或工具栏「导出…」选择 .osmnav。导出针对左侧勾选的文件图层，"
        "后台执行并支持取消。</p>"
        "<p><b>命令行</b>：<code>osm_cli input.osm --nav output.osmnav</code></p>"
        "<p><b>规范文档</b>：<code>docs/design/navigation-data-format.md</code><br>"
        "<b>核心实现</b>：<code>src/core/io/format/nav*.h/.cpp</code></p>");
    showNotice(this, QMessageBox::Information, tr("标准化导航数据格式"), text, true);
}

void MainWindow::actShowManual()
{
    if (!m_manualDialog)
        m_manualDialog = new UserManualDialog(this);
    m_manualDialog->show();
    m_manualDialog->raise();
    m_manualDialog->activateWindow();
    addEvent(tr("已打开使用说明（F1）"), EventKind::Info);
}

void MainWindow::actShowPluginManager()
{
    // 对话框自己读 PluginManager 的单例，不经过 MainWindow 转发：插件加载发生在
    // 窗口构造之前，这份数据本来就不属于窗口。
    PluginManagerDialog dialog(this);
    dialog.exec();
}

void MainWindow::actShowShortcuts()
{
    if (!m_shortcutsDialog)
        m_shortcutsDialog = new ShortcutsDialog(this);
    m_shortcutsDialog->show();
    m_shortcutsDialog->raise();
    m_shortcutsDialog->activateWindow();
    addEvent(tr("已打开快捷键一览（Ctrl+F1）"), EventKind::Info);
}

void MainWindow::actShowGuide()
{
    showGuideOverlay();
}

void MainWindow::showGuideOverlay()
{
    auto widgetForAction = [this](const QString &id) -> QWidget * {
        QAction *action = m_actions.value(id);
        if (!action)
            return nullptr;
        for (QToolBar *bar : m_toolbars) {
            if (!bar->isVisible())
                continue;
            if (QWidget *widget = bar->widgetForAction(action))
                return widget;
        }
        return nullptr;
    };

    const QVector<GuideStep> steps = {
        { tr("1. 打开 OSM 数据"),
          tr("点击工具栏的「打开…」或按 Ctrl+O，选择 .osm / .pbf / .osmx 文件；"
             "也可以把文件直接拖进窗口。多个文件会形成多个图层。"),
          widgetForAction(QStringLiteral("file.open")) },
        { tr("2. 管理文件图层"),
          tr("左侧「图层」面板列出已加载的文件；复选框控制显示，双击缩放到图层范围。"
             "右键图层可打开属性、导出或移除。"),
          m_layersDock },
        { tr("3. 查看解析结果"),
          tr("右侧「数据概览」显示节点/路径/关系计数与耗时；「标签分布」「解析信息」"
             "和底部「事件日志」可以继续查看细节。"),
          m_overviewDock },
        { tr("4. 使用工具箱"),
          tr("右侧工具箱按作业分组列出检查、清洗、坐标转换、批量处理等工具。"
             "双击条目直接运行；也可以在上方搜索框里按名称过滤。"),
          m_toolboxDock },
        { tr("5. 导出结果"),
          tr("点击「导出勾选图层…」把左侧勾选的文件导出为 OSMX / JSON / .osmnav；"
             "单个图层的 GeoJSON / SQLite / PostGIS 导出在图层右键菜单里。"),
          widgetForAction(QStringLiteral("file.export.choose")) },
        { tr("6. 随时获取帮助"),
          tr("按 F1 打开完整用户手册（可搜索），Ctrl+F1 查看快捷键，"
             "帮助菜单里还可以重播本引导或生成手册文件。"),
          menuBar() },
    };

    auto *overlay = new GuideOverlay(this, steps, this);
    connect(overlay, &GuideOverlay::finished, this, [this](bool showAgain) {
        QSettings().setValue(QStringLiteral("ux/guideAutoShow"), showAgain);
        addEvent(showAgain ? tr("操作引导已完成；下次启动仍会自动显示")
                           : tr("操作引导已完成；下次启动不再自动显示"),
                 EventKind::Info);
    });
    addEvent(tr("已打开操作引导"), EventKind::Info);
}

void MainWindow::actGenerateManual()
{
    const QString startDir = QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    const QString directory = QFileDialog::getExistingDirectory(
        this, tr("选择用户手册输出目录"), startDir);
    if (directory.isEmpty())
        return;

    const ManualExportResult result = UserManual::exportTo(directory);
    if (!result.ok()) {
        showErrorNotice(tr("生成用户手册失败"), result.error);
        return;
    }

    QStringList names;
    for (const QString &path : result.files)
        names.append(QFileInfo(path).fileName());
    const QString message = tr("用户手册已生成到 %1（%2）")
                                .arg(QDir::toNativeSeparators(directory),
                                     names.join(QStringLiteral("、")));
    addEvent(message, EventKind::Success);
    setStatusText(tr("用户手册已生成"), QStringLiteral("green"));
}

void MainWindow::actShowAbout()
{
    showNotice(this, QMessageBox::Information, tr("关于 OSM Workbench"),
               tr("<p><b>OSM Workbench</b> %1</p>"
                  "<p>一个 OpenStreetMap 数据处理工具：解析（XML / PBF / 自定义二进制中间格式）、"
                  "统计、数据清洗与质检、坐标转换与标准化导出。</p>"
                  "<p><b>构建信息</b><br/>"
                  "Qt 版本：%2<br/>"
                  "程序版本：%3</p>"
                  "<p>界面仿照 merkaartor 的经典桌面 GIS 布局：菜单栏 + 工具栏 + "
                  "可停靠面板 + 中央地图画布 + 状态栏。</p>")
                   .arg(QApplication::applicationVersion(),
                        QString::fromLatin1(qVersion()),
                        QStringLiteral("0.1")),
               true);
}

// ============================================================================
// 控制器信号响应
// ============================================================================

void MainWindow::onBusyChanged()
{
    m_allChecksDock->refresh();
    updateActionStates();
    if (m_ctrl->busy())
        setStatusText(m_ctrl->taskPhase().isEmpty() ? tr("正在处理…") : m_ctrl->taskPhase(), QString());
    onProgressChanged();
    if (!m_ctrl->busy())
        m_taskProgress->finishTask(tr("任务已结束"), m_ctrl->progress() == 100);
    updateWindowTitle();
}

void MainWindow::onProgressChanged()
{
    if (m_allChecksDock->isVisible()) m_allChecksDock->updateSummary();
    const int value = m_ctrl->progress();
    m_taskProgress->updateTask(m_ctrl->busy(), value, m_ctrl->taskPhase(), m_ctrl->sourceFileName());

    if (m_ctrl->busy())
        setStatusText(tr("%1… %2%").arg(m_ctrl->taskPhase().isEmpty() ? tr("正在处理") : m_ctrl->taskPhase()).arg(value), QString());
    else if (value == 100 && m_ctrl->hasStats())
        setStatusText(tr("解析完成"), QString());
}

void MainWindow::onFilePathChanged()
{
    updateActionStates();
    updateWindowTitle();

    const QString name = m_ctrl->sourceFileName();
    m_fileLabel->setText(name.isEmpty() ? QString() : name);
    m_fileLabel->setToolTip(m_ctrl->filePath());
}

void MainWindow::onStatsChanged()
{
    m_allChecksDock->refresh();
    refreshTopologyView();
    m_attributeDock->setReport(m_ctrl->attributeReport(), m_ctrl->filePath(), m_ctrl->attributesElapsedMs());
    updateActionStates();
}

void MainWindow::onBoundsChanged()
{
    onLayersChanged();
}

void MainWindow::onLayersChanged()
{
    m_canvas->setMapLayers(m_ctrl->visibleMapLayers());
    bool loaded = false;
    qint64 nodes = 0, ways = 0, relations = 0;
    for (const auto &file : m_ctrl->fileLayers()) {
        if (!file.data)
            continue;
        loaded = true;
        if (file.visible) {
            nodes += file.data->summaryNodeCount;
            ways += file.data->summaryWayCount;
            relations += file.data->summaryRelationCount;
        }
    }
    m_canvas->setDataSummary(loaded, nodes, ways, relations);
    osm::Bounds bounds = m_ctrl->workspaceBounds();
    if (bounds.valid) {
        // 记住最近一次有数据的地图中心：之后新建空白图层时从这里开始编辑。
        const QSettings settings;
        const double centerLon = (bounds.minLon + bounds.maxLon) * 0.5;
        const double centerLat = (bounds.minLat + bounds.maxLat) * 0.5;
        const double span = qBound(10.0, settings.value(QStringLiteral("view/editSpanMeters"), 400.0).toDouble(),
                                   200000.0);
        saveDefaultEditBounds(MapCanvasWidget::extentAround(centerLon, centerLat, span));
    } else {
        // 空白图层没有任何要素，算不出范围；OSM 恒为 WGS84 经纬度但没有范围信息，
        // 不给一个初始范围，画布就没有坐标换算，网格、缩放、定位与绘制全都不可用。
        bool anyLoaded = false;
        bool anyFeatures = false;
        for (const auto &file : m_ctrl->fileLayers()) {
            if (!file.data) continue;
            anyLoaded = true;
            if (file.data->summaryNodeCount + file.data->summaryWayCount
                    + file.data->summaryRelationCount > 0)
                anyFeatures = true;
        }
        if (anyLoaded && !anyFeatures)
            bounds = defaultBlankEditBounds();
    }
    const bool changed = bounds.valid != m_workspaceBounds.valid
        || bounds.minLat != m_workspaceBounds.minLat || bounds.maxLat != m_workspaceBounds.maxLat
        || bounds.minLon != m_workspaceBounds.minLon || bounds.maxLon != m_workspaceBounds.maxLon;
    if (changed) {
        m_workspaceBounds = bounds;
        if (bounds.valid)
            m_canvas->setBounds(bounds);
        else
            m_canvas->clearBounds();
    }
    refreshTopologyView();
    updateWindowTitle();
    updateActionStates();
}

void MainWindow::actReprojectLayer(int kind, const QString &preferredCrs)
{
    if (m_ctrl->busy()) {
        notifyInfo(tr("请稍候：有任务正在运行（解析/检查/清洗/导出/重投影），"
                      "结束后再重投影。"));
        return;
    }

    // 只列可用的文件图层；源坐标系由控制器按文件识别（OSM 规范上恒为 WGS84），
    // 识别不了（范围是米制值）的图层在对话框里直接禁用「确定」
    QVector<ReprojectDialog::LayerEntry> entries;
    for (const auto &layer : m_ctrl->fileLayers()) {
        if (!layer.error.isEmpty())
            continue;
        ReprojectDialog::LayerEntry entry;
        entry.id = layer.id;
        entry.label = QFileInfo(layer.path).fileName();
        if (layer.modified)
            entry.label += tr("（含工作区修改）");
        entry.sourceDatum = m_ctrl->detectLayerDatum(layer.id, &entry.sourceText);
        entries.append(entry);
    }
    if (entries.isEmpty()) {
        notifyInfo(tr("没有可重投影的图层：请先在左侧加载并解析 OSM 文件，再选择「重投影图层…」。"));
        return;
    }

    ReprojectDialog dialog(kind == 1 ? ReprojectDialog::Tool::Projection
                                     : ReprojectDialog::Tool::DatumConversion,
                           this);
    dialog.setLayers(entries);
    if (!preferredCrs.isEmpty())
        dialog.setPreferredTarget(preferredCrs);
    if (dialog.exec() != QDialog::Accepted)
        return;
    startReprojection(dialog.selectedLayerId(), dialog.targetCrsId());
}

void MainWindow::startReprojection(const QString &layerId, const QString &crsAuthId)
{
    if (m_ctrl->busy()) {
        notifyInfo(tr("请稍候：有任务正在运行（解析/检查/清洗/导出/重投影），"
                      "结束后再重投影。"));
        return;
    }
    if (layerId.isEmpty() || crsAuthId.isEmpty())
        return;

    m_coordinateDock->setReprojectBusy(true);
    addEvent(tr("开始重投影图层到 %1（后台换算全部要素，结果是内存图层，暂不写盘）")
                 .arg(core::crsDisplayName(crsAuthId)),
             EventKind::Info);
    setStatusText(tr("正在重投影图层…"), QString());
    m_ctrl->reprojectLayer(layerId, crsAuthId);
}

void MainWindow::onParseFinished()
{
    const QString name = m_ctrl->sourceFileName();
    addEvent(tr("解析完成：%1（节点 %2 / 路径 %3 / 关系 %4，耗时 %5）")
                 .arg(name, formatCount(m_ctrl->nodeCount()), formatCount(m_ctrl->wayCount()),
                      formatCount(m_ctrl->relationCount()),
                      formatElapsed(qint64(m_ctrl->lastElapsedMs()))),
             EventKind::Success);

    if (!m_ctrl->boundsValid()) {
        addEvent(tr("源文件未携带地理范围，地图画布保持空态（PBF 格式的常见情况）"),
                 EventKind::Warning);
    }

    // 解析成功是最需要看结果的时刻，把概览面板提到前台
    m_overviewDock->show();
    m_overviewDock->raise();
    setStatusText(tr("解析完成"), QString());
    updateActionStates();
}

void MainWindow::onParseFailed(const QString &message)
{
    updateActionStates();
    showErrorNotice(tr("解析失败"), message);
}

void MainWindow::onExportFinished(const QString &path, double elapsedMs, qint64 nodes,
                                  qint64 ways, qint64 relations, int workspaceLayers)
{
    // 把「实际写出去的是什么」讲清楚：节点/路径/关系数与数据来源都写进日志，
    // 用户拿它和清洗前的统计一对，就知道导出的是不是清洗后的数据
    const bool navigationExport = QFileInfo(path).suffix().compare(
        QLatin1String("osmnav"), Qt::CaseInsensitive) == 0;
    const QString kind = navigationExport ? tr("标准化导航数据 .osmnav，已生成路网、POI 与索引")
                                         : tr("完整数据");
    addEvent(tr("导出完成：%1（%2；源数据节点 %3 / 路径 %4 / 关系 %5，其中 %6 个图层取自"
                "工作区数据；耗时 %7）")
                 .arg(QFileInfo(path).fileName(), kind, formatCount(nodes), formatCount(ways),
                      formatCount(relations), QString::number(workspaceLayers),
                      formatElapsed(static_cast<qint64>(elapsedMs))),
             EventKind::Success);
    setStatusText(tr("导出完成"), QString());
    updateActionStates();

    // 清洗/编辑过的数据一旦导出过一次，用户很容易忘记它只存在于工作区；
    // 这里顺带说一句，避免把「源文件没变」误读成「清洗没生效」
    if (workspaceLayers > 0)
        addEvent(tr("导出的数据包含工作区内容（编辑或自动清洗结果），源文件未被修改。"),
                 EventKind::Info);
}

void MainWindow::onExportFailed(const QString &message)
{
    updateActionStates();
    showErrorNotice(tr("导出失败"), message);
}

void MainWindow::onReprojectProgress(int percent)
{
    m_coordinateDock->setReprojectProgress(percent);
}

void MainWindow::onReprojectFinished(const QString &layerId, const QString &name, qint64 nodes,
                                     qint64 ways, double elapsedMs, qint64 peakMemoryBytes)
{
    Q_UNUSED(layerId)
    m_coordinateDock->setReprojectFinished(name, nodes, ways, elapsedMs, peakMemoryBytes);

    const QString memory = peakMemoryBytes >= 0
                               ? tr("，峰值内存 %1 MB")
                                     .arg(QString::number(peakMemoryBytes / 1048576.0, 'f', 0))
                               : QString();
    addEvent(tr("重投影完成：%1（节点 %2 / 路径 %3，用时 %4%5）")
                 .arg(name, formatCount(nodes), formatCount(ways),
                      formatElapsed(static_cast<qint64>(elapsedMs)), memory),
             EventKind::Success);
    addEvent(tr("结果已作为完整内存图层加入左侧列表；需要保存时右键该图层选择「导出图层…」。"),
             EventKind::Info);
    setStatusText(tr("重投影完成，可导出图层"), QStringLiteral("green"));
    updateActionStates();
}

void MainWindow::onReprojectFailed(const QString &message)
{
    m_coordinateDock->setReprojectFailed(message);
    updateActionStates();
    showErrorNotice(tr("重投影未完成"), message);
}

void MainWindow::onVectorLayerExportProgress(int percent)
{
    Q_UNUSED(percent)
    setStatusText(tr("正在导出图层…"), QString());
}

void MainWindow::onVectorLayerExportFinished(const QString &path, qint64 nodes, qint64 ways,
                                             qint64 relations, double elapsedMs,
                                             qint64 peakMemoryBytes)
{
    const QString memory = peakMemoryBytes >= 0
                               ? tr("，峰值内存 %1 MB")
                                     .arg(QString::number(peakMemoryBytes / 1048576.0, 'f', 0))
                               : QString();
    addEvent(tr("图层已导出：%1（节点 %2 / 路径 %3 / 关系 %4，用时 %5%6）")
                 .arg(QFileInfo(path).fileName(), formatCount(nodes), formatCount(ways),
                      formatCount(relations), formatElapsed(static_cast<qint64>(elapsedMs)),
                      memory),
             EventKind::Success);
    setStatusText(tr("图层已导出"), QStringLiteral("green"));
    updateActionStates();
}

void MainWindow::onVectorLayerExportFailed(const QString &message)
{
    updateActionStates();
    showErrorNotice(tr("图层导出未完成"), message);
}

void MainWindow::actExportVectorLayer(const QString &layerId)
{
    actExportVectorLayerAs(layerId, QString());
}

void MainWindow::actExportVectorLayerAs(const QString &layerId, const QString &format)
{
    if (m_ctrl->busy()) {
        notifyInfo(tr("请稍候：有任务正在运行，结束后再导出。"));
        return;
    }
    const bool hasData = m_ctrl->vectorLayerHasData(layerId);
    if (!hasData) {
        notifyInfo(tr("无法导出：该图层没有可导出的内存数据。请重新执行一次「重投影图层…」。"));
        return;
    }

    const app::VectorLayer *layer = nullptr;
    for (const auto &candidate : m_ctrl->vectorLayers()) {
        if (candidate.id == layerId) {
            layer = &candidate;
            break;
        }
    }
    if (!layer)
        return;

    QString baseName = QFileInfo(layer->name).completeBaseName();
    if (baseName.isEmpty())
        baseName = QStringLiteral("layer");
    QString directory = QDir::homePath();
    for (const auto &file : m_ctrl->fileLayers()) {
        if (file.id == layer->sourceLayerId) {
            directory = QFileInfo(file.path).absolutePath();
            break;
        }
    }

    QString filter;
    QString defaultSuffix = QStringLiteral("csv");
    if (format == QLatin1String("osmx")) {
        filter = tr("OSMX 中间格式 (*.osmx)");
        defaultSuffix = QStringLiteral("osmx");
    } else if (format == QLatin1String("json")) {
        filter = tr("JSON 调试导出 (*.json)");
        defaultSuffix = QStringLiteral("json");
    } else {
        filter = tr("CSV 点表 (*.csv);;OSMX 中间格式 (*.osmx);;JSON 调试导出 (*.json);;所有文件 (*)");
    }
    const QString suggested = directory + QLatin1Char('/') + baseName
                              + QLatin1Char('.') + defaultSuffix;

    QString selectedFilter;
    const QString path = QFileDialog::getSaveFileName(
        this, tr("导出图层（%1）").arg(layer->crsAuthId), suggested, filter,
        &selectedFilter);
    if (path.isEmpty())
        return;

    QString finalPath = path;
    if (QFileInfo(finalPath).suffix().isEmpty()) {
        if (selectedFilter.contains(QStringLiteral("osmx")))
            finalPath += QStringLiteral(".osmx");
        else if (selectedFilter.contains(QStringLiteral("json")))
            finalPath += QStringLiteral(".json");
        else
            finalPath += QLatin1Char('.') + defaultSuffix;
    }

    addEvent(tr("开始导出图层：%1 → %2")
                 .arg(layer->name, QFileInfo(finalPath).fileName()),
             EventKind::Info);
    m_ctrl->exportVectorLayer(layerId, QUrl::fromLocalFile(finalPath));
}

void MainWindow::onTopologyFinished()
{
    m_allChecksDock->refresh();
    const osm::qa::TopologyReport *report = m_ctrl->topologyReport();
    if (!report)
        return;

    refreshTopologyView();
    m_topologyDock->show();
    m_topologyDock->raise();

    addEvent(tr("拓扑检查完成：悬挂边 %1（确认断链 %2）、孤立节点 %3、重复节点 %4 组，"
                "耗时 %5")
                 .arg(formatCount(report->danglingCount), formatCount(report->danglingConfirmedCount),
                      formatCount(report->isolatedCount),
                      formatCount(report->duplicateGroupCount),
                      formatElapsed(qint64(m_ctrl->topologyElapsedMs()))),
             EventKind::Success);
    addEvent(tr("画布已标注 %1 个问题点（每类最多 %2 个）")
                 .arg(formatCount(m_canvas->issueMarkerCount()))
                 .arg(kMarkerBudgetPerType),
             EventKind::Info);
    if (report->truncated) {
        addEvent(tr("问题明细超过保存上限已截断，面板中的列表不完整（计数仍为全量真实值）；"
                    "完整清单请用「导出清单…」或命令行的 --topology-csv"),
                 EventKind::Warning);
    }

    setStatusText(tr("拓扑检查完成"), QString("green"));
    updateActionStates();
}

void MainWindow::onAutoCleanFinished()
{
    const auto report = m_ctrl->cleanReport();
    if (!report)
        return;

    // 复检结果已在控制器里替换掉了旧报告，这里刷新即是「清洗后还剩什么」
    refreshTopologyView();
    // 属性分析与六项总览都是对清洗前的数据算的，控制器已作废它们
    m_allChecksDock->refresh();
    m_attributeDock->setReport(m_ctrl->attributeReport(), m_ctrl->filePath(),
                               m_ctrl->attributesElapsedMs());
    m_topologyDock->show();
    m_topologyDock->raise();

    addEvent(tr("自动清洗完成：删除孤立节点 %1、合并重复节点 %2、接上悬挂端点 %3（耗时 %4）")
                 .arg(formatCount(report->removedIsolatedNodes),
                      formatCount(report->mergedDuplicateNodes),
                      formatCount(report->snappedEndpoints),
                      formatElapsed(qint64(m_ctrl->cleanElapsedMs()))),
             EventKind::Success);
    if (report->truncated) {
        addEvent(tr("问题明细超过单次上限已截断，本次只处理了清单内的部分，"
                    "再运行一次可继续清洗"),
                 EventKind::Warning);
    }
    setStatusText(tr("自动清洗完成"), QString("green"));

    QString text = m_ctrl->cleanSummaryText().toHtmlEscaped();
    text.replace(QLatin1Char('\n'), QLatin1String("<br/>"));
    showNotice(this, QMessageBox::Information, tr("自动清洗完成"),
               tr("<p>%1</p>"
                  "<p>清洗结果已写入当前文件图层的工作区数据，<b>源文件未被修改</b>；"
                  "用「文件 → 导出…」导出左侧勾选的文件即可保存清洗结果。"
                  "右侧「拓扑检查」面板列出的是清洗之后仍然存在的问题。</p>")
                   .arg(text),
               true);
    updateActionStates();
}

void MainWindow::onAutoCleanFailed(const QString &message)
{
    updateActionStates();
    showErrorNotice(tr("自动清洗未完成"), message);
}

void MainWindow::refreshTopologyView()
{
    m_topologyDock->clear();
    m_canvas->clearIssueMarkers();
    const auto *topology = m_ctrl->topologyReport();
    if (topology)
        m_topologyDock->refresh();
    if (!m_ctrl->activeLayerVisible())
        return;

    using Kind = MapCanvasWidget::IssueKind;
    constexpr int kindCount = MapCanvasWidget::IssueKindCount;
    QVector<MapCanvasWidget::IssueMarker> markers;
    // 图例用的权威计数。画布只画前若干个点，图例必须报全量，否则面板上的
    // 24618 和图例上的 387 会同时存在，用户没法判断该信哪个。
    QVector<int> totals(kindCount, 0);
    const auto toInt = [](qint64 value) {
        return int(qMin<qint64>(value, std::numeric_limits<int>::max()));
    };
    bool hasTotals = false;

    if (topology) {
        // 悬挂边的确认/待确认共用 topology->dangling 这一份明细，所以预算要按
        // 「图例颜色」而不是按报告里的 type 切分。否则前 1000 条恰好都是确认
        // 断链时，待确认那一行会一直是 0。
        int drawn[2] = { 0, 0 };
        for (const auto &issue : topology->dangling) {
            const int slot = issue.confirmed ? 0 : 1;
            if (drawn[0] >= kMarkerBudgetPerType && drawn[1] >= kMarkerBudgetPerType)
                break;
            if (drawn[slot] >= kMarkerBudgetPerType)
                continue;
            ++drawn[slot];
            markers.append({ issue.lon, issue.lat,
                             issue.confirmed ? Kind::DanglingConfirmed
                                             : Kind::DanglingUnconfirmed });
        }
        const auto append = [&markers](const QVector<osm::qa::TopologyIssue> &issues,
                                       Kind kind) {
            const int count = qMin(int(issues.size()), kMarkerBudgetPerType);
            for (int i = 0; i < count; ++i)
                markers.append({ issues.at(i).lon, issues.at(i).lat, kind });
        };
        append(topology->isolated, Kind::IsolatedNode);
        append(topology->duplicates, Kind::DuplicateNode);

        totals[int(Kind::DanglingConfirmed)] = toInt(topology->danglingConfirmedCount);
        totals[int(Kind::DanglingUnconfirmed)] =
            toInt(topology->danglingCount - topology->danglingConfirmedCount);
        totals[int(Kind::IsolatedNode)] = toInt(topology->isolatedCount);
        totals[int(Kind::DuplicateNode)] = toInt(topology->duplicateGroupCount);
        hasTotals = true;

        if (!m_canvas->hasBounds() && topology->issuesBounds.valid)
            m_canvas->setBounds(topology->issuesBounds);
    }

    if (const auto attributes = m_ctrl->attributeReport()) {
        const auto appendAttributes = [&markers](const QVector<osm::qa::AttributeIssue> &issues,
                                                 Kind kind) {
            int added = 0;
            for (const auto &issue : issues) {
                if (!issue.locationValid || added >= kMarkerBudgetPerType)
                    continue;
                ++added;
                markers.append({issue.lon, issue.lat, kind});
            }
        };
        appendAttributes(attributes->details[0], Kind::MissingRoadName);
        appendAttributes(attributes->details[1], Kind::RoadClassSuggestion);
        appendAttributes(attributes->details[2], Kind::OnewayIssue);

        for (int i = 0; i < 3; ++i)
            totals[int(Kind::MissingRoadName) + i] = toInt(attributes->counts[i]);
        hasTotals = true;
    }
    m_canvas->setIssueMarkers(markers, hasTotals ? totals : QVector<int>());
}

void MainWindow::onTopologyFailed(const QString &message)
{
    updateActionStates();
    showErrorNotice(tr("拓扑检查失败"), message);
}

void MainWindow::onIssueActivated(double lon, double lat, const QString &label)
{
    // 画布没有地理范围时 focusOn() 会静默返回，此时必须告诉用户为什么没反应
    if (!m_canvas->hasBounds()) {
        addEvent(tr("无法定位 %1：当前数据没有地理范围").arg(label), EventKind::Warning);
        setStatusText(tr("画布无地理范围，无法定位"), QString("accent"));
        return;
    }
    m_canvas->focusOn(lon, lat, label);
    setStatusText(tr("已定位到 %1（%2, %3）")
                      .arg(label, QString::number(lat, 'f', 6), QString::number(lon, 'f', 6)),
                  QString());
}

void MainWindow::onThemeChanged()
{
    refreshIcons();
    // 状态文字的语义色取自主题；切换后按上次记录的语气重新着色。
    // 菜单里「主题（当前：…）」的文案在 aboutToShow 时刷新，此处不必处理。
    setStatusText(m_statusLabel->text(), m_statusLabel->property("statusTone").toString());
}

// ============================================================================
// 辅助
// ============================================================================

void MainWindow::openFileFromCommandLine(const QString &path)
{
    // 双击 .osmwp（文件关联）或 `osm_workbench xxx.osmwp` 走的都是这里：
    // 工程文件按「打开工程」处理，其余仍按数据源叠加成图层
    if (osm::project::isProjectPath(path)) {
        openProject(path);
        return;
    }
    loadFile(path);
}

void MainWindow::loadFile(const QString &path)
{
    loadFiles({path});
}

void MainWindow::loadFiles(const QStringList &paths)
{
    addFilesInternal(paths, true);
}

bool MainWindow::addFilesInternal(const QStringList &paths, bool confirmLargeFile)
{
    if (m_ctrl->busy())
        return false;
    QStringList valid;
    QStringList projectFiles;
    qint64 totalBytes = 0;
    for (const auto &path : paths) {
        // 工程文件不是数据源：混进图层列表会被当成 OSM 文件解析并报格式错误
        if (osm::project::isProjectPath(path)) {
            projectFiles.append(path);
            continue;
        }
        const QFileInfo info(path);
        if (!info.exists() || !info.isFile()) {
            notifyWarning(tr("无法打开文件（已跳过）：文件不存在或不是普通文件：%1").arg(path));
            continue;
        }
        valid.append(info.absoluteFilePath());
        totalBytes += info.size();
    }
    if (!projectFiles.isEmpty()) {
        notifyInfo(tr("「%1」是工程文件，不是数据源。请用「文件 → 打开工程…」打开它"
                      "（会按工程记录加载各数据源），或直接双击。")
                       .arg(QFileInfo(projectFiles.first()).fileName()));
    }
    if (valid.isEmpty())
        return false;
    if (confirmLargeFile && totalBytes > kLargeFileConfirmBytes && !askConfirm(
            this, tr("添加大文件图层"),
            tr("将添加 %1 个文件，共 %2。文件会逐个解析，地图几何会保留在内存中。\n是否继续？")
                .arg(valid.size()).arg(formatBytes(totalBytes)), tr("继续解析"), tr("取消")))
        return false;
    for (const auto &path : valid) {
        addRecentFile(path);
        addEvent(tr("添加文件图层：%1").arg(QFileInfo(path).fileName()), EventKind::Info);
    }
    const bool accepted = m_ctrl->addFiles(valid);
    if (accepted) {
        setStatusText(m_ctrl->busy() ? tr("正在逐个解析文件图层…")
                                     : tr("已选择文件图层"), QString());
    }
    return accepted;
}

void MainWindow::confirmBrowserFileDrop(const QString &path)
{
    if (m_ctrl->busy()) {
        setStatusText(tr("正在解析，请稍后再拖入文件"), QStringLiteral("accent"));
        return;
    }
    if (m_ctrl->editing()) {
        notifyWarning(tr("请先停止编辑，再添加其他文件。"));
        return;
    }

    const QFileInfo info(path);
    if (path.isEmpty() || !info.exists() || !info.isFile()
        || !isOsmMapFile(path)) {
        notifyInfo(tr("无法添加文件：文件不存在、不是普通文件或格式不受支持：%1").arg(path));
        return;
    }

    QString text = tr("将「%1」添加到图层并在地图上显示？").arg(info.fileName());
    if (info.size() > kBrowserDropLargeFileBytes) {
        text += tr("\n\n文件大小 %1，文件较大，解析可能需要较长时间。")
                    .arg(formatBytes(info.size()));
    }
    if (!askConfirm(this, tr("添加图层"), text, tr("添加并显示"), tr("取消")))
        return;

    if (!addFilesInternal({path}, false))
        return;

    const QString id = m_ctrl->fileLayerId(path);
    if (!id.isEmpty())
        m_ctrl->setFileLayerVisible(id, true);
}

void MainWindow::importDatabaseTable(const DatabaseTable &table, bool askFirst)
{
    if (m_ctrl->busy()) {
        setStatusText(tr("正在解析，请稍后再导入数据库图层"), QStringLiteral("accent"));
        return;
    }
    if (m_ctrl->editing()) {
        notifyInfo(tr("请先停止编辑，再导入数据库图层。"));
        return;
    }

    // 不支持的数据一律在这里拦下：原因、支持的坐标系和下一步都写清楚
    const QString reason = unsupportedTableReason(table);
    if (!reason.isEmpty()) {
        showErrorNotice(tr("不支持的数据"),
                        tr("「%1」无法作为图层显示。\n%2\n当前支持的坐标系：%3")
                            .arg(table.displayName(), reason, supportedCrsList()));
        return;
    }

    if (askFirst) {
        QString text = tr("将数据库表「%1」导入为图层并在地图上显示？").arg(table.displayName());
        text += QStringLiteral("\n\n") + tr("数据源：%1").arg(table.sourceText());
        if (!table.geometryColumn.isEmpty())
            text += QStringLiteral("\n")
                  + tr("几何列：%1（%2，SRID %3）")
                        .arg(table.geometryColumn, table.wkbTypeName, table.crsAuthId);
        text += QStringLiteral("\n\n")
              + tr("按主键分批读取全部要素，生成只读显示快照。");
        if (!askConfirm(this, tr("导入到图层"), text, tr("导入并显示"), tr("取消")))
            return;
    } else {
        setStatusText(tr("正在读取「%1」…").arg(table.displayName()), QStringLiteral("accent"));
    }

    if (m_browserDock)
        m_browserDock->importTable(table);
}

void MainWindow::onVectorLayerReady(const VectorLayerResult &result)
{
    // 打开工程时的恢复队列：结果要按保存时的显隐落位，且不能缩放画布
    // （否则多张表会互相打架），失败也只记一笔、继续恢复下一张。
    // 已取消的恢复请求：结果晚到了也直接丢弃，别塞进新打开的工作区
    if (result.requestId != 0 && m_ignoredDbRequests.remove(result.requestId))
        return;
    const bool restoring = m_dbRestoreRunning && m_dbRestoreRequestId != 0
                           && result.requestId == m_dbRestoreRequestId;
    if (restoring) {
        const PendingDbLayer pending =
            m_dbRestoreIndex < m_pendingDbRestores.size() ? m_pendingDbRestores.at(m_dbRestoreIndex)
                                                          : PendingDbLayer{};
        if (!result.ok()) {
            m_projectRestoreLost = true;
            const QString name = pending.name.isEmpty() ? result.displayName : pending.name;
            m_dbRestoreErrors.append(tr("「%1」：%2").arg(name, result.error));
        } else {
            VectorLayer layer;
            layer.id = result.layerId.isEmpty() ? pending.id : result.layerId;
            layer.name = result.displayName;
            layer.source = result.sourceText;
            layer.crsAuthId = result.crsAuthId;
            layer.geometryType = result.geometryTypeName;
            layer.featureCount = result.importedCount;
            layer.visible = pending.visible;
            layer.scene = result.scene;
            layer.sourceTable = result.table;
            layer.sessionPassword = result.sessionPassword;
            if (!pending.styleJson.isEmpty())
                layer.style = app::makeStylePtr(app::LayerStyle::fromJson(pending.styleJson));
            if (m_ctrl->addVectorLayer(layer)) {
                m_ctrl->setVectorLayerVisible(layer.id, pending.visible);
                addEvent(tr("已恢复数据库图层：%1（%2 个要素）")
                             .arg(layer.name, formatCount(result.importedCount)),
                         EventKind::Success);
            } else {
                m_projectRestoreLost = true;
                m_dbRestoreErrors.append(tr("「%1」：无法登记到图层列表").arg(layer.name));
            }
        }
        m_dbRestoreRunning = false;
        m_dbRestoreRequestId = 0;
        ++m_dbRestoreIndex;
        startNextDatabaseRestore();
        return;
    }

    if (!result.ok()) {
        showErrorNotice(tr("导入失败"), result.error);
        return;
    }

    VectorLayer layer;
    layer.id = result.layerId;
    layer.name = result.displayName;
    layer.source = result.sourceText;
    layer.crsAuthId = result.crsAuthId;
    layer.geometryType = result.geometryTypeName;
    layer.featureCount = result.importedCount;
    layer.visible = true;
    layer.scene = result.scene;
    layer.sourceTable = result.table;
    layer.sessionPassword = result.sessionPassword;
    if (!m_ctrl->addVectorLayer(layer)) {
        showErrorNotice(tr("导入失败"),
                        tr("无法把「%1」登记到图层列表。").arg(result.displayName));
        return;
    }

    addEvent(tr("已导入数据库图层：%1（%2 个要素）")
                 .arg(result.displayName, formatCount(result.importedCount)),
             EventKind::Success);
    if (!result.warning.isEmpty())
        addEvent(tr("%1：%2").arg(result.displayName, result.warning), EventKind::Warning);
    if (result.scene && result.scene->bounds.valid)
        m_canvas->setBounds(result.scene->bounds);
    setStatusText(tr("已导入 %1，共 %2 个要素")
                      .arg(result.displayName, formatCount(result.importedCount)),
                  QStringLiteral("green"));
}


void MainWindow::addEvent(const QString &message, EventKind kind)
{
    if (m_eventDock)
        m_eventDock->addEvent(message, kind);
}

void MainWindow::notifyInfo(const QString &message)
{
    addEvent(message, EventKind::Info);
    setStatusText(message, QString());
}

void MainWindow::notifyWarning(const QString &message)
{
    addEvent(message, EventKind::Warning);
    setStatusText(message, QStringLiteral("red"));
}

void MainWindow::showErrorNotice(const QString &title, const QString &message)
{
    addEvent(tr("%1：%2").arg(title, message), EventKind::Error);
    setStatusText(title, QStringLiteral("red"));

    QMessageBox box(this);
    box.setIcon(QMessageBox::Critical);
    box.setWindowTitle(title);
    box.setTextFormat(Qt::PlainText);
    box.setText(tr("%1\n\n建议：%2").arg(message, errorHint(message)));
    box.setInformativeText(tr("完整上下文可在事件日志中查看。"));
    QPushButton *logButton = box.addButton(tr("查看事件日志"), QMessageBox::ActionRole);
    box.addButton(tr("确定"), QMessageBox::AcceptRole);
    box.exec();
    if (box.clickedButton() == logButton && m_eventDock) {
        m_eventDock->show();
        m_eventDock->raise();
        m_eventDock->activateWindow();
    }
}

void MainWindow::setStatusText(const QString &text, const QString &colorName)
{
    m_statusLabel->setText(text);
    // 记住语义色：主题切换时要按同一个语义重新取值，而不是退回默认色
    m_statusLabel->setProperty("statusTone", colorName);

    const Theme &t = ThemeManager::instance().theme();
    QColor color;
    if (colorName == QLatin1String("green"))
        color = t.green;
    else if (colorName == QLatin1String("red"))
        color = t.red;
    else if (colorName == QLatin1String("accent"))
        color = t.accent;
    else if (colorName == QLatin1String("text1"))
        color = t.text1;
    else
        color = t.text2;
    if (!color.isValid())
        color = t.text1;

    QPalette p = m_statusLabel->palette();
    p.setColor(QPalette::WindowText, color);
    m_statusLabel->setPalette(p);

    // StatusDot 不是 QObject 的元对象子类（无 Q_OBJECT），不能用 qobject_cast
    static_cast<StatusDot *>(m_statusDot)->setState(
        m_ctrl->busy() ? t.accent
                       : (colorName == QLatin1String("red") ? t.red : t.text3),
        m_ctrl->busy());
}

void MainWindow::refreshPresetBar()
{
    if (!m_presetBar || !m_editorDock)
        return;
    m_presetBar->setEditingEnabled(m_ctrl->editing() && !m_ctrl->busy());
    const bool loaded = m_editorDock->hasFeature();
    m_presetBar->setFeatureLoaded(loaded);
    if (!loaded) {
        // 没有草稿：列表不按几何过滤，让用户先挑地物；挑完由 presetChosen
        // 把绘制工具切到该地物支持的几何。
        m_presetBar->setGeometry(-1, false);
        // 播种模板跟着属性栏走：属性栏是「无」时面板别再留着上一条地物，
        // 否则主按钮会按旧几何新建，画出用户没打算画的东西。
        m_editorDock->setPreset(preset::builtinCatalog().byId(m_presetBar->presetId()));
        return;
    }
    const int kind = m_editorDock->featureKind();
    const bool area = m_editorDock->featureIsArea();
    m_presetBar->setGeometry(kind, area);
    m_presetBar->syncFromTags(m_editorDock->tags(), kind, area);
}

void MainWindow::preparePresetForTool(int kind, bool area)
{
    if (!m_presetBar || !m_editorDock)
        return;
    // 属性栏会把「当前地物不支持这个几何」的情况处理成切到兜底地物，
    // 这里只需把最终选中的地物交给编辑面板当播种模板。
    m_presetBar->setGeometry(kind, area);
    m_editorDock->setPreset(preset::builtinCatalog().byId(m_presetBar->presetId()));
}

void MainWindow::startNewFeature()
{
    if (!m_presetBar || !m_editorDock)
        return;
    // 几何由属性栏里选的地物决定：水体本来就是面、河流本来就是线。原来那三个
    // 「新增节点/路线/区域」按钮是在替用户重复这个判断，还要求先点「取消」。
    const preset::Preset *preset = preset::builtinCatalog().byId(m_presetBar->presetId());
    int kind = 1;
    bool area = false;
    if (preset) {
        const bool point = (preset->geometry & preset::Point) != 0;
        const bool line = (preset->geometry & preset::Line) != 0;
        const bool hasArea = (preset->geometry & preset::Area) != 0;
        if (point && !line && !hasArea)
            kind = 0;
        else
            area = hasArea && !line; // 线面都能画的地物默认画线，需要面就切「区域」工具
    }
    startNewFeatureFor(kind, area);
}

void MainWindow::startNewFeatureFor(int kind, bool area)
{
    if (!m_presetBar || !m_editorDock)
        return;
    // setGeometry 同时负责「当前地物不支持这个几何就回落兜底地物」（河流要画面 →
    // 一般面），所以先设几何再取回最终地物，播种模板才不会跟实际几何对不上。
    m_presetBar->setGeometry(kind, area);
    m_editorDock->setPreset(preset::builtinCatalog().byId(m_presetBar->presetId()));
    m_editorDock->newFeature(kind, area);
    // 绘制工具只在「编辑已启用」时才允许切过去（防误画）。新建必然发生在编辑
    // 会话内，但这里不能假设别处已经把开关推到 true，否则工具静默留在箭头工具上。
    m_canvas->setEditingEnabled(m_ctrl->editing() && !m_ctrl->busy());
    m_canvas->setTool(kind == 0 ? MapCanvasWidget::Tool::Node
                                : area ? MapCanvasWidget::Tool::Area
                                       : MapCanvasWidget::Tool::Road);
    m_canvas->setFocus();
    updateActionStates();
}

// ---------------------------------------------------------------- 查找要素

void MainWindow::showFindBar()
{
    if (!m_searchBar)
        return;
    m_searchBar->showBar();
    if (m_findHits.isEmpty())
        m_searchBar->setMessage(tr("名称 / ID / 键=值，回车查找"));
}

void MainWindow::clearFindResults()
{
    m_findHits.clear();
    m_findIndex = -1;
}

void MainWindow::runFind(const QString &query)
{
    const QString text = query.trimmed();
    if (!m_searchBar)
        return;
    if (text.isEmpty()) {
        clearFindResults();
        m_searchBar->setMessage(tr("名称 / ID / 键=值，回车查找"));
        return;
    }

    // 表单里还有没应用的改动：跳走之后右侧面板会停在旧要素上，用户看着像「查找
    // 没生效」。这里只提示、不弹「是否放弃」对话框——查找不该逼人做一个破坏性决定。
    if (m_editorDock->hasPendingChanges()) {
        clearFindResults();
        m_searchBar->setMessage(tr("表单有未应用的内容，先应用或取消"));
        return;
    }

    const FileLayer *layer = activeFileLayer(*m_ctrl);
    if (!layer || !layer->scene) {
        clearFindResults();
        m_searchBar->setMessage(tr("当前图层没有可搜索的数据"));
        return;
    }

    const int limit = 500;
    QVector<FeatureHit> hits = searchFeatures(layer->id, layer->scene, text, limit);
    if (hits.isEmpty()) {
        clearFindResults();
        m_searchBar->setMessage(tr("未找到「%1」").arg(text));
        return;
    }

    m_findHits = hits;
    m_findIndex = -1;
    jumpToFindHit(0);
}

void MainWindow::navigateFind(int delta)
{
    if (m_findHits.isEmpty())
        return;
    jumpToFindHit(m_findIndex + delta);
}

void MainWindow::jumpToFindHit(int index)
{
    if (!m_searchBar || m_findHits.isEmpty())
        return;

    // 场景被重建（应用编辑、重投影、切换图层）之后，旧命中的下标对不上新场景，
    // 翻页会跳到不相干的要素上。命中里带着场景指针，比一下就知道结果还作不作数。
    // 放在这里做，是因为这是唯一会用到下标的地方，不必给每处数据变更都挂一个钩子。
    const FileLayer *layer = activeFileLayer(*m_ctrl);
    if (!layer || layer->scene != m_findHits.first().scene) {
        clearFindResults();
        m_searchBar->setMessage(tr("图层已更新，请重新查找"));
        return;
    }

    const int count = int(m_findHits.size());
    m_findIndex = ((index % count) + count) % count; // 取模：首尾循环，不卡在两端
    const FeatureHit &hit = m_findHits[m_findIndex];

    // 选中：编辑会话里右侧「编辑属性」会随之打开这条要素。非编辑状态下只高亮
    // 几何、不打开面板——面板本身只在编辑会话里工作，这是它既有的边界。
    m_canvas->selectFeature(hit.selection());

    // 节点没有面积、线可能是水平/垂直的（一维为 0），focusOnBounds 内部会退化到
    // 点定位语义，不会算出天文倍数。
    osm::Bounds bounds;
    bounds.valid = true;
    bounds.minLon = hit.bounds.left();
    bounds.maxLon = hit.bounds.right();
    bounds.minLat = hit.bounds.top();
    bounds.maxLat = hit.bounds.bottom();
    m_canvas->focusOnBounds(bounds, hit.displayName);

    m_searchBar->setResultInfo(m_findIndex, count,
                               count >= 500 ? tr("仅前 %1 条").arg(count) : QString());
    // 不抢焦点：焦点留在查找框里，才能接着改关键字或按「下一条」。
}

void MainWindow::updateActionStates()
{
    const bool busy = m_ctrl->busy();
    const bool hasFile = !m_ctrl->filePath().isEmpty();
    const bool hasStats = m_ctrl->hasStats();
    m_attributeDock->setWorkflowState(busy, hasStats);
    m_actions.value(QStringLiteral("file.export.choose"))->setText(tr("导出勾选图层…"));
    m_actions.value(QStringLiteral("file.export.osmx"))->setText(tr("导出勾选图层为 OSMX…"));
    m_actions.value(QStringLiteral("file.export.osm"))->setText(tr("导出勾选图层为 OSM XML…"));
    m_actions.value(QStringLiteral("file.export.json"))->setText(tr("导出勾选图层为 JSON…"));
    m_actions.value(QStringLiteral("file.export.normalized"))->setText(tr("导出为 .osmnav（自定义导航格式）…"));

    auto setEnabled = [this](const char *id, bool enabled) {
        if (QAction *action = m_actions.value(QString::fromLatin1(id)))
            action->setEnabled(enabled);
    };

    setEnabled("file.new", !busy);
    setEnabled("file.new.osm", !busy && !m_ctrl->editing());
    setEnabled("file.open", !busy && !m_ctrl->editing());
    setEnabled("file.open.navigation", !busy && !m_ctrl->editing());
    setEnabled("file.project.open", !busy && !m_ctrl->editing());
    setEnabled("file.project.save", !busy);
    setEnabled("file.project.saveas", !busy);
    setEnabled("file.close", !busy && hasFile);
    setEnabled("file.parse", !busy && hasFile && !m_ctrl->editing());
    setEnabled("file.cancel", busy);
    setEnabled("edit.session", !busy && hasStats);
    // 编辑动作的可用性：撤销/重做看历史深度，剪贴板类看「有没有选中当前图层的
    // 要素」与「剪贴板里有没有东西」；删除始终可用（没有选中时退回编辑面板）。
    const bool editReady = m_ctrl->editing() && !busy;
    const auto selected = m_canvas->selectedElement();
    const bool ownSelection = selected.valid() && selected.fileId == m_ctrl->activeLayerId();
    // 没有画布选择时，剪贴板类动作回退到编辑面板里读取过的要素
    int dockType = 0;
    const bool dockFeature = m_editorDock && m_editorDock->currentFeature(&dockType, nullptr) && dockType <= 1;
    const bool clipboardSource = (ownSelection && selected.layer <= 1) || dockFeature;
    setEnabled("edit.undo", editReady && m_ctrl->canUndo());
    setEnabled("edit.redo", editReady && m_ctrl->canRedo());
    setEnabled("edit.copy", editReady && clipboardSource);
    setEnabled("edit.cut", editReady && clipboardSource);
    setEnabled("edit.paste", editReady && m_ctrl->hasEditClipboard());
    setEnabled("edit.delete", editReady);
    if (auto *action=m_actions.value(QStringLiteral("edit.session"))) {
        action->setText(m_ctrl->editing()?tr("停止编辑"):tr("开始编辑")); action->setIconText(action->text());
    }
    m_canvas->setEditingEnabled(m_ctrl->editing()&&!busy);
    // Selecting another feature must not switch away from an active annotation tab.
    bool raiseInfo = !m_ctrl->editing();
    for (auto *dock : m_pluginDocks) {
        if (!dock->visibleRegion().isEmpty() && tabifiedDockWidgets(dock).contains(m_featureInfoDock)) {
            raiseInfo = false;
            break;
        }
    }
    m_featureInfoDock->setAutoRaiseEnabled(raiseInfo);
    const QStringList toolIds={QStringLiteral("tool.select"),QStringLiteral("tool.pan"),QStringLiteral("tool.zoomin"),QStringLiteral("tool.zoomout"),QStringLiteral("tool.node"),QStringLiteral("tool.road"),QStringLiteral("tool.area")};
    for (int i=0;i<toolIds.size();++i) {
        auto *action=m_actions.value(toolIds[i]);
        if (i >= 4) {
            const bool enabled = m_ctrl->editing() && !busy;
            action->setStatusTip(enabled ? action->toolTip()
                : busy ? tr("有后台任务正在运行，请等待任务完成。")
                       : tr("请先在可编辑的文件图层上开始编辑。"));
            action->setEnabled(enabled);
        }
        action->setChecked(int(m_canvas->tool())==i);
    }
    setEnabled("file.export.choose", !busy && !m_ctrl->spatialExportSources().isEmpty());
    setEnabled("job3.export.geojson", !busy && !m_ctrl->spatialExportSources().isEmpty());
    setEnabled("job3.export.sqlite", !busy && !m_ctrl->spatialExportSources().isEmpty());
    if (auto *action = m_actions.value(QStringLiteral("file.export.choose"))) {
        action->setToolTip(tr("导出左侧勾选的 %1 个完整文件图层；多个文件合并为一个。包含已应用的编辑；子项勾选仅控制地图显示。")
                               .arg(m_ctrl->checkedExportFiles().size()));
        action->setStatusTip(action->toolTip());
    }
    setEnabled("file.export.osmx", !busy && !m_ctrl->checkedExportFiles().isEmpty());
    if (auto *action = m_actions.value(QStringLiteral("file.export.osmx"))) {
        action->setToolTip(tr("导出左侧勾选的 %1 个完整文件图层；多个文件合并为一个。包含已应用的编辑；子项勾选仅控制地图显示。")
                               .arg(m_ctrl->checkedExportFiles().size()));
        action->setStatusTip(action->toolTip());
    }
    setEnabled("file.export.osm", !busy && !m_ctrl->checkedExportFiles().isEmpty());
    if (auto *action = m_actions.value(QStringLiteral("file.export.osm"))) {
        action->setToolTip(tr("把左侧勾选的 %1 个完整文件图层导出为 OSM XML 0.6（包含已应用的编辑）；多个文件会合并为一个。")
                               .arg(m_ctrl->checkedExportFiles().size()));
        action->setStatusTip(action->toolTip());
    }
    setEnabled("file.export.json", !busy && !m_ctrl->checkedExportFiles().isEmpty());
    if (auto *action = m_actions.value(QStringLiteral("file.export.json"))) {
        action->setToolTip(tr("导出左侧勾选的 %1 个完整文件图层；多个文件合并为一个。包含已应用的编辑；子项勾选仅控制地图显示。")
                               .arg(m_ctrl->checkedExportFiles().size()));
        action->setStatusTip(action->toolTip());
    }
    setEnabled("file.export.normalized", !busy && !m_ctrl->spatialExportSources().isEmpty());
    if (auto *action = m_actions.value(QStringLiteral("file.export.normalized"))) {
        action->setToolTip(tr("按 .osmnav v1 导出左侧勾选的 %1 个文件图层，"
                              "生成路网、POI、ID 索引和名称索引。包含已应用的编辑与自动清洗结果。")
                               .arg(m_ctrl->checkedExportFiles().size()));
        action->setStatusTip(action->toolTip());
    }
    const auto setProcessingState = [this, busy](const char *id, bool hasInput, const QString &inputHint) {
        if (auto *action = m_actions.value(QString::fromLatin1(id))) {
            const bool enabled = !busy && hasInput;
            action->setStatusTip(enabled ? action->toolTip()
                : busy ? tr("有后台任务正在运行，请等待任务完成。") : inputHint);
            action->setEnabled(enabled);
        }
    };
    for (const auto *id : {"job2.topology.dangling", "job2.topology.isolated", "job2.topology.duplicate",
                           "job2.allchecks", "job2.clean.auto", "job2.quality.score", "job2.quality.dashboard",
                           "job2.attr.roadname", "job2.attr.roadclass", "job2.attr.oneway"}) {
        setProcessingState(id, hasStats, tr("请先打开并解析一个 OSM 文件图层。"));
    }
    setProcessingState("job4.batch.process", !m_ctrl->fileLayers().isEmpty(), tr("请先添加至少一个文件图层。"));
    setProcessingState("job4.compare.diff", true, {});
    // 规划中的功能始终可点（需求：按钮先摆出来，点击查看规划说明），
    // 因此这里不把 busy 状态传播给它们。
}

void MainWindow::updateWindowTitle()
{
    const QString name = m_ctrl->sourceFileName();
    QString title = tr("OSM Workbench");
    if (!m_projectPath.isEmpty()) {
        // 打开了工程就以工程为单位命名：它才是"用户以为自己打开的那个东西"
        title = tr("%1 — OSM Workbench").arg(QFileInfo(m_projectPath).completeBaseName());
        if (m_projectDirty)
            title += tr("（工程未保存）");
    } else if (!name.isEmpty()) {
        title = tr("%1 — OSM Workbench").arg(name);
    }
    if (m_ctrl->fileLayers().size() > 1)
        title += tr("（%1 个文件图层）").arg(m_ctrl->fileLayers().size());
    if (m_ctrl->hasUnsavedEdits()) title += QStringLiteral(" *");
    if (m_ctrl->editing()) title += tr("（编辑中）");
    if (m_ctrl->busy())
        title = tr("%1（处理中…）").arg(title);
    setWindowTitle(title);
}

void MainWindow::refreshIcons()
{
    const Theme &t = ThemeManager::instance().theme();
    m_toolboxDock->toggleViewAction()->setIcon(makeIcon(QStringLiteral("toolbox"), t.accent));
    const QList<QPair<QString, QString>> componentIcons = {
        {QStringLiteral("OverviewDock"), QStringLiteral("browser-table")},
        {QStringLiteral("QualityDashboardDock"), QStringLiteral("check")},
        {QStringLiteral("EditorDock"), QStringLiteral("node")},
        {QStringLiteral("AllChecksDock"), QStringLiteral("roadmap")}
    };
    for (const auto &entry : componentIcons)
        if (auto *action = findChild<QAction *>(QStringLiteral("OpenComponent_%1").arg(entry.first)))
            action->setIcon(makeIcon(entry.second, t.accent));
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        if (spec.iconKey.isEmpty())
            continue;
        QAction *action = m_actions.value(spec.id);
        if (!action)
            continue;
        // 规划中的功能用弱化色绘制，与可用功能在工具栏上一眼可辨
        const QColor color = spec.status == FeatureStatus::Planned ? t.text3 : t.text0;
        action->setIcon(makeIcon(spec.iconKey, color, 20));
    }
}

void MainWindow::addRecentFile(const QString &path)
{
    const QString absolute = QFileInfo(path).absoluteFilePath();
    m_recentFiles.removeAll(absolute);
    m_recentFiles.prepend(absolute);
    while (m_recentFiles.size() > kMaxRecentFiles)
        m_recentFiles.removeLast();
    rebuildRecentMenu();
}

void MainWindow::rebuildRecentMenu()
{
    if (!m_recentMenu)
        return;
    m_recentMenu->clear();

    if (m_recentFiles.isEmpty()) {
        QAction *empty = m_recentMenu->addAction(tr("（暂无记录）"));
        empty->setEnabled(false);
        return;
    }

    for (const QString &path : std::as_const(m_recentFiles)) {
        const QFileInfo info(path);
        auto *action = m_recentMenu->addAction(info.fileName());
        action->setToolTip(path);
        action->setStatusTip(path);
        // 最近列表里两种东西混在一起：工程（.osmwp）要整体打开，数据文件是加图层
        connect(action, &QAction::triggered, this, [this, path] {
            if (osm::project::isProjectPath(path))
                openProject(path);
            else
                loadFile(path);
        });
    }
    m_recentMenu->addSeparator();
    QAction *clear = m_recentMenu->addAction(tr("清除最近记录"));
    connect(clear, &QAction::triggered, this, [this] {
        m_recentFiles.clear();
        rebuildRecentMenu();
    });
}

void MainWindow::openRecentFile()
{
    auto *action = qobject_cast<QAction *>(sender());
    if (!action)
        return;
    const QString path = action->data().toString();
    if (!path.isEmpty())
        loadFile(path);
}

void MainWindow::arrangeComponentDocks()
{
    setTabPosition(Qt::AllDockWidgetAreas, QTabWidget::North);
    setCorner(Qt::BottomLeftCorner, Qt::LeftDockWidgetArea);
    setCorner(Qt::BottomRightCorner, Qt::RightDockWidgetArea);
    const QList<QDockWidget *> docks = {m_browserDock, m_layersDock, m_overviewDock, m_tagsDock,
        m_topologyDock, m_propertiesDock, m_eventDock, m_featureInfoDock, m_editorDock,
        m_attributeDock, m_allChecksDock, m_qualityDashboardDock, m_roadmapDock, m_toolboxDock,
        m_coordinateDock};
    for (auto *dock : docks + m_pluginDocks) {
        dock->hide();
        dock->setFloating(false);
        removeDockWidget(dock);
        dock->setAllowedAreas(Qt::AllDockWidgetAreas);
    }

    // ---- 左侧：文件浏览 + 图层列表 ----
    addDockWidget(Qt::LeftDockWidgetArea, m_layersDock);
    addDockWidget(Qt::LeftDockWidgetArea, m_browserDock);
    tabifyDockWidget(m_layersDock, m_browserDock);
    m_layersDock->setMinimumWidth(200);
    m_layersDock->show();
    m_browserDock->show();
    m_layersDock->raise();

    // ---- 右侧：五个顶部组件统一停靠 ------------------------------------
    // 注意每个 dock 必须先 addDockWidget 再加入标签组，否则 Qt 会把它当成
    // 没有父窗口的浮窗（曾导致左上角多出一个窗口）。
    addDockWidget(Qt::RightDockWidgetArea, m_toolboxDock);
    addDockWidget(Qt::RightDockWidgetArea, m_coordinateDock);
    addDockWidget(Qt::RightDockWidgetArea, m_roadmapDock);
    tabifyDockWidget(m_toolboxDock, m_coordinateDock);
    tabifyDockWidget(m_toolboxDock, m_roadmapDock);
    for (auto *dock : m_pluginDocks) {
        addDockWidget(Qt::RightDockWidgetArea, dock);
        tabifyDockWidget(m_toolboxDock, dock);
        dock->hide();
    }

    addDockWidget(Qt::RightDockWidgetArea, m_overviewDock);
    splitDockWidget(m_toolboxDock, m_overviewDock, Qt::Vertical);
    m_overviewDock->setMinimumWidth(240);

    addDockWidget(Qt::RightDockWidgetArea, m_tagsDock);
    addDockWidget(Qt::RightDockWidgetArea, m_propertiesDock);
    addDockWidget(Qt::RightDockWidgetArea, m_featureInfoDock);
    tabifyDockWidget(m_overviewDock, m_tagsDock);
    tabifyDockWidget(m_overviewDock, m_propertiesDock);
    tabifyDockWidget(m_overviewDock, m_featureInfoDock);

    addDockWidget(Qt::RightDockWidgetArea, m_qualityDashboardDock);
    splitDockWidget(m_overviewDock, m_qualityDashboardDock, Qt::Vertical);
    addDockWidget(Qt::RightDockWidgetArea, m_editorDock);
    addDockWidget(Qt::RightDockWidgetArea, m_allChecksDock);
    tabifyDockWidget(m_qualityDashboardDock, m_editorDock);
    tabifyDockWidget(m_qualityDashboardDock, m_allChecksDock);

    m_toolboxDock->show();
    m_toolboxDock->raise();
    m_overviewDock->show();
    m_overviewDock->raise();
    for (QDockWidget *dock : { static_cast<QDockWidget *>(m_coordinateDock),
                               static_cast<QDockWidget *>(m_roadmapDock),
                               static_cast<QDockWidget *>(m_tagsDock),
                               static_cast<QDockWidget *>(m_propertiesDock),
                               static_cast<QDockWidget *>(m_featureInfoDock),
                               static_cast<QDockWidget *>(m_qualityDashboardDock),
                               static_cast<QDockWidget *>(m_editorDock),
                               static_cast<QDockWidget *>(m_allChecksDock) })
        dock->hide();

    // ---- 底部：问题/结果明细托盘 ----
    addDockWidget(Qt::BottomDockWidgetArea, m_topologyDock);
    addDockWidget(Qt::BottomDockWidgetArea, m_attributeDock);
    addDockWidget(Qt::BottomDockWidgetArea, m_eventDock);
    tabifyDockWidget(m_topologyDock, m_attributeDock);
    tabifyDockWidget(m_topologyDock, m_eventDock);
    for (QDockWidget *dock : { static_cast<QDockWidget *>(m_topologyDock),
                               static_cast<QDockWidget *>(m_attributeDock),
                               static_cast<QDockWidget *>(m_eventDock) })
        dock->hide();
}

void MainWindow::resetLayout()
{
    arrangeComponentDocks();
    for (auto *bar : std::as_const(m_toolbars)) {
        addToolBar(Qt::TopToolBarArea, bar);
        bar->show();
    }
    applyDefaultDockSizes();
    m_canvas->fitToBounds();
    addEvent(tr("已恢复工具箱与独立组件布局"), EventKind::Info);
}

void MainWindow::toggleFullScreen()
{
    if (isFullScreen())
        showNormal();
    else
        showFullScreen();
}

// ============================================================================
// 持久化
// ============================================================================

void MainWindow::readSettings()
{
    QSettings settings;

    // 主题：默认浅色（白底 + 钴蓝，与软件 logo 一致）
    const ThemeMode mode = themeModeFromString(settings.value(QStringLiteral("theme")).toString(),
                                               ThemeMode::Light);
    ThemeManager::instance().setMode(mode);

    m_recentFiles = settings.value(QStringLiteral("recentFiles")).toStringList();
    while (m_recentFiles.size() > kMaxRecentFiles)
        m_recentFiles.removeLast();
    rebuildRecentMenu();

    settings.beginGroup(QStringLiteral("MainWindow"));
    const QByteArray geometry = settings.value(QStringLiteral("geometry")).toByteArray();
    if (!geometry.isEmpty())
        restoreGeometry(geometry);
    const QByteArray state = settings.value(QStringLiteral("state")).toByteArray();
    if (!state.isEmpty()) {
        if (restoreState(state, kLayoutStateVersion)) {
            // 用户已有保存的布局，首次显示时就不要再用默认宽度覆盖它
            m_defaultDockSizesPending = false;
        } else {
            // 布局版本或 Qt 版本变化会导致恢复失败：保持默认布局即可，不是错误
            qInfo("窗口布局状态无法恢复，已使用默认布局");
        }
    }
    settings.endGroup();

    // 这里原本还有一段「把坐标转换面板收回工具箱」的补救代码，用于修复旧版本
    // 保存下来的浮窗布局。现在不再需要：buildDocks() 已经先 addDockWidget 再
    // tabify，而布局版本号递增会让那批旧布局直接失效。
    //
    // 删掉它不只是清理：在 restoreState() 之后重复 addDockWidget + tabifyDockWidget
    // 会踩到 Qt 的停靠内部，表现为启动时约 7/8 概率在 Qt6Widgets.dll 里访问违例
    // （崩溃点随布局状态而定，很难复现成固定栈）。保持停靠结构只在 buildDocks()
    // 建立一次，是更可靠的约束。
}

void MainWindow::writeSettings()
{
    QSettings settings;
    settings.setValue(QStringLiteral("theme"),
                      themeModeToString(ThemeManager::instance().mode()));
    settings.setValue(QStringLiteral("recentFiles"), m_recentFiles);

    settings.beginGroup(QStringLiteral("MainWindow"));
    settings.setValue(QStringLiteral("geometry"), saveGeometry());
    settings.setValue(QStringLiteral("state"), saveState(kLayoutStateVersion));
    settings.endGroup();
}

// ============================================================================
// 窗口事件
// ============================================================================

void MainWindow::showEvent(QShowEvent *event)
{
    QMainWindow::showEvent(event);
    if (m_defaultDockSizesPending) {
        m_defaultDockSizesPending = false;
        // 延到事件循环下一轮：showEvent 里窗口还没完成第一次布局，
        // 此时 resizeDocks() 的结果会被随后的尺寸分配冲掉。
        QTimer::singleShot(0, this, &MainWindow::applyDefaultDockSizes);
    }

    // 首次显示自动播放操作引导。设置项 ux/guideAutoShow 默认为 true；
    // 测试/自动化可用 OSM_WB_NO_GUIDE=1 关闭。只在本窗口生命周期内调度一次。
    if (m_guideShown)
        return;
    m_guideShown = true;
    QTimer::singleShot(700, this, [this] {
        if (qEnvironmentVariableIsSet("OSM_WB_NO_GUIDE"))
            return;
        if (!QSettings().value(QStringLiteral("ux/guideAutoShow"), true).toBool())
            return;
        showGuideOverlay();
    });
}

// 面板首选宽度。这只是「希望值」：实际宽度还会被各面板的 minimumWidth
// （地板）与窗口尺寸约束，两者配合才能既给出合理默认值，又允许用户拖动。
void MainWindow::applyDefaultDockSizes()
{
    resizeDocks({m_layersDock}, {260}, Qt::Horizontal);
    resizeDocks({m_toolboxDock}, {340}, Qt::Horizontal);
    resizeDocks({m_toolboxDock, m_overviewDock}, {300, 300}, Qt::Vertical);
    resizeDocks({m_topologyDock}, {250}, Qt::Vertical);
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (m_ctrl->busy()) {
        const bool quit = askConfirm(this, tr("仍有任务在进行"),
                                     tr("当前有解析或导出任务尚未完成。\n"
                                        "退出会中止该任务，确定要退出吗？"),
                                     tr("退出"), tr("继续等待"));
        if (!quit) {
            event->ignore();
            return;
        }
        m_ctrl->cancel();
    }
    if (!confirmDiscardEdits()) {event->ignore();return;}
    // 先问未导出的编辑，再问工程配置：前者是数据（丢了找不回来），后者只是配置
    if (!maybeSaveProject()) {event->ignore();return;}
    writeSettings();
    event->accept();
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent *event)
{
    QStringList paths;
    for (const auto &url : event->mimeData()->urls())
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    event->acceptProposedAction();

    // 拖入工程文件时按"打开工程"处理，且不再叠加同批拖入的数据文件：
    // 打开工程会清空工作区，先加进去的图层会立刻被替换掉，等于白解析一遍
    QStringList projects;
    QStringList dataFiles;
    for (const QString &path : std::as_const(paths)) {
        if (osm::project::isProjectPath(path))
            projects.append(path);
        else
            dataFiles.append(path);
    }
    if (!projects.isEmpty()) {
        if (projects.size() > 1)
            addEvent(tr("一次只能打开一个工程，已使用「%1」")
                         .arg(QFileInfo(projects.first()).fileName()),
                     EventKind::Warning);
        if (!dataFiles.isEmpty())
            addEvent(tr("拖放中同时包含工程文件，已忽略其余 %1 个数据文件").arg(dataFiles.size()),
                     EventKind::Warning);
        openProject(projects.first());
    } else {
        loadFiles(dataFiles);
    }
    show();
    raise();
    activateWindow();
}

} // namespace app
