// ============================================================================
// usermanual.cpp —— 用户手册解析、功能参考生成与导出
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：实现 usermanual.h 声明的全部能力。
// 思路：章节按 Markdown 二级标题（"## "）切分；功能参考直接遍历
//       FeatureCatalog，按作业分组输出 Markdown 表格。导出时 Markdown 原样
//       写出，HTML 交给 QTextDocument 的 Markdown 解析器，Word 版写成带
//       UTF-8 声明的 HTML（.doc，Word 可直接打开）。所有写文件都用 QSaveFile，
//       避免半截文档。
// 调用：UserManualDialog 与 MainWindow::actGenerateManual()。
// ============================================================================

#include "usermanual.h"

#include "featurecatalog.h"

#include <QDir>
#include <QFile>
#include <QSaveFile>
#include <QTextDocument>
#include <QUrl>

namespace {

QString escapeTableCell(QString text)
{
    text.replace(QLatin1Char('|'), QStringLiteral("\\|"));
    text.replace(QLatin1Char('\n'), QLatin1Char(' '));
    return text.trimmed();
}

QString shortcutText(const QKeySequence &key)
{
    return key.isEmpty() ? QStringLiteral("—")
                         : key.toString(QKeySequence::NativeText);
}

QString csvField(QString text)
{
    text.replace(QLatin1String("\""), QLatin1String("\"\""));
    return QStringLiteral("\"%1\"").arg(text);
}

bool writeFile(const QString &path, const QByteArray &data, QString *error)
{
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        *error = QStringLiteral("%1：%2").arg(path, file.errorString());
        return false;
    }
    if (file.write(data) != data.size() || !file.commit()) {
        *error = QStringLiteral("%1：%2").arg(path, file.errorString());
        return false;
    }
    return true;
}

} // namespace

namespace app {

QString UserManual::sourceMarkdown()
{
    QFile file(QStringLiteral(":/docs/user-manual.md"));
    if (file.open(QIODevice::ReadOnly)) {
        const QString text = QString::fromUtf8(file.readAll());
        if (!text.trimmed().isEmpty())
            return text;
    }

    // 资源缺失时的兜底：查看器仍然能打开，并明确告知用户手册正文不可用
    return QStringLiteral(
        "# OSM Workbench 用户手册\n\n"
        "## 1. 快速开始\n\n"
        "本次构建未包含用户手册正文（资源 :/docs/user-manual.md 缺失）。\n\n"
        "基本流程：打开 OSM 文件 → 等待解析 → 查看右侧概览/检查结果 → "
        "需要时编辑或清洗 → 导出左侧勾选的文件图层。\n\n"
        "重新构建程序通常可以恢复完整手册；也可以从仓库 docs/user-manual.md "
        "直接阅读。\n");
}

QVector<ManualChapter> UserManual::parseChapters(const QString &markdown)
{
    QVector<ManualChapter> result;
    const QStringList lines = markdown.split(QLatin1Char('\n'));
    QString currentTitle;
    QStringList currentBody;

    auto flush = [&] {
        if (currentTitle.isEmpty())
            return;
        ManualChapter chapter;
        chapter.id = QStringLiteral("chapter-%1").arg(result.size() + 1);
        chapter.title = currentTitle;
        chapter.markdown = currentBody.join(QLatin1Char('\n')).trimmed();
        if (!chapter.markdown.isEmpty())
            result.append(chapter);
        currentTitle.clear();
        currentBody.clear();
    };

    for (const QString &line : lines) {
        if (line.startsWith(QStringLiteral("## "))) {
            flush();
            currentTitle = line.mid(3).trimmed();
            currentBody.append(line);
            continue;
        }
        if (!currentTitle.isEmpty())
            currentBody.append(line);
    }
    flush();
    return result;
}

QVector<ManualChapter> UserManual::curatedChapters()
{
    return parseChapters(sourceMarkdown());
}

QString UserManual::featureReferenceMarkdown()
{
    QString out;
    out += QStringLiteral("## 17. 功能参考（自动生成）\n\n");
    out += QStringLiteral(
        "本章由程序的功能目录实时生成，列出当前版本全部功能、快捷键、实现状态与"
        "一句话说明。菜单中标注“规划中”的功能点击后会显示算法规划，"
        "这属于路线图入口，不是故障。\n\n");

    const QVector<FeatureJob> jobs = FeatureCatalog::jobs();
    for (FeatureJob job : jobs) {
        const auto specs = FeatureCatalog::byJob(job);
        if (specs.isEmpty())
            continue;
        out += QStringLiteral("### %1\n\n").arg(FeatureCatalog::jobTitle(job));
        out += QStringLiteral("| 功能 | 快捷键 | 状态 | 说明 |\n");
        out += QStringLiteral("|------|--------|------|------|\n");
        for (const FeatureSpec *spec : specs) {
            if (!spec)
                continue;
            out += QStringLiteral("| %1 | `%2` | %3 | %4 |\n")
                       .arg(escapeTableCell(spec->title),
                            escapeTableCell(shortcutText(spec->shortcut)),
                            FeatureCatalog::statusText(spec->status),
                            escapeTableCell(spec->summary));
        }
        out += QLatin1Char('\n');
    }
    return out;
}

QString UserManual::fullMarkdown()
{
    QString text = sourceMarkdown().trimmed();
    if (!text.endsWith(QLatin1Char('\n')))
        text += QLatin1Char('\n');
    text += QLatin1Char('\n');
    text += featureReferenceMarkdown();
    return text;
}

QVector<ManualChapter> UserManual::chapters()
{
    QVector<ManualChapter> result = curatedChapters();
    if (result.isEmpty()) {
        result = parseChapters(sourceMarkdown());
    }

    ManualChapter generated;
    generated.id = QStringLiteral("chapter-%1").arg(result.size() + 1);
    generated.title = QStringLiteral("17. 功能参考（自动生成）");
    generated.markdown = featureReferenceMarkdown();
    result.append(generated);
    return result;
}

QString UserManual::markdownToHtml(const QString &markdown)
{
    QTextDocument document;
    // 手册中的截图用相对路径 images/…；指定基准 URL 后 QTextDocument 能从
    // qrc:/docs/images/ 加载。导出的 HTML 仍保留相对路径，由同目录 images/
    // 提供图片。
    document.setBaseUrl(QUrl(QStringLiteral("qrc:/docs/")));
    document.setMarkdown(markdown);
    return document.toHtml();
}

ManualExportResult UserManual::exportTo(const QString &directory)
{
    ManualExportResult result;
    QDir dir(directory);
    if (!dir.exists()) {
        result.error = QStringLiteral("输出目录不存在：%1").arg(directory);
        return result;
    }

    // 截图随手册一起导出，HTML/Word 里的 images/… 相对路径才有效
    const QStringList imageNames = {
        QStringLiteral("guide.png"), QStringLiteral("main-window.png"),
        QStringLiteral("manual-viewer.png"), QStringLiteral("theme-dark.png")
    };
    if (!dir.mkpath(QStringLiteral("images"))) {
        result.error = QStringLiteral("无法创建截图目录：%1").arg(dir.filePath(QStringLiteral("images")));
        return result;
    }
    const QDir imageDir(dir.filePath(QStringLiteral("images")));
    for (const QString &name : imageNames) {
        QFile source(QStringLiteral(":/docs/images/%1").arg(name));
        if (!source.open(QIODevice::ReadOnly)) {
            result.error = QStringLiteral("内置截图缺失：%1").arg(name);
            return result;
        }
        if (!writeFile(imageDir.filePath(name), source.readAll(), &result.error))
            return result;
    }

    const QString markdown = fullMarkdown();
    // QTextDocument::toHtml() 已经返回完整 HTML 文档；只补一个 charset 声明，
    // 不能再套一层 <html>，否则部分浏览器/Word 会按错误编码解析。
    QString htmlDocument = markdownToHtml(markdown);
    if (!htmlDocument.contains(QLatin1String("charset"), Qt::CaseInsensitive)) {
        htmlDocument.replace(QLatin1String("<head>"),
                             QStringLiteral("<head><meta charset=\"utf-8\">"),
                             Qt::CaseInsensitive);
    }

    struct Item
    {
        QString name;
        QByteArray data;
    };
    // UTF-8 BOM：Excel/记事本打开中文 Markdown、CSV 不会乱码
    const QString bom(QChar(0xFEFF));
    const QVector<Item> items = {
        { QStringLiteral("用户手册.md"), (bom + markdown).toUtf8() },
        { QStringLiteral("用户手册.html"), htmlDocument.toUtf8() },
        { QStringLiteral("用户手册.doc"), htmlDocument.toUtf8() },
    };
    for (const Item &item : items) {
        const QString path = dir.filePath(item.name);
        if (!writeFile(path, item.data, &result.error))
            return result;
        result.files.append(path);
    }

    // 功能清单 CSV：方便在 Excel 里筛选“规划中/已实现”和快捷键
    QString csv = bom;
    csv += QStringLiteral("作业,功能,快捷键,状态,说明\n");
    for (FeatureJob job : FeatureCatalog::jobs()) {
        for (const FeatureSpec *spec : FeatureCatalog::byJob(job)) {
            if (!spec)
                continue;
            csv += QStringList{ csvField(FeatureCatalog::jobTitle(job)),
                                csvField(spec->title),
                                csvField(shortcutText(spec->shortcut)),
                                csvField(FeatureCatalog::statusText(spec->status)),
                                csvField(spec->summary) }
                       .join(QLatin1Char(','))
                 + QStringLiteral("\n");
        }
    }
    const QString csvPath = dir.filePath(QStringLiteral("功能清单.csv"));
    if (!writeFile(csvPath, csv.toUtf8(), &result.error))
        return result;
    result.files.append(csvPath);
    return result;
}

} // namespace app
