// ============================================================================
// main.cpp —— GUI 程序 osm_workbench 的入口
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：创建 QGuiApplication 与 QQmlApplicationEngine；注册跨线程元类型
//       shared_ptr<osm::OsmData>；加载中文翻译；把 AppController 以
//       contextProperty "ctrl" 暴露给 QML；从模块 OSMWorkbench 加载 Main.qml。
// 思路：C++ 只负责环境准备与一个控制器对象的生命周期，界面逻辑全部在 QML；
//       加载失败（根对象未创建）时返回退出码 -1。
// 调用：程序启动入口；QML 侧所有 ctrl.xxx 调用都指向这里创建的控制器。
// ============================================================================

#include "appcontroller.h"
#include "model/osmdata.h"

#include <QGuiApplication>
#include <QLocale>
#include <QQmlApplicationEngine>
#include <QQmlContext>
#include <QTranslator>

int main(int argc, char *argv[])
{
    QGuiApplication app(argc, argv);

    qRegisterMetaType<std::shared_ptr<osm::OsmData>>("std::shared_ptr<osm::OsmData>");

    QTranslator translator;
    const QStringList uiLanguages = QLocale::system().uiLanguages();
    for (const QString &locale : uiLanguages) {
        const QString baseName = "osm_workbench_" + QLocale(locale).name();
        if (translator.load(":/i18n/" + baseName)) {
            app.installTranslator(&translator);
            break;
        }
    }

    QQmlApplicationEngine engine;

    // 将控制器注册为 QML 上下文属性 ctrl，QML 通过 ctrl.xxx 绑定状态与调用方法
    AppController controller;
    engine.rootContext()->setContextProperty("ctrl", &controller);

    QObject::connect(&engine, &QQmlApplicationEngine::objectCreationFailed,
                     &app, []() { QCoreApplication::exit(-1); },
                     Qt::QueuedConnection);
    engine.loadFromModule("OSMWorkbench", "Main");

    return app.exec();
}
