// ============================================================================
// tst_projectfile.cpp —— 工程文件（.osmwp）读写单元测试
// 覆盖：扩展名识别、往返读写、相对路径换算、跨目录相对路径、源文件缺失时的
//       定位顺序、format/formatVersion 校验、未知图层类型、损坏 JSON，
//       以及 v2 的数据库图层（只存连接参数、绝不落盘密码）。
// 思路：全部在 QTemporaryDir 里造真实文件，不依赖仓库样例数据；断言同时检查
//       磁盘上的 JSON 文本（确保「只存配置」——文件里不出现任何要素内容）。
// ============================================================================

#include "io/format/projectfile.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <QtTest>

namespace pf = osm::project;

class TestProjectFile : public QObject
{
    Q_OBJECT

private slots:
    void extensionDetection();
    void roundTripKeepsConfiguration();
    void qualityOptionsRoundTrip();
    void qualityOptionsCompatibilityAndInvalidBlocks();
    void invalidQualityOptionsPreserveProject();
    void relativePathAcrossDirectories();
    void resolveFallsBackToAbsolutePath();
    void resolveReportsMissingFile();
    void rejectsForeignJson();
    void rejectsBrokenJson();
    void warnsOnNewerVersion();
    void skipsUnknownLayerKind();
    void ignoresOrphanActiveLayer();
    void databaseLayerRoundTripKeepsConnection();
    void databaseLayerNeverWritesPassword();
    void sqliteDatabaseLayerKeepsRelativePath();
    void skipsDatabaseLayerWithoutSource();

private:
    // 造一个内容无关紧要的「OSM 文件」：本模块只关心路径是否存在
    static QString touchFile(const QString &path)
    {
        QDir().mkpath(QFileInfo(path).absolutePath());
        QFile file(path);
        if (!file.open(QIODevice::WriteOnly))
            return {};
        file.write("<osm version=\"0.6\"/>\n");
        file.close();
        return QFileInfo(path).absoluteFilePath();
    }
};

void TestProjectFile::extensionDetection()
{
    QVERIFY(pf::isProjectPath(QStringLiteral("D:/data/city.osmwp")));
    QVERIFY(pf::isProjectPath(QStringLiteral("city.OSMWP")));   // 大小写不敏感
    QVERIFY(!pf::isProjectPath(QStringLiteral("city.osm")));
    QVERIFY(!pf::isProjectPath(QStringLiteral("city.osmx")));
    QVERIFY(!pf::isProjectPath(QString()));
    QCOMPARE(pf::projectSuffix(), QStringLiteral(".osmwp"));
    QVERIFY(pf::projectFilter().contains(QStringLiteral("*.osmwp")));
}

void TestProjectFile::roundTripKeepsConfiguration()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString data = touchFile(temp.filePath(QStringLiteral("data/sample.osm")));
    QVERIFY(!data.isEmpty());

    const QString projectPath = temp.filePath(QStringLiteral("work.osmwp"));
    pf::Project project;
    project.applicationVersion = QStringLiteral("0.1");
    project.savedAt = QStringLiteral("2026-10-28T18:00:00+08:00");
    project.layers.append(pf::makeLayer(projectPath, data, /*visible=*/false,
                                        /*nodes=*/true, /*ways=*/false, /*relations=*/false));
    project.activeLayer = project.layers.first().path;

    QString error;
    QVERIFY2(pf::write(projectPath, project, &error), qPrintable(error));
    QVERIFY(error.isEmpty());

    const pf::LoadResult loaded = pf::read(projectPath);
    QVERIFY2(loaded.ok(), qPrintable(loaded.error));
    QVERIFY(loaded.warnings.isEmpty());
    QCOMPARE(loaded.project.layers.size(), 1);
    QCOMPARE(loaded.project.layers.first().path, QStringLiteral("data/sample.osm"));
    QVERIFY(!loaded.project.layers.first().visible);
    QVERIFY(loaded.project.layers.first().nodes);
    QVERIFY(!loaded.project.layers.first().ways);
    QVERIFY(!loaded.project.layers.first().relations);
    QCOMPARE(loaded.project.activeLayer, QStringLiteral("data/sample.osm"));

    // 定位结果必须回到同一个真实文件
    QCOMPARE(pf::resolveLayerPath(projectPath, loaded.project.layers.first()),
             QDir::cleanPath(data));
}

void TestProjectFile::qualityOptionsRoundTrip()
{
    QTemporaryDir temp;
    const auto path = temp.filePath(QStringLiteral("quality.osmwp"));
    pf::Project project;
    for (int i = 0; i < 4; ++i) {
        auto layer = pf::makeLayer(path, temp.filePath(QString::number(i) + ".osm"));
        layer.qualityOptions = osm::qa::qualityPreset(static_cast<osm::qa::QualityProfile>(i));
        layer.qualityOptions.weights = {{.1, .2, .3, .4}};
        layer.qualityOptions.freshnessHalfLifeDays = 730;
        layer.qualityOptions.recentDays = 90; layer.qualityOptions.staleDays = 1800;
        layer.qualityOptions.evidenceFile = temp.filePath(QStringLiteral("references/evidence.json"));
        if (i == 1) layer.qualityOptions.requiredTagGroups = {"name|ref", "maxspeed"};
        project.layers.append(layer);
    }
    project.activeLayer = project.layers[1].path;
    QString error;
    QVERIFY2(pf::write(path, project, &error), qPrintable(error));
    auto result = pf::read(path);
    QVERIFY(result.ok()); QVERIFY(result.warnings.isEmpty());
    QCOMPARE(result.project.layers.size(), 4);
    QCOMPARE(result.project.activeLayer, project.activeLayer);
    for (int i = 0; i < 4; ++i) {
        const auto &actual = result.project.layers[i].qualityOptions;
        const auto &expected = project.layers[i].qualityOptions;
        QCOMPARE(actual.profile, expected.profile);
        QCOMPARE(actual.requiredTagGroups, expected.requiredTagGroups);
        QVERIFY(actual.weights == expected.weights);
        QCOMPARE(actual.freshnessHalfLifeDays, 730.0);
        QCOMPARE(actual.recentDays, 90.0); QCOMPARE(actual.staleDays, 1800.0);
        QCOMPARE(actual.evidenceFile, expected.evidenceFile);
    }
    QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
    const auto bytes = file.readAll();
    QVERIFY(bytes.contains("qualityScoring"));
    QVERIFY(bytes.contains("references/evidence.json"));
    const auto savedLayer=QJsonDocument::fromJson(bytes).object().value("workspace").toObject()
        .value("layers").toArray().first().toObject();
    QCOMPARE(savedLayer.value("qualityScoring").toObject().value("evidenceFile").toString(),
        QStringLiteral("references/evidence.json"));
    QVERIFY(!bytes.contains("evaluatedAt")); QVERIFY(!bytes.contains("baseline"));
    QVERIFY(!bytes.contains("timestampCount")); // Only parameters, never cached evidence.
}

void TestProjectFile::qualityOptionsCompatibilityAndInvalidBlocks()
{
    QTemporaryDir temp;
    const auto path = temp.filePath(QStringLiteral("compat.osmwp"));
    auto check = [&](const QJsonValue &block, bool warning) {
        QJsonObject layer{{"kind", "osm-file"}, {"path", "sample.osm"}};
        if (!block.isUndefined()) layer.insert("qualityScoring", block);
        QJsonObject good{{"kind", "osm-file"}, {"path", "other.osm"},
            {"qualityScoring", QJsonObject{{"version", 1}, {"profile", "poi"}}}};
        QJsonObject root{{"format", pf::kFormatId}, {"formatVersion", 1},
            {"workspace", QJsonObject{{"layers", QJsonArray{layer, good}}}}};
        QFile file(path); QVERIFY(file.open(QIODevice::WriteOnly));
        file.write(QJsonDocument(root).toJson()); file.close();
        const auto result = pf::read(path);
        QVERIFY(result.ok()); QCOMPARE(result.project.layers.size(), 2);
        QCOMPARE(result.warnings.size(), warning ? 1 : 0);
        QCOMPARE(result.project.layers[0].qualityOptions.profile, osm::qa::QualityProfile::General);
        QCOMPARE(result.project.layers[0].qualityOptions.freshnessHalfLifeDays, 365.0);
        QVERIFY(result.project.layers[0].qualityOptions.requiredTagGroups.isEmpty());
        QCOMPARE(result.project.layers[1].qualityOptions.profile, osm::qa::QualityProfile::Poi);
        QCOMPARE(result.project.layers[1].qualityOptions.requiredTagGroups, QStringList{"name"});
    };
    check(QJsonValue(QJsonValue::Undefined), false); // Existing v1/v2 projects have no block.
    check(QJsonValue(QJsonValue::Null), true);
    check(QJsonArray{}, true);
    const QJsonObject invalids[]{
        {{"version", 2}}, {{"version", 1.5}}, {{"profile", "unknown"}}, {{"profile", 1}},
        {{"weights", QJsonArray{1, 2, 3}}}, {{"weights", QJsonArray{1, "2", 3, 4}}},
        {{"weights", QJsonArray{0, 1, 1, 1}}}, {{"weights", QJsonArray{1e-300, 1e300, 1, 1}}},
        {{"freshnessHalfLifeDays", -1}}, {{"freshnessHalfLifeDays", "730"}},
        {{"recentDays", 1000}, {"staleDays", 30}},
        {{"profile", "roads"}, {"requiredTagGroups", QJsonArray{"name||ref"}}},
        {{"profile", "roads"}, {"requiredTagGroups", QJsonArray{false}}},
        {{"requiredTagGroups", QJsonArray{"name"}}}};
    for (const auto &block : invalids) check(block, true);
}

void TestProjectFile::invalidQualityOptionsPreserveProject()
{
    QTemporaryDir temp;
    const auto path = temp.filePath(QStringLiteral("safe.osmwp"));
    pf::Project project; project.layers.append(pf::makeLayer(path, temp.filePath("data.osm")));
    QString error;
    QVERIFY(pf::write(path, project, &error));
    QFile file(path); QVERIFY(file.open(QIODevice::ReadOnly));
    const auto before = file.readAll(); file.close();
    project.layers[0].qualityOptions.weights[0] = -1;
    QVERIFY(!pf::write(path, project, &error)); QVERIFY(!error.isEmpty());
    QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), before);
    file.close(); project.layers[0].qualityOptions.weights = {{1e-300, 1e300, 1, 1}};
    QVERIFY(!pf::write(path, project, &error));
    QVERIFY(file.open(QIODevice::ReadOnly)); QCOMPARE(file.readAll(), before);
}

void TestProjectFile::relativePathAcrossDirectories()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    // 数据在工程文件的上一级目录：相对路径应写成 ../source/city.osm
    const QString data = touchFile(temp.filePath(QStringLiteral("source/city.osm")));
    const QString projectDir = temp.filePath(QStringLiteral("proj"));
    QDir().mkpath(projectDir);
    const QString projectPath = QDir(projectDir).filePath(QStringLiteral("city.osmwp"));

    const pf::Layer layer = pf::makeLayer(projectPath, data);
    QCOMPARE(layer.path, QStringLiteral("../source/city.osm"));

    pf::Project project;
    project.layers.append(layer);
    QVERIFY(pf::write(projectPath, project));

    const pf::LoadResult loaded = pf::read(projectPath);
    QVERIFY(loaded.ok());
    QCOMPARE(pf::resolveLayerPath(projectPath, loaded.project.layers.first()),
             QDir::cleanPath(data));
}

void TestProjectFile::resolveFallsBackToAbsolutePath()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString data = touchFile(temp.filePath(QStringLiteral("origin/data.osm")));
    const QString projectPath = temp.filePath(QStringLiteral("origin/old.osmwp"));

    pf::Layer layer = pf::makeLayer(projectPath, data);
    QCOMPARE(layer.path, QStringLiteral("data.osm"));

    // 模拟「只把工程文件拷到别处」：相对路径失效，靠 absolutePath 找回
    const QString moved = temp.filePath(QStringLiteral("moved/new.osmwp"));
    QDir().mkpath(QFileInfo(moved).absolutePath());

    QString attempted;
    QCOMPARE(pf::resolveLayerPath(moved, layer, &attempted), QDir::cleanPath(data));
    QVERIFY(attempted.contains(QStringLiteral("data.osm")));

    // 相对路径确实失效时也不能假装成功
    pf::Layer broken = layer;
    broken.absolutePath.clear();
    QVERIFY(pf::resolveLayerPath(moved, broken).isEmpty());
}

void TestProjectFile::resolveReportsMissingFile()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString projectPath = temp.filePath(QStringLiteral("p.osmwp"));

    pf::Layer layer;
    layer.path = QStringLiteral("gone/missing.osm");
    QString attempted;
    const QString resolved = pf::resolveLayerPath(projectPath, layer, &attempted);
    QVERIFY(resolved.isEmpty());
    // 提示用的路径必须是工程目录下的绝对形式，用户才能照着去找
    QCOMPARE(attempted, QDir::cleanPath(temp.filePath(QStringLiteral("gone/missing.osm"))));
}

void TestProjectFile::rejectsForeignJson()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("other.osmwp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{\"hello\": \"world\"}");
    file.close();

    const pf::LoadResult loaded = pf::read(path);
    QVERIFY(!loaded.ok());
    QVERIFY(loaded.error.contains(QStringLiteral("format")));
}

void TestProjectFile::rejectsBrokenJson()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("broken.osmwp"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("{\"format\": \"osm-workbench-project\", \"workspace\": [");
    file.close();

    const pf::LoadResult loaded = pf::read(path);
    QVERIFY(!loaded.ok());
    QVERIFY(!loaded.error.isEmpty());
}

void TestProjectFile::warnsOnNewerVersion()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString data = touchFile(temp.filePath(QStringLiteral("a.osm")));
    const QString path = temp.filePath(QStringLiteral("future.osmwp"));

    QJsonObject layer;
    layer.insert(QStringLiteral("path"), QFileInfo(data).fileName());
    layer.insert(QStringLiteral("futureField"), true);
    QJsonObject workspace;
    workspace.insert(QStringLiteral("layers"), QJsonArray{ layer });
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("osm-workbench-project"));
    root.insert(QStringLiteral("formatVersion"), pf::kFormatVersion + 3);
    root.insert(QStringLiteral("workspace"), workspace);

    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(root).toJson());
    file.close();

    const pf::LoadResult loaded = pf::read(path);
    QVERIFY2(loaded.ok(), qPrintable(loaded.error));
    QCOMPARE(loaded.project.layers.size(), 1);   // 未知字段不影响读取
    QCOMPARE(loaded.warnings.size(), 1);
    QVERIFY(pf::resolveLayerPath(path, loaded.project.layers.first()) == QDir::cleanPath(data));
}

void TestProjectFile::skipsUnknownLayerKind()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("mixed.osmwp"));

    QJsonObject fileLayer;
    fileLayer.insert(QStringLiteral("kind"), QStringLiteral("osm-file"));
    fileLayer.insert(QStringLiteral("path"), QStringLiteral("a.osm"));
    QJsonObject dbLayer;
    dbLayer.insert(QStringLiteral("kind"), QStringLiteral("wms"));
    dbLayer.insert(QStringLiteral("path"), QStringLiteral("https://example.org/wms"));
    QJsonObject workspace;
    workspace.insert(QStringLiteral("layers"), QJsonArray{ fileLayer, dbLayer });
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("osm-workbench-project"));
    root.insert(QStringLiteral("formatVersion"), pf::kFormatVersion);
    root.insert(QStringLiteral("workspace"), workspace);

    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(root).toJson());
    file.close();

    const pf::LoadResult loaded = pf::read(path);
    QVERIFY(loaded.ok());
    QCOMPARE(loaded.project.layers.size(), 1);
    QCOMPARE(loaded.project.layers.first().path, QStringLiteral("a.osm"));
    QCOMPARE(loaded.warnings.size(), 1);
    QVERIFY(loaded.warnings.first().contains(QStringLiteral("wms")));
}

void TestProjectFile::ignoresOrphanActiveLayer()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("orphan.osmwp"));

    QJsonObject layer;
    layer.insert(QStringLiteral("path"), QStringLiteral("a.osm"));
    QJsonObject workspace;
    workspace.insert(QStringLiteral("layers"), QJsonArray{ layer });
    workspace.insert(QStringLiteral("activeLayer"), QStringLiteral("not-there.osm"));
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("osm-workbench-project"));
    root.insert(QStringLiteral("formatVersion"), pf::kFormatVersion);
    root.insert(QStringLiteral("workspace"), workspace);

    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(root).toJson());
    file.close();

    const pf::LoadResult loaded = pf::read(path);
    QVERIFY(loaded.ok());
    QVERIFY(loaded.project.activeLayer.isEmpty());
    QCOMPARE(loaded.warnings.size(), 1);
}

void TestProjectFile::databaseLayerRoundTripKeepsConnection()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString projectPath = temp.filePath(QStringLiteral("db.osmwp"));

    pf::DatabaseSource source;
    source.provider = QStringLiteral("postgresql");
    source.host = QStringLiteral("localhost");
    source.port = 5433;
    source.database = QStringLiteral("osm_test");
    source.userName = QStringLiteral("postgres");
    source.schema = QStringLiteral("public");
    source.table = QStringLiteral("roads");
    source.geometryColumn = QStringLiteral("geom");
    source.keyColumn = QStringLiteral("id");
    source.crsAuthId = QStringLiteral("EPSG:4326");
    QVERIFY(source.isValid());
    QVERIFY(source.needsPassword());
    QVERIFY(!source.isSqlite());

    pf::Project project;
    project.layers.append(pf::makeDatabaseLayer(
        projectPath, source, QStringLiteral("db:postgresql|...|public.roads|geom"), {},
        /*visible=*/false));
    project.activeLayer = project.layers.first().key();

    QString error;
    QVERIFY2(pf::write(projectPath, project, &error), qPrintable(error));

    const pf::LoadResult loaded = pf::read(projectPath);
    QVERIFY2(loaded.ok(), qPrintable(loaded.error));
    QVERIFY(loaded.warnings.isEmpty());
    QCOMPARE(loaded.project.layers.size(), 1);

    const pf::Layer &layer = loaded.project.layers.first();
    QVERIFY(layer.isDatabase());
    QCOMPARE(layer.id, QStringLiteral("db:postgresql|...|public.roads|geom"));
    QVERIFY(!layer.visible);
    QCOMPARE(layer.database.provider, QStringLiteral("postgresql"));
    QCOMPARE(layer.database.host, QStringLiteral("localhost"));
    QCOMPARE(layer.database.port, 5433);
    QCOMPARE(layer.database.database, QStringLiteral("osm_test"));
    QCOMPARE(layer.database.userName, QStringLiteral("postgres"));
    QCOMPARE(layer.database.schema, QStringLiteral("public"));
    QCOMPARE(layer.database.table, QStringLiteral("roads"));
    QCOMPARE(layer.database.geometryColumn, QStringLiteral("geom"));
    QCOMPARE(layer.database.keyColumn, QStringLiteral("id"));
    QCOMPARE(layer.database.crsAuthId, QStringLiteral("EPSG:4326"));
    QCOMPARE(loaded.project.activeLayer, layer.key());
}

void TestProjectFile::databaseLayerNeverWritesPassword()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString projectPath = temp.filePath(QStringLiteral("secret.osmwp"));

    pf::DatabaseSource source;
    source.provider = QStringLiteral("postgresql");
    source.host = QStringLiteral("db.internal");
    source.database = QStringLiteral("gis");
    source.userName = QStringLiteral("gis_user");
    source.schema = QStringLiteral("public");
    source.table = QStringLiteral("parcels");
    source.crsAuthId = QStringLiteral("EPSG:3857");

    pf::Project project;
    project.layers.append(pf::makeDatabaseLayer(projectPath, source, QStringLiteral("db:1")));
    QVERIFY(pf::write(projectPath, project));

    QFile file(projectPath);
    QVERIFY(file.open(QIODevice::ReadOnly));
    const QString text = QString::fromUtf8(file.readAll());
    file.close();

    // 工程文件是明文，密码字段连"出现"都不允许
    QVERIFY(!text.contains(QStringLiteral("password"), Qt::CaseInsensitive));
    QVERIFY(!text.contains(QStringLiteral("passwd"), Qt::CaseInsensitive));
    // 该有的连接参数一个不少，否则打开工程时无从重连
    QVERIFY(text.contains(QStringLiteral("db.internal")));
    QVERIFY(text.contains(QStringLiteral("parcels")));
    QVERIFY(text.contains(QStringLiteral("\"kind\": \"database\"")));
}

void TestProjectFile::sqliteDatabaseLayerKeepsRelativePath()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString dbFile = touchFile(temp.filePath(QStringLiteral("data/city.sqlite")));
    QVERIFY(!dbFile.isEmpty());
    const QString projectPath = temp.filePath(QStringLiteral("q.osmwp"));

    pf::DatabaseSource source;
    source.provider = QStringLiteral("sqlite");
    source.table = QStringLiteral("roads");
    source.geometryColumn = QStringLiteral("geom");
    source.crsAuthId = QStringLiteral("EPSG:4326");
    QVERIFY(!source.needsPassword());   // SQLite 不需要密码

    const pf::Layer layer =
        pf::makeDatabaseLayer(projectPath, source, QStringLiteral("db:sqlite"), dbFile);
    QCOMPARE(layer.path, QStringLiteral("data/city.sqlite"));
    QCOMPARE(pf::resolveLayerPath(projectPath, layer), QDir::cleanPath(dbFile));

    pf::Project project;
    project.layers.append(layer);
    QVERIFY(pf::write(projectPath, project));

    const pf::LoadResult loaded = pf::read(projectPath);
    QVERIFY(loaded.ok());
    QCOMPARE(loaded.project.layers.size(), 1);
    QVERIFY(loaded.project.layers.first().isDatabase());
    QCOMPARE(loaded.project.layers.first().path, QStringLiteral("data/city.sqlite"));
    QCOMPARE(pf::resolveLayerPath(projectPath, loaded.project.layers.first()),
             QDir::cleanPath(dbFile));
}

void TestProjectFile::skipsDatabaseLayerWithoutSource()
{
    QTemporaryDir temp;
    QVERIFY(temp.isValid());
    const QString path = temp.filePath(QStringLiteral("half.osmwp"));

    // 只有 kind、没有 database 对象：手改坏了或别的程序写的，跳过并告警
    QJsonObject broken;
    broken.insert(QStringLiteral("kind"), QStringLiteral("database"));
    broken.insert(QStringLiteral("id"), QStringLiteral("db:broken"));
    QJsonObject workspace;
    workspace.insert(QStringLiteral("layers"), QJsonArray{ broken });
    QJsonObject root;
    root.insert(QStringLiteral("format"), QStringLiteral("osm-workbench-project"));
    root.insert(QStringLiteral("formatVersion"), pf::kFormatVersion);
    root.insert(QStringLiteral("workspace"), workspace);

    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QJsonDocument(root).toJson());
    file.close();

    const pf::LoadResult loaded = pf::read(path);
    QVERIFY(loaded.ok());
    QVERIFY(loaded.project.layers.isEmpty());
    QCOMPARE(loaded.warnings.size(), 1);
    QVERIFY(loaded.warnings.first().contains(QStringLiteral("provider")));
}

QTEST_MAIN(TestProjectFile)
#include "tst_projectfile.moc"
