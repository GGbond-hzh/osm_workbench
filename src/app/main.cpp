// ============================================================================
// main.cpp —— GUI 程序 osm_workbench 的入口
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：创建 QApplication；装配应用图标；把样式固定为 Fusion；注册跨线程
//       元类型 shared_ptr<osm::OsmData>；加载中文翻译；应用持久化的主题；
//       创建 AppController 与 MainWindow 并显示。
// 思路：界面已全面改为 QtWidgets（原 QML 实现作废），因此这里不再有
//       QQmlApplicationEngine 与 contextProperty。启动顺序有两点讲究：
//         · organizationName/applicationName 必须先于任何 QSettings 使用，
//           否则设置会落到错误的注册表位置，下次启动读不到。
//         · Fusion 样式必须在创建任何控件之前设置。Windows 默认的
//           windowsvista 样式把大量控件颜色写死在样式里，QPalette 不生效，
//           深色主题会变成「深色背景 + 系统浅色控件」的混乱观感。
// 调用：程序启动入口。
// ============================================================================

#include "appcontroller.h"
#include "agent/mcpbridge.h"
#include "data/osm/osmdata.h"
#include "io/format/projectfile.h"
#include "plugin/apppluginhost.h"
#include "plugin/pluginmanager.h"
#include "ui/featurecatalog.h"
#include "ui/glassstyle.h"
#include "ui/mainwindow.h"
#include "ui/widgets/mapcanvaswidget.h"
#include "ui/thememanager.h"

#include <QApplication>
#include <QDockWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QIcon>
#include <QSet>
#include <QSettings>
#include <QCommandLineParser>
#include <QLocale>
#include <QTime>
#include <QTranslator>

int main(int argc, char *argv[])
{
    // Headless MCP bridge: `osm_workbench --mcp` speaks JSON-RPC over
    // stdin/stdout and forwards to the running GUI instance. It never creates
    // a QApplication, so it works without a display and does not load plugins.
    for (int i = 1; i < argc; ++i) {
        if (qstrcmp(argv[i], "--mcp") == 0)
            return app::runMcpStdio(argc, argv);
    }

    QApplication app(argc, argv);

    // QSettings 的存储位置由这两个名字决定，必须在读取设置之前设好
    QCoreApplication::setOrganizationName(QStringLiteral("OSMWorkbench"));
    QCoreApplication::setApplicationName(QStringLiteral("OSM Workbench"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1"));
    // Exercise the deployed executable and its real plugin DLLs in CTest.
    const auto testDock = qEnvironmentVariable("OSM_WB_TEST_STARTUP_DOCK");
    std::unique_ptr<QTemporaryDir> testSettings;
    if (!testDock.isEmpty()) {
        testSettings = std::make_unique<QTemporaryDir>();
        if (!testSettings->isValid()) return 2;
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, testSettings->path());
        QCoreApplication::setOrganizationName(QStringLiteral("OSMWorkbenchTests"));
    }

    // 应用图标（矢量主稿 brand/icon/vector/osm_workbench.svg 光栅化而来）：
    // qrc 里按像素档位各存一张，逐档 addFile 让 Qt 在标题栏、任务栏、Alt+Tab、
    // 关于框里直接挑到最合适的一张，不用从一个尺寸缩放。
    // 每一档都是同一份主稿渲出来的同一个图形——曾经给 32px 以下另配过简化画法，
    // 结果标题栏（16/24）和任务栏（32）看上去跟大图标不是同一个 logo，故废弃。
    // 这里不喂 QIcon 一个 SVG：QIcon 走 SVG 依赖 qsvg 图像插件，而本工程没有
    // 链接 Qt6Svg 组件，打包时插件未必跟着走，宁可只用 PNG。
    QIcon appIcon;
    for (const int px : {16, 20, 24, 32, 48, 64, 128, 256}) {
        appIcon.addFile(QStringLiteral(":/icons/osm_workbench_%1.png").arg(px));
    }
    QApplication::setWindowIcon(appIcon);

    // 外观样式由 glassstyle 提供（原 Fusion + QPalette 方案已被替换）
    app.setStyle(app::createGlassStyle());

    // 解析 worker 在子线程里通过信号回传数据，类型必须先注册
    qRegisterMetaType<std::shared_ptr<osm::OsmData>>("std::shared_ptr<osm::OsmData>");
    qRegisterMetaType<std::shared_ptr<osm::qa::AttributeReport>>(
        "std::shared_ptr<osm::qa::AttributeReport>");

    QTranslator translator;
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString &locale : uiLanguages) {
        const QString baseName = QStringLiteral("osm_workbench_") + QLocale(locale).name();
        if (translator.load(QStringLiteral(":/i18n/") + baseName)) {
            app.installTranslator(&translator);
            break;
        }
    }

    // 先把默认主题铺到 QApplication 上，之后创建的窗口自动继承；
    // MainWindow 读到持久化的模式后如有不同会再应用一次。
    app::ThemeManager::instance().applyCurrent();

    AppController controller;

    // 插件必须在 MainWindow 之前加载：插件注册的功能项要参与 buildActions()
    // 建 QAction，晚了就永远进不了菜单。加载完立即冻结功能目录，保证
    // FeatureCatalog::find() 发出的指针在窗口生命周期内有效。
    // 插件加载失败不影响启动——PluginManager 自己记录原因，用户可在
    // 「帮助 → 插件信息」里看到。
    // 先删掉上一轮标记卸载的插件文件，再读用户的启停意愿，最后才加载。
    if (testDock.isEmpty()) app::PluginManager::applyPendingRemovals();
    {
        QSettings settings;
        const QStringList disabled =
            settings.value(QStringLiteral("plugins/disabled")).toStringList();
        // Qt6 没有 QSet::fromList，手动倒一遍
        QSet<QString> disabledSet(disabled.begin(), disabled.end());
        app::PluginManager::instance().setDisabledIds(disabledSet);
    }

    app::AppPluginHost pluginHost(&controller.providerRegistry(), &controller);
    app::PluginManager::instance().loadAll(&pluginHost);
    app::FeatureCatalog::freeze();

    app::MainWindow window(&controller, nullptr, pluginHost.docks);
    pluginHost.selectionReader = [canvas = QPointer<app::MapCanvasWidget>(window.mapCanvas()),
                                  &controller]() -> core::plugin::SelectionSnapshot {
        if (!canvas || controller.busy()) return {};
        const auto sel = canvas->selectedElement();
        if (!sel.valid() || sel.layer < 0 || sel.layer > 2) return {};
        for (const auto &file : controller.fileLayers()) {
            if (file.id != sel.fileId || sel.scene != file.scene) continue;
            if (file.modified && !file.editedData) return {};
            const QString type = sel.layer == 0 ? QStringLiteral("node")
                               : sel.layer == 1 ? QStringLiteral("way") : QStringLiteral("relation");
            return {file.id, file.path, type, sel.id(), file.editedData};
        }
        return {};
    };

    for (const auto &dock : pluginHost.docks) {
        if (!dock.refreshSelection) continue;
        QObject::connect(window.mapCanvas(), &app::MapCanvasWidget::selectionChanged,
                         &window, dock.refreshSelection);
        QObject::connect(&controller, &AppController::busyChanged, &window, dock.refreshSelection);
        QObject::connect(&controller, &AppController::layersChanged, &window, dock.refreshSelection);
        dock.refreshSelection();
    }

    // 命令行参数：osm_workbench [文件]
    // 支持「用本程序打开」的文件关联，也方便脚本化冒烟测试。
    //
    // 这里刻意不像 osm_cli 那样调 SetConsoleOutputCP(CP_UTF8)：本程序是 WIN32
    // GUI 子系统，被脚本重定向调用时并没有挂到控制台，该调用会直接失败，起不到
    // 作用；而在真正的控制台里 Qt 走 WriteConsoleW 输出宽字符，中文本就是对的。
    // 实测：重定向到文件时本程序输出本地代码页（GBK）字节、osm_cli 输出 UTF-8，
    // 两者在各自的目标环境（控制台 / 管道消费者）下都是正确的。
    QCommandLineParser parser;
    parser.setApplicationDescription(
        QCoreApplication::translate("main", "OSM 数据解析、清洗质检与标准化导出工具"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QCoreApplication::translate("main", "文件"),
                                 QCoreApplication::translate("main", "要打开的 OSM 文件"),
                                 QStringLiteral("[文件]"));
    parser.process(app);

    window.show();
    if (!testDock.isEmpty()) {
        auto *dock = window.findChild<QDockWidget *>(testDock);
        if (!dock || !dock->widget()) return 3;
        dock->show();
        dock->raise();
        QTimer::singleShot(0, &window, [&window, dock] {
            QCoreApplication::exit(window.isVisible() && dock->isVisible() ? 0 : 4);
        });
        return app.exec();
    }

    // 位置参数：文件关联双击 / 命令行 / 脚本冒烟测试都走这里。
    // 工程文件（.osmwp）优先：打开工程本身会重建整个工作区，同一命令行里再
    // 叠加数据文件没有意义，因此只认第一个工程，其余位置参数忽略。
    const QStringList positional = parser.positionalArguments();
    QString projectFile;
    for (const QString &path : positional) {
        if (osm::project::isProjectPath(path)) {
            projectFile = path;
            break;
        }
    }
    if (!projectFile.isEmpty()) {
        window.openProject(projectFile);
    } else if (!positional.isEmpty()) {
        window.openFileFromCommandLine(positional.first());
    }

    return app.exec();
}
