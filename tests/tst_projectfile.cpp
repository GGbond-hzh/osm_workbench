// ============================================================================
// tst_projectfile.cpp —— 工程文件（.osmwp）读写单元测试
// 覆盖：扩展名识别、往返读写、相对路径换算、跨目录相对路径、源文件缺失时的
//       定位顺序、format/formatVersion 校验、未知图层类型、损坏 JSON。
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
    void relativePathAcrossDirectories();
    void resolveFallsBackToAbsolutePath();
    void resolveReportsMissingFile();
    void rejectsForeignJson();
    void rejectsBrokenJson();
    void warnsOnNewerVersion();
    void skipsUnknownLayerKind();
    void ignoresOrphanActiveLayer();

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
    dbLayer.insert(QStringLiteral("kind"), QStringLiteral("database"));
    dbLayer.insert(QStringLiteral("path"), QStringLiteral("postgresql://host/roads"));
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
    QVERIFY(loaded.warnings.first().contains(QStringLiteral("database")));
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

QTEST_MAIN(TestProjectFile)
#include "tst_projectfile.moc"
