#include "appcontroller.h"
#include "data/geometry/CoordinateTransform.h"
#include "io/format/projectfile.h"
#include "ui/mainwindow.h"
#include "ui/thememanager.h"
#include "ui/docks/coordinatedock.h"
#include "ui/docks/layersdock.h"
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
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSettings>
#include <QStandardPaths>
#include <QStyleFactory>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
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

        auto *button = dock->findChild<QPushButton *>(QStringLiteral("ReprojectLayerButton"));
        auto *status = dock->findChild<QLabel *>(QStringLiteral("ReprojectStatus"));
        QVERIFY(button && status);
        QVERIFY(button->isEnabled());

        // 源坐标系自动识别：OSM 的 lat/lon 规范上是 WGS84
        const QString sourceLayerId = controller.fileLayers().first().id;
        QCOMPARE(controller.detectLayerDatum(sourceLayerId), int(core::GeoDatum::Wgs84));

        // 第一次：GCJ02（对话框默认目标），确认后应得到完整内存图层，而不是 CSV
        acceptReprojectDialog(&window, button, 1);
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

        // 第二次：EPSG:3857。数据里是米制值，画布仍按经纬度绘制
        acceptReprojectDialog(&window, button, 3);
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
    static void acceptReprojectDialog(QWidget *owner, QAbstractButton *button, int targetIndex)
    {
        QTimer guard;
        guard.setSingleShot(true);
        QObject::connect(&guard, &QTimer::timeout, owner, [] {
            if (auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        guard.start(5000);
        QTimer::singleShot(0, owner, [targetIndex] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            QVERIFY(dialog);
            auto *combo = dialog->findChild<QComboBox *>(QStringLiteral("ReprojectTargetCombo"));
            QVERIFY(combo);
            QVERIFY(targetIndex >= 0 && targetIndex < combo->count());
            combo->setCurrentIndex(targetIndex);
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
