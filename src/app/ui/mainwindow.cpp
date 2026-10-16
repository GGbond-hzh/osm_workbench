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

#include "appcontroller.h"
#include "algo/qa/topologycheck.h"
#include "ui/docks/eventlogdock.h"
#include "ui/docks/layersdock.h"
#include "ui/docks/overviewdock.h"
#include "ui/docks/propertiesdock.h"
#include "ui/docks/roadmapdock.h"
#include "ui/docks/tagdistributiondock.h"
#include "ui/docks/topologydock.h"
#include "ui/featurecatalog.h"
#include "ui/formatutils.h"
#include "ui/icons.h"
#include "ui/plannedfeaturedialog.h"
#include "ui/thememanager.h"
#include "ui/widgets/mapcanvaswidget.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QGuiApplication>
#include <QLabel>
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
#include <QStatusBar>
#include <QTimer>
#include <QToolBar>
#include <QUrl>

#include <utility>

namespace app {

namespace {

// 布局状态版本号：布局结构有破坏性变更时递增，可让旧设置自动失效
constexpr int kLayoutStateVersion = 1;
// 超过该体积的文件在解析前弹确认框（10 MB）
constexpr qint64 kLargeFileConfirmBytes = 10 * 1024 * 1024;

// 画布标注每类问题最多取多少个点。报告明细本身已有 20000 条的上限，但两万个
// 标注在省级范围下既画不动也看不清，所以按类型再各取一段（每类都是从 id 最小
// 的那批开始取，同一文件每次取到的是同一批点）。孤立节点与重复节点排在悬挂边
// 之后，若只给总上限，悬挂边一多就会把它们整类挤掉——图例上显示 0 而实际有
// 三千多组，那才是真的误导。
constexpr int kMarkerBudgetPerType = 2000;

// 窗口最小尺寸。由各部分的最小宽度反推：
//   左侧绘制工具栏 ~88 + 图层面板 200 + 中央画布 >=200 + 右侧面板 320 + 分隔条
// 这个值同时要能被停靠面板的 minimumWidth 容纳——窗口最小值小于面板最小值之和
// 时，QMainWindow 不会自动放大窗口，而是让面板溢出到窗口边框之外。
constexpr int kMinimumWidth = 900;
constexpr int kMinimumHeight = 560;

// 工具栏上需要在其「之前」插入分隔线的功能 id。
// 之所以写成显式清单而不是从 order 推导：工具栏分组是视觉决策，与功能目录的
// 排序权重不是一回事，混在一起会让目录里改个顺序就意外多出一条分隔线。
const QSet<QString> &toolbarSeparators()
{
    static const QSet<QString> kSet = {
        QStringLiteral("file.parse"),       // 文件操作 | 解析控制
        QStringLiteral("file.export.choose"), // 解析控制 | 导出
        QStringLiteral("view.resetlayout"), // 视图调整 | 布局重置
    };
    return kSet;
}

// 状态栏左侧的状态圆点：空闲灰、忙碌橙、成功绿、失败红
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

QString htmlEscape(const QString &text)
{
    return text.toHtmlEscaped();
}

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

MainWindow::MainWindow(AppController *ctrl, QWidget *parent)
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
    const int wantedWidth = qBound(kMinimumWidth, area.width() - 60, 1360);
    const int wantedHeight = qBound(kMinimumHeight, area.height() - 60, 860);
    resize(wantedWidth, wantedHeight);
    setMinimumSize(kMinimumWidth, kMinimumHeight);
    setDockNestingEnabled(true);
    setAcceptDrops(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowNestedDocks
                   | QMainWindow::AllowTabbedDocks);

    ThemeManager::instance(); // 确保单例先于任何控件建立

    buildActions();
    buildDocks();     // 先建面板：菜单里的「面板」子菜单要用到它们
    buildMenus();
    buildToolBars();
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
}

void MainWindow::buildMenus()
{
    QMenuBar *bar = menuBar();

    // ---------------- 文件 ----------------
    QMenu *fileMenu = bar->addMenu(tr("文件"));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.new")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.open")));
    m_recentMenu = fileMenu->addMenu(tr("最近打开"));
    rebuildRecentMenu();
    fileMenu->addSeparator();
    fileMenu->addAction(m_actions.value(QStringLiteral("file.parse")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.cancel")));
    fileMenu->addSeparator();
    fileMenu->addAction(m_actions.value(QStringLiteral("file.export.osmx")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.export.json")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.export.normalized")));
    fileMenu->addSeparator();
    fileMenu->addAction(m_actions.value(QStringLiteral("file.close")));
    fileMenu->addAction(m_actions.value(QStringLiteral("file.quit")));

    // ---------------- 编辑 ----------------
    QMenu *editMenu = bar->addMenu(tr("编辑"));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.undo")));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.redo")));
    editMenu->addSeparator();
    editMenu->addAction(m_actions.value(QStringLiteral("edit.delete")));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.selectall")));
    editMenu->addSeparator();
    editMenu->addAction(m_actions.value(QStringLiteral("edit.find")));
    editMenu->addAction(m_actions.value(QStringLiteral("edit.preferences")));

    // ---------------- 视图 ----------------
    QMenu *viewMenu = bar->addMenu(tr("视图"));

    QMenu *themeMenu = viewMenu->addMenu(tr("主题"));
    themeMenu->addAction(m_actions.value(QStringLiteral("view.theme.toggle")));
    connect(themeMenu, &QMenu::aboutToShow, this, [this, themeMenu] {
        const ThemeMode mode = ThemeManager::instance().mode();
        themeMenu->menuAction()->setText(mode == ThemeMode::Dark ? tr("主题（当前：深色）")
                                                                 : tr("主题（当前：浅色）"));
    });

    viewMenu->addSeparator();

    QMenu *toolbarMenu = viewMenu->addMenu(tr("工具栏"));
    for (auto it = m_toolbars.constBegin(); it != m_toolbars.constEnd(); ++it)
        toolbarMenu->addAction(it.value()->toggleViewAction());

    QMenu *dockMenu = viewMenu->addMenu(tr("面板"));
    const QStringList dockOrder = { QStringLiteral("LayersDock"), QStringLiteral("OverviewDock"),
                                    QStringLiteral("TagDistributionDock"),
                                    QStringLiteral("TopologyDock"),
                                    QStringLiteral("PropertiesDock"), QStringLiteral("EventLogDock"),
                                    QStringLiteral("RoadmapDock") };
    for (const QString &id : dockOrder) {
        if (QDockWidget *dock = m_docks.value(id))
            dockMenu->addAction(dock->toggleViewAction());
    }

    viewMenu->addSeparator();
    viewMenu->addAction(m_actions.value(QStringLiteral("view.zoomin")));
    viewMenu->addAction(m_actions.value(QStringLiteral("view.zoomout")));
    viewMenu->addAction(m_actions.value(QStringLiteral("view.zoomfit")));
    viewMenu->addAction(m_actions.value(QStringLiteral("view.fullscreen")));
    viewMenu->addSeparator();
    viewMenu->addAction(m_actions.value(QStringLiteral("view.resetlayout")));

    // ---------------- 工具（完全由功能目录驱动） ----------------
    // 选取规则：menuPath 含 "/" 的条目都归「工具」，子菜单名取第一段之后的部分。
    // 这里刻意不去和 tr("工具") 比较——功能目录用的是 FeatureCatalog 的翻译
    // 上下文，本类是 MainWindow 的，两者的译文可能不同；按「是否多级路径」
    // 判定则不依赖任何字面量。
    QMenu *toolsMenu = bar->addMenu(tr("工具"));
    QVector<QString> subOrder;
    QHash<QString, QVector<const FeatureSpec *>> grouped;

    for (const FeatureSpec &spec : FeatureCatalog::all()) {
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

    // ---------------- 窗口 ----------------
    QMenu *windowMenu = bar->addMenu(tr("窗口"));
    QMenu *windowDockMenu = windowMenu->addMenu(tr("面板"));
    for (const QString &id : dockOrder) {
        if (QDockWidget *dock = m_docks.value(id))
            windowDockMenu->addAction(dock->toggleViewAction());
    }
    windowMenu->addSeparator();
    windowMenu->addAction(m_actions.value(QStringLiteral("view.resetlayout")));

    // ---------------- 帮助 ----------------
    QMenu *helpMenu = bar->addMenu(tr("帮助"));
    helpMenu->addAction(m_actions.value(QStringLiteral("help.manual")));
    helpMenu->addAction(m_actions.value(QStringLiteral("help.roadmap")));
    helpMenu->addAction(m_actions.value(QStringLiteral("help.shortcuts")));
    helpMenu->addSeparator();
    helpMenu->addAction(m_actions.value(QStringLiteral("help.about")));
}

void MainWindow::buildToolBars()
{
    struct GroupDef {
        const char *key;
        QString title;
        Qt::ToolButtonStyle style;
        Qt::ToolBarArea area;
    };
    // 绘制工具放左侧竖排（仿 merkaartor 的左侧工具箱）。放在顶部一行会与
    // 文件/视图工具栏争宽度，四个带文字的按钮必然被挤进溢出菜单。
    const GroupDef groups[] = {
        { "file", tr("文件工具栏"), Qt::ToolButtonTextBesideIcon, Qt::TopToolBarArea },
        { "view", tr("视图工具栏"), Qt::ToolButtonIconOnly, Qt::TopToolBarArea },
        { "draw", tr("绘制工具栏"), Qt::ToolButtonTextUnderIcon, Qt::LeftToolBarArea },
    };

    for (const GroupDef &group : groups) {
        // 收集该分组的功能，保持功能目录中的原始顺序
        QVector<const FeatureSpec *> specs;
        for (const FeatureSpec &spec : FeatureCatalog::all()) {
            if (spec.toolbarGroup == QLatin1String(group.key))
                specs.append(&spec);
        }
        if (specs.isEmpty())
            continue;

        auto *toolBar = new QToolBar(group.title, this);
        // objectName 必须唯一且稳定：saveState()/restoreState() 依赖它
        toolBar->setObjectName(QStringLiteral("ToolBar_%1").arg(QLatin1String(group.key)));
        toolBar->setMovable(true);
        toolBar->setFloatable(true);
        toolBar->setIconSize(QSize(20, 20));
        toolBar->setToolButtonStyle(group.style);
        toolBar->setOrientation(group.area == Qt::LeftToolBarArea ? Qt::Vertical
                                                                  : Qt::Horizontal);
        addToolBar(group.area, toolBar);

        for (const FeatureSpec *spec : specs) {
            if (toolbarSeparators().contains(spec->id))
                toolBar->addSeparator();
            if (QAction *action = m_actions.value(spec->id))
                toolBar->addAction(action);
        }
        m_toolbars.insert(QLatin1String(group.key), toolBar);
    }
}

void MainWindow::buildDocks()
{
    // ---- 中央：地图画布 ----
    m_canvas = new MapCanvasWidget(this);
    setCentralWidget(m_canvas);

    // ---- 左侧：图层 ----
    m_layersDock = new LayersDock(m_ctrl, this);
    // 最小宽度是停靠面板宽度的「地板」：只靠 resizeDocks() 定宽并不可靠，
    // 窗口尺寸分配之后会被重新压缩，图层名会被省略成「节…」甚至全空。
    m_layersDock->setMinimumWidth(200);
    addDockWidget(Qt::LeftDockWidgetArea, m_layersDock);

    // ---- 右侧：概览 / 标签分布 / 解析信息 / 事件日志 / 功能路线图（标签页堆叠）----
    m_overviewDock = new OverviewDock(m_ctrl, this);
    m_tagsDock = new TagDistributionDock(m_ctrl, this);
    m_propertiesDock = new PropertiesDock(m_ctrl, this);
    m_eventDock = new EventLogDock(this);
    m_roadmapDock = new RoadmapDock(this);
    m_topologyDock = new TopologyDock(m_ctrl, this);

    // 右侧是 6 个面板堆叠成标签页，宽度不足时标签与内容都会省略号化。
    // 拓扑检查排在标签分布之后：作业2 的截图主角是它，但不该在一启动就顶掉
    // 概览面板——tabifyDockWidget 是追加，所以顺序即下面的调用顺序。
    m_overviewDock->setMinimumWidth(320);
    // 拓扑检查面板是五列表格（id / 端点 / 经度 / 纬度 / 判定），按定宽列算下来
    // 需要约 340 逻辑像素才不至于把末列挤出去；六个面板共享同一块停靠区，这块
    // 区的最小宽度取各面板的最大值，所以抬高它等于抬高整块区的地板。
    m_topologyDock->setMinimumWidth(340);
    addDockWidget(Qt::RightDockWidgetArea, m_overviewDock);
    tabifyDockWidget(m_overviewDock, m_tagsDock);
    tabifyDockWidget(m_tagsDock, m_topologyDock);
    tabifyDockWidget(m_topologyDock, m_propertiesDock);
    tabifyDockWidget(m_propertiesDock, m_eventDock);
    tabifyDockWidget(m_eventDock, m_roadmapDock);
    m_overviewDock->raise();
    m_roadmapDock->hide(); // 路线图按需由「帮助 → 功能路线图」唤出

    for (QDockWidget *dock : { static_cast<QDockWidget *>(m_layersDock),
                               static_cast<QDockWidget *>(m_overviewDock),
                               static_cast<QDockWidget *>(m_tagsDock),
                               static_cast<QDockWidget *>(m_topologyDock),
                               static_cast<QDockWidget *>(m_propertiesDock),
                               static_cast<QDockWidget *>(m_eventDock),
                               static_cast<QDockWidget *>(m_roadmapDock) }) {
        m_docks.insert(dock->objectName(), dock);
    }

    // 面板只负责展示与交互，动作（导出、定位）一律交给主窗口：文件对话框与
    // 事件日志都在这一层，面板重复实现一遍只会多出两份日志口径
    connect(m_topologyDock, &TopologyDock::exportRequested, this, &MainWindow::actExportIssues);
    connect(m_topologyDock, &TopologyDock::issueActivated, this,
            &MainWindow::onIssueActivated);

    // 图层开关转发给画布（画布记录状态，几何渲染接入后立即生效）
    connect(m_layersDock, &LayersDock::layerVisibilityChanged,
            m_canvas, &MapCanvasWidget::setLayerVisible);
    // 画布内部拖放与主窗口拖放走到同一个加载入口
    connect(m_canvas, &MapCanvasWidget::fileDropped, this, &MainWindow::loadFile);
    connect(m_canvas, &MapCanvasWidget::cursorMoved, this, [this](double lon, double lat) {
        Q_UNUSED(lon);
        Q_UNUSED(lat);
        // 经纬度已在画布左下角就地显示；此处预留状态栏联动
    });
}

void MainWindow::buildStatusBar()
{
    auto *dot = new StatusDot(this);
    m_statusDot = dot;

    m_statusLabel = new QLabel(tr("就绪"), this);

    m_progressBar = new QProgressBar(this);
    m_progressBar->setRange(0, 100);
    m_progressBar->setValue(0);
    m_progressBar->setFixedWidth(190);
    m_progressBar->setTextVisible(false);
    m_progressBar->setVisible(false);

    m_fileLabel = new QLabel(this);
    m_fileLabel->setTextInteractionFlags(Qt::TextSelectableByMouse);
    QFont mono = m_fileLabel->font();
    mono.setPointSizeF(qMax(6.0, mono.pointSizeF() * 0.95));
    m_fileLabel->setFont(mono);

    statusBar()->addWidget(m_statusDot);
    statusBar()->addWidget(m_statusLabel, 1);
    statusBar()->addWidget(m_progressBar);
    statusBar()->addPermanentWidget(m_fileLabel);

    setStatusText(tr("就绪"), QString());
}

void MainWindow::connectController()
{
    connect(m_ctrl, &AppController::busyChanged, this, &MainWindow::onBusyChanged);
    connect(m_ctrl, &AppController::progressChanged, this, &MainWindow::onProgressChanged);
    connect(m_ctrl, &AppController::filePathChanged, this, &MainWindow::onFilePathChanged);
    connect(m_ctrl, &AppController::statsChanged, this, &MainWindow::onStatsChanged);
    connect(m_ctrl, &AppController::boundsChanged, this, &MainWindow::onBoundsChanged);
    connect(m_ctrl, &AppController::parseFinished, this, &MainWindow::onParseFinished);
    connect(m_ctrl, &AppController::parseFailed, this, &MainWindow::onParseFailed);
    connect(m_ctrl, &AppController::exportFinished, this, &MainWindow::onExportFinished);
    connect(m_ctrl, &AppController::exportFailed, this, &MainWindow::onExportFailed);
    connect(m_ctrl, &AppController::topologyFinished, this, &MainWindow::onTopologyFinished);
    connect(m_ctrl, &AppController::topologyFailed, this, &MainWindow::onTopologyFailed);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, &MainWindow::onThemeChanged);
}

void MainWindow::registerHandlers()
{
    // 约定：功能目录中标为 Implemented 的条目必须在此登记处理器，
    //       triggerFeature() 找不到处理器时会打印 qWarning 以便及早发现漏登记。
    m_handlers = {
        { QStringLiteral("file.new"), [this] { actNewWorkspace(); } },
        { QStringLiteral("file.open"), [this] { actOpenFile(); } },
        { QStringLiteral("file.close"), [this] { actCloseFile(); } },
        { QStringLiteral("file.parse"), [this] { actParse(); } },
        { QStringLiteral("file.cancel"), [this] { actCancel(); } },
        { QStringLiteral("file.export.choose"),
          [this] { actExport(QString()); } },           // 空 = 格式在对话框里选
        { QStringLiteral("file.export.osmx"),
          [this] { actExport(QStringLiteral("osmx")); } },
        { QStringLiteral("file.export.json"),
          [this] { actExport(QStringLiteral("json")); } },
        { QStringLiteral("file.quit"), [this] { close(); } },
        { QStringLiteral("view.theme.toggle"), [this] { actToggleTheme(); } },
        { QStringLiteral("view.zoomin"), [this] { actZoomIn(); } },
        { QStringLiteral("view.zoomout"), [this] { actZoomOut(); } },
        { QStringLiteral("view.zoomfit"), [this] { actZoomFit(); } },
        { QStringLiteral("view.fullscreen"), [this] { toggleFullScreen(); } },
        { QStringLiteral("view.resetlayout"), [this] { resetLayout(); } },
        { QStringLiteral("job2.topology.dangling"),
          [this] { actTopology(QStringLiteral("dangling")); } },
        { QStringLiteral("job2.topology.isolated"),
          [this] { actTopology(QStringLiteral("isolated")); } },
        { QStringLiteral("job2.topology.duplicate"),
          [this] { actTopology(QStringLiteral("duplicate")); } },
        { QStringLiteral("help.manual"), [this] { actShowManual(); } },
        { QStringLiteral("help.roadmap"), [this] { actShowRoadmap(); } },
        { QStringLiteral("help.shortcuts"), [this] { actShowShortcuts(); } },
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
        } else {
            // 目录标了「已实现」却没有处理器——属于开发期疏漏，明确报出来
            qWarning("功能 %s 标记为已实现，但未在 registerHandlers() 中注册处理器",
                     qPrintable(id));
        }
        return;
    }

    PlannedFeatureDialog dialog(*spec, this);
    dialog.exec();
}

// ============================================================================
// 已实现功能的处理器
// ============================================================================

void MainWindow::actNewWorkspace()
{
    m_ctrl->clearFile();
    m_eventDock->clearEvents();
    addEvent(tr("已新建工作区"), EventKind::Info);
    setStatusText(tr("就绪"), QString());
    updateWindowTitle();
}

void MainWindow::actOpenFile()
{
    const QString current = m_ctrl->filePath();
    const QString startDir = current.isEmpty() ? QDir::homePath()
                                               : QFileInfo(current).absolutePath();
    const QString path = QFileDialog::getOpenFileName(
        this, tr("打开 OSM 文件"), startDir,
        tr("OSM 数据文件 (*.osm *.pbf *.osmx *.xml);;"
           "OSM XML (*.osm *.xml);;"
           "OSM PBF 二进制 (*.pbf);;"
           "OSMX 中间格式 (*.osmx);;"
           "所有文件 (*)"));
    if (!path.isEmpty())
        loadFile(path);
}

void MainWindow::actCloseFile()
{
    if (m_ctrl->filePath().isEmpty())
        return;
    m_ctrl->clearFile();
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
    if (!m_ctrl->hasStats()) {
        showNotice(this, QMessageBox::Information, tr("尚无数据"),
                   tr("请先解析一个文件，再导出解析结果。"));
        return;
    }

    // format 为空 = 「由用户在对话框里选」：工具栏的「导出…」走这条，过滤列表里
    // 同时给出两种格式，第一项是对话框默认选中的那个。非空 = 菜单里那两条
    // 「导出为 OSMX…」「导出为 JSON…」已经指定了格式。
    const bool chooseInDialog = format.isEmpty();

    QString filter;
    QString defaultSuffix;
    QString caption;
    if (chooseInDialog) {
        // 两个过滤器之间用 ';;' 分隔，第一项为默认项，默认后缀须与之保持一致
        filter = tr("OSMX 二进制中间格式 (*.osmx);;JSON 调试文件 (*.json)");
        defaultSuffix = QStringLiteral("osmx");
        caption = tr("导出解析结果");
    } else {
        const bool asJson = (format != QLatin1String("osmx"));
        filter = asJson ? tr("JSON 调试文件 (*.json)")
                        : tr("OSMX 二进制中间格式 (*.osmx)");
        defaultSuffix = asJson ? QStringLiteral("json") : QStringLiteral("osmx");
        caption = tr("导出为 %1").arg(asJson ? tr("JSON") : tr("OSMX"));
    }

    const QFileInfo source(m_ctrl->filePath());
    const QString suggested = source.absolutePath() + QLatin1Char('/')
                              + source.completeBaseName() + QLatin1Char('.') + defaultSuffix;

    QString selectedFilter;
    QString path = QFileDialog::getSaveFileName(this, caption, suggested, filter,
                                                &selectedFilter);
    if (path.isEmpty())
        return;

    // 最终写哪种格式，以用户实际敲进去的后缀为准；没写后缀（或写了个双方都不认的
    // 后缀）时，退回他在对话框里选中的过滤器，再退不回就用默认格式。口径必须与
    // ExportWorker 一致——那边也是纯按输出文件后缀分派（exportworker.cpp:108）。
    QString suffix = QFileInfo(path).suffix().toLower();
    const bool known = (suffix == QLatin1String("osmx") || suffix == QLatin1String("json"));
    if (!known) {
        suffix = selectedFilter.contains(QLatin1String("json"), Qt::CaseInsensitive)
                     ? QStringLiteral("json") : defaultSuffix;
    }
    if (!path.endsWith(QLatin1Char('.') + suffix, Qt::CaseInsensitive))
        path += QLatin1Char('.') + suffix;

    const QString formatName = (suffix == QLatin1String("json")) ? tr("JSON") : tr("OSMX");
    addEvent(tr("开始导出 %1 → %2").arg(formatName, QFileInfo(path).fileName()),
             EventKind::Info);
    m_ctrl->exportTo(QUrl::fromLocalFile(path));
}

void MainWindow::actToggleTheme()
{
    ThemeManager::instance().toggle();
    const bool dark = ThemeManager::instance().mode() == ThemeMode::Dark;
    addEvent(dark ? tr("已切换到深色主题") : tr("已切换到浅色主题"), EventKind::Info);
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
    m_canvas->fitToBounds();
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
        showNotice(this, QMessageBox::Information, tr("尚无数据"),
                   tr("请先解析一个文件，再运行拓扑检查。\n"
                      "检查需要完整要素，界面上打开文件后按 F5 即可。"));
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

void MainWindow::actExportIssues()
{
    const osm::qa::TopologyReport *report = m_ctrl->topologyReport();
    if (!report) {
        showNotice(this, QMessageBox::Information, tr("尚无检查结果"),
                   tr("请先运行一次拓扑检查，再导出问题清单。"));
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
        addEvent(tr("导出问题清单失败：%1").arg(file.errorString()), EventKind::Error);
        showNotice(this, QMessageBox::Critical, tr("导出失败"),
                   tr("无法写入文件：\n%1\n\n%2").arg(path, file.errorString()));
        return;
    }

    QString error;
    if (!osm::qa::writeIssueCsv(*report, file, &error) || !file.commit()) {
        if (error.isEmpty())
            error = file.errorString();
        addEvent(tr("导出问题清单失败：%1").arg(error), EventKind::Error);
        showNotice(this, QMessageBox::Critical, tr("导出失败"), error);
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

void MainWindow::actShowManual()
{
    const QString text = tr(
        "<p><b>OSM Workbench</b> —— OSM 数据解析、清洗质检与标准化导出工具。</p>"
        "<p><b>基本流程</b></p>"
        "<ol>"
        "<li><b>打开文件</b>：菜单「文件 → 打开 OSM 文件…」（Ctrl+O），"
        "或把 .osm / .pbf / .osmx 文件直接拖进窗口。</li>"
        "<li><b>开始解析</b>：按 F5 或点工具栏的「开始解析」。解析在后台线程进行，"
        "可随时按 Shift+F5 取消。大文件会先弹确认框。</li>"
        "<li><b>查看结果</b>：右侧「概览」显示要素计数与耗时，"
        "「标签分布」显示出现次数最多的标签键，「解析信息」汇总文件与范围信息，"
        "「事件日志」记录每一步操作。</li>"
        "<li><b>导出结果</b>：点工具栏的「导出…」，在保存对话框里选择格式"
        "（OSMX 二进制中间格式 / JSON）；菜单「文件 → 导出为 OSMX…/导出为 JSON…」"
        "可直接指定格式。"
        "中央画布会按数据的地理范围绘制经纬度网格——范围取自源文件的声明，"
        "PBF 这类不含范围声明的数据则按节点经纬度极值推算。</li>"
        "<li><b>拓扑检查（作业2）</b>：菜单「工具 → 数据清洗与质检（作业2）」下的"
        "「悬挂边检测」「孤立节点检测」「重复节点检测」三项。第一次点击会完整读取"
        "源文件并一次算完三项，结果缓存下来，因此再点另外两项只是切换标签页，不会"
        "重新解析。右侧「拓扑检查」面板列出问题清单并在地图上标注问题点，"
        "双击任意一行可把画布定位到该点；「导出清单…」可导出 CSV 作为数据质量报告。</li>"
        "</ol>"
        "<p><b>尚未实现的功能</b>：菜单「工具」下按作业分组列出了后续计划实现的全部功能，"
        "点击任意一项会弹出该功能的算法规划说明；「帮助 → 功能路线图」可按作业总览进度。</p>"
        "<p><b>界面布局</b>：所有面板都可以拖动、浮动、堆叠为标签页，"
        "布局会自动记忆；「视图 → 重置界面布局」可恢复默认。</p>");

    showNotice(this, QMessageBox::Information, tr("使用说明"), text, true);
}

void MainWindow::actShowShortcuts()
{
    QStringList rows;
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        if (spec.shortcut.isEmpty())
            continue;
        const QString state = spec.status == FeatureStatus::Implemented
                                  ? tr("可用")
                                  : tr("待实现");
        rows << QStringLiteral("<tr><td style='padding:2px 18px 2px 0'>%1</td>"
                               "<td style='padding:2px 18px 2px 0'><code>%2</code></td>"
                               "<td style='padding:2px 0'>%3</td></tr>")
                    .arg(htmlEscape(spec.title),
                         htmlEscape(spec.shortcut.toString(QKeySequence::NativeText)), state);
    }
    showNotice(this, QMessageBox::Information, tr("快捷键一览"),
               QStringLiteral("<p>%1</p><table>%2</table>")
                   .arg(tr("功能目录中已定义的全部快捷键："), rows.join(QString())),
               true);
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
    updateActionStates();
    if (m_ctrl->busy())
        setStatusText(tr("正在处理…"), QString());
    updateWindowTitle();
}

void MainWindow::onProgressChanged()
{
    const int value = m_ctrl->progress();
    m_progressBar->setValue(value);
    m_progressBar->setVisible(m_ctrl->busy() && value < 100);

    if (m_ctrl->busy())
        setStatusText(tr("正在处理… %1%").arg(value), QString());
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
    // 画布要区分「未加载数据」与「已加载但源文件没带范围信息」两种空态，
    // 所以计数与范围分两个信号分别通知，画布各自持有独立状态。
    m_canvas->setDataSummary(m_ctrl->hasStats(), m_ctrl->nodeCount(), m_ctrl->wayCount(),
                             m_ctrl->relationCount());

    // 统计消失（关文件、新建工作区、换文件）时拓扑结果也已作废，界面必须同步
    // 清空，否则会拿上一个文件的问题点继续标在新文件上
    if (!m_ctrl->hasStats()) {
        m_topologyDock->clear();
        m_canvas->clearIssueMarkers();
    }

    // hasStats 是三个拓扑命令的启用条件之一，而清空统计时 busy 可能没有任何
    // 变化（onBusyChanged 不会来），不在这里补一次就会出现「没有数据但按钮还亮着」
    updateActionStates();
}

void MainWindow::onBoundsChanged()
{
    if (m_ctrl->boundsValid())
        m_canvas->setBounds(m_ctrl->bounds());
    else
        m_canvas->clearBounds();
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
    addEvent(tr("解析失败：%1").arg(message), EventKind::Error);
    setStatusText(tr("解析失败"), QString());
    updateActionStates();
    showNotice(this, QMessageBox::Critical, tr("解析失败"), message);
}

void MainWindow::onExportFinished(const QString &path, double elapsedMs)
{
    addEvent(tr("导出完成：%1（耗时 %2）")
                 .arg(QFileInfo(path).fileName(),
                      formatElapsed(static_cast<qint64>(elapsedMs))),
             EventKind::Success);
    setStatusText(tr("导出完成"), QString());
    updateActionStates();
}

void MainWindow::onExportFailed(const QString &message)
{
    addEvent(tr("导出失败：%1").arg(message), EventKind::Error);
    setStatusText(tr("导出失败"), QString());
    updateActionStates();
    showNotice(this, QMessageBox::Critical, tr("导出失败"), message);
}

void MainWindow::onTopologyFinished()
{
    const osm::qa::TopologyReport *report = m_ctrl->topologyReport();
    if (!report)
        return;

    m_topologyDock->refresh();
    m_topologyDock->show();
    m_topologyDock->raise();

    // 画布标注：按类型各取一段（见 kMarkerBudgetPerType）。取的是各自的
    // 前若干个——报告明细已按 id 升序，所以同一文件每次标的是同一批点。
    QVector<MapCanvasWidget::IssueMarker> markers;
    const auto append = [&markers](const QVector<osm::qa::TopologyIssue> &issues,
                                   MapCanvasWidget::IssueKind fixedKind) {
        const int count = qMin(issues.size(), kMarkerBudgetPerType);
        markers.reserve(markers.size() + count);
        for (int i = 0; i < count; ++i) {
            const osm::qa::TopologyIssue &issue = issues.at(i);
            markers.append({ issue.lon, issue.lat,
                             issue.type == osm::qa::IssueType::DanglingEdge
                                 ? (issue.confirmed
                                        ? MapCanvasWidget::IssueKind::DanglingConfirmed
                                        : MapCanvasWidget::IssueKind::DanglingUnconfirmed)
                                 : fixedKind });
        }
    };
    append(report->dangling, MapCanvasWidget::IssueKind::DanglingConfirmed);
    append(report->isolated, MapCanvasWidget::IssueKind::IsolatedNode);
    append(report->duplicates, MapCanvasWidget::IssueKind::DuplicateNode);

    // 源文件没带范围时（PBF 的老问题），用问题点自身的范围兜底，否则标注会
    // 落在「已加载但无范围」的空态提示上，一个点都看不见
    if (!m_canvas->hasBounds() && report->issuesBounds.valid)
        m_canvas->setBounds(report->issuesBounds);
    m_canvas->setIssueMarkers(markers);

    addEvent(tr("拓扑检查完成：悬挂边 %1（确认断链 %2）、孤立节点 %3、重复节点 %4 组，"
                "耗时 %5")
                 .arg(formatCount(report->danglingCount), formatCount(report->danglingConfirmedCount),
                      formatCount(report->isolatedCount),
                      formatCount(report->duplicateGroupCount),
                      formatElapsed(qint64(m_ctrl->topologyElapsedMs()))),
             EventKind::Success);
    addEvent(tr("画布已标注 %1 个问题点（每类最多 %2 个）")
                 .arg(formatCount(markers.size()))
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

void MainWindow::onTopologyFailed(const QString &message)
{
    addEvent(tr("拓扑检查失败：%1").arg(message), EventKind::Error);
    setStatusText(tr("拓扑检查失败"), QString("red"));
    updateActionStates();
    showNotice(this, QMessageBox::Critical, tr("拓扑检查失败"), message);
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
    loadFile(path);
}

void MainWindow::loadFile(const QString &path)
{
    const QFileInfo info(path);
    if (!info.exists() || !info.isFile()) {
        showNotice(this, QMessageBox::Warning, tr("无法打开文件"),
                   tr("文件不存在或不是普通文件：\n%1").arg(path));
        return;
    }

    m_ctrl->setFilePath(path);
    addRecentFile(path);
    addEvent(tr("已选择文件：%1（%2）").arg(info.fileName(), formatBytes(info.size())),
             EventKind::Info);

    if (info.size() > kLargeFileConfirmBytes) {
        addEvent(tr("该文件体积较大，解析前会再次确认"), EventKind::Warning);
    }
    setStatusText(tr("已选择文件，按 F5 开始解析"), QString());
}

void MainWindow::addEvent(const QString &message, EventKind kind)
{
    if (m_eventDock)
        m_eventDock->addEvent(message, kind);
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

void MainWindow::updateActionStates()
{
    const bool busy = m_ctrl->busy();
    const bool hasFile = !m_ctrl->filePath().isEmpty();
    const bool hasStats = m_ctrl->hasStats();

    auto setEnabled = [this](const char *id, bool enabled) {
        if (QAction *action = m_actions.value(QString::fromLatin1(id)))
            action->setEnabled(enabled);
    };

    setEnabled("file.new", !busy);
    setEnabled("file.open", !busy);
    setEnabled("file.close", !busy && hasFile);
    setEnabled("file.parse", !busy && hasFile);
    setEnabled("file.cancel", busy);
    setEnabled("file.export.choose", !busy && hasStats);
    setEnabled("file.export.osmx", !busy && hasStats);
    setEnabled("file.export.json", !busy && hasStats);
    // 拓扑检查必须先有数据——检查读的是文件本身而不是内存里的汇总数据，
    // 但没有解析过就点它，用户多半是搞错了顺序，直接禁用比弹提示更清楚
    setEnabled("job2.topology.dangling", !busy && hasStats);
    setEnabled("job2.topology.isolated", !busy && hasStats);
    setEnabled("job2.topology.duplicate", !busy && hasStats);
    // 规划中的功能始终可点（需求：按钮先摆出来，点击查看规划说明），
    // 因此这里不把 busy 状态传播给它们。
}

void MainWindow::updateWindowTitle()
{
    const QString name = m_ctrl->sourceFileName();
    QString title = tr("OSM Workbench");
    if (!name.isEmpty())
        title = tr("%1 — OSM Workbench").arg(name);
    if (m_ctrl->busy())
        title = tr("%1（处理中…）").arg(title);
    setWindowTitle(title);
}

void MainWindow::refreshIcons()
{
    const Theme &t = ThemeManager::instance().theme();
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
        connect(action, &QAction::triggered, this, [this, path] { loadFile(path); });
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

void MainWindow::resetLayout()
{
    // 面板：先全部摘下来，再按默认位置重新安放
    const QList<QDockWidget *> docks = { m_layersDock, m_overviewDock, m_tagsDock,
                                          m_topologyDock, m_propertiesDock, m_eventDock,
                                          m_roadmapDock };
    for (QDockWidget *dock : docks) {
        dock->setFloating(false);
        removeDockWidget(dock);
        dock->show();
    }
    addDockWidget(Qt::LeftDockWidgetArea, m_layersDock);
    addDockWidget(Qt::RightDockWidgetArea, m_overviewDock);
    tabifyDockWidget(m_overviewDock, m_tagsDock);
    tabifyDockWidget(m_tagsDock, m_topologyDock);
    tabifyDockWidget(m_topologyDock, m_propertiesDock);
    tabifyDockWidget(m_propertiesDock, m_eventDock);
    tabifyDockWidget(m_eventDock, m_roadmapDock);
    m_overviewDock->raise();
    m_roadmapDock->hide();

    // 工具栏：重新停靠到顶部并恢复可见
    for (QToolBar *bar : std::as_const(m_toolbars)) {
        addToolBar(Qt::TopToolBarArea, bar);
        bar->setVisible(true);
    }

    applyDefaultDockSizes();

    m_canvas->fitToBounds();
    addEvent(tr("已重置界面布局"), EventKind::Info);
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

    // 主题：默认深色（与旧版观感一致）
    const ThemeMode mode = themeModeFromString(settings.value(QStringLiteral("theme")).toString(),
                                               ThemeMode::Dark);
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
    if (!m_defaultDockSizesPending)
        return;
    m_defaultDockSizesPending = false;
    // 延到事件循环下一轮：showEvent 里窗口还没完成第一次布局，
    // 此时 resizeDocks() 的结果会被随后的尺寸分配冲掉。
    QTimer::singleShot(0, this, &MainWindow::applyDefaultDockSizes);
}

// 面板首选宽度。这只是「希望值」：实际宽度还会被各面板的 minimumWidth
// （地板）与窗口尺寸约束，两者配合才能既给出合理默认值，又允许用户拖动。
void MainWindow::applyDefaultDockSizes()
{
    resizeDocks({ m_layersDock }, { 268 }, Qt::Horizontal);
    // 430 是「希望值」，但在 1280×800 逻辑分辨率上它会让右侧停靠区溢出窗口
    // 右缘（末列被裁掉）；380 是这块屏幕上能完整显示的宽度。
    resizeDocks({ m_overviewDock }, { 380 }, Qt::Horizontal);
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
    const QList<QUrl> urls = event->mimeData()->urls();
    for (const QUrl &url : urls) {
        if (url.isLocalFile()) {
            loadFile(url.toLocalFile());
            break;
        }
    }
    event->acceptProposedAction();
    show();
    raise();
    activateWindow();
}

} // namespace app
