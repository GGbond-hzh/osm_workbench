// ============================================================================
// tst_userexperience.cpp —— 作业4 用户体验相关单元测试
// 所属：tests
//
// 作用：校验快捷键无冲突、手册内容与导出、功能参考覆盖范围、主题三模式持久化，
//       以及手册/快捷键对话框能离屏构建。
// 思路：不启动主窗口，只编译界面层的独立模块；手册资源通过 qrc 一并编入。
// 调用：ctest -R tst_userexperience。
// ============================================================================

#include "ui/dialogs/shortcutsdialog.h"
#include "ui/dialogs/usermanualdialog.h"
#include "ui/featurecatalog.h"
#include "ui/shortcutregistry.h"
#include "ui/theme.h"
#include "ui/thememanager.h"
#include "ui/usermanual.h"

#include <QFile>
#include <QLabel>
#include <QLineEdit>
#include <QTemporaryDir>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QtTest>

using namespace app;

class TstUserExperience : public QObject
{
    Q_OBJECT
private slots:
    void shortcutsHaveNoDuplicates();
    void shortcutsCoverPrimaryWorkflow();
    void manualHasCuratedChapters();
    void manualFeatureReferenceUsesCatalog();
    void manualExportWritesAllFiles();
    void themeModeStringsRoundTrip();
    void themeSystemResolvesToConcretePalette();
    void manualDialogBuildsAndSearches();
    void shortcutsDialogFilters();
};

void TstUserExperience::shortcutsHaveNoDuplicates()
{
    const QStringList duplicates = duplicateCatalogShortcuts();
    QVERIFY2(duplicates.isEmpty(), qPrintable(duplicates.join(QStringLiteral("; "))));
}

void TstUserExperience::shortcutsCoverPrimaryWorkflow()
{
    QStringList ids;
    const auto entries = shortcutEntries();
    for (const ShortcutEntry &entry : entries)
        ids.append(entry.id);

    const QStringList required = {
        QStringLiteral("file.open"), QStringLiteral("file.parse"),
        QStringLiteral("file.export.choose"), QStringLiteral("view.zoomfit"),
        QStringLiteral("view.theme.toggle"), QStringLiteral("view.resetlayout"),
        QStringLiteral("help.manual"), QStringLiteral("help.shortcuts"),
    };
    for (const QString &id : required)
        QVERIFY2(ids.contains(id), qPrintable(id));

    // 画布手势必须出现在清单里，否则“快捷键一览”会漏掉鼠标操作
    bool hasGesture = false;
    for (const ShortcutEntry &entry : entries)
        hasGesture = hasGesture || entry.group == QStringLiteral("画布手势");
    QVERIFY(hasGesture);
}

void TstUserExperience::manualHasCuratedChapters()
{
    const QString source = UserManual::sourceMarkdown();
    QVERIFY(source.contains(QStringLiteral("快速开始")));
    QVERIFY(source.contains(QStringLiteral("快捷键")));
    QVERIFY(source.contains(QStringLiteral("错误提示")));

    const auto chapters = UserManual::chapters();
    QVERIFY2(chapters.size() >= 15, qPrintable(QString::number(chapters.size())));
    for (const ManualChapter &chapter : chapters) {
        QVERIFY(!chapter.title.isEmpty());
        QVERIFY(!chapter.markdown.trimmed().isEmpty());
    }
}

void TstUserExperience::manualFeatureReferenceUsesCatalog()
{
    const QString reference = UserManual::featureReferenceMarkdown();
    QVERIFY(reference.contains(QStringLiteral("功能参考")));
    const auto *batch = FeatureCatalog::find(QStringLiteral("job4.batch.process"));
    QVERIFY(batch);
    QVERIFY2(reference.contains(batch->title), qPrintable(batch->title));
    QVERIFY(reference.contains(FeatureCatalog::statusText(FeatureStatus::Implemented)));
}

void TstUserExperience::manualExportWritesAllFiles()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const ManualExportResult result = UserManual::exportTo(dir.path());
    QVERIFY2(result.ok(), qPrintable(result.error));
    QCOMPARE(result.files.size(), 4);

    const QString markdownPath = dir.filePath(QStringLiteral("用户手册.md"));
    const QString htmlPath = dir.filePath(QStringLiteral("用户手册.html"));
    const QString docPath = dir.filePath(QStringLiteral("用户手册.doc"));
    const QString csvPath = dir.filePath(QStringLiteral("功能清单.csv"));

    QFile markdown(markdownPath);
    QVERIFY(markdown.open(QIODevice::ReadOnly));
    const QByteArray markdownBytes = markdown.readAll();
    QVERIFY(markdownBytes.startsWith("\xEF\xBB\xBF"));
    const QString markdownText = QString::fromUtf8(markdownBytes);
    QVERIFY(markdownText.contains(QStringLiteral("功能参考")));
    QVERIFY(markdownText.contains(QStringLiteral("images/guide.png")));
    QVERIFY(QFile::exists(dir.filePath(QStringLiteral("images/guide.png"))));
    QVERIFY(QFile::exists(dir.filePath(QStringLiteral("images/theme-dark.png"))));

    QFile html(htmlPath);
    QVERIFY(html.open(QIODevice::ReadOnly));
    const QString htmlText = QString::fromUtf8(html.readAll());
    QVERIFY(htmlText.contains(QStringLiteral("<html"), Qt::CaseInsensitive));
    QVERIFY(htmlText.contains(QStringLiteral("charset"), Qt::CaseInsensitive));
    QVERIFY(htmlText.contains(QStringLiteral("images/guide.png")));

    QFile doc(docPath);
    QVERIFY(doc.open(QIODevice::ReadOnly));
    QVERIFY(doc.size() > 1024);

    QFile csv(csvPath);
    QVERIFY(csv.open(QIODevice::ReadOnly));
    const QByteArray csvBytes = csv.readAll();
    // QString::fromUtf8 会吞掉 BOM，检查原始字节才是“Excel 能识别”的口径
    QVERIFY(csvBytes.startsWith("\xEF\xBB\xBF"));
    const QString csvText = QString::fromUtf8(csvBytes);
    QVERIFY(csvText.contains(QStringLiteral("作业,功能,快捷键,状态,说明")));
    const auto *batch = FeatureCatalog::find(QStringLiteral("job4.batch.process"));
    QVERIFY(batch);
    QVERIFY(csvText.contains(batch->title));
}

void TstUserExperience::themeModeStringsRoundTrip()
{
    QCOMPARE(themeModeToString(ThemeMode::System), QStringLiteral("system"));
    QCOMPARE(themeModeToString(ThemeMode::Light), QStringLiteral("light"));
    QCOMPARE(themeModeToString(ThemeMode::Dark), QStringLiteral("dark"));
    QCOMPARE(themeModeFromString(QStringLiteral("system")), ThemeMode::System);
    QCOMPARE(themeModeFromString(QStringLiteral("LIGHT")), ThemeMode::Light);
    QCOMPARE(themeModeFromString(QStringLiteral("bogus"), ThemeMode::Light), ThemeMode::Light);
}

void TstUserExperience::themeSystemResolvesToConcretePalette()
{
    ThemeManager &manager = ThemeManager::instance();
    manager.setMode(ThemeMode::System);
    QCOMPARE(manager.mode(), ThemeMode::System);
    QVERIFY(manager.effectiveMode() == ThemeMode::Light
            || manager.effectiveMode() == ThemeMode::Dark);
    QVERIFY(manager.theme().accent.isValid());

    manager.setMode(ThemeMode::Light);
    QCOMPARE(manager.effectiveMode(), ThemeMode::Light);
    manager.setMode(ThemeMode::Dark);
    QCOMPARE(manager.effectiveMode(), ThemeMode::Dark);
    manager.setMode(ThemeMode::Light);
}

void TstUserExperience::manualDialogBuildsAndSearches()
{
    UserManualDialog dialog;
    auto *toc = dialog.findChild<QTreeWidget *>(QStringLiteral("ManualToc"));
    auto *view = dialog.findChild<QTextBrowser *>(QStringLiteral("ManualView"));
    auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("ManualSearch"));
    auto *state = dialog.findChild<QLabel *>(QStringLiteral("ManualSearchState"));
    QVERIFY(toc);
    QVERIFY(view);
    QVERIFY(search);
    QVERIFY(state);
    QCOMPARE(toc->topLevelItemCount(), UserManual::chapters().size());
    QVERIFY(!view->toPlainText().isEmpty());

    search->setText(QStringLiteral("导出"));
    QTest::keyClick(search, Qt::Key_Return);
    QVERIFY(!state->text().isEmpty());
}

void TstUserExperience::shortcutsDialogFilters()
{
    ShortcutsDialog dialog;
    auto *search = dialog.findChild<QLineEdit *>(QStringLiteral("ShortcutSearch"));
    auto *tree = dialog.findChild<QTreeWidget *>(QStringLiteral("ShortcutTree"));
    QVERIFY(search);
    QVERIFY(tree);
    QVERIFY(tree->topLevelItemCount() > 0);

    search->setText(QStringLiteral("导出"));
    int visible = 0;
    for (int i = 0; i < tree->topLevelItemCount(); ++i) {
        auto *group = tree->topLevelItem(i);
        if (group->isHidden())
            continue;
        for (int j = 0; j < group->childCount(); ++j)
            if (!group->child(j)->isHidden())
                ++visible;
    }
    QVERIFY(visible > 0);
}

QTEST_MAIN(TstUserExperience)
#include "tst_userexperience.moc"
