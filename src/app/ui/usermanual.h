// ============================================================================
// usermanual.h —— 用户手册内容源与导出
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：把 docs/user-manual.md（编译进 Qt 资源 :/docs/user-manual.md）解析成
//       按章节目录；在手册末尾追加由 FeatureCatalog 自动生成的功能参考；
//       提供 Markdown → HTML 转换与“生成用户手册”所需的文件写出。
// 思路：正文只维护一份 Markdown。应用内查看、导出 Markdown、导出 HTML/Word
//       都从同一份内容生成；功能参考实时读取功能目录，程序新增功能后手册不会
//       脱节。资源缺失时退化为一条最小章节，保证查看器仍能打开。
// 调用：UserManualDialog（F1）与 MainWindow 的「生成用户手册…」。
// ============================================================================

#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

namespace app {

struct ManualChapter
{
    QString id;       // 稳定锚点，如 chapter-1
    QString title;    // 显示标题（含序号）
    QString markdown; // 本章 Markdown（含 "## " 标题行）
};

struct ManualExportResult
{
    QStringList files; // 实际写出的绝对路径
    QString error;     // 为空表示成功
    bool ok() const { return error.isEmpty(); }
};

class UserManual
{
public:
    // 资源中的原始 Markdown；资源缺失时返回内置的最小可用内容
    static QString sourceMarkdown();
    // 目录章节：手写章节 + 自动生成的功能参考
    static QVector<ManualChapter> chapters();
    // 只含手写章节（不含功能参考）
    static QVector<ManualChapter> curatedChapters();
    // 自动生成的功能参考（Markdown 表格，按作业分组）
    static QString featureReferenceMarkdown();
    // 完整手册正文（手写 + 功能参考）
    static QString fullMarkdown();
    // 用 QTextDocument 的 Markdown 解析器转成 HTML
    static QString markdownToHtml(const QString &markdown);

    // 在 directory 下写 用户手册.md/.html/.doc 与 功能清单.csv
    static ManualExportResult exportTo(const QString &directory);

private:
    static QVector<ManualChapter> parseChapters(const QString &markdown);
};

} // namespace app
