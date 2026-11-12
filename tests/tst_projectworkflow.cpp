#include "appcontroller.h"
#include "data/geometry/CoordinateTransform.h"
#include "io/format/projectfile.h"
#include "ui/mainwindow.h"
#include "ui/thememanager.h"
#include "ui/docks/coordinatedock.h"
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

    // 坐标面板的「整层转换」：与 QGIS 的「重投影图层」同语义——产出新文件，
    // 源图层不动。这里从界面按钮点进去（含保存对话框），验证 GUI 这条路径
    // 与 osm_cli --input 的输出口径一致。
    void coordinateDockConvertsLayerToCsv()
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

        auto *combo = dock->findChild<QComboBox *>(QStringLiteral("DatumLayerCombo"));
        auto *button = dock->findChild<QPushButton *>(QStringLiteral("DatumLayerConvert"));
        auto *status = dock->findChild<QLabel *>(QStringLiteral("DatumLayerStatus"));
        auto *sourceLabel = dock->findChild<QLabel *>(QStringLiteral("DatumLayerSource"));
        QVERIFY(combo && button && status && sourceLabel);
        QTRY_COMPARE(combo->count(), 1);
        const QString sourceLayerId = combo->currentData().toString();
        QVERIFY(!sourceLayerId.isEmpty());
        QVERIFY(button->isEnabled());

        // 源坐标系自动识别：OSM 的 lat/lon 规范上是 WGS84，面板直接写出来
        QVERIFY(sourceLabel->text().contains(QStringLiteral("WGS84")));
        QCOMPARE(controller.detectLayerDatum(sourceLayerId), int(core::GeoDatum::Wgs84));

        const auto csvPath = temp.filePath(QStringLiteral("datum.csv"));
        clickWithSaveDialog(&window, button, csvPath);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);
        QTRY_VERIFY(status->text().contains(QStringLiteral("已转换")));

        const auto rows = readCsv(csvPath);
        QVERIFY(rows.size() > 1);
        QCOMPARE(rows.first(), QStringLiteral("文件,序号,节点ID,原经度,原纬度,新经度,新纬度,偏移(m)"));
        QCOMPARE(qint64(rows.size() - 1), controller.nodeCount());
        const auto fields = rows[1].split(QLatin1Char(','));
        QCOMPARE(fields.size(), 8);
        const core::LonLat in{ fields[3].toDouble(), fields[4].toDouble() };
        const core::LonLat out{ fields[5].toDouble(), fields[6].toDouble() };
        const auto expected = core::CoordinateTransform::convert(
            in, core::GeoDatum::Wgs84, core::GeoDatum::Gcj02);
        QVERIFY(qAbs(out.lon - expected.lon) < 1e-7);
        QVERIFY(qAbs(out.lat - expected.lat) < 1e-7);

        // 转换完的结果同时叠加到中心地图：一张派生只读图层，不落地、不参与导出
        QCOMPARE(controller.vectorLayers().size(), 1);
        {
            const auto &overlay = controller.vectorLayers().first();
            QVERIFY(overlay.derived);
            QVERIFY(overlay.visible);
            QVERIFY(overlay.name.contains(QStringLiteral("GCJ02")));
            QCOMPARE(overlay.crsAuthId, QStringLiteral("GCJ02"));
            QVERIFY(overlay.scene);
            QCOMPARE(qint64(overlay.scene->points.size()), controller.nodeCount());
            QVERIFY(!overlay.scene->features.isEmpty());
            QVERIFY(overlay.scene->bounds.valid);
            // 画布上多出这张图层：源文件图层 + 转换结果
            QCOMPARE(controller.visibleMapLayers().size(), 2);
        }

        // 投影页：同一图层转 EPSG:3857，表头与备注列不同
        dock->setCurrentTab(1);
        auto *projectButton = dock->findChild<QPushButton *>(QStringLiteral("ProjectionLayerConvert"));
        auto *projectStatus = dock->findChild<QLabel *>(QStringLiteral("ProjectionLayerStatus"));
        QVERIFY(projectButton && projectStatus);
        const auto mercatorPath = temp.filePath(QStringLiteral("mercator.csv"));
        clickWithSaveDialog(&window, projectButton, mercatorPath);
        QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);
        QTRY_VERIFY(projectStatus->text().contains(QStringLiteral("已转换")));

        const auto mercatorRows = readCsv(mercatorPath);
        QCOMPARE(mercatorRows.first(),
                 QStringLiteral("文件,序号,节点ID,原经度,原纬度,输出E,输出N,备注"));
        QCOMPARE(qint64(mercatorRows.size() - 1), controller.nodeCount());
        const auto mFields = mercatorRows[1].split(QLatin1Char(','));
        QCOMPARE(mFields.size(), 8);
        bool clamped = false;
        const auto projected = core::CoordinateTransform::toWebMercator(
            core::LonLat{ mFields[3].toDouble(), mFields[4].toDouble() }, &clamped);
        QVERIFY(qAbs(mFields[5].toDouble() - projected.x) < 1e-3);
        QVERIFY(qAbs(mFields[6].toDouble() - projected.y) < 1e-3);

        // 投影结果也是一张叠加图层；画布按经纬度绘制，所以位置与源图层重合，
        // 图层名与坐标系标签写的是 EPSG:3857，米制值在 CSV 里
        QCOMPARE(controller.vectorLayers().size(), 2);
        bool foundMercatorOverlay = false;
        for (const auto &layer : controller.vectorLayers()) {
            if (!layer.derived || layer.crsAuthId != QStringLiteral("EPSG:3857"))
                continue;
            foundMercatorOverlay = true;
            QVERIFY(layer.visible);
            QVERIFY(layer.scene);
            QCOMPARE(qint64(layer.scene->points.size()), controller.nodeCount());
        }
        QVERIFY(foundMercatorOverlay);

        // 与 QGIS「重投影图层」一样只产出新文件，源数据原封不动
        QVERIFY(original.open(QIODevice::ReadOnly));
        QCOMPARE(original.readAll(), originalBytes);
        original.close();

        const auto artifacts = qEnvironmentVariable("OSM_WB_TEST_ARTIFACT_DIR");
        if (!artifacts.isEmpty()) {
            QVERIFY(QDir().mkpath(artifacts));
            dock->show();
            dock->raise();
            QCoreApplication::processEvents();
            QVERIFY(window.grab().save(QDir(artifacts).filePath("coordinate-layer-convert.png")));
            // 留一份给人工与 osm_cli --input 的输出做逐字节对比
            const auto keep = QDir(artifacts).filePath(QStringLiteral("layer_gui.csv"));
            QFile::remove(keep);
            QVERIFY(QFile::copy(csvPath, keep));
        }
    }

private:
    // 点按钮后接管弹出的保存对话框（测试里禁用原生对话框），选中目标路径
    static void clickWithSaveDialog(QWidget *owner, QPushButton *button, const QString &path)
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
