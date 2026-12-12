#include "appcontroller.h"
#include "reprojectworker.h"
#include "layerexportworker.h"
#include "data/geometry/CoordinateTransform.h"
#include "io/datacache.h"
#include "support/cacheenvironment.h"
#include "ui/docks/allchecksdock.h"
#include "ui/docks/qualitydashboarddock.h"
#include <QPushButton>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QLineEdit>
#include <QTimer>
#include <QTableWidget>
#include "maprenderer.h"
#include "vectorlayers.h"
#include "plugin/apppluginhost.h"
#include "io/provider/MemoryDataProvider.h"
#include "io/format/osmbinaryreader.h"
#include "browser/browserdrag.h"
#include "ui/docks/layersdock.h"
#include "ui/widgets/mapcanvaswidget.h"
#include <QDir>
#include <QDropEvent>
#include <QFile>
#include <QFileInfo>
#include <QMimeData>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QToolButton>
#include <QTreeWidget>
#include <QUrl>
#include <QtTest>

#include <memory>

#ifdef OSM_WB_TEST_SQLITE
#include "support/spatialitefixture.h"

#include <sqlite3.h>
#endif

namespace {

// QApplication::notify() 会把 Drop 事件转发给 QDragManager 的 currentTarget；
// 离屏测试没有真实拖拽循环，currentTarget 为空，sendEvent() 到不了控件。
// 这里暴露 protected 的 dropEvent()，直接验证拖放载荷的分发逻辑。
class DropLayersDock : public app::LayersDock
{
public:
    explicit DropLayersDock(AppController *ctrl, QWidget *parent = nullptr)
        : app::LayersDock(ctrl, parent)
    {
    }
    using app::LayersDock::dropEvent;
};

} // namespace

class TstLayers : public QObject {
    Q_OBJECT
private slots:
    void deleteNodeReferencesAndAtomicity();
    void deletedNodeExport();
    void editValidationAndAtomicity();
    void editorReloadsFreshSource();
    void editedDocumentChecksAndExport();
    void independentFilesStatisticsReportsAndExport();
    void attributeCacheAndInvalidation();
    void oneClickSixChecks();
    void qualityScoreLifecycle();
    void qualityConfigurationLifecycle();
    void editingPreservesSourceTimestamp();
    void duplicateFailureRetryAndCancel();
    void treeCheckboxesSelectionAndRemoval();
    void compositingOrderAndVisibility();
    void browserFileDropSignalsPath();
    void fileLayerIdLookup();
    void autoCleanWritesWorkspaceAndExportsCleanedData();
    void autoCleanSurvivesLayerSwitchAndMultiLayerExport();
    void autoCleanRealPbfAcceptance();
    // 撤销/重做、复制粘贴与按类型删除走的是同一套后台任务，这里端到端验证
    // 历史深度与数据是否真的回到了上一步
    void undoRedoPasteAndDelete();
    void reprojectRealPbfAcceptance();
    void reprojectLayerBuildsFullSceneAndExports();
    void mercatorLayerKeepsTargetValuesAndDisplaysInLonLat();
    void utmLayerKeepsMetersAndDisplaysInLonLat();
    void singleLayerExportTargetsOnlyRequestedLayer();
    // 插件产出的图层：从 Provider 构建场景 → 加入工作区 → 出现在可见图层里
    void pluginLayerEntersWorkspaceAndCanvas();
    // 插件读取数据库图层：Host::openLayer 能把「来源表」重新打开成 Provider
    void pluginHostOpensDatabaseLayer();
};

static QString writeSquare(const QString &path, double lon, bool water = false)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return {};
    const QString tags = water ? QStringLiteral("<tag k=\"natural\" v=\"water\"/>")
                               : QStringLiteral("<tag k=\"building\" v=\"yes\"/>");
    const QString xml = QStringLiteral(
        "<osm version=\"0.6\"><node id=\"1\" lat=\"30\" lon=\"%1\"/>"
        "<node id=\"2\" lat=\"30\" lon=\"%2\"/>"
        "<node id=\"3\" lat=\"31\" lon=\"%2\"/>"
        "<node id=\"4\" lat=\"31\" lon=\"%1\"/>"
        "<way id=\"10\"><nd ref=\"1\"/><nd ref=\"2\"/><nd ref=\"3\"/>"
        "<nd ref=\"4\"/><nd ref=\"1\"/>%3</way></osm>")
        .arg(lon, 0, 'f', 5).arg(lon + 1, 0, 'f', 5).arg(tags);
    file.write(xml.toUtf8());
    return path;
}

// 一个「可以被自动清洗改善」的小样本：节点 5 无标签、也不被任何路径引用
// （孤立节点），节点 6 与节点 2 坐标完全重合（重复节点，路径 11 引用的是 6）。
// 清洗后应剩 4 个节点，路径 11 的引用改指到 2。
static QString writeCleanable(const QString &path, double lon)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return {};
    QString xml = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<osm version=\"0.6\">\n"
        " <node id=\"1\" lat=\"30\" lon=\"%1\"/>\n"
        " <node id=\"2\" lat=\"30\" lon=\"%2\"/>\n"
        " <node id=\"3\" lat=\"31\" lon=\"%2\"/>\n"
        " <node id=\"4\" lat=\"31\" lon=\"%1\"/>\n"
        " <way id=\"10\"><nd ref=\"1\"/><nd ref=\"2\"/><nd ref=\"3\"/>"
        "<nd ref=\"4\"/><nd ref=\"1\"/><tag k=\"building\" v=\"yes\"/></way>\n");
    xml = xml.arg(lon, 0, 'f', 5).arg(lon + 1, 0, 'f', 5);
    xml += QStringLiteral(
        " <node id=\"5\" lat=\"30.5\" lon=\"%1\"/>\n"
        " <node id=\"6\" lat=\"30\" lon=\"%2\"/>\n"
        " <way id=\"11\"><nd ref=\"6\"/><nd ref=\"4\"/>"
        "<tag k=\"highway\" v=\"residential\"/></way>\n")
        .arg(lon + 0.5, 0, 'f', 5).arg(lon + 1, 0, 'f', 5);
    xml += QStringLiteral("</osm>\n");
    file.write(xml.toUtf8());
    return path;
}

void TstLayers::deleteNodeReferencesAndAtomicity()
{
    osm::OsmData source;
    for (int i=1;i<=5;++i) source.addNode({i,30.0+i,110.0+i,{}});
    source.addWay({10,{1,2,3,4,1},{{"building","yes"}}});
    source.addWay({11,{2,1,3},{{"highway","residential"}}});
    source.finalizeBounds();
    app::EditRequest request;request.id=1;request.remove=true;
    auto result=app::applyEdit(source,request);
    QVERIFY2(result.data,qPrintable(result.error));
    QVERIFY(!result.data->nodes.contains(1));
    QCOMPARE(result.data->ways[10].nodeIds,QVector<qint64>({2,3,4,2}));
    QCOMPARE(result.data->ways[11].nodeIds,QVector<qint64>({2,3}));
    QVERIFY(source.nodes.contains(1));QCOMPARE(source.ways[10].nodeIds.size(),5);
    request.id=2;auto invalid=app::applyEdit(*result.data,request);
    QVERIFY(!invalid.data);QVERIFY(!invalid.error.isEmpty());
    QVERIFY(result.data->nodes.contains(2)); // short polygon/open way: all-or-nothing
    request.id=5;auto isolated=app::applyEdit(source,request);
    QVERIFY(isolated.data);QCOMPARE(isolated.data->bounds.maxLon,114.0);
    osm::Relation relation;relation.id=20;relation.members={{osm::RelationMember::Type::Node,5,"via"}};
    source.addRelation(relation);
    auto referenced=app::applyEdit(source,request);
    QVERIFY(!referenced.data);QVERIFY(referenced.error.contains("20"));
    request.id=999;QVERIFY(!app::applyEdit(source,request).data);
    request.id=0;QVERIFY(!app::applyEdit(source,request).data);
    request.type=1;request.id=10;auto wayRemoved=app::applyEdit(source,request);
    QVERIFY2(wayRemoved.data,qPrintable(wayRemoved.error));
    QVERIFY(!wayRemoved.data->ways.contains(10));
    QVERIFY(wayRemoved.data->ways.contains(11));
    QVERIFY(!wayRemoved.data->nodes.contains(4)); // 仅被路径 10 引用的节点一并清理
    QVERIFY(wayRemoved.data->nodes.contains(2));  // 路径 11 也在用，保留
    osm::OsmData single;single.addNode({-1,30,110,{}});single.finalizeBounds();
    request.type=0;request.id=-1;result=app::applyEdit(single,request);
    QVERIFY(result.data);QVERIFY(result.data->nodes.isEmpty());QVERIFY(!result.data->bounds.valid);
    QVERIFY(app::buildMapScene(*result.data));
}

void TstLayers::deletedNodeExport()
{
    QTemporaryDir dir;
    const auto path=writeSquare(dir.filePath("original.osm"),110);
    QFile original(path);QVERIFY(original.open(QIODevice::ReadOnly));const auto bytes=original.readAll();original.close();
    AppController controller;QVERIFY(controller.addFiles({path}));QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    QVERIFY(controller.beginEditing());QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    QSignalSpy applied(&controller,&AppController::editApplied),errors(&controller,&AppController::editFailed);
    app::EditRequest request;request.id=1;request.remove=true;
    controller.submitEdit(request);QTRY_COMPARE_WITH_TIMEOUT(applied.size(),1,10000);
    QVERIFY(errors.isEmpty());QVERIFY(!controller.editableData()->nodes.contains(1));QVERIFY(controller.hasUnsavedEdits());
    const auto snapshot=controller.editableData();request.id=2;controller.submitEdit(request);
    QTRY_COMPARE_WITH_TIMEOUT(errors.size(),1,10000);QCOMPARE(controller.editableData(),snapshot);
    const auto output=dir.filePath("deleted.osmx");
    QSignalSpy exportedSignal(&controller,&AppController::exportFinished);
    controller.exportTo(QUrl::fromLocalFile(output));QTRY_COMPARE_WITH_TIMEOUT(exportedSignal.size(),1,10000);
    QString error;osm::OsmData exported;
    QFile file(output);QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY2(osm::io::OsmBinaryReader().read(file,exported,&error),qPrintable(error));
    QVERIFY(!exported.nodes.contains(1));QCOMPARE(exported.nodes.size(),3);
    QCOMPARE(exported.ways[10].nodeIds,QVector<qint64>({2,3,4,2}));
    QVERIFY(original.open(QIODevice::ReadOnly));QCOMPARE(original.readAll(),bytes);
}

void TstLayers::independentFilesStatisticsReportsAndExport()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    // Identical basenames and OSM IDs, different file contents and coordinates.
    const auto a = writeSquare(dir.filePath("a/map.osm"), 110);
    const auto b = writeSquare(dir.filePath("b/map.osm"), 114, true);
    AppController controller;
    QSignalSpy parsed(&controller, &AppController::parseFinished);
    QVERIFY(controller.addFiles({a, b}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QCOMPARE(parsed.size(), 2);
    QCOMPARE(controller.fileLayers().size(), 2);
    const auto idA = controller.fileLayers()[0].id;
    const auto idB = controller.fileLayers()[1].id;
    QVERIFY(idA != idB);
    const auto sceneA = controller.fileLayers()[0].scene;
    const auto sceneB = controller.fileLayers()[1].scene;
    QVERIFY(sceneA != sceneB);
    QCOMPARE(sceneA->bounds.minLon, 110.0);
    QCOMPARE(sceneB->bounds.minLon, 114.0);
    QCOMPARE(controller.workspaceBounds().minLon, 110.0);
    QCOMPARE(controller.workspaceBounds().maxLon, 115.0);
    QVERIFY(controller.activateLayer(idA));
    QCOMPARE(controller.filePath(), a);
    QCOMPARE(controller.nodeCount(), qint64(4));
    QSignalSpy topology(&controller, &AppController::topologyFinished);
    controller.runTopology();
    QTRY_COMPARE_WITH_TIMEOUT(topology.size(), 1, 10000);
    const auto *report = controller.topologyReport();
    QVERIFY(report);
    QVERIFY(controller.activateLayer(idB));
    QVERIFY(!controller.hasTopologyReport());
    QVERIFY(controller.activateLayer(idA));
    QCOMPARE(controller.topologyReport(), report);
    QCOMPARE(parsed.size(), 2); // switching files never reparses them
    QSignalSpy exported(&controller, &AppController::exportFinished);
    const auto output = dir.filePath("export.osmx");
    controller.exportTo(QUrl::fromLocalFile(output));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 10000);
    QFile binary(output);
    QVERIFY(binary.open(QIODevice::ReadOnly));
    osm::OsmData restored;
    osm::io::OsmBinaryReader reader;
    QString error;
    QVERIFY2(reader.read(binary, restored, &error), qPrintable(error));
    QCOMPARE(restored.nodes[1].lon, 110.0);
    QCOMPARE(restored.nodes.size(), 8);
    QCOMPARE(restored.ways.size(), 2);
    binary.close();
    // Active A is hidden: export must contain checked B, including hidden children.
    controller.setFileLayerVisible(idA, false);
    controller.setFileLayerElementVisible(idB, 0, false);
    controller.setFileLayerElementVisible(idB, 1, false);
    QCOMPARE(controller.checkedExportFiles(), QStringList{b});
    controller.exportTo(QUrl::fromLocalFile(output));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 2, 10000);
    QVERIFY(binary.open(QIODevice::ReadOnly));
    QVERIFY(reader.read(binary, restored, &error));
    QCOMPARE(restored.nodes.size(), 4);
    QCOMPARE(restored.ways.size(), 1);
    QCOMPARE(restored.nodes[1].lon, 114.0);
    binary.close();
    controller.setFileLayerVisible(idB, false);
    QSignalSpy failedExport(&controller, &AppController::exportFailed);
    controller.exportTo(QUrl::fromLocalFile(output));
    QCOMPARE(failedExport.size(), 1);
    controller.setFileLayerVisible(idB, true);
    controller.setFileLayerElementVisible(idB, 0, true);
    controller.setFileLayerElementVisible(idB, 1, true);
    controller.setFileLayerVisible(idA, false);
    QCOMPARE(controller.visibleMapLayers().size(), 1);
    QCOMPARE(controller.workspaceBounds(true).minLon, 114.0);
    QCOMPARE(controller.fileLayers()[0].scene, sceneA);
    QVERIFY(controller.removeFileLayer(idA));
    QCOMPARE(controller.activeLayerId(), idB);
    QCOMPARE(controller.mapScene(), sceneB);
    controller.clearWorkspace();
    QVERIFY(controller.fileLayers().isEmpty());
    QVERIFY(!controller.hasStats());
    QVERIFY(!controller.hasTopologyReport());
}

void TstLayers::duplicateFailureRetryAndCancel()
{
    QTemporaryDir dir;
    const auto a = writeSquare(dir.filePath("a.osm"), 110);
    const auto b = writeSquare(dir.filePath("b.osm"), 114);
    const auto missing = dir.filePath("missing.osm");
    AppController controller;
    QSignalSpy failures(&controller, &AppController::parseFailed);
    QSignalSpy parsed(&controller, &AppController::parseFinished);
    QVERIFY(controller.addFiles({a, a, missing, b}));
    QVERIFY(!controller.removeFileLayer(controller.activeLayerId()));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QCOMPARE(failures.size(), 1);
    QCOMPARE(parsed.size(), 2);
    QCOMPARE(controller.fileLayers().size(), 3);
    QVERIFY(!controller.fileLayers()[1].error.isEmpty());
    auto sceneA = controller.fileLayers()[0].scene;
    QVERIFY(controller.addFiles({a}));
    QVERIFY(!controller.busy());
    QCOMPARE(parsed.size(), 2);
    QCOMPARE(controller.fileLayers()[0].scene, sceneA);
    QVERIFY(!writeSquare(missing, 112).isEmpty());
    QVERIFY(controller.addFiles({missing}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(controller.fileLayers()[1].error.isEmpty());
    QVERIFY(controller.fileLayers()[1].scene);
    controller.clearWorkspace();
    QVERIFY(controller.addFiles({a, b}));
    controller.cancel();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(!controller.fileLayers()[1].data); // cancelled queue does not start B
}

void TstLayers::treeCheckboxesSelectionAndRemoval()
{
    QTemporaryDir dir;
    const auto a = writeSquare(dir.filePath("a.osm"), 110);
    const auto b = writeSquare(dir.filePath("b.osm"), 114);
    AppController controller;
    app::LayersDock dock(&controller);
    auto *tree = dock.findChild<QTreeWidget *>("FileLayerTree");
    QVERIFY(tree);
    QVERIFY(controller.addFiles({a, b}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QTRY_COMPARE(tree->topLevelItemCount(), 2);
    QCOMPARE(tree->topLevelItem(0)->text(0), QString("b.osm"));
    const auto idB = controller.fileLayers()[1].id;
    tree->topLevelItem(0)->setCheckState(0, Qt::Unchecked);
    QTRY_VERIFY(!controller.fileLayers()[1].visible);
    QCoreApplication::processEvents();
    tree->topLevelItem(0)->child(1)->setCheckState(0, Qt::Unchecked);
    QTRY_VERIFY(!(controller.fileLayers()[1].elements & 2));
    QCoreApplication::processEvents();
    tree->setCurrentItem(tree->topLevelItem(1));
    QCOMPARE(controller.activeLayerId(), controller.fileLayers()[0].id);
    controller.moveFileLayer(idB, -1);
    QTRY_COMPARE(tree->topLevelItem(0)->text(0), QString("a.osm"));
    auto *remove = dock.findChild<QToolButton *>("RemoveFileLayer");
    QVERIFY(remove && remove->isEnabled());
    remove->click();
    QTRY_COMPARE(tree->topLevelItemCount(), 1);
    QCOMPARE(controller.activeLayerId(), idB);
}

void TstLayers::compositingOrderAndVisibility()
{
    QTemporaryDir dir;
    const auto a = writeSquare(dir.filePath("a.osm"), 110);
    const auto b = writeSquare(dir.filePath("b.osm"), 110, true);
    AppController controller;
    QVERIFY(controller.addFiles({a, b}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    const auto idA = controller.fileLayers()[0].id;
    const auto idB = controller.fileLayers()[1].id;
    app::MapRenderRequest request;
    request.size = QSize(300, 300);
    request.transform = QTransform(200, 0, 0, -200, 50 - 110 * 200, 250 + 30 * 200);
    request.fileLayers = controller.visibleMapLayers();
    const auto both = app::renderMapFrame(request);
    const auto water = both.image.pixelColor(150, 150);
    QVERIFY(water.alpha() > 0);
    controller.setFileLayerVisible(idB, false);
    request.fileLayers = controller.visibleMapLayers();
    const auto buildingFrame = app::renderMapFrame(request);
    const auto building = buildingFrame.image.pixelColor(150, 150);
    QVERIFY(building != water);
    controller.setFileLayerVisible(idB, true);
    controller.setFileLayerElementVisible(idB, 1, false);
    request.fileLayers = controller.visibleMapLayers();
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(150, 150), building);
    controller.setFileLayerElementVisible(idB, 1, true);
    controller.moveFileLayer(idA, 1);
    request.fileLayers = controller.visibleMapLayers();
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(150, 150), building);
    controller.setFileLayerVisible(idA, false);
    controller.setFileLayerVisible(idB, false);
    request.fileLayers = controller.visibleMapLayers();
    QCOMPARE(app::renderMapFrame(request).image.pixelColor(150, 150).alpha(), 0);
}


void TstLayers::attributeCacheAndInvalidation()
{
    QTemporaryDir dir;
    const auto a = writeSquare(dir.filePath("a.osm"), 110);
    const auto b = writeSquare(dir.filePath("b.osm"), 114);
    AppController controller;
    QVERIFY(controller.addFiles({a, b}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    const auto idA = controller.fileLayers()[0].id;
    const auto idB = controller.fileLayers()[1].id;
    QVERIFY(controller.activateLayer(idA));
    QSignalSpy finished(&controller, &AppController::attributesFinished);
    QSignalSpy failed(&controller, &AppController::attributesFailed);
    controller.runAttributes();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 10000);
    QVERIFY(!controller.busy());
    const auto report = controller.attributeReport();
    QVERIFY(report); QCOMPARE(report->scannedWays, qint64(1));
    controller.runAttributes(); // cached result does not start a new worker
    QCOMPARE(finished.size(), 2); QVERIFY(!controller.busy());
    QCOMPARE(controller.attributeReport(), report);
    QVERIFY(controller.activateLayer(idB)); QVERIFY(!controller.attributeReport());
    controller.runAttributes();
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 3, 10000);
    QVERIFY(controller.attributeReport() != report);
    QVERIFY(controller.activateLayer(idA)); QCOMPARE(controller.attributeReport(), report);
    controller.clearStatistics(); QVERIFY(!controller.attributeReport());
    controller.parse(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(!controller.attributeReport());
    controller.runAttributes(); controller.cancel();
    QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 10000);
    QVERIFY(!controller.attributeReport()); QVERIFY(!controller.busy());
    controller.clearWorkspace(); QVERIFY(!controller.attributeReport());
}

void TstLayers::oneClickSixChecks()
{
    QTemporaryDir dir;
    const auto a = writeSquare(dir.filePath("all.osm"), 110);
    QByteArray original;
    { QFile file(a); QVERIFY(file.open(QIODevice::ReadOnly)); original = file.readAll(); }
    original.replace("</osm>",
        "<node id=\"5\" lat=\"30\" lon=\"110\"/>"
        "<node id=\"6\" lat=\"31.5\" lon=\"111\"/>"
        "<node id=\"7\" lat=\"30.2\" lon=\"110\"/>"
        "<node id=\"8\" lat=\"30.2\" lon=\"110.2\"/>"
        "<way id=\"20\"><nd ref=\"7\"/><nd ref=\"8\"/><tag k=\"highway\" v=\"primary\"/><tag k=\"oneway\" v=\"wrong\"/></way>"
        "<way id=\"30\"><nd ref=\"8\"/><nd ref=\"2\"/><tag k=\"name\" v=\"Test Street\"/></way></osm>");
    { QFile file(a); QVERIFY(file.open(QIODevice::WriteOnly)); QCOMPARE(file.write(original), original.size()); }
    AppController controller; QVERIFY(controller.addFiles({a}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    const bool cacheExpected = test_support::parsedDataCacheExpected();
    const auto raw = osm::io::cachedParsedData(a); if (cacheExpected) QVERIFY(raw);
    app::AllChecksDock dock(&controller); dock.refresh();
    auto *table = dock.findChild<QTableWidget *>("AllChecksResults");
    auto *run = dock.findChild<QPushButton *>("RunAllChecks"); QVERIFY(table && run);
    QCOMPARE(table->item(0, 2)->text(), QString("未检查"));
    connect(&dock, &app::AllChecksDock::runRequested, &controller, &AppController::runAllChecks);
    QSignalSpy done(&controller, &AppController::allChecksFinished), failed(&controller, &AppController::allChecksFailed);
    run->click(); QTRY_COMPARE_WITH_TIMEOUT(done.size(), 1, 10000);
    QVERIFY(!controller.busy()); QVERIFY(controller.hasTopologyReport()); QVERIFY(controller.attributeReport());
    const auto *topology = controller.topologyReport(); const auto attributes = controller.attributeReport();
    QCOMPARE(topology->danglingCount, qint64(1)); QCOMPARE(topology->isolatedCount, qint64(2)); QCOMPARE(topology->duplicateGroupCount, qint64(1));
    QCOMPARE(attributes->counts[0], qint64(1)); QCOMPARE(attributes->counts[1], qint64(1)); QCOMPARE(attributes->counts[2], qint64(1));
    if (cacheExpected) QCOMPARE(osm::io::cachedParsedData(a), raw); // no second parse
    dock.refresh();
    for (int i = 0; i < 6; ++i) QVERIFY(table->item(i, 1)->text() != "—");
    QSignalSpy details(&dock, &app::AllChecksDock::detailsRequested);
    qobject_cast<QPushButton *>(table->cellWidget(4, 3))->click();
    QCOMPARE(details.size(), 1); QCOMPARE(details[0][0].toInt(), 4);
    controller.runAllChecks(); QCOMPARE(done.size(), 2); QCOMPARE(controller.topologyReport(), topology); QCOMPARE(controller.attributeReport(), attributes);
    { QFile file(a); QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), original); }
    controller.clearStatistics(); controller.parse(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    controller.runAllChecks(); controller.cancel(); QTRY_COMPARE_WITH_TIMEOUT(failed.size(), 1, 10000);
    QVERIFY(!controller.hasTopologyReport()); QVERIFY(!controller.attributeReport());
    dock.refresh(); QCOMPARE(table->item(0, 2)->text(), QString("未检查"));
    controller.clearWorkspace(); QVERIFY(!osm::io::cachedParsedData(a));
}
void TstLayers::editingPreservesSourceTimestamp()
{
    osm::OsmData data;
    osm::Node a{1, 30, 114, {}}, b{2, 30, 115, {}}; a.timestampMs = 1234567; b.timestampMs = 2345678;
    data.addNode(a); data.addNode(b);
    osm::Way way{10, {1, 2}, {{"highway", "residential"}}}; way.timestampMs = 3456789; data.addWay(way);
    osm::Relation relation; relation.id = 20; relation.timestampMs = 4567890;
    relation.members = {{osm::RelationMember::Type::Way, 10, {}}}; data.addRelation(relation);
    app::EditRequest request; request.id = 1; request.lat = 31; request.lon = 114;
    auto result = app::applyEdit(data, request); QVERIFY(result.data);
    QCOMPARE(result.data->nodes[1].timestampMs, a.timestampMs);
    request = {}; request.type = 1; request.id = 10; request.nodeIds = {1, 2}; request.tags = {{"name", "Updated"}};
    result = app::applyEdit(*result.data, request); QVERIFY(result.data);
    QCOMPARE(result.data->ways[10].timestampMs, way.timestampMs);
    request = {}; request.type = 2; request.id = 20; request.members = relation.members; request.tags = {{"type", "route"}};
    result = app::applyEdit(*result.data, request); QVERIFY(result.data);
    QCOMPARE(result.data->relations[20].timestampMs, relation.timestampMs);
    request = {}; request.lat = 30; request.lon = 116;
    result = app::applyEdit(*result.data, request); QVERIFY(result.data);
    QCOMPARE(result.data->nodes[result.id].timestampMs, osm::kUnknownTimestamp);
}

void TstLayers::qualityConfigurationLifecycle()
{
    QTemporaryDir dir;
    const auto a = writeCleanable(dir.filePath("options-a.osm"), 110);
    const auto b = writeSquare(dir.filePath("options-b.osm"), 114);
    AppController controller; app::QualityDashboardDock dashboard(&controller);
    QVERIFY(controller.addFiles({a, b})); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    const auto idA = controller.fileLayers()[0].id, idB = controller.fileLayers()[1].id;
    QVERIFY(controller.activateLayer(idA)); controller.runAllChecks(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(controller.qualityBaseline().ok());
    const auto *topology = controller.topologyReport();
    auto *settings = dashboard.findChild<QPushButton *>(QStringLiteral("ConfigureQualityScoring"));
    QVERIFY(settings); QVERIFY(settings->isEnabled());
    QTimer::singleShot(3000, &dashboard, [&] {
        if (auto *dialog = dashboard.findChild<QDialog *>(QStringLiteral("QualityOptionsDialog"))) dialog->reject();
    });
    QTimer::singleShot(0, &dashboard, [&] {
        auto *dialog = dashboard.findChild<QDialog *>(QStringLiteral("QualityOptionsDialog"));
        QVERIFY(dialog);
        auto *profile = dialog->findChild<QComboBox *>(QStringLiteral("QualityProfile"));
        auto *rules = dialog->findChild<QLineEdit *>(QStringLiteral("QualityRequiredTags"));
        auto *half = dialog->findChild<QDoubleSpinBox *>(QStringLiteral("QualityHalfLife"));
        QVERIFY(profile && rules && half);
        profile->setCurrentIndex(1); rules->setText(QStringLiteral("name|ref;maxspeed")); half->setValue(730);
        dialog->findChild<QDialogButtonBox *>()->button(QDialogButtonBox::Ok)->click();
    });
    settings->click(); // Exercise the actual settings dialog and controller connection.
    QCOMPARE(controller.qualityOptions().profile, osm::qa::QualityProfile::Roads);
    QCOMPARE(controller.qualityOptions().freshnessHalfLifeDays, 730.0);
    QVERIFY(!controller.qualityReport().ok()); QVERIFY(!controller.qualityBaseline().ok());
    QCOMPARE(controller.topologyReport(), topology); // Cached checks can be reused, stale scores cannot.
    controller.runAllChecks(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(controller.qualityReport().ok());
    QCOMPARE(controller.qualityReport().requiredTagGroups.size(), 2);
    const auto baseline = controller.qualityBaseline();
    QVERIFY(controller.activateLayer(idB)); QCOMPARE(controller.qualityOptions().profile, osm::qa::QualityProfile::General);
    QVERIFY(controller.activateLayer(idA)); QCOMPARE(controller.qualityOptions().profile, osm::qa::QualityProfile::Roads);
    controller.runAutoClean(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
    QVERIFY(controller.qualityReport().ok());
    QVERIFY(osm::qa::comparableQualityReports(controller.qualityReport(), baseline));
    auto invalid = controller.qualityOptions(); invalid.staleDays = invalid.recentDays;
    QString error; QVERIFY(!controller.setQualityOptions(invalid, &error)); QVERIFY(!error.isEmpty());
    QCOMPARE(controller.qualityReport().freshnessHalfLifeDays, 730.0);
}

void TstLayers::qualityScoreLifecycle()
{
    QTemporaryDir dir;
    const auto a = writeCleanable(dir.filePath("quality-a.osm"), 110);
    const auto b = writeSquare(dir.filePath("quality-b.osm"), 114);
    QFile source(a); QVERIFY(source.open(QIODevice::ReadOnly)); const auto original = source.readAll(); source.close();
    AppController controller;
    app::QualityDashboardDock dashboard(&controller);
    auto *scores = dashboard.findChild<QTableWidget *>(QStringLiteral("QualityScoresTable"));
    QVERIFY(scores);
    auto *exportReport = dashboard.findChild<QPushButton *>(QStringLiteral("ExportQualityReport"));
    QVERIFY(exportReport);
    QVERIFY(controller.addFiles({a, b}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    const auto idA = controller.fileLayers()[0].id, idB = controller.fileLayers()[1].id;
    QVERIFY(controller.activateLayer(idA)); controller.runAllChecks();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(exportReport->isEnabled());
    QVERIFY(controller.qualityReport().ok()); QVERIFY(controller.qualityBaseline().ok());
    const auto baseline = controller.qualityBaseline();
    QCOMPARE(scores->item(4, 2)->text(), QString::number(baseline.total, 'f', 1));
    QCOMPARE(scores->item(3, 2)->text(), QStringLiteral("N/A"));
    QCOMPARE(controller.qualityReport().availableDimensions, 3);
    QVERIFY(controller.activateLayer(idB)); QVERIFY(!controller.qualityReport().ok()); QVERIFY(!controller.qualityBaseline().ok());
    controller.runAllChecks(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000); QVERIFY(controller.qualityReport().ok());
    QVERIFY(controller.activateLayer(idA)); QCOMPARE(controller.qualityReport().total, baseline.total);
    QVERIFY(controller.beginEditing()); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    app::EditRequest request; request.type = 1; request.id = 10;
    request.nodeIds = controller.editableData()->ways[10].nodeIds;
    request.tags = {{"building", "yes"}, {"name", "Edited"}};
    QSignalSpy applied(&controller, &AppController::editApplied);
    controller.submitEdit(request); QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 10000);
    QVERIFY(!controller.qualityReport().ok()); QCOMPARE(controller.qualityBaseline().total, baseline.total);
    QCOMPARE(scores->item(4, 2)->text(), QStringLiteral("N/A"));
    QVERIFY(!exportReport->isEnabled());
    QCOMPARE(scores->item(4, 1)->text(), QString::number(baseline.total, 'f', 1));
    controller.stopEditing(); controller.runAllChecks(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(controller.qualityReport().ok());
    controller.runAutoClean(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 15000);
    QVERIFY(controller.qualityReport().ok());
    QVERIFY(controller.qualityReport().dimensions[2].score > baseline.dimensions[2].score);
    QCOMPARE(controller.qualityBaseline().total, baseline.total);
    QCOMPARE(controller.qualityReport().evaluatedAt, baseline.evaluatedAt);
    QVERIFY(source.open(QIODevice::ReadOnly)); QCOMPARE(source.readAll(), original); source.close();
    // Existing safety rule protects edited documents from destructive reloads.
    QSignalSpy parseFailed(&controller, &AppController::parseFailed);
    controller.parse(); QCOMPARE(parseFailed.size(), 1); QCOMPARE(controller.qualityBaseline().total, baseline.total);
    QVERIFY(controller.activateLayer(idB));
    controller.clearStatistics(); controller.parse(); QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(!controller.qualityReport().ok()); QVERIFY(!controller.qualityBaseline().ok());
    // Direct cleaning, before any score request, also establishes a pre-clean score.
    AppController direct; QVERIFY(direct.addFiles({a})); QTRY_VERIFY_WITH_TIMEOUT(!direct.busy(), 10000);
    direct.runAutoClean(); QTRY_VERIFY_WITH_TIMEOUT(!direct.busy(), 15000);
    QVERIFY(direct.qualityBaseline().ok()); QVERIFY(direct.qualityReport().ok());
    QVERIFY(direct.qualityReport().total > direct.qualityBaseline().total);
}

void TstLayers::editorReloadsFreshSource()
{
    QTemporaryDir dir;const auto path=writeSquare(dir.filePath("fresh.osm"),110);
    AppController controller;controller.addFiles({path});QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    QVERIFY(controller.beginEditing());QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    const auto before=controller.editableData();QCOMPARE(before->nodes[1].lon,110.);controller.stopEditing();
    QVERIFY(!writeSquare(path,114).isEmpty());controller.parse();QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    QVERIFY(!controller.editableData());QVERIFY(controller.beginEditing());QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    QCOMPARE(controller.editableData()->nodes[1].lon,114.);QCOMPARE(before->nodes[1].lon,110.);
}
void TstLayers::editValidationAndAtomicity()
{
    osm::OsmData source;
    source.addNode(osm::Node{1,30,110,{}});source.addNode(osm::Node{2,31,111,{}});
    source.addNode(osm::Node{-1,32,112,{}});
    source.addWay(osm::Way{10,{1,2},{{"highway","residential"}}});
    osm::Relation relation;relation.id=20;relation.members={{osm::RelationMember::Type::Way,10," outer  role "}};relation.tags={{"type","multipolygon"}};
    source.addRelation(relation);
    source.finalizeBounds();
    app::EditRequest rr;rr.type=2;rr.id=20;rr.members=relation.members;rr.tags={{"type","multipolygon"},{"name","Edited Area"}};
    auto changed=app::applyEdit(source,rr);QVERIFY(changed.data);QCOMPARE(changed.data->relations[20].members[0].role,QString(" outer  role "));
    QCOMPARE(source.relations[20].tags.size(),1);QCOMPARE(changed.data->relations[20].tags.size(),2);
    rr.members[0].ref=999;QVERIFY(!app::applyEdit(source,rr).data);
    app::EditRequest request;request.type=0;request.id=1;request.lon=113;request.lat=33;request.tags={{"name","Moved"}};
    auto moved=app::applyEdit(source,request);QVERIFY2(moved.data,qPrintable(moved.error));
    QCOMPARE(source.nodes[1].lon,110.);QCOMPARE(moved.data->nodes[1].lon,113.);
    QCOMPARE(moved.data->ways[10].nodeIds,QVector<qint64>({1,2}));QCOMPARE(moved.data->bounds.maxLon,113.);
    request.lon=181;QVERIFY(!app::applyEdit(source,request).data);
    request.lon=110;request.tags={{"name","A"},{"name","B"}};QVERIFY(!app::applyEdit(source,request).data);
    request.tags={};request.id=0;auto added=app::applyEdit(source,request);QVERIFY(added.data);QCOMPARE(added.id,qint64(-2));
    request={};request.type=1;request.area=true;request.coordinates={{114,30},{115,30},{115,31}};
    auto area=app::applyEdit(source,request);QVERIFY2(area.data,qPrintable(area.error));
    const auto way=area.data->ways[area.id];QCOMPARE(way.nodeIds.size(),4);QCOMPARE(way.nodeIds.first(),way.nodeIds.last());
    QCOMPARE(area.data->nodes.size(),6);QCOMPARE(source.nodes.size(),3);QCOMPARE(source.ways.size(),1);
    for(auto id:way.nodeIds)QVERIFY(area.data->nodes.contains(id));
    request.coordinates.clear();request.nodeIds={1,999,2};QVERIFY(!app::applyEdit(source,request).data);
    request.nodeIds={1,1,2};QVERIFY(!app::applyEdit(source,request).data);
    request.area=false;request.nodeIds={1,2};auto line=app::applyEdit(source,request);QVERIFY(line.data);QCOMPARE(line.data->nodes.size(),3);
}
void TstLayers::editedDocumentChecksAndExport()
{
    QTemporaryDir dir;const auto path=writeSquare(dir.filePath("edit.osm"),110);
    QByteArray original;{QFile f(path);QVERIFY(f.open(QIODevice::ReadOnly));original=f.readAll();}
    AppController controller;QVERIFY(controller.addFiles({path}));QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    const auto raw=osm::io::cachedParsedData(path);if(test_support::parsedDataCacheExpected())QVERIFY(raw);
    QSignalSpy errors(&controller,&AppController::editFailed),applied(&controller,&AppController::editApplied);
    app::EditRequest r;r.type=1;r.id=10;r.nodeIds={1,2,3,4,1};r.tags={{"highway","residential"}};
    controller.submitEdit(r);QCOMPARE(errors.size(),1);QVERIFY(!controller.hasUnsavedEdits());
    QVERIFY(controller.beginEditing());QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);QVERIFY(controller.editing());
    controller.submitEdit(r);QTRY_COMPARE_WITH_TIMEOUT(applied.size(),1,10000);QVERIFY(!controller.busy());
    QVERIFY(controller.hasUnsavedEdits());QVERIFY(controller.editableData()->ways[10].tags[0].key=="highway");
    if(raw)QCOMPARE(raw->ways[10].tags[0].key,QString("building")); // immutable disk snapshot
    controller.runAttributes();QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);QVERIFY(controller.attributeReport());
    QCOMPARE(controller.attributeReport()->counts[0],qint64(1)); // edited road, not source building
    r.tags.append(osm::Tag{"name","Edited Street"});controller.submitEdit(r);QTRY_COMPARE_WITH_TIMEOUT(applied.size(),2,10000);
    QVERIFY(!controller.attributeReport());QVERIFY(!controller.hasTopologyReport());
    controller.runAllChecks();QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);QVERIFY(controller.attributeReport());
    QCOMPARE(controller.attributeReport()->counts[0],qint64(0));
    const auto snapshot=controller.editableData();r.nodeIds={1,999};controller.submitEdit(r);
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);QCOMPARE(controller.editableData(),snapshot);QCOMPARE(applied.size(),2);
    r={};r.lon=111.5;r.lat=30.5;r.tags={{"name","Created Node"}};controller.submitEdit(r);
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(),3,10000);QCOMPARE(controller.nodeCount(),qint64(5));
    // Cancellation is atomic even when a tiny edit finishes before the queued GUI completion.
    const auto beforeCancel=controller.editableData();controller.submitEdit(r);controller.cancel();
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);QCOMPARE(controller.editableData(),beforeCancel);QCOMPARE(applied.size(),3);
    controller.stopEditing();QVERIFY(!controller.editing());QVERIFY(!controller.removeFileLayer(controller.activeLayerId()));
    const QString output=dir.filePath("edited.osmx");QSignalSpy exported(&controller,&AppController::exportFinished);
    controller.exportTo(QUrl::fromLocalFile(output));
    // Visibility may change while export is running; saved flags follow the captured export set.
    controller.setFileLayerVisible(controller.activeLayerId(),false);
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(),1,10000);
    osm::OsmData data;QString error;QFile f(output);QVERIFY(f.open(QIODevice::ReadOnly));
    QVERIFY2(osm::io::OsmBinaryReader().read(f,data,&error),qPrintable(error));QCOMPARE(data.nodes.size(),5);
    QCOMPARE(data.ways[10].tags[1].value,QString("Edited Street"));QVERIFY(!controller.hasUnsavedEdits());
    QCOMPARE(controller.editableData()->nodes.size(),5); // export doesn't drop working document
    {QFile source(path);QVERIFY(source.open(QIODevice::ReadOnly));QCOMPARE(source.readAll(),original);}
    const auto idA=controller.activeLayerId();controller.setFileLayerVisible(idA,true);
    const auto second=writeSquare(dir.filePath("other.osm"),114,true);
    QVERIFY(controller.addFiles({second}));QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    const auto idB=controller.activeLayerId();QVERIFY(controller.beginEditing());QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(),10000);
    r={};r.lon=114.5;r.lat=30.5;r.tags={{"name","Other Node"}};controller.submitEdit(r);
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(),4,10000);controller.stopEditing();
    const auto untouchedB=controller.editableData();QVERIFY(controller.activateLayer(idA));
    QCOMPARE(controller.editableData()->nodes.size(),5);QCOMPARE(controller.editableData()->ways[10].tags[1].value,QString("Edited Street"));
    const auto combined=dir.filePath("combined.osmx");controller.exportTo(QUrl::fromLocalFile(combined));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(),2,10000);osm::OsmData merged;QFile both(combined);QVERIFY(both.open(QIODevice::ReadOnly));
    QVERIFY(osm::io::OsmBinaryReader().read(both,merged,&error));QCOMPARE(merged.nodes.size(),10);QCOMPARE(merged.ways.size(),2);
    QSet<QString> names;for(const auto &node:std::as_const(merged.nodes))for(const auto &tag:node.tags)if(tag.key=="name")names.insert(tag.value);
    QVERIFY(names.contains("Created Node"));QVERIFY(names.contains("Other Node"));
    for(const auto &way:std::as_const(merged.ways))for(auto ref:way.nodeIds)QVERIFY(merged.nodes.contains(ref));
    QVERIFY(controller.activateLayer(idB));QCOMPARE(controller.editableData(),untouchedB);QVERIFY(!controller.hasUnsavedEdits());
    controller.clearWorkspace();QVERIFY(controller.fileLayers().isEmpty());
}
void TstLayers::browserFileDropSignalsPath()
{
    AppController controller;
    DropLayersDock dock(&controller);
    QSignalSpy dropped(&dock, &app::LayersDock::browserFileDropped);

    const QString path = QDir(QDir::tempPath()).filePath(
        QStringLiteral("layers drop 道路.osm"));
    const QString expected = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    std::unique_ptr<QMimeData> mime(app::createBrowserFileMimeData(path));
    QVERIFY(mime);

    QDropEvent browserEvent(QPointF(20, 20), Qt::CopyAction, mime.get(),
                            Qt::LeftButton, Qt::NoModifier);
    dock.dropEvent(&browserEvent);
    QCOMPARE(dropped.count(), 1);
    QCOMPARE(dropped.first().at(0).toString(), expected);
    QVERIFY(browserEvent.isAccepted());

    QMimeData urlMime;
    urlMime.setUrls({QUrl::fromLocalFile(path)});
    QDropEvent urlEvent(QPointF(20, 20), Qt::CopyAction, &urlMime,
                        Qt::LeftButton, Qt::NoModifier);
    dock.dropEvent(&urlEvent);
    QCOMPARE(dropped.count(), 1);
    QVERIFY(!urlEvent.isAccepted());
}

void TstLayers::fileLayerIdLookup()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = writeSquare(dir.filePath(QStringLiteral("lookup.osm")), 110);

    AppController controller;
    QVERIFY(controller.addFiles({path}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QCOMPARE(controller.fileLayers().size(), 1);

    const QString id = controller.fileLayerId(path);
    QVERIFY(!id.isEmpty());
    QCOMPARE(id, controller.fileLayers().first().id);
    QCOMPARE(controller.fileLayerId(QDir::toNativeSeparators(path)), id);
    QVERIFY(controller.fileLayerId(
        dir.filePath(QStringLiteral("missing.osm"))).isEmpty());
}

// 一键自动清洗必须同时满足两件事：画布/统计看到的是清洗后的数据，源文件一个
// 字节都不动，而「导出勾选图层」拿到的也必须是清洗后的数据——否则用户清洗完
// 导出，得到的还是原文件，等于白洗
void TstLayers::autoCleanWritesWorkspaceAndExportsCleanedData()
{
    QTemporaryDir dir;
    const QString path = writeCleanable(dir.filePath(QStringLiteral("cleaned.osm")), 110);
    QByteArray original;
    {
        QFile file(path);
        QVERIFY(file.open(QIODevice::ReadOnly));
        original = file.readAll();
    }

    AppController controller;
    QVERIFY(controller.addFiles({path}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QCOMPARE(controller.nodeCount(), qint64(6));
    QVERIFY(!controller.editableData()); // 未编辑、未清洗前没有工作区副本

    QSignalSpy cleaned(&controller, &AppController::autoCleanFinished);
    QSignalSpy cleanFailed(&controller, &AppController::autoCleanFailed);
    controller.runAutoClean();
    QTRY_COMPARE_WITH_TIMEOUT(cleaned.size(), 1, 60000);
    QVERIFY2(cleanFailed.isEmpty(),
             cleanFailed.isEmpty() ? "" : qPrintable(cleanFailed.first().at(0).toString()));

    // 工作区里是清洗后的数据：孤立节点与重复节点都没了
    const auto snapshot = controller.editableData();
    QVERIFY(snapshot);
    QVERIFY(!snapshot->nodes.contains(5));
    QVERIFY(!snapshot->nodes.contains(6));
    QCOMPARE(snapshot->nodes.size(), 4);
    QCOMPARE(snapshot->ways[11].nodeIds, (QVector<qint64>{ 2, 4 }));
    QCOMPARE(controller.nodeCount(), qint64(4));
    QVERIFY(controller.hasUnsavedEdits());

    // 导出的必须是这份工作区数据，而不是重新从源文件读一遍
    const QString output = dir.filePath(QStringLiteral("cleaned.osmx"));
    QSignalSpy exported(&controller, &AppController::exportFinished);
    QSignalSpy exportFailed(&controller, &AppController::exportFailed);
    controller.exportTo(QUrl::fromLocalFile(output));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 20000);
    QVERIFY2(exportFailed.isEmpty(),
             exportFailed.isEmpty() ? "" : qPrintable(exportFailed.first().at(0).toString()));

    osm::OsmData written;
    QString error;
    QFile file(output);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY2(osm::io::OsmBinaryReader().read(file, written, &error), qPrintable(error));
    QCOMPARE(written.nodes.size(), 4);
    QVERIFY(!written.nodes.contains(5));
    QVERIFY(!written.nodes.contains(6));
    QCOMPARE(written.ways[11].nodeIds, (QVector<qint64>{ 2, 4 }));

    // 源文件保持原样
    QFile source(path);
    QVERIFY(source.open(QIODevice::ReadOnly));
    QCOMPARE(source.readAll(), original);
}

// 实际使用里很少只有一份文件：清洗完 A、去 B 看一眼、再切回 A、然后导出。
// 切换图层会走 saveActiveLayer()/restoreActiveLayer() 这一对，必须保证清洗
// 结果（FileLayer::editedData）不会被切丢；导出多个图层时，清洗过的那个也要
// 用工作区数据参与合并，而不是回源文件重新读一遍
void TstLayers::autoCleanSurvivesLayerSwitchAndMultiLayerExport()
{
    QTemporaryDir dir;
    const QString a = writeCleanable(dir.filePath(QStringLiteral("a.osm")), 110);
    const QString b = writeSquare(dir.filePath(QStringLiteral("b.osm")), 114, true);

    AppController controller;
    QVERIFY(controller.addFiles({ a, b }));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 20000);
    QCOMPARE(controller.fileLayers().size(), 2);

    const QString idA = controller.fileLayerId(a);
    const QString idB = controller.fileLayerId(b);
    QVERIFY(!idA.isEmpty());
    QVERIFY(!idB.isEmpty());
    QVERIFY(controller.activateLayer(idA));
    QCOMPARE(controller.nodeCount(), qint64(6));

    QSignalSpy cleaned(&controller, &AppController::autoCleanFinished);
    QSignalSpy cleanFailed(&controller, &AppController::autoCleanFailed);
    controller.runAutoClean();
    QTRY_COMPARE_WITH_TIMEOUT(cleaned.size(), 1, 60000);
    QVERIFY2(cleanFailed.isEmpty(),
             cleanFailed.isEmpty() ? "" : qPrintable(cleanFailed.first().at(0).toString()));
    QCOMPARE(controller.editableData()->nodes.size(), 4);

    // 切到 B 再切回 A：清洗结果必须还在
    QVERIFY(controller.activateLayer(idB));
    QVERIFY(controller.activateLayer(idA));
    QVERIFY2(controller.editableData(), "切回图层后工作区数据丢了");
    QCOMPARE(controller.editableData()->nodes.size(), 4);
    QCOMPARE(controller.nodeCount(), qint64(4));

    const QString output = dir.filePath(QStringLiteral("merged.osmx"));
    QSignalSpy exported(&controller, &AppController::exportFinished);
    QSignalSpy exportFailed(&controller, &AppController::exportFailed);
    controller.exportTo(QUrl::fromLocalFile(output));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 20000);
    QVERIFY2(exportFailed.isEmpty(),
             exportFailed.isEmpty() ? "" : qPrintable(exportFailed.first().at(0).toString()));

    osm::OsmData written;
    QString error;
    {
        QFile file(output);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QVERIFY2(osm::io::OsmBinaryReader().read(file, written, &error), qPrintable(error));
    }
    // A 清洗后 4 个节点 + B 的 4 个节点；A 的孤立节点（lon 110.5, lat 30.5）不能出现
    QCOMPARE(written.nodes.size(), 8);
    for (const auto &node : std::as_const(written.nodes)) {
        QVERIFY2(!(qAbs(node.lon - 110.5) < 1e-6 && qAbs(node.lat - 30.5) < 1e-6),
                 "导出结果里还留着清洗前的孤立节点");
    }

    // 覆盖同一个导出文件必须改写成功（用户第二次导出常选同一个名字）
    exportFailed.clear();
    controller.exportTo(QUrl::fromLocalFile(output));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 2, 20000);
    QVERIFY2(exportFailed.isEmpty(),
             exportFailed.isEmpty() ? "" : qPrintable(exportFailed.first().at(0).toString()));
}

// 真数据验收：仓库里不带大文件，所以由环境变量 OSM_ACCEPTANCE_PBF 指定一个
// 省级 .osm.pbf 才会执行，否则跳过。这条用例要回答的只有一个问题——「清洗完
// 导出，拿到的是不是洗过的那份」。手工跑：
//   set OSM_ACCEPTANCE_PBF=D:\...\hubei-260926.osm.pbf
//   tst_layers.exe autoCleanRealPbfAcceptance
void TstLayers::autoCleanRealPbfAcceptance()
{
    const QString path = qEnvironmentVariable("OSM_ACCEPTANCE_PBF");
    if (path.isEmpty() || !QFile::exists(path))
        QSKIP("未设置 OSM_ACCEPTANCE_PBF，跳过真实数据验收");

    AppController controller;
    QVERIFY(controller.addFiles({ path }));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 300000);
    const qint64 sourceNodes = controller.nodeCount();
    qInfo() << "源文件节点数" << sourceNodes;

    QSignalSpy cleaned(&controller, &AppController::autoCleanFinished);
    QSignalSpy cleanFailed(&controller, &AppController::autoCleanFailed);
    controller.runAutoClean();
    QTRY_COMPARE_WITH_TIMEOUT(cleaned.size(), 1, 600000);
    QVERIFY2(cleanFailed.isEmpty(),
             cleanFailed.isEmpty() ? "" : qPrintable(cleanFailed.first().at(0).toString()));

    const auto snapshot = controller.editableData();
    QVERIFY(snapshot);
    const qint64 cleanedNodes = snapshot->nodes.size();
    qInfo() << "清洗后节点数" << cleanedNodes << "报告删除孤立"
            << controller.cleanReport()->removedIsolatedNodes << "合并重复"
            << controller.cleanReport()->mergedDuplicateNodes;
    QVERIFY2(cleanedNodes < sourceNodes, "清洗没有减少任何节点，数据或策略有问题");

    QTemporaryDir dir;
    const QString output = dir.filePath(QStringLiteral("acceptance.osmx"));
    QSignalSpy exported(&controller, &AppController::exportFinished);
    QSignalSpy exportFailed(&controller, &AppController::exportFailed);
    controller.exportTo(QUrl::fromLocalFile(output));
    QTRY_COMPARE_WITH_TIMEOUT(exported.size(), 1, 300000);
    QVERIFY2(exportFailed.isEmpty(),
             exportFailed.isEmpty() ? "" : qPrintable(exportFailed.first().at(0).toString()));

    // 关键断言：导出文件里的要素数 == 清洗后工作区的要素数（而不是源文件的）
    QCOMPARE(exported.first().at(2).toLongLong(), cleanedNodes);
    osm::OsmData written;
    QString error;
    QFile file(output);
    QVERIFY(file.open(QIODevice::ReadOnly));
    QVERIFY2(osm::io::OsmBinaryReader().read(file, written, &error), qPrintable(error));
    QCOMPARE(qint64(written.nodes.size()), cleanedNodes);
    QVERIFY(qint64(written.nodes.size()) != sourceNodes);
    // 工作区数据来源必须是这份被清洗的图层
    QCOMPARE(exported.first().at(5).toInt(), 1);
}

void TstLayers::undoRedoPasteAndDelete()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto path = writeSquare(dir.filePath("edit_history.osm"), 110);
    AppController controller;
    QVERIFY(controller.addFiles({path}));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(controller.beginEditing());
    QTRY_VERIFY_WITH_TIMEOUT(!controller.busy(), 10000);
    QVERIFY(!controller.canUndo()); // 刚进入编辑时没有历史

    QSignalSpy applied(&controller, &AppController::editApplied);
    QSignalSpy reverted(&controller, &AppController::editReverted);
    app::EditRequest request;
    request.type = 0;
    request.lon = 115.0;
    request.lat = 33.0;
    request.tags = {{QStringLiteral("amenity"), QStringLiteral("bench")}};
    controller.submitEdit(request);
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 1, 10000);
    const qint64 newId = applied.at(0).at(1).toLongLong();
    QVERIFY(newId < 0);
    QVERIFY(controller.editableData()->nodes.contains(newId));
    QVERIFY(controller.canUndo());

    // 撤销：节点消失，栈顶移到重做栈
    controller.undoEdit();
    QTRY_COMPARE_WITH_TIMEOUT(reverted.size(), 1, 10000);
    QVERIFY(!controller.editableData()->nodes.contains(newId));
    QVERIFY(reverted.at(0).at(1).toBool());
    QVERIFY(controller.canRedo());
    QVERIFY(!controller.canUndo());

    // 重做：节点回到工作区
    controller.redoEdit();
    QTRY_COMPARE_WITH_TIMEOUT(reverted.size(), 2, 10000);
    QVERIFY(controller.editableData()->nodes.contains(newId));
    QVERIFY(!reverted.at(1).at(1).toBool());
    QVERIFY(controller.canUndo());

    // 复制 + 粘贴到锚点：新要素落在锚点，被复制的节点不受影响
    QVERIFY(controller.copyFeature(0, newId));
    QVERIFY(controller.hasEditClipboard());
    QVERIFY(controller.pasteFeature(true, 118.0, 34.0));
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 2, 10000);
    const qint64 pastedId = applied.at(1).at(1).toLongLong();
    QVERIFY(pastedId != newId);
    auto data = controller.editableData();
    QCOMPARE(data->nodes[pastedId].lon, 118.0);
    QCOMPARE(data->nodes[pastedId].lat, 34.0);
    QCOMPARE(data->nodes[pastedId].tags.size(), 1);
    QCOMPARE(data->nodes[newId].lon, 115.0);

    // 删除路径 10：它的节点只被自己引用且无标签，应一并清理
    controller.removeFeature(1, 10);
    QTRY_COMPARE_WITH_TIMEOUT(applied.size(), 3, 10000);
    QVERIFY(!controller.editableData()->ways.contains(10));
    QVERIFY(!controller.editableData()->nodes.contains(1));

    // 撤销删除：路径和它的节点一起回来（4 个原始节点 + 新增 + 粘贴）
    controller.undoEdit();
    QTRY_COMPARE_WITH_TIMEOUT(reverted.size(), 3, 10000);
    data = controller.editableData();
    QVERIFY(data->ways.contains(10));
    QVERIFY(data->nodes.contains(1));
    QCOMPARE(data->nodes.size(), 6);

    // 停止编辑后历史清空：避免下次进入编辑时误撤销到上个会话的动作
    controller.stopEditing();
    QVERIFY(!controller.canUndo());
    QVERIFY(!controller.canRedo());
}

// 重投影真数据验收：同样用环境变量指定省级 .pbf，确认「千万节点能一次重投影
// 成完整内存图层」并且数值、规模、峰值内存都有落点。手工跑：
//   set OSM_REPROJECT_PBF=D:\...\hubei-260926.osm.pbf
//   tst_layers.exe reprojectRealPbfAcceptance
void TstLayers::reprojectRealPbfAcceptance()
{
    const QString path = qEnvironmentVariable("OSM_REPROJECT_PBF");
    if (path.isEmpty() || !QFile::exists(path))
        QSKIP("未设置 OSM_REPROJECT_PBF，跳过真实数据验收");

    qRegisterMetaType<app::ReprojectResult>("app::ReprojectResult");
    ReprojectWorker worker;
    worker.setSourceFile(path);
    worker.setTargetCrs(QStringLiteral("BD09"));
    QSignalSpy finishedSpy(&worker, &ReprojectWorker::finished);
    QSignalSpy failSpy(&worker, &ReprojectWorker::failed);
    worker.run();
    QVERIFY2(failSpy.isEmpty(), qPrintable(failSpy.isEmpty()
                                               ? QString()
                                               : failSpy.first().at(0).toString()));
    QCOMPARE(finishedSpy.count(), 1);
    const auto result = finishedSpy.first().at(0).value<app::ReprojectResult>();
    QVERIFY(result.scene && result.data);
    QCOMPARE(result.nodeCount, qint64(result.data->nodes.size()));
    QCOMPARE(qint64(result.scene->points.size()), result.nodeCount);   // 完整，不抽样
    QVERIFY(result.scene->bounds.valid);
    QVERIFY(result.peakMemoryBytes >= 0);
    qInfo() << "重投影耗时(ms)" << result.elapsedMs
            << "峰值内存(MB)" << double(result.peakMemoryBytes) / 1048576.0
            << "节点" << result.nodeCount << "路径" << result.wayCount
            << "场景点" << result.scene->points.size()
            << "场景路径" << result.scene->features.size();

    // 导出是独立的一步：把同一张内存图层写成 CSV 点表，记录写盘开销
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString csv = temp.filePath(QStringLiteral("reprojected.csv"));
    LayerExportWorker exporter;
    exporter.setData(result.data);
    exporter.setCrsText(result.crsAuthId);
    exporter.setProjected(result.projected);
    exporter.setOutputFile(csv);
    QSignalSpy exportFinished(&exporter, &LayerExportWorker::finished);
    QSignalSpy exportFailed(&exporter, &LayerExportWorker::failed);
    exporter.run();
    QVERIFY2(exportFailed.isEmpty(),
             qPrintable(exportFailed.isEmpty() ? QString() : exportFailed.first().at(0).toString()));
    QCOMPARE(exportFinished.count(), 1);
    QCOMPARE(exportFinished.first().at(1).toLongLong(), result.nodeCount);
    QVERIFY(QFileInfo(csv).size() > 0);
    qInfo() << "导出耗时(ms)" << exportFinished.first().at(4).toDouble()
            << "峰值内存(MB)" << exportFinished.first().at(5).toLongLong() / 1048576.0
            << "CSV(MB)" << QFileInfo(csv).size() / 1048576.0;
}

// 重投影图层：结果必须是完整的（不抽样）内存图层——QGIS「重投影图层」的
// 语义就是得到一张新图层，而不是一份抽取过的显示快照。这里用 15 万节点 +
// 3 万路径验证：场景点数/路径数与源数据一致，目标坐标数据保留，导出 CSV
// 仍是全量；顺带覆盖峰值内存回报。
void TstLayers::reprojectLayerBuildsFullSceneAndExports()
{
    constexpr qint64 kNodes = 150000;
    constexpr qint64 kWays = 30000;

    osm::OsmData data;
    data.nodes.reserve(kNodes);
    for (qint64 i = 0; i < kNodes; ++i) {
        osm::Node node;
        node.id = i + 1;
        node.lon = 114.0 + double(i) * 1e-5;
        node.lat = 30.5 + double(i % 1000) * 1e-5;
        data.nodes.insert(node.id, node);
    }
    data.ways.reserve(kWays);
    for (qint64 i = 0; i < kWays; ++i) {
        osm::Way way;
        way.id = 1000000 + i;
        way.nodeIds = { i + 1, i + 2 };
        way.tags = { { QStringLiteral("highway"), QStringLiteral("residential") } };
        data.ways.insert(way.id, way);
    }

    qRegisterMetaType<app::ReprojectResult>("app::ReprojectResult");
    ReprojectWorker worker;
    worker.setSnapshot(std::make_shared<const osm::OsmData>(std::move(data)));
    worker.setTargetCrs(QStringLiteral("GCJ02"));
    QSignalSpy finishedSpy(&worker, &ReprojectWorker::finished);
    QSignalSpy failSpy(&worker, &ReprojectWorker::failed);
    worker.run();

    QVERIFY2(failSpy.isEmpty(), qPrintable(failSpy.isEmpty()
                                               ? QString()
                                               : failSpy.first().at(0).toString()));
    QCOMPARE(finishedSpy.count(), 1);
    const auto result = finishedSpy.first().at(0).value<app::ReprojectResult>();
    QVERIFY(result.scene);
    QVERIFY(result.data);
    QCOMPARE(result.nodeCount, kNodes);
    QCOMPARE(result.wayCount, kWays);
    QCOMPARE(result.crsAuthId, QStringLiteral("GCJ02"));
    QVERIFY(!result.projected);
    // 完整场景：15 万点 / 3 万条，没有任何抽样
    QCOMPARE(qint64(result.scene->points.size()), kNodes);
    QCOMPARE(qint64(result.scene->features.size()), kWays);
    QVERIFY(result.scene->bounds.valid);
    // 目标坐标留在数据里：节点 1 的坐标应等于 WGS84→GCJ02 的结果
    const auto node = result.data->nodes.constFind(1);
    QVERIFY(node != result.data->nodes.cend());
    const auto expected = core::CoordinateTransform::convert(
        core::LonLat{ 114.0, 30.5 }, core::GeoDatum::Wgs84, core::GeoDatum::Gcj02);
    QVERIFY(qAbs(node->lon - expected.lon) < 1e-9);
    QVERIFY(qAbs(node->lat - expected.lat) < 1e-9);
    QVERIFY(result.peakMemoryBytes >= 0);

    // 「导出图层」写盘：默认 CSV 包含全部节点
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString csv = temp.filePath(QStringLiteral("layer.csv"));
    LayerExportWorker exporter;
    exporter.setData(result.data);
    exporter.setCrsText(result.crsAuthId);
    exporter.setProjected(result.projected);
    exporter.setOutputFile(csv);
    QSignalSpy exportSpy(&exporter, &LayerExportWorker::finished);
    QSignalSpy exportFailSpy(&exporter, &LayerExportWorker::failed);
    exporter.run();
    QVERIFY2(exportFailSpy.isEmpty(), qPrintable(exportFailSpy.isEmpty()
                                                     ? QString()
                                                     : exportFailSpy.first().at(0).toString()));
    QCOMPARE(exportSpy.count(), 1);

    QFile file(csv);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    QCOMPARE(bytes.count('\n'), int(kNodes) + 1);
    const auto lines = QString::fromUtf8(bytes).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    QCOMPARE(lines.first(), QStringLiteral("节点ID,经度,纬度"));
    const auto fields = lines.at(1).split(QLatin1Char(','));
    QCOMPARE(fields.size(), 3);
    QCOMPARE(fields.at(0).toLongLong(), qint64(1));
    QVERIFY(qAbs(fields.at(1).toDouble() - expected.lon) < 1e-7);
    QVERIFY(qAbs(fields.at(2).toDouble() - expected.lat) < 1e-7);
}

// EPSG:3857：数据里存米制值，显示场景要反算回经纬度（画布只有经纬度概念），
// 否则整张图层会画到坐标轴外。两条都要成立，缺一就是「图层看得见但导出不对」
// 或「导出对了但看不见」。
void TstLayers::mercatorLayerKeepsTargetValuesAndDisplaysInLonLat()
{
    osm::OsmData data;
    for (qint64 i = 0; i < 4; ++i) {
        osm::Node node;
        node.id = i + 1;
        node.lon = 114.0 + double(i) * 0.5;
        node.lat = 30.0 + double(i) * 0.5;
        node.tags = { { QStringLiteral("name"), QStringLiteral("p%1").arg(i) } };
        data.nodes.insert(node.id, node);
    }
    osm::Way way;
    way.id = 100;
    way.nodeIds = { 1, 2 };
    way.tags = { { QStringLiteral("highway"), QStringLiteral("primary") } };
    data.ways.insert(way.id, way);

    qRegisterMetaType<app::ReprojectResult>("app::ReprojectResult");
    ReprojectWorker worker;
    worker.setSnapshot(std::make_shared<const osm::OsmData>(std::move(data)));
    worker.setTargetCrs(QStringLiteral("EPSG:3857"));
    QSignalSpy finishedSpy(&worker, &ReprojectWorker::finished);
    QSignalSpy failSpy(&worker, &ReprojectWorker::failed);
    worker.run();

    QVERIFY2(failSpy.isEmpty(), qPrintable(failSpy.isEmpty()
                                               ? QString()
                                               : failSpy.first().at(0).toString()));
    QCOMPARE(finishedSpy.count(), 1);
    const auto result = finishedSpy.first().at(0).value<app::ReprojectResult>();
    QCOMPARE(result.crsAuthId, QStringLiteral("EPSG:3857"));
    QVERIFY(result.projected);
    QVERIFY(result.scene);
    QVERIFY(result.data);
    QCOMPARE(result.scene->points.size(), result.data->nodes.size());
    QCOMPARE(qint64(result.scene->features.size()), 1);

    // 数据里是米制值
    const auto node = result.data->nodes.constFind(1);
    QVERIFY(node != result.data->nodes.cend());
    bool clamped = false;
    const auto projected = core::CoordinateTransform::toWebMercator(
        core::LonLat{ 114.0, 30.0 }, &clamped);
    QVERIFY(qAbs(node->lon - projected.x) < 1e-6);
    QVERIFY(qAbs(node->lat - projected.y) < 1e-6);

    // 场景画回经纬度：范围落在源数据附近
    QVERIFY(result.scene->bounds.valid);
    QVERIFY(result.scene->bounds.maxLon < 180.0);
    QVERIFY(result.scene->bounds.maxLat < 90.0);
    QVERIFY(qAbs(result.scene->bounds.minLon - 114.0) < 1e-6);
    QVERIFY(qAbs(result.scene->bounds.minLat - 30.0) < 1e-6);
}



// 新增投影坐标系（WGS84 / UTM 50N）走同一条链路：数据里是 E/N，场景回到
// 经纬度。参考值来自 pyproj 3.7.2，容差 1 mm。
void TstLayers::utmLayerKeepsMetersAndDisplaysInLonLat()
{
    osm::OsmData data;
    for (qint64 i = 0; i < 4; ++i) {
        osm::Node node;
        node.id = i + 1;
        node.lon = 114.0 + double(i) * 0.5;
        node.lat = 30.0 + double(i) * 0.5;
        data.nodes.insert(node.id, node);
    }

    qRegisterMetaType<app::ReprojectResult>("app::ReprojectResult");
    ReprojectWorker worker;
    worker.setSnapshot(std::make_shared<const osm::OsmData>(std::move(data)));
    worker.setTargetCrs(QStringLiteral("EPSG:32650"));
    QSignalSpy finishedSpy(&worker, &ReprojectWorker::finished);
    QSignalSpy failSpy(&worker, &ReprojectWorker::failed);
    worker.run();

    QVERIFY2(failSpy.isEmpty(), qPrintable(failSpy.isEmpty()
                                               ? QString()
                                               : failSpy.first().at(0).toString()));
    QCOMPARE(finishedSpy.count(), 1);
    const auto result = finishedSpy.first().at(0).value<app::ReprojectResult>();
    QCOMPARE(result.crsAuthId, QStringLiteral("EPSG:32650"));
    QVERIFY(result.projected);
    QVERIFY(result.scene && result.data);

    const auto node = result.data->nodes.constFind(1);
    QVERIFY(node != result.data->nodes.cend());
    QVERIFY(qAbs(node->lon - 210590.346764) < 1e-3);
    QVERIFY(qAbs(node->lat - 3322575.904385) < 1e-3);

    QVERIFY(result.scene->bounds.valid);
    QVERIFY(qAbs(result.scene->bounds.minLon - 114.0) < 1e-6);
    QVERIFY(qAbs(result.scene->bounds.minLat - 30.0) < 1e-6);
}


// 图层右键的单图层导出：即使该图层没有勾选，也只导出它自己，不合并其它图层。
void TstLayers::singleLayerExportTargetsOnlyRequestedLayer()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const auto a = writeSquare(dir.filePath("a.osm"), 110.0);
    const auto b = writeSquare(dir.filePath("b.osm"), 114.0);
    QVERIFY(!a.isEmpty() && !b.isEmpty());
    QFile sourceA(a);
    QVERIFY(sourceA.open(QIODevice::ReadOnly));
    const auto originalA = sourceA.readAll();
    sourceA.close();

    AppController controller;
    QVERIFY(controller.addFiles({ a, b }));
    QTRY_VERIFY_WITH_TIMEOUT(!controller.filesLoading() && !controller.busy(), 15000);
    QString idA, idB;
    for (const auto &layer : controller.fileLayers()) {
        if (layer.path == a) idA = layer.id;
        if (layer.path == b) idB = layer.id;
    }
    QVERIFY(!idA.isEmpty());
    QVERIFY(!idB.isEmpty());

    // 取消勾选 A：右键导出不受「左侧勾选」影响
    controller.setFileLayerVisible(idA, false);
    QSignalSpy finished(&controller, &AppController::exportFinished);
    QSignalSpy failed(&controller, &AppController::exportFailed);
    const auto output = dir.filePath("only_a.osmx");
    controller.exportLayerTo(idA, QUrl::fromLocalFile(output));
    QTRY_COMPARE_WITH_TIMEOUT(finished.size(), 1, 15000);
    QVERIFY(failed.isEmpty());

    osm::OsmData written;
    QString error;
    QFile out(output);
    QVERIFY(out.open(QIODevice::ReadOnly));
    QVERIFY2(osm::io::OsmBinaryReader().read(out, written, &error), qPrintable(error));
    QCOMPARE(written.nodes.size(), 4);   // 只有 A 的 4 个节点
    QCOMPARE(written.ways.size(), 1);
    for (const auto &node : written.nodes) {
        QVERIFY(node.lon >= 110.0 && node.lon <= 111.0);   // 不含 B（114°）
    }
    // 源文件不被改写
    QVERIFY(sourceA.open(QIODevice::ReadOnly));
    QCOMPARE(sourceA.readAll(), originalA);
}

void TstLayers::pluginLayerEntersWorkspaceAndCanvas()
{
    AppController controller;
    QSignalSpy added(&controller, &AppController::pluginLayerAdded);

    core::Fields fields;
    fields.append(core::Field(QStringLiteral("city"), core::FieldType::String));
    auto provider = std::make_unique<core::MemoryDataProvider>(
        fields, core::CoordinateReferenceSystem::fromAuthId(QStringLiteral("EPSG:4326")),
        core::WkbType::Point);

    core::Feature pointFeature;
    pointFeature.setGeometry(core::Geometry::fromWkt(QStringLiteral("POINT (114.30 30.50)")));
    // 未安装 GEOS 时 Geometry 是空桩，插件图层没有几何可导入；这是构建环境
    // 的可选依赖缺失，不是导入逻辑失败。
    if (pointFeature.geometry().isNull())
        QSKIP("本次构建未启用 GEOS，跳过插件图层几何验收");
    pointFeature.setAttributes({QVariant(QStringLiteral("武汉"))});
    QVector<core::Feature> features{pointFeature};
    QVERIFY(provider->addFeatures(features));

    auto imported = app::buildVectorLayerFromProvider(
        std::move(provider), QStringLiteral("缓冲区结果"),
        QStringLiteral("插件：缓冲区结果"), QStringLiteral("plugin"), nullptr);
    QVERIFY2(imported.ok(), qPrintable(imported.error));
    QCOMPARE(imported.importedCount, qint64(1));
    QVERIFY(imported.scene != nullptr);
    QVERIFY(!imported.scene->points.isEmpty());

    QVERIFY(controller.addPluginLayer(imported, QStringLiteral("缓冲区结果")));
    QCOMPARE(controller.vectorLayers().size(), 1);
    QCOMPARE(added.count(), 1);
    QCOMPARE(controller.vectorLayers().first().name, QStringLiteral("缓冲区结果"));
    QVERIFY(controller.vectorLayers().first().derived);

    // 画布拿到的就是 visibleMapLayers()，这里断言结果真的在里面
    const auto visible = controller.visibleMapLayers();
    QCOMPARE(visible.size(), 1);
    QCOMPARE(visible.first().id, controller.vectorLayers().first().id);
    QVERIFY(visible.first().scene != nullptr);
}

void TstLayers::pluginHostOpensDatabaseLayer()
{
#ifdef OSM_WB_TEST_SQLITE
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("plugin_layer.sqlite"));

    sqlite3 *db = nullptr;
    QVERIFY(sqlite3_open(path.toUtf8().constData(), &db) == SQLITE_OK);
    QString error;
    if (!test_support::loadSpatialite(db, &error)) {
        sqlite3_close(db);
        QSKIP(qPrintable(error));   // 本机没有 mod_spatialite 运行时不制造假绿
    }
    const bool created =
        test_support::execSqlite(db, QStringLiteral("SELECT InitSpatialMetadata(1)"), &error)
        && test_support::execSqlite(
            db, QStringLiteral("CREATE TABLE roads (id INTEGER PRIMARY KEY, name TEXT)"), &error)
        && test_support::execSqlite(
            db,
            QStringLiteral("SELECT AddGeometryColumn('roads','geom',4326,'LINESTRING','XY')"),
            &error)
        && test_support::execSqlite(
            db,
            QStringLiteral("INSERT INTO roads (id,name,geom) VALUES "
                           "(1,'a',GeomFromText('LINESTRING(114.30 30.50,114.31 30.51)',4326)),"
                           "(2,'b',GeomFromText('LINESTRING(114.32 30.52,114.33 30.53)',4326))"),
            &error);
    sqlite3_close(db);
    QVERIFY2(created, qPrintable(error));

    app::DatabaseTable table;
    table.providerKey = QStringLiteral("sqlite");
    table.path = path;
    table.name = QStringLiteral("roads");
    table.geometryColumn = QStringLiteral("geom");
    table.keyColumn = QStringLiteral("id");
    table.crsAuthId = QStringLiteral("EPSG:4326");

    AppController controller;
    const app::VectorLayerResult imported =
        app::buildVectorLayer(table, controller.providerRegistry());
    QVERIFY2(imported.ok(), qPrintable(imported.error));

    app::VectorLayer layer;
    layer.id = table.layerId();
    layer.name = table.displayName();
    layer.source = imported.sourceText;
    layer.crsAuthId = imported.crsAuthId;
    layer.featureCount = imported.importedCount;
    layer.scene = imported.scene;
    layer.sourceTable = table;   // 生产代码里由 BrowserWorker 回填（密码已摘掉）
    QVERIFY(controller.addVectorLayer(layer));

    app::AppPluginHost host(&controller.providerRegistry(), &controller);

    // 1. 插件看到这一层"可读"，且没有本地文件（以前被直接跳过，就是这个 bug）
    bool found = false;
    for (const core::plugin::LayerSummary &summary : host.layers()) {
        if (summary.id != layer.id)
            continue;
        found = true;
        QVERIFY2(summary.readable, "数据库图层应标记为可读");
        QVERIFY(summary.path.isEmpty());
        QCOMPARE(summary.featureCount, qint64(2));
    }
    QVERIFY(found);

    // 2. Host::openLayer 真的能重新打开来源表并读到要素与字段
    QString openError;
    std::unique_ptr<core::DataProvider> provider = host.openLayer(layer.id, &openError);
    QVERIFY2(provider != nullptr, qPrintable(openError));
    QCOMPARE(provider->featureCount(), qint64(2));
    QCOMPARE(provider->fields().count(), 1);
    QCOMPARE(provider->fields().at(0).name(), QStringLiteral("name"));
    provider->close();

    // 3. 未知 id 明确报错，而不是悄悄给空数据源
    std::unique_ptr<core::DataProvider> missing =
        host.openLayer(QStringLiteral("db:missing"), &openError);
    QVERIFY(!missing);
    QVERIFY(!openError.isEmpty());
#else
    QSKIP("本次构建未启用 SQLite");
#endif
}

QTEST_MAIN(TstLayers)
#include "tst_layers.moc"