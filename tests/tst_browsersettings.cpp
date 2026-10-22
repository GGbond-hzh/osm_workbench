#include "browser/browsersettings.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest>

using namespace app;

class TestBrowserSettings : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void profileCrudOrderAndDedupe();
    void profileNameLookup();
    void invalidEntriesAreIgnored();
    void recentPathsNormalizeDedupeAndLimit();
    void noPasswordKeysAreWritten();

private:
    QTemporaryDir mTempDir;
    QString mIni;
};

void TestBrowserSettings::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    mIni = mTempDir.filePath(QStringLiteral("browser.ini"));
}

void TestBrowserSettings::init()
{
    QFile::remove(mIni);
}

void TestBrowserSettings::profileCrudOrderAndDedupe()
{
    BrowserSettings settings(mIni);

    PostgresConnectionProfile first;
    first.id = QStringLiteral("id-a");
    first.name = QStringLiteral("Alpha");
    first.host = QStringLiteral("db1.example");
    first.port = 5432;
    first.database = QStringLiteral("one");
    first.userName = QStringLiteral("alice");

    PostgresConnectionProfile second;
    second.id = QStringLiteral("id-b");
    second.name = QStringLiteral("Beta");
    second.host = QStringLiteral("db2.example");
    second.port = 5433;
    second.database = QStringLiteral("two");
    second.userName = QStringLiteral("bob");

    QVERIFY(settings.savePostgresProfile(first));
    QVERIFY(settings.savePostgresProfile(second));
    QVector<PostgresConnectionProfile> profiles = settings.postgresProfiles();
    QCOMPARE(profiles.size(), 2);
    QCOMPARE(profiles.at(0).id, QStringLiteral("id-a"));
    QCOMPARE(profiles.at(1).id, QStringLiteral("id-b"));

    first.name = QStringLiteral("Alpha Renamed");
    first.port = 5433;
    QVERIFY(settings.savePostgresProfile(first));
    profiles = settings.postgresProfiles();
    QCOMPARE(profiles.size(), 2);
    QCOMPARE(profiles.at(0).name, QStringLiteral("Alpha Renamed"));
    QCOMPARE(profiles.at(0).port, 5433);

    QVERIFY(settings.removePostgresProfile(QStringLiteral("id-a")));
    QCOMPARE(settings.postgresProfiles().size(), 1);
    QVERIFY(!settings.removePostgresProfile(QStringLiteral("id-a")));

    BrowserSettings reopened(mIni);
    QCOMPARE(reopened.postgresProfiles().size(), 1);
    QCOMPARE(reopened.postgresProfiles().first().id, QStringLiteral("id-b"));
}

void TestBrowserSettings::profileNameLookup()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile profile;
    profile.id = QStringLiteral("id-x");
    profile.name = QStringLiteral("Alpha");
    profile.host = QStringLiteral("localhost");
    profile.port = 5432;
    profile.database = QStringLiteral("gis");
    profile.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(profile));

    QVERIFY(settings.hasPostgresProfileName(QStringLiteral("Alpha")));
    QVERIFY(settings.hasPostgresProfileName(QStringLiteral("alpha")));
    QVERIFY(settings.hasPostgresProfileName(QStringLiteral("ALPHA")));
    QVERIFY(!settings.hasPostgresProfileName(QStringLiteral("alpha"), QStringLiteral("id-x")));
    QVERIFY(!settings.hasPostgresProfileName(QStringLiteral("beta")));
}

void TestBrowserSettings::invalidEntriesAreIgnored()
{
    {
        QSettings raw(mIni, QSettings::IniFormat);
        raw.remove(QStringLiteral("browser/postgres/connections"));
        raw.beginWriteArray(QStringLiteral("browser/postgres/connections"), 4);

        raw.setArrayIndex(0);
        raw.setValue(QStringLiteral("id"), QStringLiteral("valid"));
        raw.setValue(QStringLiteral("name"), QStringLiteral("Valid"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("port"), 5432);
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.setArrayIndex(1);
        raw.setValue(QStringLiteral("name"), QStringLiteral("Missing Id"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("port"), 5432);
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.setArrayIndex(2);
        raw.setValue(QStringLiteral("id"), QStringLiteral("bad-port"));
        raw.setValue(QStringLiteral("name"), QStringLiteral("Bad Port"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("port"), 70000);
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.setArrayIndex(3);
        raw.setValue(QStringLiteral("id"), QStringLiteral("default-port"));
        raw.setValue(QStringLiteral("name"), QStringLiteral("Default Port"));
        raw.setValue(QStringLiteral("host"), QStringLiteral("localhost"));
        raw.setValue(QStringLiteral("database"), QStringLiteral("gis"));
        raw.setValue(QStringLiteral("username"), QStringLiteral("alice"));

        raw.endArray();
        raw.sync();
    }

    BrowserSettings settings(mIni);
    const QVector<PostgresConnectionProfile> profiles = settings.postgresProfiles();
    QCOMPARE(profiles.size(), 2);
    QCOMPARE(profiles.at(0).id, QStringLiteral("valid"));
    QCOMPARE(profiles.at(1).id, QStringLiteral("default-port"));
    QCOMPARE(profiles.at(1).port, 5432);
}

void TestBrowserSettings::recentPathsNormalizeDedupeAndLimit()
{
    BrowserSettings settings(mIni);
    const QString p1 = mTempDir.filePath(QStringLiteral("one.sqlite"));
    const QString p2 = mTempDir.filePath(QStringLiteral("two.sqlite"));
    const QString expected1 = QDir::cleanPath(QFileInfo(p1).absoluteFilePath());
    const QString expected2 = QDir::cleanPath(QFileInfo(p2).absoluteFilePath());

    settings.addRecentSqlitePath(p1);
    settings.addRecentSqlitePath(p2);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected2, expected1 }));

    settings.addRecentSqlitePath(p2);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected2, expected1 }));

    settings.addRecentSqlitePath(p1);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected1, expected2 }));

    settings.removeRecentSqlitePath(p2);
    QCOMPARE(settings.recentSqlitePaths(), (QStringList{ expected1 }));

    for (int i = 0; i < 25; ++i)
        settings.addRecentSqlitePath(mTempDir.filePath(QStringLiteral("db%1.sqlite").arg(i)));

    const QStringList paths = settings.recentSqlitePaths();
    QCOMPARE(paths.size(), 20);
    QCOMPARE(paths.first(), QDir::cleanPath(mTempDir.filePath(QStringLiteral("db24.sqlite"))));
    QCOMPARE(paths.last(), QDir::cleanPath(mTempDir.filePath(QStringLiteral("db5.sqlite"))));

    BrowserSettings reopened(mIni);
    QCOMPARE(reopened.recentSqlitePaths(), paths);
}

void TestBrowserSettings::noPasswordKeysAreWritten()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile profile;
    profile.id = QStringLiteral("id-password-check");
    profile.name = QStringLiteral("No Password");
    profile.host = QStringLiteral("localhost");
    profile.port = 5432;
    profile.database = QStringLiteral("gis");
    profile.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(profile));
    settings.addRecentSqlitePath(mTempDir.filePath(QStringLiteral("secret.sqlite")));

    QSettings raw(mIni, QSettings::IniFormat);
    const QStringList keys = raw.allKeys();
    QVERIFY(!keys.isEmpty());
    for (const QString &key : keys)
        QVERIFY2(!key.toLower().contains(QStringLiteral("password")), qPrintable(key));
}

QTEST_GUILESS_MAIN(TestBrowserSettings)

#include "tst_browsersettings.moc"
