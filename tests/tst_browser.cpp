#include "browser/browserdrag.h"
#include "browser/browserfiletypes.h"
#include "browser/browsersettings.h"
#include "ui/docks/browserdock.h"
#include "ui/dialogs/postgresconnectiondialog.h"

#include <QByteArray>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QMimeData>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QtTest>

#include <memory>

namespace {

QTreeWidgetItem *findTopLevelItem(QTreeWidget *tree, const QString &text)
{
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        QTreeWidgetItem *item = tree->topLevelItem(i);
        if (item->text(0) == text)
            return item;
    }
    return nullptr;
}

QTreeWidgetItem *findChildItem(QTreeWidgetItem *parent, const QString &text)
{
    for (int i = 0; i < parent->childCount(); ++i) {
        if (parent->child(i)->text(0) == text)
            return parent->child(i);
    }
    return nullptr;
}

QString driveRootFor(const QString &path)
{
#ifdef Q_OS_WIN
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    return absolute.left(2); // "C:"
#else
    Q_UNUSED(path);
    return QStringLiteral("/");
#endif
}

QTreeWidgetItem *expandToFolder(QTreeWidget *tree, const QString &path)
{
    const QString root = driveRootFor(path);
    QTreeWidgetItem *item = nullptr;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        const QString label = tree->topLevelItem(i)->text(0);
        if (label.startsWith(root, Qt::CaseInsensitive)) {
            item = tree->topLevelItem(i);
            break;
        }
    }
    if (!item)
        return nullptr;

    tree->expandItem(item);
    const QString absolute = QDir::cleanPath(QFileInfo(path).absoluteFilePath());
    const QStringList parts = absolute.mid(root.size()).split(
        QLatin1Char('/'), Qt::SkipEmptyParts);
    for (const QString &part : parts) {
        QTreeWidgetItem *next = nullptr;
        for (int i = 0; i < item->childCount(); ++i) {
            if (item->child(i)->text(0)
                    .compare(part, Qt::CaseInsensitive) == 0) {
                next = item->child(i);
                break;
            }
        }
        if (!next)
            return nullptr;
        item = next;
        tree->expandItem(item);
    }
    return item;
}

} // namespace

using namespace app;

class TestBrowser : public QObject
{
    Q_OBJECT

private slots:
    void initTestCase();
    void init();

    void fileTypeDetection();
    void browserFileMimeRoundTrip();
    void folderListsLoadableFiles();
    void osmFileHasNoChildren();
    void osmFileDragPayload();
    void dialogValidationAndAutoName();
    void dialogDuplicateNameRejected();
    void dialogEditKeepsId();
    void rootsAndObjectNames();
    void postgresRootShowsSavedConnections();
    void addSqliteDatabaseAddsOnce();
    void addSqliteDatabaseRejectsMissingFile();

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

void TestBrowser::fileTypeDetection()
{
    QVERIFY(isOsmMapFile(QStringLiteral("map.osm")));
    QVERIFY(isOsmMapFile(QStringLiteral("MAP.OSM")));
    QVERIFY(isOsmMapFile(QStringLiteral("map.pbf")));
    QVERIFY(isOsmMapFile(QStringLiteral("map.osm.pbf")));
    QVERIFY(isOsmMapFile(QStringLiteral("map.osmx")));
    QVERIFY(!isOsmMapFile(QStringLiteral("map.xml")));
    QVERIFY(!isOsmMapFile(QStringLiteral("map.txt")));
    QVERIFY(!isOsmMapFile(QStringLiteral("map.json")));
    QVERIFY(!isOsmMapFile(QStringLiteral("README")));
    QVERIFY(!isOsmMapFile(QString()));

    QVERIFY(isSqliteDatabaseFile(QStringLiteral("map.sqlite")));
    QVERIFY(isSqliteDatabaseFile(QStringLiteral("map.sqlite3")));
    QVERIFY(isSqliteDatabaseFile(QStringLiteral("MAP.DB")));
    QVERIFY(!isSqliteDatabaseFile(QStringLiteral("map.osm")));
}

void TestBrowser::browserFileMimeRoundTrip()
{
    const QString path = QDir(mTempDir.path()).filePath(
        QStringLiteral("中文 目录/道路 网.osm"));
    const QString expected = QDir::cleanPath(
        QFileInfo(QDir::fromNativeSeparators(path)).absoluteFilePath());

    std::unique_ptr<QMimeData> mime(createBrowserFileMimeData(path));
    QVERIFY(mime);
    QVERIFY(mime->hasFormat(QLatin1String(kBrowserFileMimeType)));
    QCOMPARE(browserFileFromMimeData(mime.get()), expected);
    QCOMPARE(mime->data(QLatin1String(kBrowserFileMimeType)),
             expected.toUtf8());

    std::unique_ptr<QMimeData> empty(createBrowserFileMimeData(QStringLiteral("  ")));
    QVERIFY(!empty);

    QMimeData other;
    QVERIFY(browserFileFromMimeData(&other).isEmpty());
    QVERIFY(browserFileFromMimeData(nullptr).isEmpty());

    QMimeData garbage;
    garbage.setData(QLatin1String(kBrowserFileMimeType),
                    QByteArray::fromHex("fffe"));
    QVERIFY(browserFileFromMimeData(&garbage).isEmpty());
}

void TestBrowser::folderListsLoadableFiles()
{
    // Browser 不列出隐藏目录；系统临时目录通常位于隐藏的 AppData 下，
    // 因此把测试目录放在当前构建目录里，确保逐级展开时路径可见。
    QTemporaryDir dir(QDir::currentPath() + QStringLiteral("/browser-test-XXXXXX"));
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("sub")));
    for (const QString &name : {QStringLiteral("a.osm"), QStringLiteral("b.pbf"),
                                QStringLiteral("c.osmx"), QStringLiteral("d.sqlite"),
                                QStringLiteral("e.txt")}) {
        QFile file(dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
    }

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *folder = expandToFolder(tree, dir.path());
    QVERIFY(folder);

    QStringList texts;
    for (int i = 0; i < folder->childCount(); ++i)
        texts.append(folder->child(i)->text(0));
    QCOMPARE(texts, QStringList({QStringLiteral("sub"), QStringLiteral("a.osm"),
                                 QStringLiteral("b.pbf"), QStringLiteral("c.osmx"),
                                 QStringLiteral("d.sqlite")}));
}

void TestBrowser::osmFileHasNoChildren()
{
    // Browser 不列出隐藏目录；系统临时目录通常位于隐藏的 AppData 下，
    // 因此把测试目录放在当前构建目录里，确保逐级展开时路径可见。
    QTemporaryDir dir(QDir::currentPath() + QStringLiteral("/browser-test-XXXXXX"));
    QVERIFY(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("roads.osm"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write("<osm version=\"0.6\"/>");
    file.close();

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *folder = expandToFolder(tree, dir.path());
    QVERIFY(folder);
    QTreeWidgetItem *osm = findChildItem(folder, QStringLiteral("roads.osm"));
    QVERIFY(osm);
    QCOMPARE(osm->childCount(), 0);
    QCOMPARE(osm->toolTip(0),
             QDir::cleanPath(QFileInfo(path).absoluteFilePath()));
    tree->expandItem(osm);
    QCOMPARE(osm->childCount(), 0);
}

void TestBrowser::osmFileDragPayload()
{
    QTemporaryDir dir(QDir::currentPath() + QStringLiteral("/browser-test-XXXXXX"));
    QVERIFY(dir.isValid());
    QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("sub")));
    for (const QString &name : {QStringLiteral("roads.osm"), QStringLiteral("data.sqlite"),
                                QStringLiteral("notes.txt")}) {
        QFile file(dir.filePath(name));
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("x");
    }

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *folder = expandToFolder(tree, dir.path());
    QVERIFY(folder);

    QTreeWidgetItem *osm = findChildItem(folder, QStringLiteral("roads.osm"));
    QVERIFY(osm);
    std::unique_ptr<QMimeData> mime(
        tree->model()->mimeData({tree->indexFromItem(osm)}));
    QVERIFY(mime);
    QCOMPARE(browserFileFromMimeData(mime.get()),
             QDir::cleanPath(QFileInfo(dir.filePath(QStringLiteral("roads.osm")))
                                 .absoluteFilePath()));

    QVERIFY(!findChildItem(folder, QStringLiteral("notes.txt")));
    for (const QString &name : {QStringLiteral("sub"), QStringLiteral("data.sqlite")}) {
        QTreeWidgetItem *item = findChildItem(folder, name);
        QVERIFY(item);
        QVERIFY(!tree->model()->mimeData({tree->indexFromItem(item)}));
    }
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

void TestBrowser::rootsAndObjectNames()
{
    BrowserDock dock(nullptr, mIni);
    QCOMPARE(dock.objectName(), QStringLiteral("BrowserDock"));
    QCOMPARE(dock.allowedAreas(), Qt::AllDockWidgetAreas);
    QVERIFY(dock.minimumWidth() >= 200);

    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QVERIFY(tree->isHeaderHidden());
    QVERIFY(findTopLevelItem(tree, QStringLiteral("PostgreSQL")));
    QVERIFY(findTopLevelItem(tree, QStringLiteral("SQLite")));
}

void TestBrowser::postgresRootShowsSavedConnections()
{
    BrowserSettings settings(mIni);
    PostgresConnectionProfile profile;
    profile.id = QStringLiteral("profile-1");
    profile.name = QStringLiteral("Profile A");
    profile.host = QStringLiteral("db.example");
    profile.port = 5432;
    profile.database = QStringLiteral("gis");
    profile.userName = QStringLiteral("alice");
    QVERIFY(settings.savePostgresProfile(profile));

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *root = findTopLevelItem(tree, QStringLiteral("PostgreSQL"));
    QVERIFY(root);
    QCOMPARE(root->childCount(), 1);
    QTreeWidgetItem *connection = root->child(0);
    QCOMPARE(connection->text(0), QStringLiteral("Profile A"));
    QCOMPARE(connection->toolTip(0), QStringLiteral("alice@db.example:5432/gis"));
    QVERIFY(!connection->isExpanded());
}

void TestBrowser::addSqliteDatabaseAddsOnce()
{
    const QString path = mTempDir.filePath(QStringLiteral("browse.sqlite"));
    QFile file(path);
    QVERIFY(file.open(QIODevice::WriteOnly));
    file.write(QByteArrayLiteral("SQLite format 3\0"));
    file.close();

    BrowserDock dock(nullptr, mIni);
    auto *tree = dock.findChild<QTreeWidget *>(QStringLiteral("BrowserTree"));
    QVERIFY(tree);
    QTreeWidgetItem *root = findTopLevelItem(tree, QStringLiteral("SQLite"));
    QVERIFY(root);

    dock.addSqliteDatabase(path);
    QCOMPARE(root->childCount(), 1);
    QCOMPARE(root->child(0)->text(0),
             QDir::cleanPath(QFileInfo(path).absoluteFilePath()));

    BrowserSettings stored(mIni);
    QCOMPARE(stored.recentSqlitePaths().size(), 1);
    QCOMPARE(stored.recentSqlitePaths().first(),
             QDir::cleanPath(QFileInfo(path).absoluteFilePath()));

    dock.addSqliteDatabase(path);
    QCOMPARE(root->childCount(), 1);
}

void TestBrowser::addSqliteDatabaseRejectsMissingFile()
{
    BrowserDock dock(nullptr, mIni);
    QSignalSpy spy(&dock, &BrowserDock::errorOccurred);
    dock.addSqliteDatabase(mTempDir.filePath(QStringLiteral("missing.sqlite")));
    QCOMPARE(spy.count(), 1);
    QVERIFY(spy.first().at(0).toString().contains(QStringLiteral("不存在")));
}

QTEST_MAIN(TestBrowser)

#include "tst_browser.moc"
