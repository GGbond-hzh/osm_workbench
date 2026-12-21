#include "appcontroller.h"
#include "agent/agentdock.h"
#include "agentmodelstub.h"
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

class TestProjectWorkflow : public QObject {
    Q_OBJECT
private slots:
    void agentSelectionAndCommand()
    {
        QSettings().clear();
        AppController controller;
        app::MainWindow window(&controller);
        window.show();
        auto *dock = dynamic_cast<app::AgentDock *>(window.findChild<QDockWidget *>("AgentDock"));
        QVERIFY(dock);
        dock->show();
        dock->raise();
        auto *canvas = window.findChild<app::MapCanvasWidget *>();
        QVERIFY(canvas);
        const auto &agent = dock->agent();
        auto before = canvas->zoom();
        QVERIFY(!agent.executePlan({"selection.focus"})["ok"].toBool());
        QVERIFY(!agent.executePlan({"selection.read","view.zoomin"})["ok"].toBool());
        QCOMPARE(canvas->zoom(), before);
        QVERIFY(!agent.call("view.zoomin", {{"extra",1}})["ok"].toBool());
        QVERIFY(!agent.executePlan({"view.zoomin","edit.delete"})["ok"].toBool());
        QVERIFY(!agent.executePlan({"file.overwrite"})["ok"].toBool());
        QVERIFY(!agent.call("file.project.save")["ok"].toBool());
        QVERIFY(!agent.executePlan({"external.send"})["ok"].toBool());
        QVERIFY(!agent.executePlan({"org.example.demo.hello"})["ok"].toBool());
        QCOMPARE(canvas->zoom(),before);
        QVERIFY(controller.addFiles({QStringLiteral(TOPOLOGY_SAMPLE_PATH)}));
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),15000);
        QVERIFY(!controller.fileLayers().isEmpty());
        const auto file = controller.fileLayers().first();
        QVERIFY(file.scene && !file.scene->pointIds.isEmpty());
        canvas->selectFeature({file.id,file.scene,0,0});
        QVERIFY(canvas->selectedElement().valid());
        before = canvas->zoom();
        const auto result = agent.executePlan({"selection.read","view.zoomin"});
        QVERIFY2(result["ok"].toBool(),qPrintable(result["message"].toString()));
        const auto steps = result["steps"].toArray();
        QCOMPARE(steps.size(),2);
        QCOMPARE(steps.at(0).toObject()["output"].toObject()["id"].toString(),
                 QString::number(file.scene->pointIds.first()));
        QCOMPARE(steps.at(1).toObject()["tool"].toString(), "view.zoomin");
        QCOMPARE(canvas->zoom(),before*1.35);
        const auto focus = agent.executePlan({"selection.focus"});
        QVERIFY(focus["ok"].toBool());
        QCOMPARE(focus["steps"].toArray().size(),2);
        QVERIFY(!agent.call("selection.focus",{{"id","stale"},{"type","node"},{"layerId",file.id}})["ok"].toBool());
        QVERIFY(!agent.call("selection.focus")["ok"].toBool());
        QVERIFY(!controller.fileLayers().first().modified);
        auto *input = dock->findChild<QLineEdit *>("AgentInput");
        auto *history = dock->findChild<QPlainTextEdit *>("AgentHistory");
        QVERIFY(input && history);
        input->setText("查看工作区");
        input->returnPressed();
        QVERIFY(history->toPlainText().isEmpty());
        auto *planner = dock->findChild<QDialog *>("AgentPlanner");
        QVERIFY(planner && planner->isVisible());
        auto *provider = planner->findChild<QComboBox *>("PlannerProvider");
        auto *endpoint = planner->findChild<QLineEdit *>("PlannerEndpoint");
        auto *key = planner->findChild<QLineEdit *>("PlannerKey");
        auto *send = planner->findChild<QPushButton *>("PlannerSend");
        auto *apply = planner->findChild<QPushButton *>("PlannerApply");
        auto *stop = planner->findChild<QPushButton *>("PlannerStop");
        auto *instruction = planner->findChild<QLineEdit *>("PlannerInstruction");
        QVERIFY(provider && endpoint && key && send && apply && stop && instruction);
        QCOMPARE(endpoint->text(),"https://api.openai.com/v1");
        QVERIFY(!apply->isEnabled());
        key->setText("old-secret");
        provider->setCurrentIndex(1);
        QCOMPARE(endpoint->text(),"https://api.deepseek.com");
        QVERIFY(key->text().isEmpty());
        send->click();
        QVERIFY(!apply->isEnabled() && send->isEnabled());
        AgentModelStub stub;
        QVERIFY(stub.configure(planner));
        instruction->setText("看看选的是谁，再把地图缩小两级");
        const auto oldZoom = canvas->zoom();
        stub.steps = {"view.zoomin","file.project.save"};
        send->click();
        QTRY_VERIFY(send->isEnabled());
        QCOMPARE(stub.requests,1);
        QVERIFY(!apply->isEnabled());
        QCOMPARE(canvas->zoom(),oldZoom);
        QVERIFY(stub.headers.contains("post /v1/chat/completions "));
        QVERIFY(stub.headers.contains("authorization: bearer test-secret"));
        QVERIFY(!stub.body.contains("test-secret"));
        QVERIFY(!stub.body.contains(file.path.toUtf8()));
        QVERIFY(!stub.body.contains(file.id.toUtf8()));
        const auto body = QJsonDocument::fromJson(stub.body).object();
        QCOMPARE(body["model"].toString(),"test-chat");
        QCOMPARE(body["messages"].toArray().size(),2);
        QCOMPARE(body["messages"].toArray().last().toObject()["content"].toString(),instruction->text());
        stub.hold = true;
        send->click();
        QTRY_COMPARE(stub.requests,2);
        stop->click();
        QVERIFY(!apply->isEnabled() && send->isEnabled());
        stub.hold = false;
        for (const auto &content : QStringList{"not json","{\"steps\":[],\"execute\":true}",
                                          "{\"steps\":[{\"tool\":\"view.zoomin\"}]}"}) {
            stub.overrideContent = content;
            send->click();
            QTRY_VERIFY(send->isEnabled());
            QVERIFY(!apply->isEnabled());
            QCOMPARE(canvas->zoom(),oldZoom);
        }
        stub.overrideContent = "```json\n{\"steps\":[\"view.zoomin\"]}\n```";
        send->click();
        QTRY_VERIFY(apply->isEnabled());
        instruction->setText("再看一下选区，缩小两级");
        QVERIFY(!apply->isEnabled());
        stub.overrideContent.clear();
        stub.steps = {"selection.read","view.zoomout","view.zoomout"};
        send->click();
        QTRY_VERIFY(apply->isEnabled());
        QCOMPARE(canvas->zoom(),oldZoom);
        canvas->clearSelection();
        QVERIFY(!apply->isEnabled());
        canvas->selectFeature({file.id,file.scene,0,0});
        send->click();
        QTRY_VERIFY(apply->isEnabled());
        apply->click();
        QVERIFY(!planner->isVisible());
        QCOMPARE(canvas->zoom(),oldZoom/1.35/1.35);
        QVERIFY(history->toPlainText().contains("选中 node/"));
        QVERIFY(!history->toPlainText().contains("hidden"));
        for (const auto &entry : agent.tools()) {
            auto tool = entry.toObject();
            QVERIFY(!tool["effect"].toString().isEmpty());
            QCOMPARE(tool["inputSchema"].toObject()["type"].toString(),"object");
            QCOMPARE(tool["outputSchema"].toObject()["type"].toString(),"object");
            QCOMPARE(tool["source"].toString(),"native");
        }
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
        auto *dock = dynamic_cast<app::AgentDock *>(window.findChild<QDockWidget *>("AgentDock"));
        QVERIFY(dock);
        QVERIFY(!dock->agent().call("org.example.demo.hello")["ok"].toBool());
        QVERIFY(!dock->agent().executePlan({"org.osmworkbench.spatial.tools"})["ok"].toBool());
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
        auto *dock = dynamic_cast<app::AgentDock *>(window.findChild<QDockWidget *>("AgentDock"));
        QVERIFY(dock);
        const auto &agent = dock->agent();
        const auto listed = [&agent](const QString &id) {
            for (const auto &entry : agent.tools())
                if (entry.toObject()["id"].toString()==id) return true;
            return false;
        };
        const QStringList ids{"org.example.demo.hello","org.osmworkbench.spatial.tools"};
        AgentModelStub stub;
        auto *planner = dock->findChild<QDialog *>("AgentPlanner");
        QVERIFY(planner && stub.configure(planner));
        auto *input = dock->findChild<QLineEdit *>("AgentInput");
        auto *send = planner->findChild<QPushButton *>("PlannerSend");
        auto *apply = planner->findChild<QPushButton *>("PlannerApply");
        QVERIFY(input && send && apply);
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
            input->setText(i==0 ? "请让示例插件问好" : "帮我打开空间分析工具箱");
            input->returnPressed();
            stub.steps = {id};
            send->click();
            QTRY_VERIFY(apply->isEnabled());
            QVERIFY(observed.isEmpty());
            apply->click();
            QVERIFY(!planner->isVisible());
            QCOMPARE(observed,expected);
            qInfo().noquote() << "Manual and Agent matched" << id << expected;
            observed.clear();
            const QString file = app::ActionRegistry::instance().ownerFile(id);
            QVERIFY(!file.isEmpty());
            input->setText("再次打开");
            input->returnPressed();
            send->click();
            QTRY_VERIFY(apply->isEnabled());
            settings.setValue("plugins/pendingRemove",QStringList{file});
            apply->click();
            QVERIFY(!apply->isEnabled());
            QVERIFY(observed.isEmpty());
            planner->reject();
            QVERIFY(!listed(id));
            QVERIFY(!agent.call(id)["ok"].toBool());
            QVERIFY(observed.isEmpty());
            settings.remove("plugins/pendingRemove");
            settings.setValue("plugins/disabled",QStringList{id.section('.',0,-2)});
            QVERIFY(!listed(id));
            settings.remove("plugins/disabled");
            app::ActionRegistry::instance().removeHandler(id);
            QVERIFY(!agent.executePlan({id})["ok"].toBool());
            QVERIFY(!listed(id));
        }
        settings.clear();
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
