// ============================================================================
// shortcutregistry.cpp —— 快捷键分组与冲突检查实现
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：遍历 FeatureCatalog 生成 ShortcutEntry，并追加画布手势。
// 思路：按 id 前缀分组，顺序固定，保证对话框每次都一样；重复检查用
//       QKeySequence::PortableText 归一化，避免本地化文本差异导致漏报。
// 调用：ShortcutsDialog / MainWindow / 测试。
// ============================================================================

#include "shortcutregistry.h"

#include "featurecatalog.h"

#include <QHash>
#include <QKeySequence>

namespace {

QString groupForId(const QString &id)
{
    if (id.startsWith(QLatin1String("file.")))
        return QStringLiteral("文件");
    if (id.startsWith(QLatin1String("edit.")) || id.startsWith(QLatin1String("tool.node"))
        || id.startsWith(QLatin1String("tool.road")) || id.startsWith(QLatin1String("tool.area")))
        return QStringLiteral("编辑");
    if (id.startsWith(QLatin1String("view.")) || id.startsWith(QLatin1String("tool.")))
        return QStringLiteral("视图与地图");
    if (id.startsWith(QLatin1String("job")))
        return QStringLiteral("工具");
    if (id.startsWith(QLatin1String("help.")) || id.contains(QLatin1String("ux.guide"))
        || id.contains(QLatin1String("docs.manual")))
        return QStringLiteral("帮助");
    return QStringLiteral("其他");
}

} // namespace

namespace app {

QVector<ShortcutEntry> shortcutEntries()
{
    QVector<ShortcutEntry> entries;
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        if (spec.shortcut.isEmpty())
            continue;
        ShortcutEntry entry;
        entry.id = spec.id;
        entry.group = groupForId(spec.id);
        entry.action = spec.title;
        entry.keys = spec.shortcut.toString(QKeySequence::NativeText);
        entry.note = spec.summary;
        entry.available = spec.status == FeatureStatus::Implemented;
        entries.append(entry);
    }
    // 重做同时支持 Ctrl+Shift+Z，目录只存一个快捷键，这里补一行提示
    for (ShortcutEntry &entry : entries) {
        if (entry.id == QLatin1String("edit.redo"))
            entry.keys += QStringLiteral(" / Ctrl+Shift+Z");
    }

    const QVector<ShortcutEntry> gestures = {
        { {}, QStringLiteral("画布手势"), QStringLiteral("缩放地图"), QStringLiteral("滚轮"),
          QStringLiteral("以鼠标位置为中心放大或缩小"), true },
        { {}, QStringLiteral("画布手势"), QStringLiteral("平移地图"), QStringLiteral("中键拖动"),
          QStringLiteral("任何工具下按住鼠标中键拖动"), true },
        { {}, QStringLiteral("画布手势"), QStringLiteral("取消绘制 / 清除选择"), QStringLiteral("Esc"),
          QStringLiteral("结束当前操作，不提交绘制结果"), true },
        { {}, QStringLiteral("画布手势"), QStringLiteral("结束道路 / 区域绘制"), QStringLiteral("Enter"),
          QStringLiteral("完成折线或闭合区域并进入属性编辑"), true },
        { {}, QStringLiteral("画布手势"), QStringLiteral("上下文菜单"), QStringLiteral("右键"),
          QStringLiteral("画布与图层列表的右键菜单"), true },
        { {}, QStringLiteral("画布手势"), QStringLiteral("定位问题点"), QStringLiteral("双击"),
          QStringLiteral("双击检查结果中的一行，把画布移到该问题点"), true },
    };
    entries += gestures;
    return entries;
}

QStringList duplicateCatalogShortcuts()
{
    QHash<QString, QStringList> byKey;
    for (const FeatureSpec &spec : FeatureCatalog::all()) {
        if (spec.shortcut.isEmpty())
            continue;
        const QString key = spec.shortcut.toString(QKeySequence::PortableText);
        byKey[key].append(spec.id);
    }

    QStringList duplicates;
    for (auto it = byKey.constBegin(); it != byKey.constEnd(); ++it) {
        if (it.value().size() > 1)
            duplicates.append(QStringLiteral("%1：%2").arg(it.key(), it.value().join(QStringLiteral("、"))));
    }
    duplicates.sort();
    return duplicates;
}

} // namespace app
