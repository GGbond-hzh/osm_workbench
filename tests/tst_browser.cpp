#include "browser/browsersettings.h"
#include "ui/dialogs/postgresconnectiondialog.h"

#include <QFile>
#include <QLineEdit>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QtTest>

using namespace app;

class TestBrowser : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void dialogValidationAndAutoName();
    void dialogDuplicateNameRejected();
    void dialogEditKeepsId();

private:
    QTemporaryDir mTempDir;
    QString mIni;
};

void TestBrowser::initTestCase()
{
    QVERIFY(mTempDir.isValid());
    mIni = mTempDir.filePath(QStringLiteral("browser.ini"));
}

void TestBrowser::init()
{
    QFile::remove(mIni);
}

void TestBrowser::dialogValidationAndAutoName()
{
    BrowserSettings settings(mIni);
    PostgresConnectionDialog dialog(settings);

    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("ConnectionNameEdit"));
    auto *host = dialog.findChild<QLineEdit *>(QStringLiteral("HostEdit"));
    auto *port = dialog.findChild<QSpinBox *>(QStringLiteral("PortSpin"));
    auto *database = dialog.findChild<QLineEdit *>(QStringLiteral("DatabaseEdit"));
    auto *user = dialog.findChild<QLineEdit *>(QStringLiteral("UserEdit"));
    auto *password = dialog.findChild<QLineEdit *>(QStringLiteral("PasswordEdit"));
    QVERIFY(name && host && port && database && user && password);

    QCOMPARE(host->text(), QStringLiteral("localhost"));
    QCOMPARE(port->value(), 5432);

    QString error;
    PostgresConnectionProfile profile;
    QVERIFY(!dialog.buildProfile(&profile, &error));
    QVERIFY(!error.isEmpty());

    database->setText(QStringLiteral("gis"));
    user->setText(QStringLiteral("alice"));
    password->setText(QStringLiteral("secret"));
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QVERIFY(error.isEmpty());
    QCOMPARE(profile.name, QStringLiteral("alice@localhost:5432/gis"));
    QCOMPARE(profile.id, QString());
    QCOMPARE(profile.host, QStringLiteral("localhost"));
    QCOMPARE(profile.port, 5432);
    QCOMPARE(profile.database, QStringLiteral("gis"));
    QCOMPARE(profile.userName, QStringLiteral("alice"));
    QCOMPARE(dialog.password(), QStringLiteral("secret"));

    dialog.accept();
    QVERIFY(!dialog.profile().id.isEmpty());
    QCOMPARE(dialog.profile().name, QStringLiteral("alice@localhost:5432/gis"));
    QCOMPARE(dialog.profile().host, QStringLiteral("localhost"));
    QCOMPARE(dialog.profile().database, QStringLiteral("gis"));
    QCOMPARE(dialog.profile().userName, QStringLiteral("alice"));
}

void TestBrowser::dialogDuplicateNameRejected()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile existing;
    existing.id = QStringLiteral("existing");
    existing.name = QStringLiteral("alice@localhost:5432/gis");
    existing.host = QStringLiteral("localhost");
    existing.port = 5432;
    existing.database = QStringLiteral("gis");
    existing.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(existing));

    PostgresConnectionDialog dialog(settings);
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("ConnectionNameEdit"));
    auto *database = dialog.findChild<QLineEdit *>(QStringLiteral("DatabaseEdit"));
    auto *user = dialog.findChild<QLineEdit *>(QStringLiteral("UserEdit"));
    auto *password = dialog.findChild<QLineEdit *>(QStringLiteral("PasswordEdit"));
    QVERIFY(name && database && user && password);

    database->setText(QStringLiteral("gis"));
    user->setText(QStringLiteral("alice"));
    password->setText(QStringLiteral("secret"));
    name->setText(QStringLiteral("alice@localhost:5432/gis"));

    QString error;
    PostgresConnectionProfile profile;
    QVERIFY(!dialog.buildProfile(&profile, &error));
    QVERIFY(error.contains(QStringLiteral("已存在")));

    name->clear();
    database->setText(QStringLiteral("other"));
    error.clear();
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QCOMPARE(profile.name, QStringLiteral("alice@localhost:5432/other"));

    database->setText(QStringLiteral("gis"));
    name->clear();
    error.clear();
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QCOMPARE(profile.name, QStringLiteral("alice@localhost:5432/gis (2)"));
}

void TestBrowser::dialogEditKeepsId()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile existing;
    existing.id = QStringLiteral("edit-id");
    existing.name = QStringLiteral("My DB");
    existing.host = QStringLiteral("old-host");
    existing.port = 5433;
    existing.database = QStringLiteral("gis");
    existing.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(existing));

    PostgresConnectionDialog dialog(settings, &existing);
    auto *name = dialog.findChild<QLineEdit *>(QStringLiteral("ConnectionNameEdit"));
    auto *host = dialog.findChild<QLineEdit *>(QStringLiteral("HostEdit"));
    auto *port = dialog.findChild<QSpinBox *>(QStringLiteral("PortSpin"));
    auto *password = dialog.findChild<QLineEdit *>(QStringLiteral("PasswordEdit"));
    QVERIFY(name && host && port && password);

    QCOMPARE(name->text(), QStringLiteral("My DB"));
    QCOMPARE(host->text(), QStringLiteral("old-host"));
    QCOMPARE(port->value(), 5433);
    QVERIFY(password->text().isEmpty());

    host->setText(QStringLiteral("new-host"));
    QString error;
    PostgresConnectionProfile profile;
    QVERIFY2(dialog.buildProfile(&profile, &error), qPrintable(error));
    QCOMPARE(profile.id, QStringLiteral("edit-id"));
    QCOMPARE(profile.host, QStringLiteral("new-host"));
    QCOMPARE(profile.name, QStringLiteral("My DB"));

    dialog.accept();
    QCOMPARE(dialog.profile().id, QStringLiteral("edit-id"));
}

QTEST_MAIN(TestBrowser)

#include "tst_browser.moc"
