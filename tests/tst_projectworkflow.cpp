#include "appcontroller.h"
#include "io/format/projectfile.h"
#include "ui/mainwindow.h"
#include "ui/thememanager.h"
#include "ui/docks/qualitydashboarddock.h"
#include "ui/docks/topologydock.h"
#include "ui/docks/editordock.h"
#include "ui/docks/attributedock.h"
#include "ui/widgets/taskprogresswidget.h"
#include "ui/widgets/mapcanvaswidget.h"
#include "ui/featurecatalog.h"
#include <QAction>
#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileDialog>
#include <QFontDatabase>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleFactory>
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

class TestProjectWorkflow : public QObject {
    Q_OBJECT
private slots:
    void navigationFormatFeatureImplemented()
    {
        const auto *navExport = app::FeatureCatalog::find(QStringLiteral("file.export.normalized"));
        QVERIFY(navExport);
        QCOMPARE(static_cast<int>(navExport->status), static_cast<int>(app::FeatureStatus::Implemented));
        const auto *navFormat = app::FeatureCatalog::find(QStringLiteral("job3.format.spec"));
        QVERIFY(navFormat);
        QCOMPARE(static_cast<int>(navFormat->status), static_cast<int>(app::FeatureStatus::Implemented));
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
        QCOMPARE(window.dockWidgetArea(toolbox), Qt::RightDockWidgetArea);
        QVERIFY(score->isFloating()); QVERIFY(editor->isFloating());
        QVERIFY(!score->isVisible()); QVERIFY(!editor->isVisible());
        QVERIFY(!window.tabifiedDockWidgets(toolbox).contains(score));
        QVERIFY(!window.tabifiedDockWidgets(window.findChild<QDockWidget *>("LayersDock"))
                     .contains(window.findChild<QDockWidget *>("OverviewDock")));
        QCOMPARE(window.findChildren<QToolBar *>().size(), 2);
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
            if (!spec.id.startsWith(QLatin1String("edit.")) &&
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
        QVERIFY(visibleTools().contains(QStringLiteral("job3.export.geojson")));
        QVERIFY(visibleTools().contains(QStringLiteral("job4.batch.process")));
        search->setText(QStringLiteral("道路名称"));
        QCOMPARE(visibleTools(), QStringList{QStringLiteral("job2.attr.roadname")});
        search->setText(QStringLiteral("拓扑检查"));
        QCOMPARE(visibleTools().size(), 3);
        search->setText(QStringLiteral("no-such-tool-1234"));
        QVERIFY(visibleTools().isEmpty());
        QVERIFY(toolbox->findChild<QLabel *>("ToolboxEmpty")->isVisible());
        search->clear();
        QCOMPARE(visibleTools().size(), processingTools);
        auto *openScore = window.findChild<QAction *>("OpenComponent_QualityDashboardDock"); QVERIFY(openScore);
        openScore->trigger(); QVERIFY(score->isVisible()); QVERIFY(score->isFloating());
        score->close(); QVERIFY(!openScore->isChecked());
        auto *openEditor = window.findChild<QAction *>("OpenComponent_EditorDock"); QVERIFY(openEditor);
        openEditor->trigger(); QVERIFY(editor->isVisible());
        QVERIFY(!controller.editing()); // opening a component does not start a data operation
        editor->close();
        QAction *pan = nullptr;
        for (auto *action : window.findChildren<QAction *>())
            if (action->data().toString() == QLatin1String("tool.pan")) pan = action;
        QVERIFY(pan);
        auto *workspaceBar = window.findChild<QToolBar *>("ToolBar_workspace"); QVERIFY(workspaceBar);
        QVERIFY(workspaceBar->actions().contains(pan));
        pan->trigger(); QVERIFY(pan->isChecked());
        search->setText(QStringLiteral("GeoJSON"));
        QCOMPARE(visibleTools(), QStringList{QStringLiteral("job3.export.geojson")});
        bool plannedDialogOpened = false;
        QTimer::singleShot(0, &window, [&] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget())) {
                plannedDialogOpened = true; dialog->reject();
            }
        });
        QTest::keyClick(search, Qt::Key_Return);
        QVERIFY(plannedDialogOpened);
        auto *favorite = toolbox->findChild<QToolButton *>("ToggleToolFavorite"); QVERIFY(favorite);
        favorite->click();
        auto *favorites = toolbox->findChild<QToolButton *>("FavoriteTools"); QVERIFY(favorites);
        QCOMPARE(favorites->menu()->actions().first()->data().toString(), QStringLiteral("job3.export.geojson"));
        auto *recent = toolbox->findChild<QToolButton *>("RecentTools"); QVERIFY(recent);
        QTRY_COMPARE(recent->menu()->actions().first()->data().toString(), QStringLiteral("job3.export.geojson"));
        search->clear();
        // Save and restore the user's choice to dock a component independently.
        score->setFloating(false); window.addDockWidget(Qt::BottomDockWidgetArea, score); score->show();
        QVERIFY(window.close());
        AppController restoredController;
        app::MainWindow restored(&restoredController); restored.show();
        auto *restoredFavorites = restored.findChild<QToolButton *>("FavoriteTools"); QVERIFY(restoredFavorites);
        QCOMPARE(restoredFavorites->menu()->actions().first()->data().toString(), QStringLiteral("job3.export.geojson"));
        auto *restoredScore = restored.findChild<QDockWidget *>("QualityDashboardDock");
        QVERIFY(!restoredScore->isFloating());
        QCOMPARE(restored.dockWidgetArea(restoredScore), Qt::BottomDockWidgetArea);
        for (auto *action : restored.findChildren<QAction *>())
            if (action->data().toString() == QLatin1String("view.resetlayout")) { action->trigger(); break; }
        QVERIFY(restoredScore->isFloating()); QVERIFY(!restoredScore->isVisible());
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
        topologyRecheck->click(); QVERIFY(!controller.busy()); QVERIFY(editor->hasPendingChanges());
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
};

int main(int argc, char **argv)
{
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
