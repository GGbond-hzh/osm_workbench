// ============================================================================
// tst_datasourceuri.cpp —— core::DataSourceURI 单元测试
// 覆盖：scheme/path 解析（含 Windows 盘符）、重复参数顺序、编码解码、
//       参数改写、密码掩码、非法 URI。
// ============================================================================

#include "io/provider/DataSourceURI.h"

#include <QtTest>

using core::DataSourceURI;

class TestDataSourceURI : public QObject
{
    Q_OBJECT

private slots:
    void invalidUri();
    void schemeAndParams();
    void repeatedParams();
    void decodedValues();
    void sqliteWindowsPath();
    void postgresCredentials();
    void setters();
    void maskedString();
};

void TestDataSourceURI::invalidUri()
{
    QVERIFY(!DataSourceURI().isValid());
    QVERIFY(!DataSourceURI(QStringLiteral("no-scheme")).isValid());
    QVERIFY(!DataSourceURI(QStringLiteral("")).isValid());
    QVERIFY(!DataSourceURI(QStringLiteral("://x")).isValid());
}

void TestDataSourceURI::schemeAndParams()
{
    const DataSourceURI uri(
        QStringLiteral("MEMORY:?crs=EPSG:4326&layer=roads"));
    QVERIFY(uri.isValid());
    QCOMPARE(uri.providerKey(), QStringLiteral("memory"));   // 统一小写
    QVERIFY(uri.hasParam(QStringLiteral("layer")));
    QCOMPARE(uri.param(QStringLiteral("layer")), QStringLiteral("roads"));
    QCOMPARE(uri.param(QStringLiteral("missing"), QStringLiteral("d")),
             QStringLiteral("d"));
    QCOMPARE(uri.paramKeys(),
             QStringList({QStringLiteral("crs"), QStringLiteral("layer")}));
    QVERIFY(uri.path().isEmpty());   // memory 没有路径语义
}

void TestDataSourceURI::repeatedParams()
{
    const DataSourceURI uri(QStringLiteral(
        "memory:?field=name:String&field=lanes:Int32&field=name:Int32"));
    const QStringList fields = uri.params(QStringLiteral("field"));
    QCOMPARE(fields.size(), 3);
    QCOMPARE(fields.at(0), QStringLiteral("name:String"));
    QCOMPARE(fields.at(1), QStringLiteral("lanes:Int32"));
    QCOMPARE(fields.at(2), QStringLiteral("name:Int32"));   // 顺序保留
    QCOMPARE(uri.param(QStringLiteral("field")), QStringLiteral("name:String"));
}

void TestDataSourceURI::decodedValues()
{
    const DataSourceURI uri(QStringLiteral(
        "memory:?crs=EPSG%3A4326&field=name%3AString"));
    QCOMPARE(uri.param(QStringLiteral("crs")), QStringLiteral("EPSG:4326"));
    QCOMPARE(uri.param(QStringLiteral("field")), QStringLiteral("name:String"));
}

void TestDataSourceURI::sqliteWindowsPath()
{
    const DataSourceURI uri(
        QStringLiteral("sqlite:///D:/data/city.sqlite?layer=roads"));
    QVERIFY(uri.isValid());
    QCOMPARE(uri.providerKey(), QStringLiteral("sqlite"));
    QCOMPARE(uri.path(), QStringLiteral("D:/data/city.sqlite"));
    QCOMPARE(uri.param(QStringLiteral("layer")), QStringLiteral("roads"));
}

void TestDataSourceURI::postgresCredentials()
{
    const DataSourceURI uri(QStringLiteral(
        "postgresql://alice:s3cret@db.example.com:5433/osm_test?layer=roads"));
    QVERIFY(uri.isValid());
    QCOMPARE(uri.providerKey(), QStringLiteral("postgresql"));
    QCOMPARE(uri.url().host(), QStringLiteral("db.example.com"));
    QCOMPARE(uri.url().port(), 5433);
    QCOMPARE(uri.url().userName(), QStringLiteral("alice"));
    QCOMPARE(uri.url().password(), QStringLiteral("s3cret"));
    QCOMPARE(uri.url().path(), QStringLiteral("/osm_test"));
}

void TestDataSourceURI::setters()
{
    DataSourceURI uri;
    QVERIFY(!uri.isValid());
    uri.setProviderKey(QStringLiteral("sqlite"));
    uri.setPath(QStringLiteral("D:/tmp/a.sqlite"));
    uri.setParam(QStringLiteral("layer"), QStringLiteral("roads"));
    QVERIFY(uri.isValid());
    QCOMPARE(uri.providerKey(), QStringLiteral("sqlite"));
    QCOMPARE(uri.path(), QStringLiteral("D:/tmp/a.sqlite"));
    QCOMPARE(uri.param(QStringLiteral("layer")), QStringLiteral("roads"));

    // setParam 替换全部同名项
    uri.addParam(QStringLiteral("layer"), QStringLiteral("rails"));
    QCOMPARE(uri.params(QStringLiteral("layer")).size(), 2);
    uri.setParam(QStringLiteral("layer"), QStringLiteral("water"));
    QCOMPARE(uri.params(QStringLiteral("layer")),
             QStringList({QStringLiteral("water")}));

    // addParam 允许重复
    uri.addParam(QStringLiteral("field"), QStringLiteral("a:Int32"));
    uri.addParam(QStringLiteral("field"), QStringLiteral("b:String"));
    QCOMPARE(uri.params(QStringLiteral("field")).size(), 2);
}

void TestDataSourceURI::maskedString()
{
    const DataSourceURI uri(QStringLiteral(
        "postgresql://alice:s3cret@localhost:5432/osm"));
    QVERIFY(uri.toString().contains(QStringLiteral("s3cret")));
    const QString masked = uri.toMaskedString();
    QVERIFY(!masked.contains(QStringLiteral("s3cret")));
    QVERIFY(masked.contains(QStringLiteral("***")));
    QVERIFY(masked.contains(QStringLiteral("alice")));
}

QTEST_MAIN(TestDataSourceURI)
#include "tst_datasourceuri.moc"
