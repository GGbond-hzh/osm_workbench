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
