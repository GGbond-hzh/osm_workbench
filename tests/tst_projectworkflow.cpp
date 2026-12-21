#include "appcontroller.h"
#include "agent/workbenchagent.h"
#include "agent/mcpcontrolserver.h"
#include "plugin/apppluginhost.h"
#include "plugin/pluginmanager.h"
#include "ui/actionregistry.h"
#include "io/format/navwriter.h"
#include "io/format/osmbinarywriter.h"
#include "io/parser/osmparser.h"
#include "ui/docks/featureinfodock.h"
#include "io/format/projectfile.h"
#include "ui/mainwindow.h"
#include "ui/docks/coordinatedock.h"
#include "ui/docks/layersdock.h"
#include "ui/dialogs/reprojectdialog.h"
#include "ui/dialogs/newosmfiledialog.h"
#include "osmfileutil.h"
#include "ui/dialogs/datacomparisondialog.h"
#include "data/geometry/CrsCatalog.h"
#include "data/geometry/CoordinateTransform.h"
#include "ui/thememanager.h"
#include "ui/docks/qualitydashboarddock.h"
#include "ui/docks/topologydock.h"
#include "ui/docks/editordock.h"
#include "ui/docks/attributedock.h"
#include "ui/widgets/taskprogresswidget.h"
#include "ui/widgets/mapcanvaswidget.h"
#include "ui/widgets/presetbar.h"
#include "ui/widgets/searchbar.h"
#include "ui/featurecatalog.h"
#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QLocalSocket>
#include <QMessageBox>
#include <QPushButton>
#include <QPlainTextEdit>
#include <QProcess>
#include <QSettings>
#include <QScopeGuard>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QToolButton>
#include <QTemporaryDir>
#include <QTimer>
#include <QToolBar>
#include <QToolButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QXmlStreamReader>
#include <QProgressBar>
#include <QLabel>
#include <QMenu>
#include <QScrollArea>
#include <QTableView>
#include <QTableWidget>
#include <QTabWidget>
#include <QtTest>
#include <QUrl>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <functional>




static QTreeWidgetItem *findCrsTreeItem(QTreeWidgetItem *parent, const QString &authId)
{
    if (parent->data(0, Qt::UserRole).toString().compare(authId, Qt::CaseInsensitive) == 0)
        return parent;
    for (int i = 0; i < parent->childCount(); ++i) {
        auto *child = parent->child(i);
        if (child->data(0, Qt::UserRole).toString().compare(authId, Qt::CaseInsensitive) == 0)
            return child;
        if (auto *nested = findCrsTreeItem(child, authId))
            return nested;
    }
    return nullptr;
}

static QStringList crsTreeIds(QTreeWidget *tree)
{
    QStringList ids;
    std::function<void(QTreeWidgetItem *)> walk = [&](QTreeWidgetItem *item) {
        const QString id = item->data(0, Qt::UserRole).toString();
        if (!id.isEmpty())
            ids.append(id);
        for (int i = 0; i < item->childCount(); ++i)
            walk(item->child(i));
    };
    for (int i = 0; i < tree->topLevelItemCount(); ++i)
        walk(tree->topLevelItem(i));
    return ids;
}

static QByteArray mcpRequestLine(const QJsonObject &object)
{
    QByteArray line = QJsonDocument(object).toJson(QJsonDocument::Compact);
    line.append('\n');
    return line;
}

// Reads one newline-delimited JSON object from a local socket or child process
// while keeping the GUI event loop alive.
static QJsonObject waitForMcpLine(QIODevice &device, QByteArray &buffer, int timeoutMs)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeoutMs) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        if (device.bytesAvailable() > 0) buffer.append(device.readAll());
        const qsizetype newline = buffer.indexOf('\n');
        if (newline >= 0) {
            const QByteArray line = buffer.left(newline).trimmed();
            buffer.remove(0, newline + 1);
            if (line.isEmpty()) continue;
            return QJsonDocument::fromJson(line).object();
        }
        QTest::qWait(5);
    }
    return {};
}

struct McpTestClient {
    QLocalSocket socket;
    QByteArray buffer;
    int nextId = 1;

    bool open(const QString &server)
    {
        socket.connectToServer(server);
        return socket.waitForConnected(2000);
    }
    int send(const QString &method, const QJsonObject &params = {})
    {
        const int id = nextId++;
        socket.write(mcpRequestLine(QJsonObject{{"id", id}, {"method", method}, {"params", params}}));
        socket.flush();
        return id;
    }
    QJsonObject read(int timeoutMs = 5000)
    {
        return waitForMcpLine(socket, buffer, timeoutMs);
    }
    QJsonObject request(const QString &method, const QJsonObject &params = {})
    {
        send(method, params);
        return read();
    }
};

// Opens 设置 → MCP 服务…, reads the checkbox state, then closes the dialog.
static bool mcpSettingsState(QWidget *window, QAction *action, bool *checkedOut)
{
    bool seen = false;
    QTimer::singleShot(0, window, [&] {
        auto *dialog = window->findChild<QDialog *>("McpSettingsDialog");
        if (!dialog) return;
        auto *toggle = dialog->findChild<QCheckBox *>("McpSettingsEnabled");
        if (!toggle) return;
        seen = true;
        if (checkedOut) *checkedOut = toggle->isChecked();
        dialog->accept();
    });
    action->trigger();
    return seen;
}

class TestProjectWorkflow : public QObject {
    Q_OBJECT
private slots:
    void workbenchAgentTools()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *canvas = window.findChild<app::MapCanvasWidget *>();
        QVERIFY(canvas);
        const auto *agent = window.workbenchAgent();
        QVERIFY(agent);
        // The 工作台助手 dock panel is gone; MCP lives in 设置 → MCP 服务…
        QVERIFY(!window.findChild<QDockWidget *>("AgentDock"));
        auto before = canvas->zoom();
        QVERIFY(!agent->call("selection.focus")["ok"].toBool());
        QCOMPARE(canvas->zoom(), before);
        QVERIFY(!agent->call("view.zoomin", {{"extra", 1}})["ok"].toBool());
        QVERIFY(!agent->call("edit.delete")["ok"].toBool());
        QVERIFY(!agent->call("file.overwrite")["ok"].toBool());
        QVERIFY(!agent->call("file.project.save")["ok"].toBool());
        QVERIFY(!agent->call("external.send")["ok"].toBool());
        QVERIFY(!agent->call("org.example.demo.hello")["ok"].toBool());
        QCOMPARE(canvas->zoom(), before);
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(!controller.fileLayers().isEmpty());
        const auto file = controller.fileLayers().first();
        QVERIFY(file.scene && !file.scene->pointIds.isEmpty());
        canvas->selectFeature({file.id, file.scene, 0, 0});
        QVERIFY(canvas->selectedElement().valid());
        before = canvas->zoom();
        const auto read = agent->call("selection.read");
        QVERIFY2(read["ok"].toBool(), qPrintable(read["message"].toString()));
        QCOMPARE(read["output"].toObject()["id"].toString(),
                 QString::number(file.scene->pointIds.first()));
        const auto zoom = agent->call("view.zoomin");
        QVERIFY2(zoom["ok"].toBool(), qPrintable(zoom["message"].toString()));
        QCOMPARE(canvas->zoom(), before * 1.35);
        const QString idText = QString::number(file.scene->pointIds.first());
        const auto focus = agent->call("selection.focus",
                                       {{"id", idText}, {"type", "node"}, {"layerId", file.id}});
        QVERIFY2(focus["ok"].toBool(), qPrintable(focus["message"].toString()));
        QVERIFY(!agent->call("selection.focus",
                             {{"id", "stale"}, {"type", "node"}, {"layerId", file.id}})["ok"].toBool());
        QVERIFY(!agent->call("selection.focus")["ok"].toBool());
        QVERIFY(!controller.fileLayers().first().modified);
        for (const auto &entry : agent->tools()) {
            const auto tool = entry.toObject();
            QVERIFY(!tool["effect"].toString().isEmpty());
            QVERIFY(!tool["summary"].toString().isEmpty());
            QCOMPARE(tool["inputSchema"].toObject()["type"].toString(), QString("object"));
            QCOMPARE(tool["outputSchema"].toObject()["type"].toString(), QString("object"));
            QCOMPARE(tool["source"].toString(), QString("native"));
        }
    }

    void blankLayerDefaultExtent()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *canvas = window.findChild<app::MapCanvasWidget *>();
        QVERIFY(canvas);
        QVERIFY(!canvas->hasBounds());
        const auto *agent = window.workbenchAgent();
        QVERIFY(agent);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("blank.osm");
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<osm version=\"0.6\">\n</osm>\n");
        file.close();
        QVERIFY(controller.addFiles({path}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QCOMPARE(controller.fileLayers().size(), 1);
        // 空白图层没有要素，但必须拿到默认编辑范围；否则没有经纬度换算，绘制与定位全部失效。
        QTRY_VERIFY_WITH_TIMEOUT(canvas->hasBounds(), 5000);
        auto bounds = canvas->viewBounds();
        QVERIFY(qAbs((bounds.minLon + bounds.maxLon) * 0.5 - 116.3974) < 1e-6);
        QVERIFY(qAbs((bounds.minLat + bounds.maxLat) * 0.5 - 39.9093) < 1e-6);
        const double initialLatMeters = (bounds.maxLat - bounds.minLat) * 111320.0;
        QVERIFY(qAbs(initialLatMeters - 400.0) < 5.0);

        // view.center：定位并记住中心，供新建空白图层时沿用。
        const auto moved = agent->call("view.center", {{"lon", 121.47}, {"lat", 31.23}, {"spanMeters", 800}});
        QVERIFY2(moved["ok"].toBool(), qPrintable(moved["message"].toString()));
        QVERIFY(canvas->hasBounds());
        bounds = canvas->viewBounds();
        QVERIFY(qAbs((bounds.minLon + bounds.maxLon) * 0.5 - 121.47) < 1e-6);
        QVERIFY(qAbs((bounds.minLat + bounds.maxLat) * 0.5 - 31.23) < 1e-6);
        QVERIFY(qAbs((bounds.maxLat - bounds.minLat) * 111320.0 - 800.0) < 5.0);
        QVERIFY(qAbs(QSettings().value("view/editCenterLon").toDouble() - 121.47) < 1e-6);
        QVERIFY(qAbs(QSettings().value("view/editCenterLat").toDouble() - 31.23) < 1e-6);
        QVERIFY(qAbs(QSettings().value("view/editSpanMeters").toDouble() - 800.0) < 1e-6);
        // 参数越界与缺参必须拒绝，且不改变当前视图。
        QVERIFY(!agent->call("view.center", {{"lon", 200.0}, {"lat", 31.23}, {"spanMeters", 800}})["ok"].toBool());
        QVERIFY(!agent->call("view.center", {{"lon", 121.47}, {"lat", -91.0}, {"spanMeters", 800}})["ok"].toBool());
        QVERIFY(!agent->call("view.center", {{"lon", 121.47}, {"lat", 31.23}, {"spanMeters", 5}})["ok"].toBool());
        QVERIFY(!agent->call("view.center")["ok"].toBool());
        const auto rejected = canvas->viewBounds();
        QCOMPARE(rejected.minLon, bounds.minLon);
        QCOMPARE(rejected.maxLat, bounds.maxLat);
        for (const auto &entry : agent->tools()) {
            const auto tool = entry.toObject();
            if (tool["id"].toString() == QStringLiteral("view.center")) {
                QCOMPARE(tool["effect"].toString(), QString("view"));
                break;
            }
        }

        // 功能目录与视图菜单都提供入口。
        const auto *spec = app::FeatureCatalog::find(QStringLiteral("view.gotolocation"));
        QVERIFY(spec);
        QCOMPARE(spec->status, app::FeatureStatus::Implemented);
        bool found = false;
        for (QAction *action : window.findChildren<QAction *>())
            if (action->data().toString() == QStringLiteral("view.gotolocation")) found = true;
        QVERIFY(found);
    }

    void newOsmFileDialogRangeAndCrs()
    {
        app::NewOsmFileDialog dialog;
        auto *pathEdit = dialog.findChild<QLineEdit *>("NewOsmPath");
        auto *crsCombo = dialog.findChild<QComboBox *>("NewOsmCrs");
        auto *west = dialog.findChild<QDoubleSpinBox *>("NewOsmWest");
        auto *east = dialog.findChild<QDoubleSpinBox *>("NewOsmEast");
        auto *south = dialog.findChild<QDoubleSpinBox *>("NewOsmSouth");
        auto *north = dialog.findChild<QDoubleSpinBox *>("NewOsmNorth");
        auto *buttons = dialog.findChild<QDialogButtonBox *>("NewOsmButtons");
        auto *preview = dialog.findChild<QLabel *>("NewOsmPreview");
        QVERIFY(pathEdit && crsCombo && west && east && south && north && buttons && preview);
        auto *ok = buttons->button(QDialogButtonBox::Ok);
        QVERIFY(ok);
        QVERIFY(crsCombo->findData(QStringLiteral("EPSG:4326")) >= 0);
        QVERIFY(crsCombo->findData(QStringLiteral("EPSG:3857")) >= 0);
        QVERIFY(crsCombo->findData(QStringLiteral("EPSG:32650")) >= 0);
        QVERIFY(crsCombo->findData(QStringLiteral("GCJ02")) >= 0);
        QCOMPARE(dialog.crsAuthId(), QString("EPSG:4326"));

        // 没有路径时不能确认
        QVERIFY(!dialog.inputsValid());
        QVERIFY(!ok->isEnabled());

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        dialog.setFilePath(dir.filePath("dialog-range.osm"));
        QVERIFY(dialog.inputsValid());
        QVERIFY(ok->isEnabled());

        osm::Bounds initial;
        initial.valid = true;
        initial.minLon = 116.395;
        initial.maxLon = 116.399;
        initial.minLat = 39.907;
        initial.maxLat = 39.911;
        dialog.setInitialBounds(initial);
        osm::Bounds got;
        QString err;
        QVERIFY2(dialog.wgs84Bounds(&got, &err), qPrintable(err));
        QVERIFY(qAbs(got.minLon - 116.395) < 1e-9);
        QVERIFY(qAbs(got.maxLon - 116.399) < 1e-9);
        QVERIFY(qAbs(got.minLat - 39.907) < 1e-9);
        QVERIFY(qAbs(got.maxLat - 39.911) < 1e-9);
        QVERIFY(qAbs(west->value() - 116.395) < 1e-6);
        QVERIFY(qAbs(north->value() - 39.911) < 1e-6);
        QVERIFY(preview->text().contains("WGS84"));

        // 切到投影坐标系：数值变为米，换算回 WGS84 后仍是同一片范围
        crsCombo->setCurrentIndex(crsCombo->findData(QStringLiteral("EPSG:3857")));
        QCOMPARE(dialog.crsAuthId(), QString("EPSG:3857"));
        QVERIFY(west->value() > 10000000.0);
        QVERIFY(preview->text().contains("米"));
        QVERIFY2(dialog.wgs84Bounds(&got, &err), qPrintable(err));
        QVERIFY(qAbs(got.minLon - 116.395) < 1e-5);
        QVERIFY(qAbs(got.maxLon - 116.399) < 1e-5);
        QVERIFY(qAbs(got.minLat - 39.907) < 1e-5);
        QVERIFY(qAbs(got.maxLat - 39.911) < 1e-5);

        // UTM 50N 与 GCJ02 同样可换算为有效的 WGS84 范围
        crsCombo->setCurrentIndex(crsCombo->findData(QStringLiteral("EPSG:32650")));
        QVERIFY2(dialog.wgs84Bounds(&got, &err), qPrintable(err));
        QVERIFY(qAbs(got.minLon - 116.395) < 1e-5);
        QVERIFY(qAbs(got.maxLat - 39.911) < 1e-5);
        crsCombo->setCurrentIndex(crsCombo->findData(QStringLiteral("GCJ02")));
        QVERIFY2(dialog.wgs84Bounds(&got, &err), qPrintable(err));
        QVERIFY(got.minLon < got.maxLon && got.minLat < got.maxLat);
        QVERIFY(got.maxLon > 100.0 && got.maxLon < 130.0);

        // 西界 >= 东界：校验失败并禁用确认
        crsCombo->setCurrentIndex(crsCombo->findData(QStringLiteral("EPSG:4326")));
        east->setValue(west->value() - 0.001);
        QVERIFY(!dialog.inputsValid());
        QVERIFY(!ok->isEnabled());
        east->setValue(west->value() + 0.002);
        QVERIFY(dialog.inputsValid());
        QVERIFY(ok->isEnabled());
        // 路径后缀错误同样拦截
        dialog.setFilePath(dir.filePath("bad.txt"));
        QVERIFY(!dialog.inputsValid());
        dialog.setFilePath(dir.filePath("ok.osm"));
        QVERIFY(dialog.inputsValid());

        // 默认范围的保存与读取往返
        app::saveDefaultEditBounds(initial);
        const osm::Bounds loaded = app::loadDefaultEditBounds();
        QVERIFY(loaded.valid);
        QCOMPARE(loaded.minLon, initial.minLon);
        QCOMPARE(loaded.maxLat, initial.maxLat);
    }

    void newOsmLayerDialogFlow()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *canvas = window.findChild<app::MapCanvasWidget *>();
        QVERIFY(canvas);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString path = dir.filePath("from-dialog.osm");
        QAction *newAction = nullptr;
        for (QAction *action : window.findChildren<QAction *>()) {
            if (action->data().toString() == QStringLiteral("file.new.osm")) {
                newAction = action;
                break;
            }
        }
        QVERIFY(newAction);
        bool dialogSeen = false;
        QTimer::singleShot(0, &window, [&] {
            for (QWidget *widget : QApplication::topLevelWidgets()) {
                auto *dialog = qobject_cast<app::NewOsmFileDialog *>(widget);
                if (!dialog || !dialog->isVisible()) continue;
                dialogSeen = true;
                dialog->setFilePath(path);
                dialog->setPreferredCrs(QStringLiteral("EPSG:3857"));
                osm::Bounds range;
                range.valid = true;
                range.minLon = 121.40;
                range.maxLon = 121.42;
                range.minLat = 31.22;
                range.maxLat = 31.24;
                dialog->setInitialBounds(range);
                auto *buttons = dialog->findChild<QDialogButtonBox *>("NewOsmButtons");
                buttons->button(QDialogButtonBox::Ok)->click();
                break;
            }
        });
        newAction->trigger();
        QVERIFY(dialogSeen);
        QVERIFY2(QFileInfo::exists(path), qPrintable(path));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy() && controller.fileLayers().size() == 1, 15000);
        QTRY_VERIFY_WITH_TIMEOUT(canvas->hasBounds(), 5000);
        const osm::Bounds view = canvas->viewBounds();
        QVERIFY(qAbs((view.minLon + view.maxLon) * 0.5 - 121.41) < 1e-5);
        QVERIFY(qAbs((view.minLat + view.maxLat) * 0.5 - 31.23) < 1e-5);
        QVERIFY(qAbs(view.maxLon - view.minLon - 0.02) < 1e-5);
        QVERIFY(qAbs(view.maxLat - view.minLat - 0.02) < 1e-5);
        QCOMPARE(QSettings().value("view/editCrs").toString(), QString("EPSG:3857"));
        const osm::Bounds saved = app::loadDefaultEditBounds();
        QVERIFY(saved.valid);
        QVERIFY(qAbs(saved.minLon - 121.40) < 1e-6);
        QVERIFY(qAbs(saved.maxLat - 31.24) < 1e-6);
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QByteArray content = file.readAll();
        QVERIFY(content.contains("<osm version=\"0.6\""));
        QVERIFY(content.contains("</osm>"));
    }

    void agentExternalPlugins()
    {
        // Run in an isolated process. Never discover DLLs from a default path here.
        const QString root = qEnvironmentVariable("OSM_AGENT_TEST_PLUGIN_DIR");
        if (root.isEmpty()) QSKIP("Set OSM_AGENT_TEST_PLUGIN_DIR to a trusted test directory");
        QTemporaryDir fixture;
        QVERIFY(fixture.isValid());
        const QStringList dlls{"osm_plugin_example.dll","osm_plugin_spatial.dll"};
        for (const auto &dll : dlls)
            QVERIFY(QFile::copy(QDir(root).filePath(dll),fixture.filePath(dll)));
        QProcess session;
        auto env = QProcessEnvironment::systemEnvironment();
        env.insert("OSM_AGENT_FIXTURE",fixture.path());
        session.setProcessEnvironment(env);
        session.setProcessChannelMode(QProcess::MergedChannels);
        const auto report = fixture.filePath("session.txt");
        session.start(QCoreApplication::applicationFilePath(),
                      {"-platform","offscreen","agentPluginSession","-o",report+",txt"});
        QVERIFY(session.waitForFinished(30000));
        QFile log(report);
        QVERIFY2(log.open(QIODevice::ReadOnly),session.readAll().constData());
        const auto result = log.readAll();
        qInfo().noquote() << QString::fromLocal8Bit(result);
        QCOMPARE(session.exitStatus(),QProcess::NormalExit);
        QCOMPARE(session.exitCode(),0);
        QVERIFY(result.contains("Manual and Agent matched org.example.demo.hello"));
        QVERIFY(result.contains("Manual and Agent matched org.osmworkbench.spatial.tools"));

        // The previous host has exited. Only disposable copies enter the real removal queue.
        QSettings settings;
        settings.clear();
        QStringList files;
        for (const auto &dll : dlls) files << fixture.filePath(dll);
        settings.setValue("plugins/pendingRemove",files);
        app::PluginManager::applyPendingRemovals();
        for (const auto &file : files) QVERIFY(!QFileInfo::exists(file));
        AppController controller;
        app::AppPluginHost host(&controller.providerRegistry(),&controller);
        QCOMPARE(app::PluginManager::instance().loadAll(fixture.path(),&host),0);
        app::MainWindow window(&controller);
        const auto *agent = window.workbenchAgent();
        QVERIFY(agent);
        QVERIFY(!agent->call("org.example.demo.hello")["ok"].toBool());
        QVERIFY(!agent->call("org.osmworkbench.spatial.tools")["ok"].toBool());
    }

    void agentPluginSession()
    {
        const auto fixture = qEnvironmentVariable("OSM_AGENT_FIXTURE");
        if (fixture.isEmpty()) QSKIP("Child session only");
        QSettings settings;
        settings.clear();
        AppController controller;
        app::AppPluginHost host(&controller.providerRegistry(),&controller);
        auto &manager = app::PluginManager::instance();
        QCOMPARE(manager.loadAll(fixture, &host),2);
        app::FeatureCatalog::freeze();
        app::MainWindow window(&controller);
        window.show();
        const auto *agent = window.workbenchAgent();
        QVERIFY(agent);
        const auto listed = [agent](const QString &id) {
            for (const auto &entry : agent->tools())
                if (entry.toObject()["id"].toString()==id) return true;
            return false;
        };
        const QStringList ids{"org.example.demo.hello","org.osmworkbench.spatial.tools"};
        for (int i=0; i<ids.size(); ++i) {
            const auto id = ids.at(i);
            QVERIFY2(listed(id),qPrintable(id));
            QAction *manual = nullptr;
            for (auto *action : window.findChildren<QAction *>())
                if (action->data().toString()==id) manual = action;
            QVERIFY(manual);
            // Observe the actual plugin dialog, then dismiss it without performing any operations.
            QString observed;
            QTimer observer;
            connect(&observer,&QTimer::timeout,&window,[&] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                if (!dialog) return;
                observed = QString::fromLatin1(dialog->metaObject()->className())+" "+dialog->windowTitle();
                if (auto *box = qobject_cast<QMessageBox *>(dialog)) observed += " "+box->text();
                dialog->reject();
            });
            observer.start(25);
            manual->trigger();
            const auto expected = observed;
            QVERIFY(!expected.isEmpty());
            if (i==0) QVERIFY(expected.contains("插件命令执行成功"));
            else QVERIFY(expected.contains("空间"));
            observed.clear();
            const auto called = agent->call(id);
            QVERIFY2(called["ok"].toBool(), qPrintable(called["message"].toString()));
            QCOMPARE(observed,expected);
            qInfo().noquote() << "Manual and Agent matched" << id << expected;
            observed.clear();
            const QString file = app::ActionRegistry::instance().ownerFile(id);
            QVERIFY(!file.isEmpty());
            settings.setValue("plugins/pendingRemove",QStringList{file});
            const auto pending = agent->call(id);
            QVERIFY(!pending["ok"].toBool());
            QVERIFY(observed.isEmpty());
            settings.remove("plugins/pendingRemove");
            settings.setValue("plugins/disabled",QStringList{id.section('.',0,-2)});
            QVERIFY(!listed(id));
            QVERIFY(!agent->call(id)["ok"].toBool());
            settings.remove("plugins/disabled");
            app::ActionRegistry::instance().removeHandler(id);
            QVERIFY(!agent->call(id)["ok"].toBool());
            QVERIFY(!listed(id));
        }
        settings.clear();
    }

    void genericMcpPlugin()
    {
        const QString root=qEnvironmentVariable("OSM_TEST_MCP_MODULES");
        if (root.isEmpty() || !QCoreApplication::arguments().contains("genericMcpPlugin"))
            QSKIP("Dedicated plugin test only");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const auto runtime=dir.filePath("runtime.json");
        const auto name="test_generic_"+QString::number(QCoreApplication::applicationPid());
        qputenv("OSM_WORKBENCH_MCP_RUNTIME_FILE",runtime.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_SERVER_NAME",name.toUtf8());
        AppController controller;
        app::AppPluginHost host(&controller.providerRegistry(),&controller);
        QCOMPARE(app::PluginManager::instance().loadAll(root,&host),1);
        app::FeatureCatalog::freeze();
        app::MainWindow window(&controller);
        window.show();
        auto *server=window.findChild<app::McpControlServer *>("McpControlServer");
        QVERIFY(server && server->start());
        QSignalSpy approvals(server,&app::McpControlServer::approvalRequested);
        QFile file(runtime);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const auto token=QJsonDocument::fromJson(file.readAll()).object().value("token").toString();
        McpTestClient client;
        QVERIFY(client.open(name));
        QVERIFY(client.request("hello",{{"token",token},{"client","fixture"}})["ok"].toBool());
        auto call=[&](QString tool,QJsonObject args=QJsonObject{}) {
            return client.request("callTool",{{"name",tool},{"arguments",args}})["result"].toObject();
        };
        QVERIFY(call("test_counter_increment")["ok"].toBool());
        QVERIFY(!call("test_counter_check",{{"expected","1"}})["ok"].toBool());
        QVERIFY(call("test_counter_check",{{"expected",1}})["output"].toObject()["equal"].toBool());
        const auto path=dir.filePath("fresh.osm");
        QVERIFY(call("layer_new",{{"path",path}})["ok"].toBool());
        QVERIFY(QFile::exists(path));
        QVERIFY(!call("layer_new",{{"path",path}})["ok"].toBool());
        QVERIFY(call("edit_begin")["ok"].toBool());
        QVERIFY(call("edit_end")["ok"].toBool());
        QCOMPARE(approvals.count(),0);
        QSettings().setValue("plugins/disabled",QStringList{"test.counter"});
        QVERIFY(!call("test_counter_increment")["ok"].toBool());
        QVERIFY(!call("test_counter_check",{{"expected",1}})["ok"].toBool());
        QVERIFY(!QJsonDocument(client.request("listTools")).toJson().contains("test.counter"));
        server->stop();
    }

    void loomscapeMcpSession()
    {
        // Run only as an isolated test with an explicit trusted plugin directory.
        const auto root = qEnvironmentVariable("LOOM_MCP_FIXTURE");
        if (root.isEmpty() || !QCoreApplication::arguments().contains("loomscapeMcpSession"))
            QSKIP("Dedicated Loomscape integration process only");
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QSettings().clear();
        QVERIFY(QFile::exists(QDir(root).filePath("loomscape.dll")));
        QFile map(dir.filePath("test.osm"));
        QVERIFY(map.open(QIODevice::WriteOnly));
        map.write("<osm><way id='1'/><way id='2'/></osm>");
        map.close();
        QImage image(24,24,QImage::Format_RGB32);
        image.fill(Qt::blue);
        QVERIFY(image.save(dir.filePath("view.png")));
        AppController controller;
        app::AppPluginHost host(&controller.providerRegistry(),&controller);
        core::plugin::SelectionSnapshot selected{"campus",map.fileName(),"way",1,{}};
        host.selectionReader = [&] { return selected; };
        QCOMPARE(app::PluginManager::instance().loadAll(root,&host),1);
        app::FeatureCatalog::freeze();
        app::MainWindow window(&controller,nullptr,host.docks);
        window.show();
        const auto runtime = dir.filePath("mcp.json");
        const auto name = "gallery_test_"+QString::number(QCoreApplication::applicationPid());
        qputenv("OSM_WORKBENCH_MCP_RUNTIME_FILE",runtime.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_AUDIT_FILE",dir.filePath("audit").toUtf8());
        qputenv("OSM_WORKBENCH_MCP_SERVER_NAME",name.toUtf8());
        app::McpControlServer server(*window.workbenchAgent(),&controller);
        QVERIFY(server.start());
        QFile file(runtime);
        QVERIFY(file.open(QIODevice::ReadOnly));
        const QString token = QJsonDocument::fromJson(file.readAll()).object().value("token").toString();
        QVERIFY(!token.isEmpty());
        McpTestClient client;
        QVERIFY(client.open(name));
        QVERIFY(client.request("hello",{{"token",token},{"client","gallery-test"}})["ok"].toBool());
        const auto listed = [&] { return QJsonDocument(client.request("listTools")).toJson(); };
        QVERIFY(listed().contains("loomscape.gallery"));
        QJsonObject target{{"layerId","campus"},{"type","way"},{"id","1"}};
        auto call = [&](QString tool,QJsonObject args) {
            return client.request("callTool",{{"name",tool},{"arguments",args}})["result"].toObject();
        };
        int approvals=0;
        connect(&server,&app::McpControlServer::approvalRequested,&server,[&](QJsonObject req){
            server.answerApproval(req["requestId"].toString(),++approvals>1);
        },Qt::QueuedConnection);
        auto attach=target;
        attach["path"]=dir.filePath("view.png");
        QVERIFY(listed().contains("org.osmworkbench.loomscape.bind"));
        QVERIFY(call("org_osmworkbench_loomscape_bind",{})["ok"].toBool());
        QCOMPARE(approvals,0);
        server.setConfirmOperations(true);
        QVERIFY(!call("loomscape.attach",attach)["ok"].toBool());
        QCOMPARE(call("loomscape.gallery",target)["output"].toObject()["count"].toInt(-1),0);
        const auto result=call("loomscape.attach",attach);
        QVERIFY2(result["ok"].toBool(),qPrintable(result["message"].toString()));
        QCOMPARE(call("loomscape.gallery",target)["output"].toObject()["count"].toInt(),1);
        selected.id=2;
        QVERIFY(!call("loomscape.gallery",target)["ok"].toBool());
        target["id"]="2";
        auto link=target;
        link["hash"]=result["output"].toObject()["hash"];
        QVERIFY(call("loomscape.link",link)["ok"].toBool());
        QCOMPARE(approvals,3);
        server.setConfirmOperations(false);
        QVERIFY(call("loomscape.link",link)["ok"].toBool());
        QVERIFY(call("loomscape.attach",QJsonObject{{"layerId","campus"},{"type","way"},
                {"id","2"},{"path",dir.filePath("view.png")}})["ok"].toBool());
        QCOMPARE(approvals,3);
        QCOMPARE(call("loomscape.gallery",target)["output"].toObject()["count"].toInt(),1);
        QProcess bridge;
        bridge.start(QCoreApplication::applicationDirPath()+"/osm_workbench.exe",{"--mcp"});
        QVERIFY(bridge.waitForStarted());
        QByteArray buffer;
        auto rpc=[&](int seq,QString method,QJsonObject params) {
            bridge.write(mcpRequestLine({{"jsonrpc","2.0"},{"id",seq},{"method",method},{"params",params}}));
            return waitForMcpLine(bridge,buffer,8000)["result"].toObject();
        };
        QVERIFY(rpc(1,"initialize",{{"protocolVersion","2025-06-18"}}).contains("capabilities"));
        bridge.write(mcpRequestLine({{"jsonrpc","2.0"},{"method","notifications/initialized"}}));
        const auto tools=QJsonDocument(rpc(2,"tools/list",{})).toJson();
        QVERIFY(tools.contains("org_osmworkbench_loomscape_bind"));
        for (const auto &name : {"loomscape_gallery","loomscape_attach","loomscape_link"})
            QVERIFY(tools.contains(name));
        const auto gallery=rpc(3,"tools/call",{{"name","loomscape_gallery"},{"arguments",target}});
        QVERIFY(!gallery["isError"].toBool(true));
        QVERIFY(QJsonDocument(gallery).toJson().contains(link["hash"].toString().toUtf8()));
        bridge.closeWriteChannel();
        QVERIFY(bridge.waitForFinished(5000));
        QSettings().setValue("plugins/disabled",QStringList{"org.osmworkbench.loomscape"});
        QVERIFY(!listed().contains("loomscape."));
        QVERIFY(!listed().contains("org.osmworkbench.loomscape.bind"));
        QVERIFY(!call("loomscape.gallery",target)["ok"].toBool());
        QSettings().clear();
    }

    void agentMcpControlAndTools()
    {
        QSettings().clear();
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString runtimeFile = temp.filePath("mcp-runtime.json");
        const QString auditFile = temp.filePath("mcp-audit.log");
        const QString serverName = QString("osm_workbench_test_%1").arg(QCoreApplication::applicationPid());
        qputenv("OSM_WORKBENCH_MCP_RUNTIME_FILE", runtimeFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_AUDIT_FILE", auditFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_SERVER_NAME", serverName.toUtf8());
        qunsetenv("OSM_WORKBENCH_MCP_APPROVAL_TIMEOUT_MS");
        const auto cleanupEnv = qScopeGuard([] {
            qunsetenv("OSM_WORKBENCH_MCP_RUNTIME_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_AUDIT_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_SERVER_NAME");
            qunsetenv("OSM_WORKBENCH_MCP_APPROVAL_TIMEOUT_MS");
        });

        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *canvas = window.findChild<app::MapCanvasWidget *>();
        QVERIFY(canvas);
        auto *settingsMenu = window.findChild<QMenu *>("SettingsMenu");
        auto *settingsAction = window.findChild<QAction *>("actionMcpSettings");
        QVERIFY(settingsMenu && settingsAction);
        QVERIFY(settingsMenu->title().contains(QStringLiteral("设置")));
        const auto *agent = window.workbenchAgent();
        QVERIFY(agent);
        // 工作台助手面板已移除，MCP 开关只在「设置」菜单里
        QVERIFY(!window.findChild<QDockWidget *>("AgentDock"));

        const auto setMcpEnabled = [&window, settingsAction](bool enabled) {
            bool ok = false;
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = window.findChild<QDialog *>("McpSettingsDialog");
                if (!dialog) return;
                auto *toggle = dialog->findChild<QCheckBox *>("McpSettingsEnabled");
                auto *status = dialog->findChild<QLabel *>("McpSettingsStatus");
                if (!toggle || !status) return;
                toggle->setChecked(enabled);
                ok = status->text().contains(enabled ? QStringLiteral("运行中") : QStringLiteral("已关闭"));
                dialog->accept();
            });
            settingsAction->trigger();
            return ok;
        };

        // TC-01: tool catalog.
        QStringList toolIds;
        for (const auto &entry : agent->tools()) {
            const auto tool = entry.toObject();
            const auto id = tool.value("id").toString();
            QVERIFY(!id.isEmpty());
            QVERIFY2(!tool.value("title").toString().isEmpty(), qPrintable(id));
            QVERIFY2(!tool.value("summary").toString().isEmpty(), qPrintable(id));
            QVERIFY2(!tool.value("effect").toString().isEmpty(), qPrintable(id));
            QCOMPARE(tool.value("inputSchema").toObject().value("type").toString(), QString("object"));
            QCOMPARE(tool.value("outputSchema").toObject().value("type").toString(), QString("object"));
            toolIds << id;
        }
        for (const auto &id : {"layer.list", "selection.tags", "feature.search", "qa.summary",
                               "view.snapshot", "selection.select"})
            QVERIFY2(toolIds.contains(id), id);

        // TC-02..05: read tools on an empty workspace.
        const auto layersEmpty = agent->call("layer.list");
        QVERIFY(layersEmpty.value("ok").toBool());
        QCOMPARE(layersEmpty.value("output").toObject().value("count").toInt(), 0);
        const auto searchEmpty = agent->call("feature.search", {{"query", "a"}});
        QVERIFY(searchEmpty.value("ok").toBool());
        QCOMPARE(searchEmpty.value("output").toObject().value("count").toInt(), 0);
        QVERIFY(!agent->call("feature.search", {{"query", ""}}).value("ok").toBool());
        QVERIFY(!agent->call("selection.tags").value("ok").toBool());
        const auto qaEmpty = agent->call("qa.summary");
        QVERIFY(qaEmpty.value("ok").toBool());
        const auto qaEmptyOut = qaEmpty.value("output").toObject();
        QVERIFY(!qaEmptyOut.value("topologyChecked").toBool());
        QVERIFY(!qaEmptyOut.value("attributesChecked").toBool());
        QVERIFY(!qaEmptyOut.value("qualityAvailable").toBool());
        QVERIFY(!qaEmptyOut.value("cleanAvailable").toBool());

        // TC-06..09: tools on a loaded sample with a selection.
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(!controller.fileLayers().isEmpty());
        const auto file = controller.fileLayers().first();
        QVERIFY(file.scene && !file.scene->pointIds.isEmpty());
        const qint64 pointId = file.scene->pointIds.first();
        canvas->selectFeature({file.id, file.scene, 0, 0});

        const auto layerList = agent->call("layer.list");
        QVERIFY(layerList.value("ok").toBool());
        const auto layerListOut = layerList.value("output").toObject();
        QCOMPARE(layerListOut.value("count").toInt(), 1);
        const auto layerFirst = layerListOut.value("layers").toArray().first().toObject();
        QCOMPARE(layerFirst.value("id").toString(), file.id);
        QCOMPARE(layerFirst.value("kind").toString(), QString("file"));
        QVERIFY(layerFirst.value("featureCount").toInt() > 0);
        QVERIFY(layerFirst.value("active").toBool());

        const auto selectionRead = agent->call("selection.read");
        QVERIFY(selectionRead.value("ok").toBool());
        QCOMPARE(selectionRead.value("output").toObject().value("id").toString(), QString::number(pointId));
        const auto tagsResult = agent->call("selection.tags");
        QVERIFY(tagsResult.value("ok").toBool());
        const auto tagsOut = tagsResult.value("output").toObject();
        QCOMPARE(tagsOut.value("id").toString(), QString::number(pointId));
        QCOMPARE(tagsOut.value("tagCount").toInt(), tagsOut.value("tags").toArray().size());
        const auto search = agent->call("feature.search", {{"query", QString::number(pointId)}});
        QVERIFY(search.value("ok").toBool());
        const auto searchOut = search.value("output").toObject();
        QVERIFY(searchOut.value("count").toInt() >= 1);
        const auto firstMatch = searchOut.value("matches").toArray().first().toObject();
        QCOMPARE(firstMatch.value("layerId").toString(), file.id);
        QCOMPARE(firstMatch.value("type").toString(), QString("node"));
        QCOMPARE(firstMatch.value("id").toString(), QString::number(pointId));

        const QString pointIdText = QString::number(pointId);
        QVERIFY(!agent->call("selection.select", {{"id", pointIdText}, {"type", "point"}, {"layerId", file.id}}).value("ok").toBool());
        QVERIFY(!agent->call("selection.select", {{"id", "abc"}, {"type", "node"}, {"layerId", file.id}}).value("ok").toBool());
        QVERIFY(!agent->call("selection.select", {{"id", "999999999"}, {"type", "node"}, {"layerId", file.id}}).value("ok").toBool());
        QVERIFY(!agent->call("selection.select", {{"id", pointIdText}, {"type", "node"}, {"layerId", "missing-layer"}}).value("ok").toBool());
        QCOMPARE(canvas->selectedElement().id(), pointId);

        canvas->clearSelection();
        QVERIFY(!canvas->selectedElement().valid());
        const auto selected = agent->call("selection.select", {{"id", pointIdText}, {"type", "node"}, {"layerId", file.id}});
        QVERIFY2(selected.value("ok").toBool(), qPrintable(selected.value("message").toString()));
        QVERIFY(canvas->selectedElement().valid());
        QCOMPARE(canvas->selectedElement().id(), pointId);
        const auto afterSelect = agent->call("selection.read").value("output").toObject();
        QCOMPARE(selected.value("output").toObject().value("name").toString(), afterSelect.value("name").toString());

        const auto snapshot = agent->call("view.snapshot");
        QVERIFY2(snapshot.value("ok").toBool(), qPrintable(snapshot.value("message").toString()));
        const auto snapshotOut = snapshot.value("output").toObject();
        const QString snapshotPath = snapshotOut.value("path").toString();
        QVERIFY(QFileInfo(snapshotPath).isFile());
        QFile png(snapshotPath);
        QVERIFY(png.open(QIODevice::ReadOnly));
        QCOMPARE(png.read(8).toHex(), QByteArray("89504e470d0a1a0a"));
        png.close();
        QVERIFY(snapshotOut.value("width").toInt() > 0 && snapshotOut.value("height").toInt() > 0);
        QFile::remove(snapshotPath);

        // TC-10: MCP is off by default; the settings dialog opens unchecked and stopped.
        bool initialChecked = true;
        QVERIFY(mcpSettingsState(&window, settingsAction, &initialChecked));
        QVERIFY(!initialChecked);
        QVERIFY(!QFile::exists(runtimeFile));
        {
            QLocalSocket probe;
            probe.connectToServer(serverName);
            QVERIFY(!probe.waitForConnected(300));
        }

        // TC-11: enabling via 设置 → MCP 服务… starts the local server.
        QVERIFY(setMcpEnabled(true));
        QVERIFY(QFile::exists(runtimeFile));
        QFile runtime(runtimeFile);
        QVERIFY(runtime.open(QIODevice::ReadOnly));
        const auto runtimeInfo = QJsonDocument::fromJson(runtime.readAll()).object();
        runtime.close();
        QCOMPARE(runtimeInfo.value("server").toString(), serverName);
        const QString token = runtimeInfo.value("token").toString();
        QVERIFY(!token.isEmpty());
        QCOMPARE(runtimeInfo.value("pid").toInteger(), QCoreApplication::applicationPid());
        QVERIFY(QSettings().value("agent/mcpEnabled").toBool());

        // TC-12: requests before hello are refused and the socket is closed.
        {
            McpTestClient unauth;
            QVERIFY(unauth.open(serverName));
            const auto response = unauth.request("listTools");
            QVERIFY(!response.value("ok").toBool());
            QTRY_VERIFY(unauth.socket.state() == QLocalSocket::UnconnectedState);
        }
        // TC-13: a wrong token is refused.
        {
            McpTestClient wrong;
            QVERIFY(wrong.open(serverName));
            const auto response = wrong.request("hello", {{"token", "wrong-token"}});
            QVERIFY(!response.value("ok").toBool());
            QTRY_VERIFY(wrong.socket.state() == QLocalSocket::UnconnectedState);
        }

        // TC-14: authenticated listTools only exposes read/view tools.
        McpTestClient client;
        QVERIFY(client.open(serverName));
        const auto hello = client.request("hello", {{"token", token}, {"client", "workbuddy-test/1.0"}});
        QVERIFY(hello.value("ok").toBool());
        QCOMPARE(hello.value("result").toObject().value("app").toString(), QString("osm_workbench"));
        const auto listed = client.request("listTools");
        QVERIFY(listed.value("ok").toBool());
        const auto listedTools = listed.value("result").toObject().value("tools").toArray();
        QStringList listedIds;
        for (const auto &value : listedTools) {
            const auto tool = value.toObject();
            listedIds << tool.value("id").toString();
            QVERIFY(tool.value("effect").toString() != "open_dialog");
        }
        QVERIFY(listedIds.contains("workspace.summary"));
        QVERIFY(listedIds.contains("layer.list"));
        QVERIFY(listedIds.contains("selection.select"));
        QVERIFY(listedIds.contains("view.snapshot"));
        QVERIFY(listedIds.contains("edit.begin"));
        QVERIFY(!listedIds.contains("org.example.demo.hello"));

        // TC-15: dialog tools are refused even when asked for by id.
        const auto forbidden = client.request("callTool", {{"name", "org.example.demo.hello"}, {"arguments", QJsonObject{}}});
        QVERIFY(forbidden.value("ok").toBool());
        QVERIFY(!forbidden.value("result").toObject().value("ok").toBool());

        // TC-16: read tools run without approval.
        const auto summaryCall = client.request("callTool", {{"name", "workspace.summary"}, {"arguments", QJsonObject{}}});
        QVERIFY(summaryCall.value("ok").toBool());
        const auto summaryResult = summaryCall.value("result").toObject();
        QVERIFY(summaryResult.value("ok").toBool());
        QCOMPARE(summaryResult.value("output").toObject().value("files").toInt(), 1);
        QVERIFY(!window.findChild<QDialog *>("McpApprovalDialog"));

        // Default mode executes immediately. The settings switch restores approvals.
        QVERIFY(client.request("callTool",{{"name","view.zoomin"}})["result"].toObject()["ok"].toBool());
        QVERIFY(!window.findChild<QDialog *>("McpApprovalDialog"));
        bool toggled=false;
        QTimer::singleShot(0,&window,[&] {
            auto *dlg=window.findChild<QDialog *>("McpSettingsDialog");
            if (!dlg) return;
            auto *toggle=dlg->findChild<QCheckBox *>("McpSettingsConfirmOperations");
            if (toggle && !toggle->isChecked()) { toggle->click(); toggled=toggle->isChecked(); }
            dlg->accept();
        });
        settingsAction->trigger();
        QVERIFY(toggled && QSettings().value("agent/mcpConfirmOperations").toBool());
        // TC-17: view tool waits for the approval dialog; deny leaves the zoom untouched.
        const double zoomBefore = canvas->zoom();
        client.send("callTool", {{"name", "view.zoomin"}, {"arguments", QJsonObject{}}});
        QTRY_VERIFY_WITH_TIMEOUT(window.findChild<QDialog *>("McpApprovalDialog") != nullptr, 3000);
        auto *approvalDialog = window.findChild<QDialog *>("McpApprovalDialog");
        auto *approvalLabel = approvalDialog->findChild<QLabel *>("McpApprovalLabel");
        auto *approvalAllow = approvalDialog->findChild<QPushButton *>("McpApprovalAllow");
        auto *approvalDeny = approvalDialog->findChild<QPushButton *>("McpApprovalDeny");
        auto *approvalRemember = approvalDialog->findChild<QCheckBox *>("McpApprovalRemember");
        QVERIFY(approvalLabel && approvalAllow && approvalDeny && approvalRemember);
        QTRY_VERIFY_WITH_TIMEOUT(approvalDialog->isVisible(), 3000);
        QVERIFY(approvalLabel->text().contains("workbuddy-test/1.0"));
        QVERIFY(approvalLabel->text().contains("放大一级"));
        QCOMPARE(canvas->zoom(), zoomBefore);
        approvalDeny->click();
        const auto denied = client.read();
        QVERIFY(denied.value("ok").toBool());
        const auto deniedResult = denied.value("result").toObject();
        QVERIFY(!deniedResult.value("ok").toBool());
        QVERIFY(deniedResult.value("message").toString().contains("拒绝"));
        QCOMPARE(canvas->zoom(), zoomBefore);
        QTRY_VERIFY_WITH_TIMEOUT(!approvalDialog->isVisible(), 2000);

        // TC-18: allow executes the view tool.
        client.send("callTool", {{"name", "view.zoomin"}, {"arguments", QJsonObject{}}});
        QTRY_VERIFY_WITH_TIMEOUT(approvalDialog->isVisible(), 3000);
        approvalAllow->click();
        const auto allowed = client.read();
        QVERIFY(allowed.value("ok").toBool());
        const auto allowedResult = allowed.value("result").toObject();
        QVERIFY2(allowedResult.value("ok").toBool(), qPrintable(allowedResult.value("message").toString()));
        const double zoomAfterAllow = canvas->zoom();
        QVERIFY(zoomAfterAllow > zoomBefore);
        QTRY_VERIFY_WITH_TIMEOUT(!approvalDialog->isVisible(), 2000);

        // TC-22: an unanswered approval times out, dismisses the dialog and is denied.
        qputenv("OSM_WORKBENCH_MCP_APPROVAL_TIMEOUT_MS", "500");
        client.send("callTool", {{"name", "view.zoomout"}, {"arguments", QJsonObject{}}});
        QTRY_VERIFY_WITH_TIMEOUT(approvalDialog->isVisible(), 3000);
        const auto timedOut = client.read(5000);
        qunsetenv("OSM_WORKBENCH_MCP_APPROVAL_TIMEOUT_MS");
        QVERIFY(timedOut.value("ok").toBool());
        const auto timedOutResult = timedOut.value("result").toObject();
        QVERIFY(!timedOutResult.value("ok").toBool());
        QVERIFY(timedOutResult.value("message").toString().contains("超时"));
        QCOMPARE(canvas->zoom(), zoomAfterAllow);
        QTRY_VERIFY_WITH_TIMEOUT(!approvalDialog->isVisible(), 2000);

        // TC-19: "remember" allows later view calls without another prompt.
        client.send("callTool", {{"name", "view.zoomout"}, {"arguments", QJsonObject{}}});
        QTRY_VERIFY_WITH_TIMEOUT(approvalDialog->isVisible(), 3000);
        approvalRemember->setChecked(true);
        approvalAllow->click();
        const auto remembered = client.read();
        QVERIFY(remembered.value("ok").toBool());
        QVERIFY(remembered.value("result").toObject().value("ok").toBool());
        const double zoomAfterRemember = canvas->zoom();
        QVERIFY(zoomAfterRemember < zoomAfterAllow);
        const auto unremembered = client.request("callTool", {{"name", "view.zoomout"}, {"arguments", QJsonObject{}}});
        QVERIFY(unremembered.value("ok").toBool());
        QVERIFY(unremembered.value("result").toObject().value("ok").toBool());
        QVERIFY(canvas->zoom() < zoomAfterRemember);
        QVERIFY(!approvalDialog->isVisible());
        approvalRemember->setChecked(false);

        // TC-20: every callTool decision is written to the audit log.
        QFile audit(auditFile);
        QVERIFY(audit.open(QIODevice::ReadOnly));
        const auto lines = QString::fromUtf8(audit.readAll()).split('\n', Qt::SkipEmptyParts);
        QVERIFY2(lines.size() >= 6, qPrintable(QString::number(lines.size())));
        QStringList decisions, auditTools;
        for (const auto &line : lines) {
            const auto entry = QJsonDocument::fromJson(line.toUtf8()).object();
            QVERIFY(!entry.value("time").toString().isEmpty());
            QVERIFY(!entry.value("client").toString().isEmpty());
            QVERIFY(!entry.value("tool").toString().isEmpty());
            QVERIFY(entry.contains("arguments"));
            QVERIFY(entry.contains("decision"));
            QVERIFY(entry.contains("ok"));
            QVERIFY(entry.contains("message"));
            decisions << entry.value("decision").toString();
            auditTools << entry.value("tool").toString();
        }
        QVERIFY(decisions.contains("auto"));
        QVERIFY(decisions.contains("approved"));
        QVERIFY(decisions.contains("denied"));
        QVERIFY(auditTools.contains("view.zoomin"));

        // TC-21: disabling via the settings dialog stops the endpoint and removes the runtime file.
        client.socket.disconnectFromServer();
        QTRY_VERIFY(client.socket.state() == QLocalSocket::UnconnectedState);
        QVERIFY(setMcpEnabled(false));
        QVERIFY(!QFile::exists(runtimeFile));
        QVERIFY(!QSettings().value("agent/mcpEnabled").toBool());
        {
            QLocalSocket probeAfter;
            probeAfter.connectToServer(serverName);
            QVERIFY(!probeAfter.waitForConnected(300));
        }
    }

    void agentMcpStdioBridge()
    {
        QSettings().clear();
        QSettings().setValue("agent/mcpConfirmOperations",true);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString runtimeFile = temp.filePath("mcp-runtime.json");
        const QString auditFile = temp.filePath("mcp-audit.log");
        const QString serverName = QString("osm_workbench_test_bridge_%1").arg(QCoreApplication::applicationPid());
        qputenv("OSM_WORKBENCH_MCP_RUNTIME_FILE", runtimeFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_AUDIT_FILE", auditFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_SERVER_NAME", serverName.toUtf8());
        const auto cleanupEnv = qScopeGuard([] {
            qunsetenv("OSM_WORKBENCH_MCP_RUNTIME_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_AUDIT_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_SERVER_NAME");
        });

        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *canvas = window.findChild<app::MapCanvasWidget *>();
        QVERIFY(canvas);
        auto *settingsAction = window.findChild<QAction *>("actionMcpSettings");
        QVERIFY(settingsAction);
        const auto setMcpEnabled = [&window, settingsAction](bool enabled) {
            bool ok = false;
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = window.findChild<QDialog *>("McpSettingsDialog");
                if (!dialog) return;
                auto *toggle = dialog->findChild<QCheckBox *>("McpSettingsEnabled");
                auto *status = dialog->findChild<QLabel *>("McpSettingsStatus");
                if (!toggle || !status) return;
                toggle->setChecked(enabled);
                ok = status->text().contains(enabled ? QStringLiteral("运行中") : QStringLiteral("已关闭"));
                dialog->accept();
            });
            settingsAction->trigger();
            return ok;
        };
        QVERIFY(setMcpEnabled(true));
        QVERIFY(QFile::exists(runtimeFile));

#ifdef Q_OS_WIN
        const QString exe = QCoreApplication::applicationDirPath() + "/osm_workbench.exe";
#else
        const QString exe = QCoreApplication::applicationDirPath() + "/osm_workbench";
#endif
        QVERIFY2(QFileInfo::exists(exe), qPrintable(exe));

        QProcess bridge;
        bridge.start(exe, {"--mcp"});
        QVERIFY2(bridge.waitForStarted(5000), qPrintable(bridge.errorString()));
        QByteArray outBuffer;
        const auto send = [&bridge](const QJsonObject &message) {
            bridge.write(mcpRequestLine(message));
        };
        const auto readMessage = [&] { return waitForMcpLine(bridge, outBuffer, 8000); };

        // TC-23: initialize handshake.
        send({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "initialize"},
              {"params", QJsonObject{{"protocolVersion", "2025-06-18"}, {"capabilities", QJsonObject{}},
                  {"clientInfo", QJsonObject{{"name", "workbuddy-test"}, {"version", "1.0"}}}}}});
        const auto init = readMessage();
        QCOMPARE(init.value("id").toInt(), 1);
        const auto initResult = init.value("result").toObject();
        QCOMPARE(initResult.value("protocolVersion").toString(), QString("2025-06-18"));
        QCOMPARE(initResult.value("serverInfo").toObject().value("name").toString(), QString("osm-workbench"));
        QVERIFY(initResult.value("capabilities").toObject().contains("tools"));

        // TC-24: notifications get no response; tools/list maps ids to MCP names.
        send({{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}});
        send({{"jsonrpc", "2.0"}, {"id", 2}, {"method", "tools/list"}});
        const auto listResponse = readMessage();
        QCOMPARE(listResponse.value("id").toInt(), 2);
        const auto tools = listResponse.value("result").toObject().value("tools").toArray();
        QVERIFY(!tools.isEmpty());
        QStringList names;
        for (const auto &value : tools) {
            const auto tool = value.toObject();
            const auto name = tool.value("name").toString();
            names << name;
            QVERIFY(!name.contains('.'));
            QVERIFY(!tool.value("description").toString().isEmpty());
            QCOMPARE(tool.value("inputSchema").toObject().value("type").toString(), QString("object"));
        }
        QVERIFY(names.contains("workspace_summary"));
        QVERIFY(names.contains("layer_list"));
        QVERIFY(names.contains("view_snapshot"));
        QVERIFY(names.contains("edit_state"));
        QVERIFY(!names.contains("org_example_demo_hello"));

        // TC-25: read tool returns text content with message and JSON output.
        send({{"jsonrpc", "2.0"}, {"id", 3}, {"method", "tools/call"},
              {"params", QJsonObject{{"name", "workspace_summary"}, {"arguments", QJsonObject{}}}}});
        const auto summary = readMessage();
        QCOMPARE(summary.value("id").toInt(), 3);
        QVERIFY(!summary.contains("error"));
        const auto summaryResult = summary.value("result").toObject();
        QVERIFY(!summaryResult.value("isError").toBool());
        const auto summaryContent = summaryResult.value("content").toArray().first().toObject();
        QCOMPARE(summaryContent.value("type").toString(), QString("text"));
        QVERIFY(summaryContent.value("text").toString().contains("文件图层"));

        // TC-26: snapshot returns a real PNG path in the text output.
        send({{"jsonrpc", "2.0"}, {"id", 4}, {"method", "tools/call"},
              {"params", QJsonObject{{"name", "view_snapshot"}, {"arguments", QJsonObject{}}}}});
        const auto snapshot = readMessage();
        QCOMPARE(snapshot.value("id").toInt(), 4);
        const auto snapshotResult = snapshot.value("result").toObject();
        QVERIFY(!snapshotResult.value("isError").toBool());
        const QString snapshotText = snapshotResult.value("content").toArray().first().toObject()
                                         .value("text").toString();
        const int textBreak = snapshotText.indexOf('\n');
        QVERIFY(textBreak > 0);
        const auto snapshotOutput = QJsonDocument::fromJson(snapshotText.mid(textBreak + 1).toUtf8()).object();
        const QString snapshotPath = snapshotOutput.value("path").toString();
        QVERIFY(QFileInfo(snapshotPath).isFile());
        QFile::remove(snapshotPath);

        // TC-27: view tool stays pending until the user approves it in the dialog.
        const double zoomBefore = canvas->zoom();
        send({{"jsonrpc", "2.0"}, {"id", 5}, {"method", "tools/call"},
              {"params", QJsonObject{{"name", "view_zoomin"}, {"arguments", QJsonObject{}}}}});
        QJsonObject zoomResponse;
        QElapsedTimer waitTimer;
        waitTimer.start();
        while (waitTimer.elapsed() < 8000) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            if (bridge.bytesAvailable() > 0) outBuffer.append(bridge.readAll());
            const qsizetype newline = outBuffer.indexOf('\n');
            if (newline >= 0) {
                const QByteArray line = outBuffer.left(newline).trimmed();
                outBuffer.remove(0, newline + 1);
                if (!line.isEmpty()) {
                    zoomResponse = QJsonDocument::fromJson(line).object();
                    break;
                }
            }
            if (auto *dialog = window.findChild<QDialog *>("McpApprovalDialog")) {
                if (dialog->isVisible()) {
                    if (auto *allowButton = dialog->findChild<QPushButton *>("McpApprovalAllow"))
                        allowButton->click();
                }
            }
            QTest::qWait(5);
        }
        QVERIFY2(!zoomResponse.isEmpty(), "no response for view_zoomin");
        QCOMPARE(zoomResponse.value("id").toInt(), 5);
        const auto zoomResult = zoomResponse.value("result").toObject();
        QVERIFY2(!zoomResult.value("isError").toBool(), qPrintable(zoomResult.value("content").toArray().first().toObject().value("text").toString()));
        QVERIFY(canvas->zoom() > zoomBefore);

        // TC-28: protocol-level errors.
        bridge.write("not json\n");
        const auto parseError = readMessage();
        QCOMPARE(parseError.value("error").toObject().value("code").toInt(), -32700);
        QVERIFY(parseError.value("id").isNull());
        send({{"jsonrpc", "2.0"}, {"id", 6}, {"method", "foo/bar"}});
        const auto unknown = readMessage();
        QCOMPARE(unknown.value("id").toInt(), 6);
        QCOMPARE(unknown.value("error").toObject().value("code").toInt(), -32601);

        // An edit-related read tool runs through the bridge without confirmation.
        send({{"jsonrpc", "2.0"}, {"id", 7}, {"method", "tools/call"},
              {"params", QJsonObject{{"name", "edit_state"}, {"arguments", QJsonObject{}}}}});
        const auto editState = readMessage();
        QCOMPARE(editState.value("id").toInt(), 7);
        const auto editStateResult = editState.value("result").toObject();
        QVERIFY(!editStateResult.value("isError").toBool());
        QVERIFY(editStateResult.value("content").toArray().first().toObject()
                    .value("text").toString().contains("编辑"));

        // TC-29: closing stdin lets the bridge exit cleanly.
        bridge.closeWriteChannel();
        QVERIFY(bridge.waitForFinished(5000));
        QCOMPARE(bridge.exitStatus(), QProcess::NormalExit);
        QCOMPARE(bridge.exitCode(), 0);

        // TC-30: without an enabled GUI endpoint tools/list reports a JSON-RPC error.
        QVERIFY(setMcpEnabled(false));
        QVERIFY(!QFile::exists(runtimeFile));
        QProcess offline;
        offline.start(exe, {"--mcp"});
        QVERIFY(offline.waitForStarted(5000));
        QByteArray offlineBuffer;
        offline.write(mcpRequestLine(QJsonObject{{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}}));
        const auto offlineResponse = waitForMcpLine(offline, offlineBuffer, 8000);
        QCOMPARE(offlineResponse.value("error").toObject().value("code").toInt(), -32000);
        QVERIFY(offlineResponse.value("error").toObject().value("message").toString().contains("MCP"));
        QTRY_VERIFY(window.findChild<QMessageBox *>("McpEnablePrompt"));
        window.findChild<QMessageBox *>("McpEnablePrompt")->reject();
        QTRY_VERIFY(!window.findChild<QMessageBox *>("McpEnablePrompt"));
        offline.write(mcpRequestLine({{"jsonrpc","2.0"},{"id",2},{"method","tools/list"}}));
        QVERIFY(waitForMcpLine(offline,offlineBuffer,8000).contains("error"));
        QTRY_VERIFY(!QFile::exists(runtimeFile+".request"));
        QVERIFY(!window.findChild<QMessageBox *>("McpEnablePrompt"));
        QVERIFY(setMcpEnabled(true));
        offline.write(mcpRequestLine({{"jsonrpc","2.0"},{"id",3},{"method","tools/list"}}));
        QVERIFY(waitForMcpLine(offline,offlineBuffer,8000).contains("result"));
        QVERIFY(!window.findChild<QMessageBox *>("McpEnablePrompt"));
        QVERIFY(setMcpEnabled(false));
        offline.write(mcpRequestLine({{"jsonrpc","2.0"},{"id",4},{"method","tools/list"}}));
        QVERIFY(waitForMcpLine(offline,offlineBuffer,8000).contains("error"));
        QTRY_VERIFY(window.findChild<QMessageBox *>("McpEnablePrompt"));
        auto *prompt=window.findChild<QMessageBox *>("McpEnablePrompt");
        for (auto *button : prompt->buttons())
            if (prompt->buttonRole(button)==QMessageBox::AcceptRole) { button->click(); break; }
        QTRY_VERIFY(QFile::exists(runtimeFile));
        QVERIFY(setMcpEnabled(false));
        offline.closeWriteChannel();
        QVERIFY(offline.waitForFinished(5000));
        QCOMPARE(offline.exitCode(), 0);
    }

    void agentMcpEditing()
    {
        QSettings().clear();
        QSettings().setValue("agent/mcpConfirmOperations",true);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString runtimeFile = temp.filePath("mcp-runtime.json");
        const QString auditFile = temp.filePath("mcp-audit.log");
        const QString serverName = QString("osm_workbench_test_edit_%1").arg(QCoreApplication::applicationPid());
        qputenv("OSM_WORKBENCH_MCP_RUNTIME_FILE", runtimeFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_AUDIT_FILE", auditFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_SERVER_NAME", serverName.toUtf8());
        const auto cleanupEnv = qScopeGuard([] {
            qunsetenv("OSM_WORKBENCH_MCP_RUNTIME_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_AUDIT_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_SERVER_NAME");
        });

        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *settingsAction = window.findChild<QAction *>("actionMcpSettings");
        QVERIFY(settingsAction);
        const auto *agent = window.workbenchAgent();
        QVERIFY(agent);
        // Typed input schema: a string where a number is required is rejected.
        QVERIFY(!agent->call("edit.create_node",
                             {{"lon", "116.4"}, {"lat", 39.9}, {"tags", QJsonObject{}}})["ok"].toBool());

        const auto setMcpEnabled = [&window, settingsAction](bool enabled) {
            bool ok = false;
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = window.findChild<QDialog *>("McpSettingsDialog");
                if (!dialog) return;
                auto *toggle = dialog->findChild<QCheckBox *>("McpSettingsEnabled");
                auto *status = dialog->findChild<QLabel *>("McpSettingsStatus");
                if (!toggle || !status) return;
                toggle->setChecked(enabled);
                ok = status->text().contains(enabled ? QStringLiteral("运行中") : QStringLiteral("已关闭"));
                dialog->accept();
            });
            settingsAction->trigger();
            return ok;
        };
        QVERIFY(setMcpEnabled(true));
        QFile runtime(runtimeFile);
        QVERIFY(runtime.open(QIODevice::ReadOnly));
        const QString token = QJsonDocument::fromJson(runtime.readAll()).object().value("token").toString();
        runtime.close();
        QVERIFY(!token.isEmpty());

        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(!controller.fileLayers().isEmpty());
        const auto file = controller.fileLayers().first();
        QVERIFY(file.scene && file.scene->pointIds.size() >= 2);
        const QString sourcePath = file.path;
        QFile source(sourcePath);
        QVERIFY(source.open(QIODevice::ReadOnly));
        const QByteArray sourceBytes = source.readAll();
        source.close();
        const qint64 existingNode = file.scene->pointIds.first();
        qint64 otherNode = 0;
        for (const qint64 id : file.scene->pointIds)
            if (id != existingNode) { otherNode = id; break; }
        QVERIFY(otherNode != 0);

        McpTestClient client;
        QVERIFY(client.open(serverName));
        const auto hello = client.request("hello", {{"token", token}, {"client", "workbuddy-edit/1.0"}});
        QVERIFY(hello.value("ok").toBool());

        // Tool list exposes edit tools and still no open_dialog tools.
        const auto listed = client.request("listTools");
        QVERIFY(listed.value("ok").toBool());
        QStringList listedIds;
        for (const auto &value : listed.value("result").toObject().value("tools").toArray()) {
            const auto tool = value.toObject();
            listedIds << tool.value("id").toString();
            QVERIFY(tool.value("effect").toString() != "open_dialog");
        }
        for (const auto &id : {"edit.state", "element.read", "edit.begin", "edit.end", "edit.create_node",
                               "edit.create_way", "edit.create_line", "edit.create_area",
                               "edit.move_node", "edit.set_tags", "edit.delete",
                               "edit.undo", "edit.redo"})
            QVERIFY2(listedIds.contains(id), id);

        const auto waitForDialog = [&]() -> QDialog * {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < 4000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                auto *dialog = window.findChild<QDialog *>("McpApprovalDialog");
                if (dialog && dialog->isVisible()) return dialog;
                QTest::qWait(5);
            }
            return nullptr;
        };
        const auto toolCall = [&](const QString &name, const QJsonObject &arguments, bool allow,
                                  const QString &headingPart) -> QJsonObject {
            client.send("callTool", QJsonObject{{"name", name}, {"arguments", arguments}});
            QDialog *dialog = waitForDialog();
            if (!dialog) return QJsonObject{{"error", "approval dialog did not appear"}};
            auto *heading = dialog->findChild<QLabel *>("McpApprovalHeading");
            if (!heading || !heading->text().contains(headingPart))
                return QJsonObject{{"error", "unexpected heading"}};
            if (allow) dialog->findChild<QPushButton *>("McpApprovalAllow")->click();
            else dialog->findChild<QPushButton *>("McpApprovalDeny")->click();
            const auto response = client.read(15000);
            if (response.isEmpty()) return QJsonObject{{"error", "no response"}};
            return response;
        };
        const auto callOutput = [](const QJsonObject &response) {
            return response.value("result").toObject();
        };

        // A "remember view permissions" grant must not skip per-call edit confirmation.
        client.send("callTool", QJsonObject{{"name", "view.zoomfit"}, {"arguments", QJsonObject{}}});
        QDialog *viewDialog = waitForDialog();
        QVERIFY(viewDialog);
        auto *remember = viewDialog->findChild<QCheckBox *>("McpApprovalRemember");
        QVERIFY(remember && remember->isVisible());
        remember->setChecked(true);
        viewDialog->findChild<QPushButton *>("McpApprovalAllow")->click();
        const auto zoomFit = client.read(5000);
        QVERIFY(zoomFit.value("result").toObject().value("ok").toBool());

        // edit.begin still shows the edit confirmation dialog and waits for completion.
        auto response = toolCall("edit.begin", QJsonObject{}, true, "修改工作区");
        QVERIFY2(!response.contains("error"), qPrintable(response.value("error").toString()));
        QVERIFY(response.value("ok").toBool());
        auto result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        QVERIFY(result.value("output").toObject().value("editing").toBool());

        auto stateResp = client.request("callTool", QJsonObject{{"name", "edit.state"}, {"arguments", QJsonObject{}}});
        QVERIFY2(stateResp.value("result").toObject().value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(stateResp).toJson(QJsonDocument::Compact))));
        QVERIFY(stateResp.value("result").toObject().value("output").toObject().value("editing").toBool());
        // The control server also accepts the MCP spelling of tool names (dots -> underscores).
        const auto mcpNamed = client.request("callTool", QJsonObject{{"name", "edit_state"}, {"arguments", QJsonObject{}}});
        QVERIFY2(mcpNamed.value("result").toObject().value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(mcpNamed).toJson(QJsonDocument::Compact))));

        const auto readNode = [&](qint64 id) {
            const auto resp = client.request("callTool", QJsonObject{{"name", "element.read"},
                {"arguments", QJsonObject{{"type", "node"}, {"id", id}}}});
            return resp.value("result").toObject().value("output").toObject();
        };
        const auto tagValue = [](const QJsonObject &element, const QString &key) {
            for (const auto &value : element.value("tags").toArray()) {
                const auto tag = value.toObject();
                if (tag.value("key").toString() == key) return tag.value("value").toString();
            }
            return QString();
        };
        auto nodeInfo = readNode(existingNode);
        QVERIFY(nodeInfo.value("exists").toBool());
        QCOMPARE(nodeInfo.value("id").toString(), QString::number(existingNode));
        QVERIFY(nodeInfo.contains("lon") && nodeInfo.contains("lat"));

        // Deny a create: nothing changes.
        response = toolCall("edit.create_node",
                            QJsonObject{{"lon", 116.4}, {"lat", 39.9}, {"tags", QJsonObject{{"name", "denied"}}}},
                            false, "修改工作区");
        QVERIFY2(!response.contains("error"), qPrintable(response.value("error").toString()));
        result = response.value("result").toObject();
        QVERIFY(!result.value("ok").toBool());
        QVERIFY(result.value("message").toString().contains("拒绝"));

        // Allow create_node.
        response = toolCall("edit.create_node",
                            QJsonObject{{"lon", 116.4}, {"lat", 39.9},
                                        {"tags", QJsonObject{{"name", "MCP测试点"}, {"amenity", "bench"}}}},
                            true, "修改工作区");
        QVERIFY2(!response.contains("error"), qPrintable(response.value("error").toString()));
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        auto out = result.value("output").toObject();
        QCOMPARE(out.value("type").toString(), QString("node"));
        const qint64 newNode = out.value("id").toString().toLongLong();
        QVERIFY(newNode < 0);
        QVERIFY(out.value("undoDepth").toInt() >= 1);

        nodeInfo = readNode(newNode);
        QVERIFY(nodeInfo.value("exists").toBool());
        QCOMPARE(nodeInfo.value("id").toString(), QString::number(newNode));
        QCOMPARE(tagValue(nodeInfo, "name"), QString("MCP测试点"));
        QCOMPARE(tagValue(nodeInfo, "amenity"), QString("bench"));
        QVERIFY(qAbs(nodeInfo.value("lon").toDouble() - 116.4) < 1e-9);
        QVERIFY(qAbs(nodeInfo.value("lat").toDouble() - 39.9) < 1e-9);

        // move_node keeps tags and updates coordinates.
        response = toolCall("edit.move_node", QJsonObject{{"id", newNode}, {"lon", 116.401}, {"lat", 39.901}},
                            true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        nodeInfo = readNode(newNode);
        QVERIFY(qAbs(nodeInfo.value("lon").toDouble() - 116.401) < 1e-9);
        QVERIFY(qAbs(nodeInfo.value("lat").toDouble() - 39.901) < 1e-9);
        QCOMPARE(tagValue(nodeInfo, "name"), QString("MCP测试点"));

        // set_tags replaces the whole tag set.
        response = toolCall("edit.set_tags",
                            QJsonObject{{"type", "node"}, {"id", newNode},
                                        {"tags", QJsonObject{{"name", "改名点"}, {"note", "x"}}}},
                            true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        nodeInfo = readNode(newNode);
        QCOMPARE(tagValue(nodeInfo, "name"), QString("改名点"));
        QCOMPARE(tagValue(nodeInfo, "note"), QString("x"));
        QCOMPARE(nodeInfo.value("tagCount").toInt(), 2);

        // create_way references the new node and an existing one.
        response = toolCall("edit.create_way",
                            QJsonObject{{"nodeIds", QJsonArray{newNode, otherNode}},
                                        {"tags", QJsonObject{{"highway", "path"}}}},
                            true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        out = result.value("output").toObject();
        QCOMPARE(out.value("type").toString(), QString("way"));
        const qint64 newWay = out.value("id").toString().toLongLong();
        QVERIFY(newWay < 0);
        const auto readWay = [&](qint64 id) {
            const auto resp = client.request("callTool", QJsonObject{{"name", "element.read"},
                {"arguments", QJsonObject{{"type", "way"}, {"id", id}}}});
            return resp.value("result").toObject().value("output").toObject();
        };
        QVERIFY(readWay(newWay).value("exists").toBool());
        QCOMPARE(readWay(newWay).value("nodeIds").toArray().size(), 2);

        // undo removes the way, redo restores it.
        response = toolCall("edit.undo", QJsonObject{}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        QVERIFY(result.value("output").toObject().value("undone").toBool());
        QVERIFY(result.value("output").toObject().value("canRedo").toBool());
        QVERIFY(!readWay(newWay).value("exists").toBool());
        response = toolCall("edit.redo", QJsonObject{}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        QVERIFY(!result.value("output").toObject().value("undone").toBool());
        QVERIFY(readWay(newWay).value("exists").toBool());

        // Deleting a node that is referenced by a way is rejected asynchronously.
        response = toolCall("edit.delete", QJsonObject{{"type", "node"}, {"id", newNode}}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY(!result.value("ok").toBool());
        QVERIFY2(result.value("message").toString().contains("不能删除节点"), qPrintable(result.value("message").toString()));
        QVERIFY(readNode(newNode).value("exists").toBool());

        // Delete the way first, then the node.
        response = toolCall("edit.delete", QJsonObject{{"type", "way"}, {"id", newWay}}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        response = toolCall("edit.delete", QJsonObject{{"type", "node"}, {"id", newNode}}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        QVERIFY(!readNode(newNode).value("exists").toBool());

        // End the editing session: workspace keeps the edits, source file is untouched.
        response = toolCall("edit.end", QJsonObject{}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        QVERIFY(!result.value("output").toObject().value("editing").toBool());
        QVERIFY(controller.fileLayers().first().modified);
        QVERIFY(!controller.editing());
        QFile sourceAfter(sourcePath);
        QVERIFY(sourceAfter.open(QIODevice::ReadOnly));
        QCOMPARE(sourceAfter.readAll(), sourceBytes);

        // After edit.end, edit tools still ask for confirmation and then fail politely.
        response = toolCall("edit.create_node",
                            QJsonObject{{"lon", 116.4}, {"lat", 39.9}, {"tags", QJsonObject{}}},
                            true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY(!result.value("ok").toBool());
        QVERIFY2(result.value("message").toString().contains("编辑会话"), qPrintable(result.value("message").toString()));

        // Remember-edits session opt-in: checking it on one edit confirmation skips later edit dialogs.
        client.send("callTool", QJsonObject{{"name", "edit.begin"}, {"arguments", QJsonObject{}}});
        QDialog *secondEditDialog = waitForDialog();
        QVERIFY(secondEditDialog);
        auto *editRemember = secondEditDialog->findChild<QCheckBox *>("McpApprovalRemember");
        QVERIFY(editRemember && editRemember->isVisible());
        QVERIFY(editRemember->text().contains(QStringLiteral("编辑")));
        editRemember->setChecked(true);
        secondEditDialog->findChild<QPushButton *>("McpApprovalAllow")->click();
        const auto rememberedBegin = client.read(15000);
        QVERIFY2(rememberedBegin.value("result").toObject().value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(rememberedBegin).toJson(QJsonDocument::Compact))));

        client.send("callTool", QJsonObject{{"name", "edit.create_line"},
            {"arguments", QJsonObject{{"tags", QJsonObject{{"highway", "path"}}},
                {"coordinates", QJsonArray{QJsonObject{{"lon", 116.4}, {"lat", 39.9}},
                                          QJsonObject{{"lon", 116.401}, {"lat", 39.9}}}}}}});
        const auto lineResponse = client.read(15000);
        QVERIFY2(lineResponse.value("result").toObject().value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(lineResponse).toJson(QJsonDocument::Compact))));
        const auto lineOut = lineResponse.value("result").toObject().value("output").toObject();
        QCOMPARE(lineOut.value("type").toString(), QString("way"));
        QVERIFY(lineOut.value("id").toString().toLongLong() < 0);

        client.send("callTool", QJsonObject{{"name", "edit.create_area"},
            {"arguments", QJsonObject{{"tags", QJsonObject{{"building", "yes"}}},
                {"coordinates", QJsonArray{QJsonObject{{"lon", 116.402}, {"lat", 39.9}},
                                          QJsonObject{{"lon", 116.403}, {"lat", 39.9}},
                                          QJsonObject{{"lon", 116.403}, {"lat", 39.901}}}}}}});
        const auto areaResponse = client.read(15000);
        QVERIFY2(areaResponse.value("result").toObject().value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(areaResponse).toJson(QJsonDocument::Compact))));
        const auto areaOut = areaResponse.value("result").toObject().value("output").toObject();
        QCOMPARE(areaOut.value("type").toString(), QString("way"));
        const qint64 areaWay = areaOut.value("id").toString().toLongLong();
        QVERIFY(areaWay < 0);
        auto *reusedDialog = window.findChild<QDialog *>("McpApprovalDialog");
        QVERIFY(!reusedDialog || !reusedDialog->isVisible());
        const auto areaInfoResp = client.request("callTool", QJsonObject{{"name", "element.read"},
            {"arguments", QJsonObject{{"type", "way"}, {"id", areaWay}}}});
        const auto areaInfo = areaInfoResp.value("result").toObject().value("output").toObject();
        QVERIFY(areaInfo.value("exists").toBool());
        const auto areaNodes = areaInfo.value("nodeIds").toArray();
        QCOMPARE(areaNodes.size(), 4);
        QCOMPARE(areaNodes.first().toDouble(), areaNodes.last().toDouble());
        QCOMPARE(tagValue(areaInfo, "building"), QString("yes"));
        QCOMPARE(tagValue(areaInfo, "area"), QString("yes"));

        // edit.end is also auto-approved (effect=edit) while remember-edits is on.
        const auto autoEnd = client.request("callTool", QJsonObject{{"name", "edit.end"}, {"arguments", QJsonObject{}}});
        QVERIFY2(autoEnd.value("result").toObject().value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(autoEnd).toJson(QJsonDocument::Compact))));
        QVERIFY(!controller.editing());

        // Audit log records approved / denied edit decisions.
        QFile audit(auditFile);
        QVERIFY(audit.open(QIODevice::ReadOnly));
        const auto auditLines = QString::fromUtf8(audit.readAll()).split('\n', Qt::SkipEmptyParts);
        bool approvedCreate = false, deniedCreate = false, failedDelete = false, autoEdit = false;
        for (const auto &line : auditLines) {
            const auto entry = QJsonDocument::fromJson(line.toUtf8()).object();
            const QString tool = entry.value("tool").toString();
            const QString decision = entry.value("decision").toString();
            const bool ok = entry.value("ok").toBool();
            if (tool == "edit.create_node" && decision == "approved" && ok) approvedCreate = true;
            if (tool == "edit.create_node" && decision == "denied") deniedCreate = true;
            if (tool == "edit.delete" && decision == "approved" && !ok) failedDelete = true;
            if (decision == "auto-edit" && ok) autoEdit = true;
        }
        QVERIFY(approvedCreate);
        QVERIFY(deniedCreate);
        QVERIFY(failedDelete);
        QVERIFY(autoEdit);

        client.socket.disconnectFromServer();
        QTRY_VERIFY(client.socket.state() == QLocalSocket::UnconnectedState);
        QVERIFY(setMcpEnabled(false));
        QVERIFY(!QFile::exists(runtimeFile));
    }

    void agentMcpFiles()
    {
        QSettings().clear();
        QSettings().setValue("agent/mcpConfirmOperations",true);
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const QString runtimeFile = temp.filePath("mcp-runtime.json");
        const QString auditFile = temp.filePath("mcp-audit.log");
        const QString serverName = QString("osm_workbench_test_files_%1").arg(QCoreApplication::applicationPid());
        qputenv("OSM_WORKBENCH_MCP_RUNTIME_FILE", runtimeFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_AUDIT_FILE", auditFile.toUtf8());
        qputenv("OSM_WORKBENCH_MCP_SERVER_NAME", serverName.toUtf8());
        const auto cleanupEnv = qScopeGuard([] {
            qunsetenv("OSM_WORKBENCH_MCP_RUNTIME_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_AUDIT_FILE");
            qunsetenv("OSM_WORKBENCH_MCP_SERVER_NAME");
        });

        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *settingsAction = window.findChild<QAction *>("actionMcpSettings");
        QVERIFY(settingsAction);

        // The UI exposes both new commands in the feature catalog / menu.
        const auto *newSpec = app::FeatureCatalog::find(QStringLiteral("file.new.osm"));
        QVERIFY(newSpec);
        QCOMPARE(static_cast<int>(newSpec->status), static_cast<int>(app::FeatureStatus::Implemented));
        QVERIFY(newSpec->title.contains(QStringLiteral("新建 OSM 文件")));
        const auto *exportSpec = app::FeatureCatalog::find(QStringLiteral("file.export.osm"));
        QVERIFY(exportSpec);
        QCOMPARE(static_cast<int>(exportSpec->status), static_cast<int>(app::FeatureStatus::Implemented));
        QVERIFY(exportSpec->title.contains(QStringLiteral("OSM XML")));
        bool foundNewAction = false;
        for (const auto &action : window.findChildren<QAction *>())
            if (action->data().toString() == QStringLiteral("file.new.osm")
                && action->text().contains(QStringLiteral("新建 OSM 文件")))
                foundNewAction = true;
        QVERIFY(foundNewAction);

        const auto setMcpEnabled = [&window, settingsAction](bool enabled) {
            bool ok = false;
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = window.findChild<QDialog *>("McpSettingsDialog");
                if (!dialog) return;
                auto *toggle = dialog->findChild<QCheckBox *>("McpSettingsEnabled");
                auto *status = dialog->findChild<QLabel *>("McpSettingsStatus");
                if (!toggle || !status) return;
                toggle->setChecked(enabled);
                ok = status->text().contains(enabled ? QStringLiteral("运行中") : QStringLiteral("已关闭"));
                dialog->accept();
            });
            settingsAction->trigger();
            return ok;
        };
        QVERIFY(setMcpEnabled(true));
        QFile runtime(runtimeFile);
        QVERIFY(runtime.open(QIODevice::ReadOnly));
        const QString token = QJsonDocument::fromJson(runtime.readAll()).object().value("token").toString();
        runtime.close();
        QVERIFY(!token.isEmpty());

        McpTestClient client;
        QVERIFY(client.open(serverName));
        const auto hello = client.request("hello", {{"token", token}, {"client", "workbuddy-files/1.0"}});
        QVERIFY(hello.value("ok").toBool());

        const auto listed = client.request("listTools");
        QVERIFY(listed.value("ok").toBool());
        QStringList listedIds;
        for (const auto &value : listed.value("result").toObject().value("tools").toArray()) {
            const auto tool = value.toObject();
            listedIds << tool.value("id").toString();
            QVERIFY(tool.value("effect").toString() != "open_dialog");
        }
        QVERIFY(listedIds.contains("layer.new"));
        QVERIFY(listedIds.contains("layer.export"));

        const auto waitForDialog = [&]() -> QDialog * {
            QElapsedTimer timer;
            timer.start();
            while (timer.elapsed() < 4000) {
                QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
                auto *dialog = window.findChild<QDialog *>("McpApprovalDialog");
                if (dialog && dialog->isVisible()) return dialog;
                QTest::qWait(5);
            }
            return nullptr;
        };
        const auto toolCall = [&](const QString &name, const QJsonObject &arguments, bool allow,
                                  const QString &headingPart) -> QJsonObject {
            client.send("callTool", QJsonObject{{"name", name}, {"arguments", arguments}});
            QDialog *dialog = waitForDialog();
            if (!dialog) return QJsonObject{{"error", "approval dialog did not appear"}};
            auto *heading = dialog->findChild<QLabel *>("McpApprovalHeading");
            if (!heading || !heading->text().contains(headingPart))
                return QJsonObject{{"error", "unexpected heading"}};
            auto *remember = dialog->findChild<QCheckBox *>("McpApprovalRemember");
            if (heading->text().contains(QStringLiteral("写入本机文件"))
                && remember && remember->isVisible())
                return QJsonObject{{"error", "file confirmation should not offer remember opt-in"}};
            if (allow) dialog->findChild<QPushButton *>("McpApprovalAllow")->click();
            else dialog->findChild<QPushButton *>("McpApprovalDeny")->click();
            const auto response = client.read(15000);
            if (response.isEmpty()) return QJsonObject{{"error", "no response"}};
            return response;
        };

        // TC-42: create a brand-new blank OSM layer through MCP.
        const QString newLayerPath = temp.filePath("mcp_new_layer.osm");
        auto response = toolCall("layer.new", QJsonObject{{"path", newLayerPath}}, true, "写入本机文件");
        QVERIFY2(!response.contains("error"), qPrintable(response.value("error").toString()));
        QVERIFY(response.value("ok").toBool());
        auto result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        auto out = result.value("output").toObject();
        const QString layerId = out.value("layerId").toString();
        QVERIFY(!layerId.isEmpty());
        QCOMPARE(out.value("name").toString(), QString("mcp_new_layer.osm"));
        QCOMPARE(out.value("featureCount").toInt(), 0);
        QCOMPARE(controller.fileLayers().size(), 1);
        QCOMPARE(controller.activeLayerId(), layerId);
        QFile created(newLayerPath);
        QVERIFY(created.open(QIODevice::ReadOnly));
        const QByteArray createdBytes = created.readAll();
        created.close();
        QVERIFY(createdBytes.contains("<osm version=\"0.6\""));
        QVERIFY(!createdBytes.contains("<node"));
        QVERIFY(!createdBytes.contains("<way"));

        // TC-43: layer.new never overwrites an existing file (fails after confirmation).
        response = toolCall("layer.new", QJsonObject{{"path", newLayerPath}}, true, "写入本机文件");
        result = response.value("result").toObject();
        QVERIFY(!result.value("ok").toBool());
        QVERIFY2(result.value("message").toString().contains("已存在"), qPrintable(result.value("message").toString()));
        QVERIFY(!controller.editing());

        // TC-44: invalid suffix / missing directory are rejected.
        response = toolCall("layer.new", QJsonObject{{"path", temp.filePath("bad.txt")}}, true, "写入本机文件");
        QVERIFY(!response.value("result").toObject().value("ok").toBool());
        response = toolCall("layer.new", QJsonObject{{"path", temp.filePath("no_such_dir/x.osm")}}, true, "写入本机文件");
        QVERIFY(!response.value("result").toObject().value("ok").toBool());

        // TC-45: edit the new layer, then export it as OSM XML (workspace edits included).
        response = toolCall("edit.begin", QJsonObject{}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(),
                 qPrintable(QString::fromUtf8(QJsonDocument(response).toJson(QJsonDocument::Compact))));
        response = toolCall("edit.create_area",
            QJsonObject{{"tags", QJsonObject{{"building", "yes"}, {"name", "测试楼"}}},
                        {"coordinates", QJsonArray{QJsonObject{{"lon", 116.401}, {"lat", 39.901}},
                                                  QJsonObject{{"lon", 116.402}, {"lat", 39.901}},
                                                  QJsonObject{{"lon", 116.402}, {"lat", 39.902}}}}},
            true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        response = toolCall("edit.create_line",
            QJsonObject{{"tags", QJsonObject{{"highway", "residential"}, {"name", "测试路"}}},
                        {"coordinates", QJsonArray{QJsonObject{{"lon", 116.403}, {"lat", 39.901}},
                                                  QJsonObject{{"lon", 116.404}, {"lat", 39.901}}}}},
            true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));

        const QString exportPath = temp.filePath("saved_export.osm");
        response = toolCall("layer.export", QJsonObject{{"layerId", layerId}, {"path", exportPath}},
                            true, "写入本机文件");
        QVERIFY2(!response.contains("error"), qPrintable(response.value("error").toString()));
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        out = result.value("output").toObject();
        QCOMPARE(out.value("format").toString(), QString("osm"));
        QCOMPARE(out.value("nodes").toInt(), 5);
        QCOMPARE(out.value("ways").toInt(), 2);
        QCOMPARE(out.value("relations").toInt(), 0);
        QVERIFY(out.value("bytes").toInt() > 0);
        QFile exported(exportPath);
        QVERIFY(exported.open(QIODevice::ReadOnly));
        const QByteArray xml = exported.readAll();
        exported.close();
        QVERIFY(xml.contains("k=\"building\" v=\"yes\""));
        QVERIFY(xml.contains("v=\"测试楼\""));
        QVERIFY(xml.contains("k=\"highway\" v=\"residential\""));
        QVERIFY(xml.contains("v=\"测试路\""));
        QVERIFY(xml.contains("k=\"area\" v=\"yes\""));
        int xmlNodes = 0, xmlWays = 0, xmlRelations = 0;
        bool closedWay = false;
        QXmlStreamReader reader(xml);
        QStringList currentTags;
        while (!reader.atEnd()) {
            const auto token = reader.readNext();
            if (token == QXmlStreamReader::StartElement) {
                if (reader.name() == QLatin1String("osm")) {
                    QCOMPARE(reader.attributes().value("version").toString(), QString("0.6"));
                } else if (reader.name() == QLatin1String("node")) {
                    ++xmlNodes;
                } else if (reader.name() == QLatin1String("way")) {
                    ++xmlWays;
                } else if (reader.name() == QLatin1String("relation")) {
                    ++xmlRelations;
                }
            }
        }
        QVERIFY(!reader.hasError());
        QCOMPARE(xmlNodes, 5);
        QCOMPARE(xmlWays, 2);
        QCOMPARE(xmlRelations, 0);
        Q_UNUSED(closedWay);
        Q_UNUSED(currentTags);

        // TC-46: export refuses existing targets, unsupported suffixes and unknown layers.
        response = toolCall("layer.export", QJsonObject{{"layerId", layerId}, {"path", exportPath}},
                            true, "写入本机文件");
        result = response.value("result").toObject();
        QVERIFY(!result.value("ok").toBool());
        QVERIFY2(result.value("message").toString().contains("已存在"), qPrintable(result.value("message").toString()));
        response = toolCall("layer.export", QJsonObject{{"layerId", layerId}, {"path", temp.filePath("x.txt")}},
                            true, "写入本机文件");
        result = response.value("result").toObject();
        QVERIFY(!result.value("ok").toBool());
        QVERIFY2(result.value("message").toString().contains("后缀"), qPrintable(result.value("message").toString()));
        response = toolCall("layer.export", QJsonObject{{"layerId", "missing"}, {"path", temp.filePath("y.osm")}},
                            true, "写入本机文件");
        QVERIFY(!response.value("result").toObject().value("ok").toBool());

        // TC-47: existing formats still work through the same tool (.osmx).
        const QString osmxPath = temp.filePath("saved_export.osmx");
        response = toolCall("layer.export", QJsonObject{{"layerId", layerId}, {"path", osmxPath}},
                            true, "写入本机文件");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));
        QCOMPARE(result.value("output").toObject().value("format").toString(), QString("osmx"));
        QVERIFY(QFileInfo(osmxPath).size() > 0);
        QVERIFY(QFileInfo(exportPath).size() > 0);

        // TC-48: deny path writes nothing.
        const QString deniedPath = temp.filePath("denied_export.osm");
        response = toolCall("layer.export", QJsonObject{{"layerId", layerId}, {"path", deniedPath}},
                            false, "写入本机文件");
        result = response.value("result").toObject();
        QVERIFY(!result.value("ok").toBool());
        QVERIFY(result.value("message").toString().contains("拒绝"));
        QVERIFY(!QFileInfo::exists(deniedPath));

        response = toolCall("edit.end", QJsonObject{}, true, "修改工作区");
        result = response.value("result").toObject();
        QVERIFY2(result.value("ok").toBool(), qPrintable(result.value("message").toString()));

        // TC-49: audit records approved file operations.
        QFile audit(auditFile);
        QVERIFY(audit.open(QIODevice::ReadOnly));
        bool approvedNew = false, approvedExport = false;
        for (const auto &line : QString::fromUtf8(audit.readAll()).split('\n', Qt::SkipEmptyParts)) {
            const auto entry = QJsonDocument::fromJson(line.toUtf8()).object();
            if (entry.value("tool").toString() == "layer.new" && entry.value("decision").toString() == "approved"
                && entry.value("ok").toBool()) approvedNew = true;
            if (entry.value("tool").toString() == "layer.export" && entry.value("decision").toString() == "approved"
                && entry.value("ok").toBool()) approvedExport = true;
        }
        QVERIFY(approvedNew);
        QVERIFY(approvedExport);

        client.socket.disconnectFromServer();
        QTRY_VERIFY(client.socket.state() == QLocalSocket::UnconnectedState);
        QVERIFY(setMcpEnabled(false));
        QVERIFY(!QFile::exists(runtimeFile));
    }

    void reopenedSpatialSelection();
    void openNavigationFromFileMenu();
    void navigationFormatFeatureImplemented()
    {
        const auto *navExport = app::FeatureCatalog::find(QStringLiteral("file.export.normalized"));
        QVERIFY(navExport);
        QCOMPARE(static_cast<int>(navExport->status), static_cast<int>(app::FeatureStatus::Implemented));
        const auto *navFormat = app::FeatureCatalog::find(QStringLiteral("job3.format.spec"));
        QVERIFY(navFormat);
        QCOMPARE(static_cast<int>(navFormat->status), static_cast<int>(app::FeatureStatus::Implemented));
    }
    void dataComparisonWorkflow()
    {
        using app::ComparisonLayer;
        using osm::diff::ChangeKind;
        const auto before = QFINDTESTDATA("data/diff-before.osm");
        const auto after = QFINDTESTDATA("data/diff-after.osm");
        QVERIFY(!before.isEmpty());
        QVERIFY(!after.isEmpty());
        std::atomic_bool cancel{false};
        const auto comparison = app::compareFiles(before, after, false, cancel);
        QVERIFY2(comparison->report.ok(), qPrintable(comparison->report.error));
        QCOMPARE(comparison->report.changes.size(), 8);
        QCOMPARE(comparison->incompleteGeometry, 2);
        const auto oldScene = comparison->scenes[size_t(ComparisonLayer::Previous)];
        const auto newScene = comparison->scenes[size_t(ComparisonLayer::Modified)];
        QVERIFY(oldScene);
        QVERIFY(newScene);
        const auto isPolygon = [](const app::MapFeature &feature) {
            return feature.layer == int(osm::RelationMember::Type::Relation) && feature.id == 10;
        };
        const auto oldPolygon = std::find_if(oldScene->features.cbegin(), oldScene->features.cend(), isPolygon);
        const auto newPolygon = std::find_if(newScene->features.cbegin(), newScene->features.cend(), isPolygon);
        QVERIFY(oldPolygon != oldScene->features.cend());
        QVERIFY(newPolygon != newScene->features.cend());
        QVERIFY(oldPolygon->area);
        QVERIFY(newPolygon->area);
        QVERIFY(!newPolygon->path.contains(QPointF(114.008, 30.007)));
        QVERIFY(newPolygon->path.contains(QPointF(114.012, 30.012)));
        QVERIFY(oldPolygon->path != newPolygon->path);
        const app::MapSceneLayer movedOnly{QString(), newScene, 7, {},
            quint8(osm::diff::Reason::Coordinates)};
        QVERIFY(movedOnly.includesPoint(newScene->pointIds.indexOf(2)));
        QVERIFY(!movedOnly.includesFeature(*newPolygon));

        const auto evidence = qEnvironmentVariable("OSM_DIFF_EVIDENCE_DIR");
        if (!evidence.isEmpty()) {
            const auto writePolygon = [&](const QString &name, const QPainterPath &path) {
                QStringList rings;
                for (const auto &ring : path.toSubpathPolygons()) {
                    QStringList coords;
                    for (const auto &point : ring)
                        coords.append(QStringLiteral("%1 %2")
                            .arg(QString::number(point.x(), 'f', 9), QString::number(point.y(), 'f', 9)));
                    rings.append(QStringLiteral("(") + coords.join(u',') + QStringLiteral(")"));
                }
                QFile file(QDir(evidence).filePath(name));
                QVERIFY(file.open(QIODevice::WriteOnly));
                const auto wkt = (QStringLiteral("POLYGON (") + rings.join(u',') + QStringLiteral(")")).toUtf8();
                QCOMPARE(file.write(wkt), wkt.size());
            };
            writePolygon("before-relation-10.wkt", oldPolygon->path);
            writePolygon("after-relation-10.wkt", newPolygon->path);
        }

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto csvPath = temp.filePath("comparison.csv");
        QString error;
        QVERIFY(!app::writeComparisonCsv(before, *comparison, error));
        QVERIFY(!error.isEmpty());
        error.clear();
        QVERIFY(app::writeComparisonCsv(csvPath, *comparison, error));
        QFile csv(csvPath);
        QVERIFY(csv.open(QIODevice::ReadOnly));
        const auto bytes = csv.readAll();
        QCOMPARE(bytes.count('\n'), 9);
        QVERIFY(QString::fromUtf8(bytes).contains(QStringLiteral("旧路")));
        QVERIFY(QString::fromUtf8(bytes).contains(QStringLiteral("新路")));

        app::DataComparisonDialog dialog({before, after});
        dialog.show();
        auto *start = dialog.findChild<QPushButton *>("DiffStart"); QVERIFY(start);
        auto *table = dialog.findChild<QTableView *>("DiffTable"); QVERIFY(table);
        auto *filter = dialog.findChild<QComboBox *>("DiffKindFilter"); QVERIFY(filter);
        auto *map = dialog.findChild<app::MapCanvasWidget *>("DiffMap"); QVERIFY(map);
        auto *newDetails = dialog.findChild<QPlainTextEdit *>("DiffNewDetail"); QVERIFY(newDetails);
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(table->model()->rowCount(), 8, 10000);
        if (!evidence.isEmpty()) {
            table->setCurrentIndex(table->model()->index(3, 0));
            QTest::qWait(250);
            QTRY_VERIFY_WITH_TIMEOUT(!map->isMapRendering(), 5000);
            QVERIFY(dialog.grab().save(QDir(evidence).filePath("data-comparison.png")));
        }
        auto *isolate = dialog.findChild<QCheckBox *>("DiffOnlySelected"); QVERIFY(isolate);
        auto *versions = dialog.findChild<QComboBox *>("DiffVersionView"); QVERIFY(versions);
        auto *locateMove = dialog.findChild<QPushButton *>("DiffFocusMovement"); QVERIFY(locateMove);
        auto *selection = dialog.findChild<QLabel *>("DiffSelectionDetail"); QVERIFY(selection);
        QCOMPARE(table->model()->index(3, 2).data().toString(), QStringLiteral("1"));
        table->setCurrentIndex(table->model()->index(3, 0));
        QVERIFY(locateMove->isEnabled());
        QVERIFY(selection->text().contains(QStringLiteral("节点 2 位移")));
        QVERIFY(selection->text().contains(QStringLiteral("30.00000000")));
        QVERIFY(selection->text().contains(QStringLiteral("30.00100000")));
        locateMove->click();
        QVERIFY(isolate->isChecked());
        QVERIFY(versions->isEnabled());
        QVERIFY(map->hasBounds());
        QCOMPARE(map->zoom(), 1.0);
        versions->setCurrentIndex(1);
        QVERIFY(map->hasBounds());
        versions->setCurrentIndex(2);
        QVERIFY(map->hasBounds());
        isolate->setChecked(false);
        QVERIFY(versions->isEnabled());

        auto *reason = dialog.findChild<QComboBox *>("DiffReasonFilter"); QVERIFY(reason);
        reason->setCurrentIndex(reason->findData(1));
        QCOMPARE(table->model()->rowCount(), 1);
        QCOMPARE(table->model()->index(0, 2).data().toString(), QStringLiteral("2"));
        reason->setCurrentIndex(reason->findData(-1));
        filter->setCurrentIndex(filter->findData(int(ChangeKind::Removed)));
        QCOMPARE(table->model()->rowCount(), 1);
        const auto row = table->model()->index(0, 2);
        QCOMPARE(row.data().toString(), QStringLiteral("20"));
        table->activated(row);
        QVERIFY(newDetails->toPlainText().contains(QStringLiteral("无该要素")));
        QVERIFY(map->hasBounds());
        QVERIFY(isolate->isChecked());
        QCOMPARE(versions->currentIndex(), 0);

        auto *newPath = dialog.findChild<QLineEdit *>("DiffAfter"); QVERIFY(newPath);
        newPath->setText(temp.filePath("unavailable.osm"));
        start->click();
        QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 10000);
        QCOMPARE(table->model()->rowCount(), 1);

        const auto fromDialog = temp.filePath("all-changes.csv");
        auto *exportButton = dialog.findChild<QPushButton *>("DiffExport"); QVERIFY(exportButton);
        QTimer::singleShot(0, &dialog, [&] {
            auto *fileDialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            QVERIFY(fileDialog);
            fileDialog->selectFile(fromDialog);
            QMetaObject::invokeMethod(fileDialog, "accept");
        });
        exportButton->click();
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(fromDialog), 10000);
        QFile written(fromDialog);
        QVERIFY(written.open(QIODevice::ReadOnly));
        QCOMPARE(written.readAll().count('\n'), 9);
    }

    void invalidComparisonInnerRingsStayUnfilled()
    {
        const auto file = QFINDTESTDATA("data/diff-before.osm");
        QFile input(file);
        QVERIFY(input.open(QIODevice::ReadOnly));
        const auto parser = osm::OsmParser::createForPath(file);
        QVERIFY(parser);
        osm::OsmData original;
        QString error;
        QVERIFY2(parser->parse(input, original, &error), qPrintable(error));
        const auto type = osm::RelationMember::Type::Relation;
        const auto valid = app::mapObjectGeometry(original, type, 10);
        QVERIFY(valid.complete);
        QVERIFY(valid.area);
        for (const double offset : {0.012, 0.05}) {
            auto changed = original;
            for (qint64 id = 5; id <= 8; ++id)
                changed.nodes[id].lon += offset;
            const auto geometry = app::mapObjectGeometry(changed, type, 10);
            QVERIFY(geometry.bounds.valid);
            QVERIFY(!geometry.path.isEmpty());
            QVERIFY(!geometry.complete);
            QVERIFY(!geometry.area);
        }

        const auto addRing = [](osm::OsmData &data, double longitude, bool inner) {
            data.addNode({41, 30.007, longitude});
            data.addNode({42, 30.007, longitude + .004});
            data.addNode({43, 30.011, longitude + .004});
            data.addNode({44, 30.011, longitude});
            data.addWay({31, {41, 42, 43, 44, 41}});
            data.relations[10].members.append(osm::RelationMember{osm::RelationMember::Type::Way, 31,
                inner ? QStringLiteral("inner") : QStringLiteral("outer")});
        };

        auto overlappingHoles = original;
        addRing(overlappingHoles, 114.008, true);
        const auto holes = app::mapObjectGeometry(overlappingHoles, type, 10);
        QVERIFY(!holes.complete);
        QVERIFY(!holes.area);
        QVERIFY(!holes.path.isEmpty());

        auto separateHoles = original;
        addRing(separateHoles, 114.012, true);
        const auto separate = app::mapObjectGeometry(separateHoles, type, 10);
        QVERIFY(separate.complete);
        QVERIFY(separate.area);
        QVERIFY(!separate.path.contains(QPointF(114.014, 30.009)));

        auto overlappingShells = original;
        addRing(overlappingShells, 114.018, false);
        const auto shells = app::mapObjectGeometry(overlappingShells, type, 10);
        QVERIFY(!shells.complete);
        QVERIFY(!shells.area);

        auto selfCrossing = original;
        selfCrossing.ways[11].nodeIds = {5, 7, 6, 8, 5};
        QVERIFY(!app::mapObjectGeometry(selfCrossing, type, 10).area);
    }

    void dataComparisonLocatesLongReferences()
    {
        app::ComparisonDetail inserted;
        inserted.before.nodeIds = {1, 2, 3};
        inserted.after.nodeIds = {1, 4, 2, 3};
        const auto insertion = app::comparisonReferenceChanges(inserted, false);
        QCOMPARE(insertion.size(), 1);
        QCOMPARE(insertion.first().before, -1);
        QCOMPARE(insertion.first().after, 1);

        app::ComparisonDetail interleaved;
        interleaved.before.nodeIds = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
        interleaved.after.nodeIds = {1, 100, 2, 3, 5, 6, 200, 7, 9, 10};
        bool positionOnly = true;
        const auto edits = app::comparisonReferenceChanges(interleaved, false, &positionOnly);
        QVERIFY(!positionOnly);
        QCOMPARE(edits.size(), 4);
        QCOMPARE(edits.at(0).before, -1);
        QCOMPARE(edits.at(0).after, 1);
        QCOMPARE(edits.at(1).before, 3);
        QCOMPARE(edits.at(1).after, -1);
        QCOMPARE(edits.at(2).before, -1);
        QCOMPARE(edits.at(2).after, 6);
        QCOMPARE(edits.at(3).before, 7);
        QCOMPARE(edits.at(3).after, -1);

        app::ComparisonDetail dense;
        for (int i = 1; i <= 400; ++i) {
            dense.before.nodeIds.append(i);
            dense.after.nodeIds.append(i + 1000);
        }
        QCOMPARE(app::comparisonReferenceChanges(dense, false, &positionOnly).size(), 400);
        QVERIFY(positionOnly);

        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto before = temp.filePath("before.osm");
        const auto after = temp.filePath("after.osm");
        const auto write = [](const QString &path, const QByteArray &role) {
            QFile file(path);
            if (!file.open(QIODevice::WriteOnly))
                return false;
            QByteArray xml = "<osm version=\"0.6\"><node id=\"1\" lat=\"30\" lon=\"114\"/><relation id=\"9\">";
            for (int i = 0; i < 190; ++i) {
                xml += "<member type=\"node\" ref=\"1\" role=\"";
                xml += i == 180 ? role : QByteArray("unchanged");
                xml += "\"/>";
            }
            xml += "</relation></osm>";
            return file.write(xml) == xml.size();
        };
        QVERIFY(write(before, "role-before"));
        QVERIFY(write(after, "role-after"));
        std::atomic_bool cancel{false};
        const auto result = app::compareFiles(before, after, false, cancel);
        QVERIFY2(result->report.ok(), qPrintable(result->report.error));
        QCOMPARE(result->report.modified, 1);
        QString error;
        const auto csv = temp.filePath("changes.csv");
        QVERIFY2(app::writeComparisonCsv(csv, *result, error), qPrintable(error));
        QFile report(csv);
        QVERIFY(report.open(QIODevice::ReadOnly));
        const auto fields = report.readAll();
        QVERIFY(fields.contains("[181,"));
        QVERIFY(fields.contains("role-before"));
        QVERIFY(fields.contains("role-after"));

        app::DataComparisonDialog dialog({before, after});
        dialog.show();
        auto *start = dialog.findChild<QPushButton *>("DiffStart"); QVERIFY(start);
        auto *results = dialog.findChild<QTableView *>("DiffTable"); QVERIFY(results);
        auto *references = dialog.findChild<QTableView *>("DiffReferenceTable"); QVERIFY(references);
        start->click();
        QTRY_COMPARE_WITH_TIMEOUT(results->model()->rowCount(), 1, 10000);
        results->setCurrentIndex(results->model()->index(0, 0));
        QCOMPARE(references->model()->rowCount(), 1);
        QVERIFY(references->isVisible());
        const auto oldReference = references->model()->index(0, 0).data().toString();
        const auto newReference = references->model()->index(0, 1).data().toString();
        QVERIFY(oldReference.startsWith("#181"));
        QVERIFY(oldReference.contains("role-before"));
        QVERIFY(newReference.startsWith("#181"));
        QVERIFY(newReference.contains("role-after"));
    }

    void dataComparisonBinaryInputs()
    {
        QTemporaryDir folder;
        QVERIFY(folder.isValid());
        const auto writeSnapshot = [&](const QString &name, double latitude) {
            osm::OsmData data;
            data.addNode({1, latitude, 114.0});
            QFile file(folder.filePath(name));
            return file.open(QIODevice::WriteOnly) && osm::io::OsmBinaryWriter{}.write(file, data);
        };
        QVERIFY(writeSnapshot(QStringLiteral("before.osmx"), 30.0));
        QVERIFY(writeSnapshot(QStringLiteral("after.osmx"), 30.001));
        const auto before = folder.filePath(QStringLiteral("before.osmx"));
        const auto after = folder.filePath(QStringLiteral("after.osmx"));
        const auto damaged = folder.filePath(QStringLiteral("damaged.osmx"));
        {
            QFile file(damaged);
            QVERIFY(file.open(QIODevice::WriteOnly));
            QCOMPARE(file.write("damaged"), 7);
        }

        std::atomic_bool cancelled{false};
        QVector<int> percentages;
        const auto result = app::compareFiles(before, after, false, cancelled,
            [&](int value, const QString &) { percentages.append(value); });
        QVERIFY2(result->report.ok(), qPrintable(result->report.error));
        QCOMPARE(result->report.changes.size(), 1);
        QCOMPARE(result->report.changes.front().id, 1);
        QVERIFY(result->details.front().movement.has_value());
        QVERIFY(!percentages.isEmpty());
        QVERIFY(std::is_sorted(percentages.cbegin(), percentages.cend()));
        QCOMPARE(percentages.first(), 0);
        QCOMPARE(percentages.last(), 100);

        for (const bool olderIsDamaged : {true, false}) {
            const auto failure = app::compareFiles(olderIsDamaged ? damaged : before,
                olderIsDamaged ? after : damaged, false, cancelled);
            QVERIFY(!failure->report.ok());
            QVERIFY(!failure->report.cancelled);
            QVERIFY2(failure->report.error.contains(QStringLiteral("magic")), qPrintable(failure->report.error));
            QVERIFY(failure->details.isEmpty());
        }

        const auto stopped = app::compareFiles(before, after, false, cancelled,
            [&](int, const QString &) { cancelled.store(true); });
        QVERIFY(stopped->report.cancelled);
        QVERIFY(stopped->details.isEmpty());
    }

    void dataComparisonLargeGui()
    {
        const QString before = qEnvironmentVariable("OSM_DIFF_GUI_BEFORE");
        const QString after = qEnvironmentVariable("OSM_DIFF_GUI_AFTER");
        if (before.isEmpty() || after.isEmpty())
            QSKIP("Set OSM_DIFF_GUI_BEFORE and OSM_DIFF_GUI_AFTER to exercise large GUI input.");
        QVERIFY(QFileInfo(before).size() > 100'000'000);
        QVERIFY(QFileInfo(after).size() > 100'000'000);
        const auto evidence = qEnvironmentVariable("OSM_DIFF_EVIDENCE_DIR");
        auto &theme = app::ThemeManager::instance();
        const auto originalTheme = theme.mode();
        const auto restoreTheme = qScopeGuard([&] { theme.setMode(originalTheme); });
        if (!evidence.isEmpty())
            theme.setMode(app::ThemeMode::Dark);
        app::DataComparisonDialog dialog({before, after});
        dialog.show();
        auto *start = dialog.findChild<QPushButton *>("DiffStart"); QVERIFY(start);
        auto *stop = dialog.findChild<QPushButton *>("DiffCancel"); QVERIFY(stop);
        auto *progress = dialog.findChild<QProgressBar *>("DiffProgress"); QVERIFY(progress);
        auto *percent = dialog.findChild<QLabel *>("DiffProgressPercent"); QVERIFY(percent);
        auto *table = dialog.findChild<QTableView *>("DiffTable"); QVERIFY(table);
        auto *status = dialog.findChild<QLabel *>("DiffStatus"); QVERIFY(status);
        auto *map = dialog.findChild<app::MapCanvasWidget *>("DiffMap"); QVERIFY(map);
        QElapsedTimer elapsed;
        elapsed.start();
        QVector<qint64> heartbeats;
        QTimer timer;
        timer.setInterval(20);
        connect(&timer, &QTimer::timeout, &dialog, [&] { heartbeats.append(elapsed.elapsed()); });
        QSignalSpy mapFrames(map, &app::MapCanvasWidget::mapFrameReady);
        timer.start();
        start->click();
        QTRY_VERIFY_WITH_TIMEOUT(progress->value() > 0 && progress->value() < 100, 10000);
        const bool parallelRead = status->text().contains(QStringLiteral("并行读取"));
        if (qEnvironmentVariableIsSet("OSM_DIFF_EXPECT_PARALLEL"))
            QVERIFY2(parallelRead, qPrintable(status->text()));
        QVERIFY(percent->isVisible());
        QVERIFY(!progress->isTextVisible());
        QCOMPARE(percent->text(), QStringLiteral("%1%").arg(progress->value()));
        QVERIFY(percent->height() >= percent->fontMetrics().height());
        if (!evidence.isEmpty()) {
            QTRY_VERIFY_WITH_TIMEOUT(progress->value() >= 14 && progress->value() < 100, 15000);
            QVERIFY(dialog.grab().save(QDir(evidence).filePath("hubei-diff-progress.png")));
        }

        QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 60000);
        QVERIFY2(table->model()->rowCount() > 0, qPrintable(status->text()));
        QVERIFY(map->hasBounds());
        QVERIFY(!percent->isVisible());
        const auto resultsMs = elapsed.elapsed();
        QTRY_VERIFY_WITH_TIMEOUT(!mapFrames.isEmpty(), 45000);
        QVERIFY(!map->isMapRendering());
        timer.stop();
        QVERIFY(heartbeats.size() > 4);
        QVector<qint64> gaps;
        for (qsizetype i = 1; i < heartbeats.size(); ++i)
            gaps.append(heartbeats.at(i) - heartbeats.at(i - 1));
        std::sort(gaps.begin(), gaps.end());
        const auto expected = table->model()->rowCount();
        qInfo() << "results_ms" << resultsMs << "full_gui_ms" << elapsed.elapsed() << "changes" << expected
                << "parallel_read" << parallelRead << "generalized" << map->isMapOverview()
                << "ui_heartbeat_p95_ms" << gaps.at((gaps.size() - 1) * 95 / 100);

        if (!evidence.isEmpty()) {
            const auto save = [&](const QString &name) {
                QTest::qWait(160);
                QTRY_VERIFY_WITH_TIMEOUT(!map->isMapRendering(), 10000);
                QVERIFY(dialog.grab().save(QDir(evidence).filePath(name)));
            };
            save(QStringLiteral("hubei-diff-overview.png"));
            const QPoint anchor(map->width() * 65 / 100, map->height() / 2);
            QWheelEvent zoom(anchor, map->mapToGlobal(anchor), QPoint(), QPoint(0, 960), Qt::NoButton,
                             Qt::NoModifier, Qt::NoScrollPhase, false);
            QApplication::sendEvent(map, &zoom);
            save(QStringLiteral("hubei-diff-overview-zoomed.png"));
            map->fitToBounds();

            auto *kind = dialog.findChild<QComboBox *>("DiffKindFilter"); QVERIFY(kind);
            auto *type = dialog.findChild<QComboBox *>("DiffTypeFilter"); QVERIFY(type);
            auto *isolate = dialog.findChild<QCheckBox *>("DiffOnlySelected"); QVERIFY(isolate);
            auto *locateMove = dialog.findChild<QPushButton *>("DiffFocusMovement"); QVERIFY(locateMove);
            auto *selection = dialog.findChild<QLabel *>("DiffSelectionDetail"); QVERIFY(selection);
            kind->setCurrentIndex(kind->findData(int(osm::diff::ChangeKind::Modified)));
            type->setCurrentIndex(type->findData(int(osm::diff::ElementType::Way)));
            for (int i = 0; i < std::min(100, table->model()->rowCount()) && !locateMove->isEnabled(); ++i)
                table->setCurrentIndex(table->model()->index(i, 0));
            QVERIFY(locateMove->isEnabled());
            table->activated(table->currentIndex());
            QVERIFY(isolate->isChecked());
            save(QStringLiteral("hubei-diff-selected-road.png"));
            QVERIFY(!map->isMapOverview());
            locateMove->click();
            save(QStringLiteral("hubei-old-new-positions.png"));
            qInfo() << "position_inspection" << selection->text();

            isolate->setChecked(false);
            kind->setCurrentIndex(kind->findData(-1));
            type->setCurrentIndex(type->findData(-1));
            QCOMPARE(table->model()->rowCount(), expected);
        }
        start->click();
        QTRY_VERIFY(stop->isEnabled());
        QTRY_VERIFY_WITH_TIMEOUT(progress->value() > 0 && progress->value() < 100, 10000);
        elapsed.restart();
        stop->click();
        QTRY_VERIFY_WITH_TIMEOUT(start->isEnabled(), 10000);
        QVERIFY(status->text().contains(QStringLiteral("已取消")));
        QCOMPARE(table->model()->rowCount(), expected);
        qInfo() << "cancel_ms" << elapsed.elapsed();
    }

    void pluginDockLayout()
    {
        QSettings().clear();
        AppController controller;
        core::plugin::DockHost::Contribution plugin;
        plugin.create = [](QWidget *parent) {
            auto *dock = new QDockWidget("Annotation", parent);
            dock->setObjectName("TestAnnotation");
            dock->setWidget(new QWidget(dock));
            return dock;
        };
        {
            app::MainWindow window(&controller, nullptr, {plugin});
            window.show();
            auto *dock = window.findChild<QDockWidget *>("TestAnnotation");
            QVERIFY(dock && dock->isHidden());
            dock->toggleViewAction()->trigger();
            dock->raise();
            QVERIFY(dock->isVisible());
            window.addDockWidget(Qt::LeftDockWidgetArea, dock);
            QVERIFY(window.close());
        }
        app::MainWindow restored(&controller, nullptr, {plugin});
        restored.show();
        auto *dock = restored.findChild<QDockWidget *>("TestAnnotation");
        QVERIFY(dock && dock->isVisible());
        QCOMPARE(restored.dockWidgetArea(dock), Qt::LeftDockWidgetArea);
        restored.close();
        QSettings().clear();
    }

    void toolboxAndIndependentComponents()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.resize(1280, 800); window.show();
        QTest::qWait(80);
        auto *toolbox = window.findChild<QDockWidget *>("ToolboxDock"); QVERIFY(toolbox);
        auto *tree = toolbox->findChild<QTreeWidget *>("ToolboxTree"); QVERIFY(tree);
        auto *search = toolbox->findChild<QLineEdit *>("ToolboxSearch"); QVERIFY(search);
        auto *score = window.findChild<QDockWidget *>("QualityDashboardDock"); QVERIFY(score);
        auto *editor = window.findChild<QDockWidget *>("EditorDock"); QVERIFY(editor);
        auto *overview = window.findChild<QDockWidget *>("OverviewDock"); QVERIFY(overview);
        auto *allChecks = window.findChild<QDockWidget *>("AllChecksDock"); QVERIFY(allChecks);
        auto *tags = window.findChild<QDockWidget *>("TagDistributionDock"); QVERIFY(tags);
        auto *properties = window.findChild<QDockWidget *>("PropertiesDock"); QVERIFY(properties);
        auto *featureInfo = window.findChild<QDockWidget *>("FeatureInfoDock"); QVERIFY(featureInfo);
        // 五类顶部组件默认统一停靠在右侧，质量/编辑/检查是隐藏标签
        QCOMPARE(window.dockWidgetArea(toolbox), Qt::RightDockWidgetArea);
        QCOMPARE(window.dockWidgetArea(overview), Qt::RightDockWidgetArea);
        QCOMPARE(window.dockWidgetArea(score), Qt::RightDockWidgetArea);
        QCOMPARE(window.dockWidgetArea(editor), Qt::RightDockWidgetArea);
        QCOMPARE(window.dockWidgetArea(allChecks), Qt::RightDockWidgetArea);
        QVERIFY(!score->isFloating()); QVERIFY(!editor->isFloating());
        QVERIFY(!score->isVisible()); QVERIFY(!editor->isVisible());
        QVERIFY(!allChecks->isVisible());
        // 隐藏标签要用 show() 之后才能从 tabifiedDockWidgets() 里看到
        for (QDockWidget *info : {tags, properties, featureInfo}) {
            info->show();
            QVERIFY(window.tabifiedDockWidgets(overview).contains(info));
            QCOMPARE(window.dockWidgetArea(info), Qt::RightDockWidgetArea);
            info->hide();
        }
        // 三条工具栏：工作区、组件、地物属性栏（编辑属性栏是独立一条，
        // 因为它要装下拉+字段，塞进工作区那条会把图标按钮挤没）
        QCOMPARE(window.findChildren<QToolBar *>().size(), 3);
        const auto visibleTools = [&] {
            QStringList ids;
            for (QTreeWidgetItemIterator it(tree); *it; ++it) {
                bool visible = !(*it)->isHidden();
                for (auto *p = (*it)->parent(); p; p = p->parent()) visible = visible && !p->isHidden();
                if (visible && (*it)->childCount() == 0) ids.append((*it)->data(0, Qt::UserRole).toString());
            }
            return ids;
        };
        int processingTools = 0;
        for (const auto &spec : app::FeatureCatalog::all()) {
            if (spec.toolboxVisible && !spec.id.startsWith(QLatin1String("edit.")) &&
                (spec.job == app::FeatureJob::Job2CleanQa || spec.job == app::FeatureJob::Job3GeoExport ||
                 spec.job == app::FeatureJob::Job4Toolkit)) {
                ++processingTools;
                QVERIFY2(visibleTools().contains(spec.id), qPrintable(spec.id));
            }
        }
        QCOMPARE(visibleTools().size(), processingTools);
        QVERIFY(!visibleTools().contains(QStringLiteral("file.open")));
        QVERIFY(!visibleTools().contains(QStringLiteral("tool.pan")));
        QVERIFY(!visibleTools().contains(QStringLiteral("edit.session")));
        QVERIFY(!visibleTools().contains(QStringLiteral("job3.export.geojson")));
        QVERIFY(!visibleTools().contains(QStringLiteral("job3.format.spec")));
        QVERIFY(!visibleTools().contains(QStringLiteral("file.export.normalized")));
        QVERIFY(!visibleTools().contains(QStringLiteral("job4.ux.guide")));
        QVERIFY(!visibleTools().contains(QStringLiteral("job4.docs.manual")));
        QVERIFY(visibleTools().contains(QStringLiteral("job4.batch.process")));
        const auto *batchSpec = app::FeatureCatalog::find(QStringLiteral("job4.batch.process"));
        QVERIFY(batchSpec);
        QVERIFY(batchSpec->status == app::FeatureStatus::Implemented);
        search->setText(QStringLiteral("道路名称"));
        QCOMPARE(visibleTools(), QStringList{QStringLiteral("job2.attr.roadname")});
        search->setText(QStringLiteral("缺名"));
        QCOMPARE(visibleTools(), QStringList{QStringLiteral("job2.attr.roadname")});
        auto *description = toolbox->findChild<QLabel *>("ToolboxDescription"); QVERIFY(description);
        QVERIFY(description->text().contains(QStringLiteral("请先打开并解析")));
        QVERIFY(description->text().contains(QStringLiteral("道路属性分析")));
        search->setText(QStringLiteral("断链"));
        QCOMPARE(visibleTools(), QStringList{QStringLiteral("job2.topology.dangling")});
        search->setText(QStringLiteral("转坐标"));
        QCOMPARE(visibleTools(), QStringList{QStringLiteral("job3.coord.convert")});
        search->setText(QStringLiteral("拓扑检查"));
        QCOMPARE(visibleTools().size(), 3);
        search->setText(QStringLiteral("no-such-tool-1234"));
        QVERIFY(visibleTools().isEmpty());
        QVERIFY(toolbox->findChild<QLabel *>("ToolboxEmpty")->isVisible());
        search->clear();
        QCOMPARE(visibleTools().size(), processingTools);
        auto *openScore = window.findChild<QAction *>("OpenComponent_QualityDashboardDock"); QVERIFY(openScore);
        openScore->trigger(); QVERIFY(score->isVisible()); QVERIFY(!score->isFloating());
        QCOMPARE(window.dockWidgetArea(score), Qt::RightDockWidgetArea);
        score->close(); QVERIFY(!openScore->isChecked());
        auto *openEditor = window.findChild<QAction *>("OpenComponent_EditorDock"); QVERIFY(openEditor);
        openEditor->trigger(); QVERIFY(editor->isVisible());
        QVERIFY(!editor->isFloating());
        QCOMPARE(window.dockWidgetArea(editor), Qt::RightDockWidgetArea);
        QVERIFY(!controller.editing()); // opening a component does not start a data operation
        editor->close();
        QAction *pan = nullptr;
        for (auto *action : window.findChildren<QAction *>())
            if (action->data().toString() == QLatin1String("tool.pan")) pan = action;
        QVERIFY(pan);
        auto *workspaceBar = window.findChild<QToolBar *>("ToolBar_workspace"); QVERIFY(workspaceBar);
        QVERIFY(workspaceBar->actions().contains(pan));
        pan->trigger(); QVERIFY(pan->isChecked());
        // 数据对比可从工具箱打开，也能像其他工具一样收藏。
        search->setText(QStringLiteral("数据对比"));
        QCOMPARE(visibleTools(), QStringList{QStringLiteral("job4.compare.diff")});
        bool comparisonOpened = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                comparisonOpened = dialog->objectName() == QLatin1String("DataComparisonDialog");
                dialog->reject();
            }
        });
        QTest::keyClick(search, Qt::Key_Return);
        QVERIFY(comparisonOpened);
        auto *favorite = toolbox->findChild<QToolButton *>("ToggleToolFavorite"); QVERIFY(favorite);
        favorite->click();
        auto *favorites = toolbox->findChild<QToolButton *>("FavoriteTools"); QVERIFY(favorites);
        QCOMPARE(favorites->menu()->actions().first()->data().toString(), QStringLiteral("job4.compare.diff"));
        auto *recent = toolbox->findChild<QToolButton *>("RecentTools"); QVERIFY(recent);
        QTRY_COMPARE(recent->menu()->actions().first()->data().toString(), QStringLiteral("job4.compare.diff"));
        search->clear();
        // 帮助菜单收编了操作引导与用户手册（作业4 已实现）
        auto *helpMenu = window.findChild<QMenu *>(QStringLiteral("HelpMenu"));
        QVERIFY(helpMenu);
        QStringList helpIds;
        for (auto *action : helpMenu->actions())
            helpIds.append(action->data().toString());
        QVERIFY(helpIds.contains(QStringLiteral("job4.ux.guide")));
        QVERIFY(helpIds.contains(QStringLiteral("job4.docs.manual")));
        QVERIFY(app::FeatureCatalog::find(QStringLiteral("job4.ux.guide"))->status
                == app::FeatureStatus::Implemented);
        QVERIFY(app::FeatureCatalog::find(QStringLiteral("job4.docs.manual"))->status
                == app::FeatureStatus::Implemented);

        // 主题菜单：跟随系统 / 浅色 / 深色三个互斥选项 + 快速切换
        auto *themeMenu = window.findChild<QMenu *>(QStringLiteral("ThemeMenu"));
        QVERIFY(themeMenu);
        QStringList themeIds;
        for (auto *action : themeMenu->actions())
            if (!action->isSeparator())
                themeIds.append(action->data().toString());
        QVERIFY(themeIds.contains(QStringLiteral("view.theme.system")));
        QVERIFY(themeIds.contains(QStringLiteral("view.theme.light")));
        QVERIFY(themeIds.contains(QStringLiteral("view.theme.dark")));
        QVERIFY(themeIds.contains(QStringLiteral("view.theme.toggle")));

        // Save and restore the user's choice to dock a component independently.
        score->setFloating(false); window.addDockWidget(Qt::BottomDockWidgetArea, score); score->show();
        QVERIFY(window.close());
        AppController restoredController;
        app::MainWindow restored(&restoredController); restored.show();
        auto *restoredFavorites = restored.findChild<QToolButton *>("FavoriteTools"); QVERIFY(restoredFavorites);
        QCOMPARE(restoredFavorites->menu()->actions().first()->data().toString(), QStringLiteral("job4.compare.diff"));
        auto *restoredScore = restored.findChild<QDockWidget *>("QualityDashboardDock");
        QVERIFY(!restoredScore->isFloating());
        QCOMPARE(restored.dockWidgetArea(restoredScore), Qt::BottomDockWidgetArea);
        for (auto *action : restored.findChildren<QAction *>())
            if (action->data().toString() == QLatin1String("view.resetlayout")) { action->trigger(); break; }
        QVERIFY(!restoredScore->isFloating());
        QCOMPARE(restored.dockWidgetArea(restoredScore), Qt::RightDockWidgetArea);
        QVERIFY(!restoredScore->isVisible());
        QSettings().clear();
    }

    void compactPanelsAndIssueRepairWorkflow()
    {
        QSettings().clear();
        AppController controller; app::MainWindow window(&controller);
        window.resize(1000, 640); window.show();
        auto *overviewDetails = window.findChild<QToolButton *>("OverviewDetailsToggle"); QVERIFY(overviewDetails);
        QVERIFY(!overviewDetails->isChecked());
        overviewDetails->click(); QVERIFY(overviewDetails->isChecked()); overviewDetails->click();
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        controller.runAllChecks();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(controller.issueSnapshot().complete());
        auto *score = window.findChild<app::QualityDashboardDock *>(); QVERIFY(score);
        score->resize(400, 560); score->show();
        QCoreApplication::processEvents();
        QVERIFY(!score->findChild<QToolButton *>("QualityEvidenceDetailsToggle")->isChecked());
        QVERIFY(!score->findChild<QLabel *>("QualityScoreExplanation")->isVisible());
        QVERIFY(score->findChild<QLabel *>("QualityAssessmentNotice")->isVisible());
        QVERIFY(!score->findChild<QLabel *>("QualityNextStep")->text().isEmpty());
        auto *scoreScroll = score->findChild<QScrollArea *>(); QVERIFY(scoreScroll);
        QVERIFY(scoreScroll->widget()->width() <= scoreScroll->viewport()->width());
        const auto artifacts = qEnvironmentVariable("OSM_WB_TEST_ARTIFACT_DIR");
        if (!artifacts.isEmpty()) {
            QVERIFY(QDir().mkpath(artifacts));
            QVERIFY(score->grab().save(QDir(artifacts).filePath("compact-score.png")));
        }
        score->findChild<QToolButton *>("QualityEvidenceDetailsToggle")->click();
        QVERIFY(score->findChild<QLabel *>("QualityScoreExplanation")->isVisible());
        score->hide();
        auto *topology = window.findChild<app::TopologyDock *>(); QVERIFY(topology);
        topology->showIssueType(osm::qa::IssueType::IsolatedNode); topology->show(); topology->raise();
        auto *table = topology->findChild<QTableView *>("TopologyResults1"); QVERIFY(table);
        QVERIFY(table->model()->rowCount() > 0); table->selectRow(0);
        auto *canvas = window.findChild<app::MapCanvasWidget *>(); QVERIFY(canvas);
        const double beforePreview = canvas->zoom();
        QSignalSpy highlighted(topology, &app::TopologyDock::issuePreviewRequested);
        const auto row = table->model()->index(0, 0);
        QVERIFY(QMetaObject::invokeMethod(table, "clicked", Qt::DirectConnection, Q_ARG(QModelIndex, row)));
        QCOMPARE(highlighted.size(), 1);
        QCOMPARE(canvas->zoom(), beforePreview);
        auto *locate = topology->findChild<QToolButton *>("LocateTopologyIssue"); QVERIFY(locate->isEnabled());
        QSignalSpy located(topology, &app::TopologyDock::issueActivated);
        locate->click(); QCOMPARE(located.size(), 1);
        topology->findChild<QPushButton *>("EditTopologyIssue")->click();
        QTRY_VERIFY_WITH_TIMEOUT(controller.editing() && !controller.busy(), 15000);
        auto *editor = window.findChild<app::EditorDock *>(); QVERIFY(editor);
        auto *longitude = editor->findChild<QDoubleSpinBox *>("EditLongitude"); QVERIFY(longitude);
        auto *recheck = editor->findChild<QPushButton *>("RecheckEditedLayer"); QVERIFY(recheck);
        longitude->setValue(longitude->value() + .000001);
        QVERIFY(editor->hasPendingChanges()); QVERIFY(!recheck->isEnabled());
        auto *topologyRecheck = topology->findChild<QToolButton *>("RecheckTopologyIssues");
        topologyRecheck->click();
        QVERIFY(!controller.busy()); QVERIFY(editor->hasPendingChanges());
        editor->findChild<QPushButton *>("ApplyFeatureEdit")->click();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(!editor->hasPendingChanges());
        QVERIFY(!controller.qualityReport().ok());
        QVERIFY(editor->findChild<QLabel *>("EditValidationHint")->text().contains(QStringLiteral("失效")));
        QVERIFY(recheck->isEnabled()); recheck->click();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy() && controller.issueSnapshot().complete(), 15000);
        QVERIFY(controller.qualityReport().ok());
        QVERIFY(editor->findChild<QLabel *>("EditValidationHint")->text().contains(QStringLiteral("已完成")));
        QVERIFY(window.width() <= 1000); QVERIFY(window.height() <= 640);
        if (!artifacts.isEmpty())
            QVERIFY(window.grab().save(QDir(artifacts).filePath("compact-workspace.png")));
        controller.stopEditing();
        QSettings().clear();
    }

    void presetBarSeedsNewFeatureTags()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller); window.show();
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(controller.beginEditing());
        QTRY_VERIFY_WITH_TIMEOUT(controller.editing() && !controller.busy(), 15000);

        auto *bar = window.findChild<app::PresetBar *>(QStringLiteral("PresetBar")); QVERIFY(bar);
        auto *editor = window.findChild<app::EditorDock *>(); QVERIFY(editor);
        auto *canvas = window.findChild<app::MapCanvasWidget *>(); QVERIFY(canvas);
        auto *tags = editor->findChild<QTableWidget *>(QStringLiteral("EditFeatureTags")); QVERIFY(tags);
        auto *apply = editor->findChild<QPushButton *>(QStringLiteral("ApplyFeatureEdit")); QVERIFY(apply);
        const auto hasTag = [tags](const char *key, const char *value) {
            for (int row = 0; row < tags->rowCount(); ++row) {
                const auto *k = tags->item(row, 0);
                const auto *v = tags->item(row, 1);
                if (k && v && k->text() == QLatin1String(key) && v->text() == QLatin1String(value))
                    return true;
            }
            return false;
        };

        // 1) 选「水体」：主窗口把地物交给编辑面板，并把绘制工具切到面
        bar->activatePreset(QStringLiteral("water"));
        QCOMPARE(bar->presetId(), QStringLiteral("water"));
        QVERIFY(editor->preset());
        QCOMPARE(editor->preset()->id, QStringLiteral("water"));
        QCOMPARE(static_cast<int>(canvas->tool()),
                 static_cast<int>(app::MapCanvasWidget::Tool::Area));

        // 2) 新建面要素：标签表直接带 natural=water，不用再手打
        editor->newFeature(1, true, QVector<QPointF>{{114.30, 30.60}, {114.31, 30.60},
                                                     {114.31, 30.61}});
        QVERIFY2(hasTag("natural", "water"), "新建水体草稿应自动带 natural=water");
        QCOMPARE(bar->presetId(), QStringLiteral("water")); // 选中后反查回同一地物

        // 字段经 PresetTarget 写回标签表：真机里每次击键都会 tagsEdited 回声一次
        auto *nameField = bar->findChild<QLineEdit *>(QStringLiteral("PresetField_name"));
        QVERIFY(nameField);
        nameField->setFocus();
        QTest::keyClicks(nameField, QStringLiteral("EastLake"));
        QVERIFY2(hasTag("name", "EastLake"), "属性栏字段应写入标签表");

        // 3) 草稿里换地物：旧固定键清掉、新固定键写入，手工填的字段保留
        bar->activatePreset(QStringLiteral("forest"));
        QVERIFY2(hasTag("landuse", "forest"), "换地物后应写入新固定标签");
        QVERIFY(!hasTag("natural", "water"));
        QVERIFY(hasTag("name", "EastLake"));
        bar->activatePreset(QStringLiteral("water"));
        QVERIFY(hasTag("natural", "water"));
        QVERIFY(!hasTag("landuse", "forest"));

        // 4) 应用 → 工作区真的多了带该标签的面，且整步可撤销
        const auto countWater = [](const auto &data) -> int {
            if (!data) return 0;
            int count = 0;
            for (auto it = data->ways.constBegin(); it != data->ways.constEnd(); ++it)
                for (const auto &tag : it->tags)
                    if (tag.key == QLatin1String("natural")
                        && tag.value == QLatin1String("water")) { ++count; break; }
            return count;
        };
        const int before = countWater(controller.editableData());
        apply->click();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY2(countWater(controller.editableData()) > before,
                 "应用后工作区应包含 natural=water 的要素");
        QVERIFY(controller.canUndo());
        controller.undoEdit();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QCOMPARE(countWater(controller.editableData()), before);
        controller.stopEditing();
        QSettings().clear();
    }

    void createFeatureMenuCanDrawAreaWithoutPreset()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.resize(1280, 800); window.show();
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(controller.beginEditing());
        QTRY_VERIFY_WITH_TIMEOUT(controller.editing() && !controller.busy(), 15000);

        auto *bar = window.findChild<app::PresetBar *>(QStringLiteral("PresetBar")); QVERIFY(bar);
        auto *editor = window.findChild<app::EditorDock *>(); QVERIFY(editor);
        auto *canvas = window.findChild<app::MapCanvasWidget *>(); QVERIFY(canvas);
        auto *create = editor->findChild<QToolButton *>(QStringLiteral("CreateFeature")); QVERIFY(create);
        auto *apply = editor->findChild<QPushButton *>(QStringLiteral("ApplyFeatureEdit")); QVERIFY(apply);

        // 刚开始编辑：属性栏是「无」，按地物推断不出几何。这正是原来「只有点或线」
        // 的场景——路径在 startNewFeature() 里默默退回 kind=1/area=false。
        QVERIFY2(bar->presetId().isEmpty(), qPrintable(bar->presetId()));

        // 小箭头里的「新建区域…」不经过地物推断，直接给定几何
        QCOMPARE(create->menu()->actions().size(), 3);
        create->menu()->actions().at(2)->trigger();
        QVERIFY(editor->hasFeature());
        QCOMPARE(editor->featureKind(), 1);
        QVERIFY(editor->featureIsArea());
        QCOMPARE(bar->presetId(), QStringLiteral("generic-area"));
        QCOMPARE(static_cast<int>(canvas->tool()), static_cast<int>(app::MapCanvasWidget::Tool::Area));

        // 真画一个三角形并应用，确认「面」这条路整条通
        for (const QPoint &point : {QPoint(320, 280), QPoint(430, 280), QPoint(430, 360)})
            QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, point);
        QTest::mouseClick(canvas, Qt::RightButton, Qt::NoModifier, QPoint(430, 360));
        QVERIFY2(canvas->hasDraftGeometry(), "右键画完后要素必须已经显示在画布上");
        const int before = controller.editableData() ? int(controller.editableData()->ways.size()) : 0;
        apply->click();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(int(controller.editableData()->ways.size()) > before);

        // 有地物时主按钮仍然按地物几何走（不必每次翻菜单）。先点空白结束上一条
        // 会话，否则表单还挂着刚应用的草稿，canLeave() 会拦下新建。
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, QPoint(8, 8));
        QVERIFY(bar->presetId().isEmpty());
        bar->activatePreset(QStringLiteral("forest"));
        create->click();
        QCOMPARE(static_cast<int>(canvas->tool()), static_cast<int>(app::MapCanvasWidget::Tool::Area));

        controller.stopEditing();
        QSettings().clear();
    }

    void newFeatureButtonStartsDrawingAndBlankClickClearsPreset()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.resize(1280, 800); window.show();
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(controller.beginEditing());
        QTRY_VERIFY_WITH_TIMEOUT(controller.editing() && !controller.busy(), 15000);

        auto *bar = window.findChild<app::PresetBar *>(QStringLiteral("PresetBar")); QVERIFY(bar);
        auto *editor = window.findChild<app::EditorDock *>(); QVERIFY(editor);
        auto *canvas = window.findChild<app::MapCanvasWidget *>(); QVERIFY(canvas);
        auto *apply = editor->findChild<QPushButton *>(QStringLiteral("ApplyFeatureEdit")); QVERIFY(apply);

        // 1) 三个「新增节点/路线/区域」已经合并成一个「新建地物」（按钮带几何菜单）
        auto *create = editor->findChild<QToolButton *>(QStringLiteral("CreateFeature")); QVERIFY(create);
        QVERIFY(create->menu());
        QCOMPARE(create->menu()->actions().size(), 3);
        for (int i = 0; i < 3; ++i)
            QVERIFY(!editor->findChild<QPushButton *>(QStringLiteral("CreateFeature%1").arg(i)));

        // 2) 选「水体」后点「新建地物」：几何直接变成面，不需要先点「取消」
        bar->activatePreset(QStringLiteral("water"));
        create->click();
        QVERIFY(editor->hasFeature());
        QCOMPARE(editor->featureKind(), 1);
        QVERIFY(editor->featureIsArea());
        QCOMPARE(static_cast<int>(canvas->tool()), static_cast<int>(app::MapCanvasWidget::Tool::Area));

        // 3) 地图上点三点 + 右键完成：画布上立刻有预览，工作区里还没有
        for (const QPoint &point : {QPoint(320, 280), QPoint(430, 280), QPoint(430, 360)})
            QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, point);
        QTest::mouseClick(canvas, Qt::RightButton, Qt::NoModifier, QPoint(430, 360));
        QVERIFY2(canvas->hasDraftGeometry(), "右键画完后要素必须已经显示在画布上");
        QVERIFY(editor->hasPendingChanges());

        // 4) 点「应用」才写进工作区，预览交给工作区里的真要素
        const int before = controller.editableData() ? int(controller.editableData()->ways.size()) : 0;
        apply->click();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY2(!canvas->hasDraftGeometry(), "应用之后画布上的预览该换成工作区里的要素");
        QVERIFY(int(controller.editableData()->ways.size()) > before);
        QCOMPARE(static_cast<int>(canvas->tool()), static_cast<int>(app::MapCanvasWidget::Tool::Select));

        // 5) 点画布空白：所选地物回到「无」，否则下一次「应用」会误改这条要素
        QCOMPARE(bar->presetId(), QStringLiteral("water"));
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, QPoint(8, 8));
        QVERIFY2(bar->presetId().isEmpty(), qPrintable(bar->presetId()));
        QVERIFY(!editor->hasFeature());

        // 6) 重新选地物再点「新建地物」，可以直接接着画
        bar->activatePreset(QStringLiteral("forest"));
        create->click();
        QVERIFY(editor->hasFeature());
        QCOMPARE(static_cast<int>(canvas->tool()), static_cast<int>(app::MapCanvasWidget::Tool::Area));

        controller.stopEditing();
        QSettings().clear();
    }

    void visibleProgressAndCancellation()
    {
        AppController controller;
        app::MainWindow window(&controller); window.show();
        auto *card = window.findChild<app::TaskProgressWidget *>(); QVERIFY(card);
        auto *bar = card->findChild<QProgressBar *>("TaskProgressBar"); QVERIFY(bar);
        QVERIFY(!card->isVisible());
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QVERIFY(controller.busy()); QVERIFY(card->isVisible());
        QCoreApplication::processEvents();
        QVERIFY(card->height() <= 52);
        QVERIFY(bar->height() >= 8);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QCOMPARE(bar->value(), 100);
        QCOMPARE(card->property("outcome").toString(), QStringLiteral("success"));
        window.resize(1024, 600);
        const QString longPhase(80, QChar(0x68c0));
        card->updateTask(true, 42, longPhase, QStringLiteral("long-file-name.osm"));
        QCoreApplication::processEvents();
        auto *cancel = card->findChild<QToolButton *>("TaskCancelButton"); QVERIFY(cancel);
        auto *title = card->findChild<QLabel *>("TaskProgressTitle"); QVERIFY(title);
        QVERIFY(card->height() <= 52);
        QVERIFY(cancel->geometry().right() < card->width());
        QVERIFY(title->text().size() < longPhase.size());
        QCOMPARE(title->toolTip(), longPhase);
        // Cancellation after a previous 100% must never be displayed as success.
        QTimer dismiss;
        connect(&dismiss, &QTimer::timeout, &window, [] {
            if (auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget())) box->accept();
        });
        dismiss.start(10);
        QSignalSpy failed(&controller, &AppController::parseFailed);
        controller.parse(); controller.cancel();
        QTRY_VERIFY_WITH_TIMEOUT(!failed.isEmpty(), 15000);
        QVERIFY(!controller.busy());
        QCOMPARE(card->property("outcome").toString(), QStringLiteral("stopped"));
        QVERIFY(card->isVisible());
        dismiss.stop();
    }

    void workspacePreview()
    {
        const auto artifacts = qEnvironmentVariable("OSM_WB_TEST_ARTIFACT_DIR");
        if (artifacts.isEmpty()) QSKIP("No screenshot directory requested");
        QSettings().clear();
        AppController controller; app::MainWindow window(&controller);
        window.resize(1440, 900); window.show();
        auto *canvas = window.findChild<app::MapCanvasWidget *>(); QVERIFY(canvas);
        QSignalSpy frames(canvas, &app::MapCanvasWidget::mapFrameReady);
        const auto demo = qEnvironmentVariable("OSM_WB_UI_DEMO");
        QVERIFY(controller.addFiles({demo.isEmpty() ? QStringLiteral(TOPOLOGY_SAMPLE_PATH) : demo}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        QVERIFY(QDir().mkpath(artifacts));
        auto *card = window.findChild<app::TaskProgressWidget *>(); QVERIFY(card);
        card->hide();
        QTest::qWait(80); canvas->grab();
        QTRY_VERIFY_WITH_TIMEOUT(!frames.isEmpty(), 10000);
        QVERIFY(window.grab().save(QDir(artifacts).filePath("workspace-dark.png")));
        app::ThemeManager::instance().setMode(app::ThemeMode::Light);
        frames.clear(); canvas->grab();
        QTRY_VERIFY_WITH_TIMEOUT(!frames.isEmpty(), 10000);
        QVERIFY(window.grab().save(QDir(artifacts).filePath("workspace-light.png")));
        card->updateTask(true, 64, QStringLiteral("正在检查道路拓扑与属性"), controller.sourceFileName());
        QTest::qWait(80); frames.clear(); canvas->grab();
        QTRY_VERIFY_WITH_TIMEOUT(!frames.isEmpty(), 10000);
        QVERIFY(window.grab().save(QDir(artifacts).filePath("workspace-progress.png")));
        card->finishTask(QStringLiteral("检查完成"), true);
        controller.runAllChecks();
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
        auto *score = window.findChild<QDockWidget *>("QualityDashboardDock"); QVERIFY(score);
        score->show(); score->raise(); QTest::qWait(100);
        QVERIFY(score->grab().save(QDir(artifacts).filePath("quality-component.png")));
        app::ThemeManager::instance().setMode(app::ThemeMode::Dark);
        QSettings().clear();
    }

    void qualitySettingsSaveReopenCleanAndExport()
    {
        QTemporaryDir temp;
        const auto source = temp.filePath(QStringLiteral("道路样本.osm"));
        const auto other = temp.filePath(QStringLiteral("other.osm"));
        const auto projectPath = temp.filePath(QStringLiteral("评分工程.osmwp"));
        const auto reportPath = temp.filePath(QStringLiteral("quality.json"));
        const auto evidencePath = temp.filePath(QStringLiteral("manifest.json"));
        const QDir evidenceSource(QStringLiteral(EVIDENCE_SAMPLE_PATH));
        QVERIFY(QFile::copy(evidenceSource.filePath("roads.geojson"),temp.filePath("roads.geojson")));
        QFile evidenceSourceFile(evidenceSource.filePath("manifest.json")); QVERIFY(evidenceSourceFile.open(QIODevice::ReadOnly));
        auto evidenceConfig=QJsonDocument::fromJson(evidenceSourceFile.readAll()).object();
        evidenceConfig.remove("extraction");
        QFile evidenceFile(evidencePath); QVERIFY(evidenceFile.open(QIODevice::WriteOnly));
        evidenceFile.write(QJsonDocument(evidenceConfig).toJson()); evidenceFile.close();
        QVERIFY(QFile::copy(QStringLiteral(TOPOLOGY_SAMPLE_PATH), source));
        QVERIFY(QFile::copy(QStringLiteral(TOPOLOGY_SAMPLE_PATH), other));
        QFile original(source); QVERIFY(original.open(QIODevice::ReadOnly));
        const auto originalBytes = original.readAll(); original.close();
        osm::project::Project project;
        auto layer = osm::project::makeLayer(projectPath, source);
        layer.qualityOptions = osm::qa::qualityPreset(osm::qa::QualityProfile::Roads);
        project.layers.append(layer);
        layer = osm::project::makeLayer(projectPath, other);
        layer.qualityOptions = osm::qa::qualityPreset(osm::qa::QualityProfile::Poi);
        project.layers.append(layer); project.activeLayer = project.layers[0].path;
        QString error;
        QVERIFY(osm::project::write(projectPath, project, &error));
        {
            AppController controller; app::MainWindow window(&controller);
            window.resize(1400, 960); window.show();
            QVERIFY(window.openProject(projectPath));
            QTRY_VERIFY_WITH_TIMEOUT(!controller.filesLoading() && !controller.busy(), 15000);
            QCOMPARE(controller.qualityOptions().profile, osm::qa::QualityProfile::Roads);
            QCOMPARE(controller.fileLayers()[1].qualityOptions.profile, osm::qa::QualityProfile::Poi);
            QVERIFY(!controller.qualityReport().ok()); QVERIFY(!controller.qualityBaseline().ok());
            QVERIFY(!window.windowTitle().contains(QStringLiteral("工程未保存")));
            auto *dashboard = window.findChild<app::QualityDashboardDock *>(); QVERIFY(dashboard);
            dashboard->show(); dashboard->raise();
            auto *run = dashboard->findChild<QPushButton *>("RunQualityChecks"); QVERIFY(run);
            run->click(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
            QVERIFY(controller.qualityReport().ok());
            auto *settings = dashboard->findChild<QPushButton *>("ConfigureQualityScoring"); QVERIFY(settings);
            auto *importReference = dashboard->findChild<QPushButton *>("ImportRoadReference");
            QVERIFY(importReference);
            QVERIFY(importReference->isEnabled());
            QTimer timeout; timeout.setSingleShot(true);
            connect(&timeout, &QTimer::timeout, &window, [] {
                if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) dialog->reject();
            });
            timeout.start(4000);
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = dashboard->findChild<QDialog *>("QualityOptionsDialog"); QVERIFY(dialog);
                auto *rules = dialog->findChild<QLineEdit *>("QualityRequiredTags"); QVERIFY(rules);
                auto *half = dialog->findChild<QDoubleSpinBox *>("QualityHalfLife"); QVERIFY(half);
                rules->setText(QStringLiteral("name|ref;maxspeed")); half->setValue(730);
                auto *evidence=dialog->findChild<QLineEdit *>("QualityEvidenceFile"); QVERIFY(evidence);
                evidence->setText(evidencePath);
                dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
            });
            settings->click(); timeout.stop();
            QCOMPARE(controller.qualityOptions().freshnessHalfLifeDays, 730.0);
            QCOMPARE(controller.qualityOptions().evidenceFile,evidencePath);
            QVERIFY(window.windowTitle().contains(QStringLiteral("工程未保存")));
            QVERIFY(!controller.qualityReport().ok()); QVERIFY(!controller.qualityBaseline().ok());
            QAction *save = nullptr;
            for (auto *action : window.findChildren<QAction *>())
                if (action->data().toString() == QLatin1String("file.project.save")) save = action;
            QVERIFY(save); QVERIFY(save->isEnabled()); save->trigger();
            QVERIFY(!window.windowTitle().contains(QStringLiteral("工程未保存")));
            auto saved = osm::project::read(projectPath); QVERIFY(saved.ok());
            QCOMPARE(saved.project.layers[0].qualityOptions.freshnessHalfLifeDays, 730.0);
            QCOMPARE(saved.project.layers[0].qualityOptions.evidenceFile,evidencePath);
            QCOMPARE(saved.project.layers[0].qualityOptions.requiredTagGroups, QStringList({"name|ref", "maxspeed"}));
            QCOMPARE(saved.project.layers[1].qualityOptions.profile, osm::qa::QualityProfile::Poi);
            // Also exercise restoration when parsed sources are already cached.
            QVERIFY(window.openProject(projectPath));
            QTRY_VERIFY_WITH_TIMEOUT(!controller.filesLoading() && !controller.busy(), 15000);
            QCOMPARE(controller.qualityOptions().freshnessHalfLifeDays, 730.0);
            QVERIFY(!window.windowTitle().contains(QStringLiteral("工程未保存")));
            run->click(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
            QVERIFY(controller.qualityReport().ok());
            const auto before = controller.qualityBaseline(); QVERIFY(before.ok());
            QVERIFY(!before.externalEvidence.value("roadComparison").toObject().isEmpty());
            auto *clean = dashboard->findChild<QPushButton *>("RepairQualityIssues"); QVERIFY(clean);
            QTimer completion;
            connect(&completion, &QTimer::timeout, &window, [] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget());
                if (box && box->windowTitle() == QStringLiteral("自动清洗完成"))
                    for (auto *button : box->buttons()) if (box->buttonRole(button) == QMessageBox::AcceptRole) {
                        button->click(); return;
                    }
            });
            completion.start(50);
            timeout.start(4000);
            QTimer::singleShot(0, &window, [] {
                auto *box = qobject_cast<QMessageBox *>(QApplication::activeModalWidget()); QVERIFY(box);
                for (auto *button : box->buttons()) if (box->buttonRole(button) == QMessageBox::AcceptRole) {
                    button->click(); return;
                }
                QFAIL("Missing clean confirmation button");
            });
            clean->click(); timeout.stop();
            QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
            completion.stop();
            QVERIFY(controller.qualityReport().ok());
            QCOMPARE(controller.qualityReport().freshnessHalfLifeDays, 730.0);
            QCOMPARE(controller.qualityReport().evaluatedAt, before.evaluatedAt);
            QVERIFY(controller.qualityReport().elementCount < before.elementCount);
            auto *exportReport = dashboard->findChild<QPushButton *>("ExportQualityReport"); QVERIFY(exportReport);
            timeout.start(4000);
            QTimer::singleShot(0, &window, [&] {
                auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget()); QVERIFY(dialog);
                dialog->selectNameFilter(QStringLiteral("JSON 报告 (*.json)"));
                dialog->selectFile(reportPath);
                QVERIFY(QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection));
            });
            exportReport->click(); timeout.stop();
            QFile report(reportPath); QVERIFY(report.open(QIODevice::ReadOnly));
            const auto json = QJsonDocument::fromJson(report.readAll()).object();
            QCOMPARE(json.value("current").toObject().value("freshnessHalfLifeDays").toDouble(), 730.0);
            QVERIFY(!json.value("current").toObject().value("externalEvidence").toObject().isEmpty());
            QCOMPARE(json.value("baseline").toObject().value("elementCount").toInteger(), before.elementCount);
            QVERIFY(json.value("baselineComparable").toBool());
            const auto artifacts = qEnvironmentVariable("OSM_WB_TEST_ARTIFACT_DIR");
            if (!artifacts.isEmpty()) {
                QVERIFY(QDir().mkpath(artifacts));
                dashboard->show(); dashboard->raise(); QCoreApplication::processEvents();
                QVERIFY(window.grab().save(QDir(artifacts).filePath("quality-project-workflow.png")));
            }
        }
        // A new controller/window must recover settings without recovering old scores.
        {
            AppController controller; app::MainWindow window(&controller);
            QVERIFY(window.openProject(projectPath));
            QTRY_VERIFY_WITH_TIMEOUT(!controller.filesLoading() && !controller.busy(), 15000);
            QCOMPARE(controller.qualityOptions().profile, osm::qa::QualityProfile::Roads);
            QCOMPARE(controller.qualityOptions().evidenceFile,evidencePath);
            QCOMPARE(controller.qualityOptions().freshnessHalfLifeDays, 730.0);
            QVERIFY(!controller.qualityReport().ok()); QVERIFY(!controller.qualityBaseline().ok());
            QVERIFY(!window.windowTitle().contains(QStringLiteral("工程未保存")));
        }
        QVERIFY(original.open(QIODevice::ReadOnly)); QCOMPARE(original.readAll(), originalBytes);
    }
    void reprojectDialogFiltersTargetsByTool()
    {
        app::ReprojectDialog datum(app::ReprojectDialog::Tool::DatumConversion);
        auto *datumTree = datum.findChild<QTreeWidget *>(QStringLiteral("ReprojectTargetTree"));
        QVERIFY(datumTree);
        const QStringList datumIds = crsTreeIds(datumTree);
        QVERIFY(datumIds.size() >= 4);
        for (const auto &id : datumIds) {
            const core::CrsSpec *crs = core::findCrs(id);
            QVERIFY(crs);
            QVERIFY(!crs->isProjected());   // 基准面工具不能出现投影坐标系
        }
        QVERIFY(datumIds.contains(QStringLiteral("GCJ02")));

        // 默认目标：WGS84 图层落到 GCJ02（而不是近似恒等的 CGCS2000）
        app::ReprojectDialog::LayerEntry entry;
        entry.id = QStringLiteral("demo");
        entry.label = QStringLiteral("demo.osm");
        entry.sourceDatum = int(core::GeoDatum::Wgs84);
        entry.sourceText = QStringLiteral("按 OSM 规范");
        datum.setLayers({ entry });
        QCOMPARE(datumTree->currentItem()->data(0, Qt::UserRole).toString(),
                 QStringLiteral("GCJ02"));

        app::ReprojectDialog projection(app::ReprojectDialog::Tool::Projection);
        auto *projectionTree = projection.findChild<QTreeWidget *>(QStringLiteral("ReprojectTargetTree"));
        QVERIFY(projectionTree);
        // 分组结构：WGS 84（Web/World Mercator、UTM 南北半球）与 CGCS2000（3° GK）
        QCOMPARE(projectionTree->topLevelItemCount(), 2);
        QCOMPARE(projectionTree->topLevelItem(0)->text(0), QStringLiteral("WGS 84"));
        QCOMPARE(projectionTree->topLevelItem(1)->text(0), QStringLiteral("CGCS2000"));
        const QStringList projectionIds = crsTreeIds(projectionTree);
        QVERIFY(projectionIds.size() > 100);
        for (const auto &id : projectionIds) {
            const core::CrsSpec *crs = core::findCrs(id);
            QVERIFY(crs);
            QVERIFY(crs->isProjected());   // 投影工具不能出现经纬度坐标系
        }
        QVERIFY(projectionIds.contains(QStringLiteral("EPSG:3857")));
        QVERIFY(projectionIds.contains(QStringLiteral("EPSG:32650")));
        QVERIFY(projectionIds.contains(QStringLiteral("EPSG:4547")));
        // 默认选中第一个叶子（Web 墨卡托）
        QCOMPARE(projectionTree->currentItem()->data(0, Qt::UserRole).toString(),
                 QStringLiteral("EPSG:3857"));
    }

    // 坐标面板的「重投影图层」：与 QGIS 的 Reproject Layer 同语义——先得到
    // 一张完整的内存图层（不抽样），写盘是之后单独的「导出图层…」动作。
    void reprojectLayerFromDialogAndExport()
    {
        QTemporaryDir temp;
        QVERIFY(temp.isValid());
        const auto source = temp.filePath(QStringLiteral("样例.osm"));
        QVERIFY(QFile::copy(QStringLiteral(TOPOLOGY_SAMPLE_PATH), source));
        QFile original(source);
        QVERIFY(original.open(QIODevice::ReadOnly));
        const auto originalBytes = original.readAll();
        original.close();

        AppController controller;
        app::MainWindow window(&controller);
        window.resize(1400, 960);
        window.show();
        QVERIFY(controller.addFiles({ source }));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.filesLoading() && !controller.busy(), 15000);

        auto *dock = window.findChild<app::CoordinateDock *>();
        QVERIFY(dock);
        dock->show();
        dock->raise();

        auto *button = dock->findChild<QPushButton *>(QStringLiteral("ReprojectDatumButton"));
        auto *status = dock->findChild<QLabel *>(QStringLiteral("ReprojectStatus"));
        QVERIFY(button && status);
        QVERIFY(button->isEnabled());

        // 源坐标系自动识别：OSM 的 lat/lon 规范上是 WGS84
        const QString sourceLayerId = controller.fileLayers().first().id;
        QCOMPARE(controller.detectLayerDatum(sourceLayerId), int(core::GeoDatum::Wgs84));

        // 第一次：GCJ02（对话框默认目标），确认后应得到完整内存图层，而不是 CSV
        acceptReprojectDialog(&window, button, QStringLiteral("GCJ02"));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);
        QTRY_VERIFY(status->text().contains(QStringLiteral("已生成内存图层")));

        QCOMPARE(controller.vectorLayers().size(), 1);
        const QString gcjLayerId = controller.vectorLayers().first().id;
        {
            const auto &layer = controller.vectorLayers().first();
            QVERIFY(layer.derived);
            QVERIFY(layer.visible);
            QVERIFY(layer.name.contains(QStringLiteral("GCJ02")));
            QCOMPARE(layer.crsAuthId, QStringLiteral("GCJ02"));
            QVERIFY(layer.scene);
            QVERIFY(layer.data);
            // 完整图层，不抽样：场景点数与节点数一致
            QCOMPARE(qint64(layer.scene->points.size()), controller.nodeCount());
            QVERIFY(!layer.scene->features.isEmpty());
            QVERIFY(layer.scene->bounds.valid);
            QCOMPARE(controller.visibleMapLayers().size(), 2);
        }
        QVERIFY(controller.vectorLayerHasData(gcjLayerId));

        // 工具栏「导出」按钮：选中重投影图层后才可用，点它弹保存对话框
        auto *tree = window.findChild<QTreeWidget *>(QStringLiteral("FileLayerTree"));
        auto *exportButton = window.findChild<QToolButton *>(QStringLiteral("ExportLayer"));
        QVERIFY(tree && exportButton);
        QTreeWidgetItem *derivedItem = nullptr;
        QTRY_VERIFY_WITH_TIMEOUT(([&] {
            for (int i = 0; i < tree->topLevelItemCount(); ++i) {
                if (tree->topLevelItem(i)->text(0).contains(QStringLiteral("GCJ02"))) {
                    derivedItem = tree->topLevelItem(i);
                    return true;
                }
            }
            return false;
        })(), 3000);
        tree->setCurrentItem(derivedItem);
        QTRY_VERIFY(exportButton->isEnabled());

        // 「导出图层…」写盘才产生文件：CSV 列出目标坐标
        const auto csvPath = temp.filePath(QStringLiteral("gcj.csv"));
        clickWithSaveDialog(&window, exportButton, csvPath);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);
        const auto rows = readCsv(csvPath);
        QVERIFY(rows.size() > 1);
        QCOMPARE(rows.first(), QStringLiteral("节点ID,经度,纬度"));
        QCOMPARE(qint64(rows.size() - 1), controller.nodeCount());
        const auto fields = rows[1].split(QLatin1Char(','));
        QCOMPARE(fields.size(), 3);
        const qint64 firstId = fields[0].toLongLong();
        const osm::Node *sourceNode = nullptr;
        for (const auto &node : controller.vectorLayers().first().data->nodes) {
            if (node.id == firstId) {
                sourceNode = &node;
                break;
            }
        }
        QVERIFY(sourceNode);
        QVERIFY(qAbs(fields[1].toDouble() - sourceNode->lon) < 1e-7);
        QVERIFY(qAbs(fields[2].toDouble() - sourceNode->lat) < 1e-7);

        // 工具箱里两个坐标入口都在；双击/触发「投影转换」应直接以 EPSG:3857
        // 预选目标打开对话框（不再要求用户手选）
        auto *toolbox = window.findChild<QTreeWidget *>(QStringLiteral("ToolboxTree"));
        QVERIFY(toolbox);
        bool hasDatumTool = false, hasProjectionTool = false;
        for (QTreeWidgetItemIterator it(toolbox); *it; ++it) {
            const QString toolId = (*it)->data(0, Qt::UserRole).toString();
            hasDatumTool = hasDatumTool || toolId == QStringLiteral("job3.coord.convert");
            hasProjectionTool = hasProjectionTool || toolId == QStringLiteral("job3.coord.projection");
        }
        QVERIFY(hasDatumTool);
        QVERIFY(hasProjectionTool);
        QAction *projectionAction = nullptr;
        for (auto *action : window.findChildren<QAction *>()) {
            if (action->data().toString() == QStringLiteral("job3.coord.projection"))
                projectionAction = action;
        }
        QVERIFY(projectionAction);
        QVERIFY(projectionAction->isEnabled());

        // 第二次：EPSG:3857。数据里是米制值，画布仍按经纬度绘制
        {
            QTimer guard;
            guard.setSingleShot(true);
            QObject::connect(&guard, &QTimer::timeout, &window, [] {
                if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                    dialog->reject();
            });
            guard.start(5000);
            QTimer::singleShot(0, &window, [] {
                auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
                QVERIFY(dialog);
                auto *tree = dialog->findChild<QTreeWidget *>(QStringLiteral("ReprojectTargetTree"));
                QVERIFY(tree);
                QCOMPARE(tree->currentItem()->data(0, Qt::UserRole).toString(),
                         QStringLiteral("EPSG:3857"));
                QVERIFY(QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection));
            });
            projectionAction->trigger();
            guard.stop();
        }
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);
        QCOMPARE(controller.vectorLayers().size(), 2);
        bool foundMercator = false;
        QString mercatorLayerId;
        for (const auto &layer : controller.vectorLayers()) {
            if (layer.crsAuthId != QStringLiteral("EPSG:3857"))
                continue;
            foundMercator = true;
            mercatorLayerId = layer.id;
            QVERIFY(layer.visible);
            QVERIFY(layer.scene && layer.data);
            QCOMPARE(qint64(layer.scene->points.size()), controller.nodeCount());
            QVERIFY(layer.scene->bounds.valid);
            QVERIFY(layer.scene->bounds.maxLon < 180.0);
            QVERIFY(layer.scene->bounds.maxLat < 90.0);
            const auto first = layer.data->nodes.constBegin();
            QVERIFY(std::abs(first->lon) > 1000000.0);   // 米制量级
            QVERIFY(std::abs(first->lat) > 100000.0);
        }
        QVERIFY(foundMercator);
        QVERIFY(controller.vectorLayerHasData(mercatorLayerId));

        const auto mercatorPath = temp.filePath(QStringLiteral("mercator.csv"));
        controller.exportVectorLayer(mercatorLayerId, QUrl::fromLocalFile(mercatorPath));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);
        const auto mercatorRows = readCsv(mercatorPath);
        QCOMPARE(mercatorRows.first(), QStringLiteral("节点ID,EPSG3857_E,EPSG3857_N"));
        QCOMPARE(qint64(mercatorRows.size() - 1), controller.nodeCount());

        // 与 QGIS「重投影图层」一样只产出新图层/新文件，源数据原封不动
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), originalBytes);
        original.close();

        const auto artifacts = qEnvironmentVariable("OSM_WB_TEST_ARTIFACT_DIR");
        if (!artifacts.isEmpty()) {
            QVERIFY(QDir().mkpath(artifacts));
            dock->show();
            dock->raise();
            QCoreApplication::processEvents();
            QVERIFY(window.grab().save(QDir(artifacts).filePath("coordinate-reproject-layer.png")));
            const auto keep = QDir(artifacts).filePath(QStringLiteral("layer_gui_gcj.csv"));
            QFile::remove(keep);
            QVERIFY(QFile::copy(csvPath, keep));
        }
    }

private:
    // 点「重投影图层…」后接管弹出的自定义对话框：选目标坐标系并确认
    static void acceptReprojectDialog(QWidget *owner, QAbstractButton *button,
                                      const QString &targetCrs)
    {
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, owner, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        guard.start(5000);
        QTimer::singleShot(0, owner, [targetCrs] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *tree = dialog->findChild<QTreeWidget *>(QStringLiteral("ReprojectTargetTree"));
            QVERIFY(tree);
            QTreeWidgetItem *item = nullptr;
            for (int i = 0; i < tree->topLevelItemCount() && !item; ++i)
                item = findCrsTreeItem(tree->topLevelItem(i), targetCrs);
            QVERIFY(item);
            for (auto *parent = item->parent(); parent; parent = parent->parent())
                parent->setExpanded(true);
            tree->setCurrentItem(item);
            QVERIFY(QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection));
        });
        button->click();
        guard.stop();
    }

    // 点按钮后接管弹出的保存对话框（测试里禁用原生对话框），选中目标路径
    static void clickWithSaveDialog(QWidget *owner, QAbstractButton *button, const QString &path)
    {
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, owner, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        guard.start(5000);
        QTimer::singleShot(0, owner, [path] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->selectFile(path);
            QVERIFY(QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection));
        });
        button->click();
        guard.stop();
    }

    /** 读 CSV：返回各行（去掉 UTF-8 BOM 与空行）。 */
    static QStringList readCsv(const QString &path)
    {
        QFile file(path);
        if (!file.open(QIODevice::ReadOnly))
            return {};
        const auto bytes = file.readAll();
        const auto text = QString::fromUtf8(bytes.mid(bytes.startsWith("\xEF\xBB\xBF") ? 3 : 0));
        return text.split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    }

public slots:
    // 查找要素：Ctrl+F 那条动作 → 查找栏 → 命中后缩放并选中 → 下一条循环
    void findBarLocatesFeatureAndCycles()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.resize(1280, 800); window.show();
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);

        auto *canvas = window.findChild<app::MapCanvasWidget *>(); QVERIFY(canvas);
        auto *bar = window.findChild<app::SearchBar *>(); QVERIFY(bar);
        auto *input = bar->findChild<QLineEdit *>(QStringLiteral("FindInput")); QVERIFY(input);
        auto *status = bar->findChild<QLabel *>(QStringLiteral("FindStatus")); QVERIFY(status);
        auto *next = bar->findChild<QToolButton *>(QStringLiteral("FindNext")); QVERIFY(next);

        // 查找栏平时不占地方
        QVERIFY(!bar->isVisible());

        // 「编辑 → 查找要素…」就是 Ctrl+F 那一条
        QAction *find = nullptr;
        for (auto *action : window.findChildren<QAction *>()) {
            if (action->data().toString() == QLatin1String("edit.find")) { find = action; break; }
        }
        QVERIFY(find);
        QCOMPARE(find->shortcut(), QKeySequence(QKeySequence::Find));
        find->trigger();
        QVERIFY(bar->isVisible());
        // 贴在画布右上角（内缩 16px）
        QCOMPARE(bar->y(), 16);
        QCOMPARE(bar->x() + bar->width(), canvas->width() - 16);

        // 名称包含：样例里有两处「饮水点」，都要命中并能循环。
        // 这里点「查找」按钮（需求里的操作方式），下面那条改用回车覆盖键盘路径。
        auto *go = bar->findChild<QToolButton *>(QStringLiteral("FindGo"));
        QVERIFY(go);
        input->setText(QStringLiteral("饮水点"));
        go->click();
        QTRY_COMPARE(status->text(), QStringLiteral("1/2"));
        QVERIFY(canvas->selectedElement().valid());
        QCOMPARE(canvas->selectedElement().layer, 0);
        const qint64 firstId = canvas->selectedElement().id();

        next->click();
        QCOMPARE(status->text(), QStringLiteral("2/2"));
        QVERIFY(canvas->selectedElement().valid());
        next->click(); // 末条之后再点回到第一条
        QCOMPARE(status->text(), QStringLiteral("1/2"));
        QCOMPARE(canvas->selectedElement().id(), firstId);

        // 路径：选中 + 视野真的落在它身上（画布中心对应的经纬度落在要素包围盒里）
        input->setText(QStringLiteral("断头小路"));
        QTest::keyClick(input, Qt::Key_Return);
        QTRY_COMPARE(status->text(), QStringLiteral("1/1"));
        const auto selected = canvas->selectedElement();
        QCOMPARE(selected.layer, 1);
        bool named = false;
        for (const auto &tag : selected.tags())
            if (tag.key == QLatin1String("name") && tag.value == QStringLiteral("断头小路"))
                named = true;
        QVERIFY2(named, "选中的应当就是查找命中的那条要素");
        const QRectF bounds = selected.scene->features[selected.index].bounds;
        QVERIFY(bounds.isValid());
        QTest::mouseMove(canvas, QPoint(canvas->width() / 2, canvas->height() / 2));
        double lon = 0.0, lat = 0.0;
        QVERIFY(canvas->cursorGeo(&lon, &lat));
        QVERIFY2(lon >= bounds.left() - 1e-6 && lon <= bounds.right() + 1e-6,
                 qPrintable(QStringLiteral("中心经度 %1 不在包围盒 [%2, %3]")
                                .arg(lon).arg(bounds.left()).arg(bounds.right())));
        QVERIFY2(lat >= bounds.top() - 1e-6 && lat <= bounds.bottom() + 1e-6,
                 qPrintable(QStringLiteral("中心纬度 %1 不在包围盒 [%2, %3]")
                                .arg(lat).arg(bounds.top()).arg(bounds.bottom())));

        // 查不到要有明确提示，而不是静默什么都不发生
        input->setText(QStringLiteral("这条地名不存在"));
        QTest::keyClick(input, Qt::Key_Return);
        QVERIFY(status->text().contains(QStringLiteral("未找到")));

        // Esc 收起，并且撤掉定位环
        QTest::keyClick(input, Qt::Key_Escape);
        QVERIFY(!bar->isVisible());
    }

};

void TestProjectWorkflow::reopenedSpatialSelection()
{
    const QString path=qEnvironmentVariable("G1_GUI_SQLITE"), schema=qEnvironmentVariable("G1_GUI_SCHEMA");
    if (path.isEmpty() && schema.isEmpty()) QSKIP("requires a spatial acceptance dataset");
    app::DatabaseTable table;
    table.providerKey=schema.isEmpty() ? "sqlite" : "postgresql";
    table.path=path; table.schema=schema; table.crsAuthId="EPSG:4326";
    table.host=qEnvironmentVariable("PGHOST"); table.port=qEnvironmentVariableIntValue("PGPORT");
    table.userName=qEnvironmentVariable("PGUSER"); table.password=qEnvironmentVariable("PGPASSWORD");
    table.database=qEnvironmentVariable("PGDATABASE"); table.keyColumn="fid"; table.geometryColumn="geom";
    const bool tail=qEnvironmentVariableIsSet("G1_GUI_TAIL");
    const QStringList names=tail ? QStringList{"points"} : QStringList{"points","lines","areas"};
    const QVector<QPointF> locations=tail ? QVector<QPointF>{{105.00002,30}} :
        QVector<QPointF>{{113.99,29.99},{114.02,30},{114.005,30.005}};
    const QStringList types{"Point","LineString","MultiPolygon"};
    const QStringList keys=tail ? QStringList{"name"} : QStringList{"geom","surface","addr:housenumber"};
    const QStringList values=tail ? QStringList{"尾部控制点"} : QStringList{"几何标签","asphalt","七号"};
    for (int i=0;i<names.size();++i) {
        table.name=names[i]; table.wkbTypeName=types[i];
        const auto layer=app::buildVectorLayer(table, core::DataProviderRegistry::instance());
        QVERIFY2(layer.scene,qPrintable(layer.error));
        app::MapCanvasWidget canvas;
        canvas.resize(840,600); canvas.setMapLayers({{table.name,layer.scene,7}});
        app::FeatureInfoDock inspector(&canvas);
        const auto p=locations[i];
        const double span=tail ? 0.000014 : 0.03;
        canvas.setBounds({true,p.y()-span,p.x()-span,p.y()+span,p.x()+span});
        canvas.show();
        QTest::qWait(250);
        canvas.zoomIn(); canvas.zoomOut();
        QTest::mouseClick(&canvas,Qt::LeftButton,Qt::NoModifier,QPoint(420,300));
        auto *fields=inspector.findChild<QTableWidget *>("PickedFeatureDetails");
        QVERIFY(fields);
        auto hasField=[&]{
            for(int r=0;r<fields->rowCount();++r)
                if(fields->item(r,0) && fields->item(r,1) && fields->item(r,0)->text()==keys[i] && fields->item(r,1)->text()==values[i]) return true;
            return false;
        };
        QTRY_VERIFY_WITH_TIMEOUT(hasField(),3000);
        const auto output=qEnvironmentVariable("G1_GUI_EVIDENCE");
        if (!output.isEmpty()) {
            const auto prefix=output+"/"+table.providerKey+"-"+(tail?"tail":table.name);
            QVERIFY(canvas.grab().save(prefix+"-canvas.png"));
            QVERIFY(inspector.grab().save(prefix+"-fields.png"));
        }
    }
}

void TestProjectWorkflow::openNavigationFromFileMenu()
{
    QTemporaryDir directory;
    QVERIFY(directory.isValid());
    const QString provided = qEnvironmentVariable("G1_GUI_NAV_FILE");
    const QString filePath = directory.filePath("route.osmnav");
    if (provided.isEmpty()) {
        QFile source(QFINDTESTDATA("data/spatial-roundtrip.osm"));
        QVERIFY(source.open(QIODevice::ReadOnly));
        auto parser = osm::OsmParser::createForPath(source.fileName());
        QVERIFY(parser);
        osm::OsmData osmData;
        QString error;
        QVERIFY2(parser->parse(source, osmData, &error), qPrintable(error));
        osm::nav::NavDataset navigation;
        QVERIFY2(osm::nav::buildNavDataset(osmData, navigation, nullptr, &error), qPrintable(error));
        QFile output(filePath);
        QVERIFY(output.open(QIODevice::WriteOnly));
        QVERIFY2(osm::nav::NavWriter().write(output, navigation, &error), qPrintable(error));
    }

    if (!provided.isEmpty()) QVERIFY(QFile::copy(provided, filePath));
    AppController controller;
    controller.setFilePath(directory.filePath("source.osm"));
    app::MainWindow window(&controller);
    window.resize(1280, 850);
    window.show();
    QAction *open = nullptr;
    for (auto *action : window.findChildren<QAction *>()) {
        if (action->data().toString() == "file.open.navigation") {
            open = action;
            break;
        }
    }
    QVERIFY(open);
    QVERIFY(open->isEnabled());
    const auto openFile = [&](const QString &path) {
        QTimer timer;
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, &window, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        timer.start(3000);
        QTimer::singleShot(0, &window, [path] {
            auto *dialog = qobject_cast<QFileDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            dialog->selectFile(QFileInfo(path).fileName());
            QVERIFY(QMetaObject::invokeMethod(dialog, "accept", Qt::QueuedConnection));
        });
        open->trigger();
    };
    QSignalSpy opened(&controller, &AppController::navigationOpened);
    openFile(filePath);
    QTRY_COMPARE_WITH_TIMEOUT(opened.size(), 1, 30000);
    QCOMPARE(controller.vectorLayers().size(), 1);
    const auto &layer = controller.vectorLayers().first();
    QVERIFY(layer.navigation);
    const bool hubei = qEnvironmentVariableIsSet("G1_GUI_NAV_HUBEI");
    QCOMPARE(layer.scene->features.size(), hubei ? 272872 : 3);
    QCOMPARE(layer.scene->points.size(), hubei ? 22106 : 1);
    QVERIFY(layer.scene->bounds.valid);
    auto *canvas = window.findChild<app::MapCanvasWidget *>();
    QVERIFY(canvas);
    if (!hubei) {
        const QPointF point = layer.scene->points.first();
        canvas->setBounds({true, point.y()-.01, point.x()-.01, point.y()+.01, point.x()+.01});
        QTest::mouseClick(canvas, Qt::LeftButton, Qt::NoModifier, canvas->rect().center());
        QTRY_COMPARE(canvas->selectedElement().id(), 13);
        const auto tags = canvas->selectedElement().tags();
        QVERIFY(std::any_of(tags.begin(), tags.end(), [](const auto &tag) {
            return tag.key == "name" && tag.value == "新站名";
        }));
        const auto road = std::find_if(layer.scene->features.cbegin(), layer.scene->features.cend(),
                                       [](const auto &feature) { return feature.id == 100; });
        QVERIFY(road != layer.scene->features.cend());
        QVERIFY(std::any_of(road->tags.cbegin(), road->tags.cend(), [](const auto &tag) {
            return tag.key == "maxspeed" && tag.value == "40";
        }));
    }
    const QString evidence = qEnvironmentVariable("G1_GUI_NAV_EVIDENCE");
    if (!evidence.isEmpty()) {
        canvas->setBounds(layer.scene->bounds);
        QTest::qWait(2000);
        QVERIFY(canvas->grab().save(evidence));
    }
}

int main(int argc, char **argv)
{
    // 首次启动引导会盖住主窗口，自动化测试不需要它
    qputenv("OSM_WB_NO_GUIDE", "1");
    QCoreApplication::setAttribute(Qt::AA_DontUseNativeDialogs);
    QApplication application(argc, argv);
    QStandardPaths::setTestModeEnabled(true);
    QTemporaryDir settings;
    QCoreApplication::setOrganizationName("OSMWorkbenchTests");
    QCoreApplication::setApplicationName("ProjectWorkflow");
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings.path());
#ifdef Q_OS_WIN
    // The offscreen platform does not discover the native Windows font database.
    const auto fonts = QDir(qEnvironmentVariable("WINDIR")).filePath("Fonts");
    QFontDatabase::addApplicationFont(QDir(fonts).filePath("msyh.ttc"));
    QFontDatabase::addApplicationFont(QDir(fonts).filePath("segoeui.ttf"));
#endif
    application.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    app::ThemeManager::instance().applyCurrent();
    TestProjectWorkflow test;
    return QTest::qExec(&test, argc, argv);
}
#include "tst_projectworkflow.moc"
