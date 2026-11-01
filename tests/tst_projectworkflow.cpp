#include "appcontroller.h"
#include "io/format/projectfile.h"
#include "ui/mainwindow.h"
#include "ui/thememanager.h"
#include "ui/docks/qualitydashboarddock.h"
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
#include <QtTest>

class TestProjectWorkflow : public QObject {
    Q_OBJECT
private slots:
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
