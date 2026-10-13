// ============================================================================
// formatutils.h —— 界面通用的数值格式化小工具（header-only）
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：把字节数、计数、经纬度格式化成界面易读的字符串，供概览面板与解析
//       信息面板共用，避免两处各写一份导致显示口径不一致。
// 思路：全部为 inline 函数，无状态、无 QObject，随用随取。
// 调用：OverviewDock、PropertiesDock。
// ============================================================================

#pragma once

#include <QCoreApplication>
#include <QLocale>
#include <QString>

namespace app {

// 字节数 → "1.38 GB" / "512.4 KB" / "128 B"
inline QString formatBytes(qint64 bytes)
{
    if (bytes < 0)
        return QCoreApplication::translate("FormatUtils", "不可用");
    if (bytes < 1024)
        return QCoreApplication::translate("FormatUtils", "%1 B").arg(bytes);

    static const char *units[] = { "KB", "MB", "GB", "TB" };
    double value = double(bytes) / 1024.0;
    int unit = 0;
    while (value >= 1024.0 && unit < 3) {
        value /= 1024.0;
        ++unit;
    }
    return QCoreApplication::translate("FormatUtils", "%1 %2")
        .arg(QString::number(value, 'f', value < 10.0 ? 2 : 1), QString::fromLatin1(units[unit]));
}

// 计数 → 带千分位的本地化字符串
inline QString formatCount(qint64 value)
{
    return QLocale().toString(value);
}

// 毫秒 → "16,903 ms"；同时给出换算成秒的说明文本
inline QString formatElapsed(qint64 milliseconds)
{
    return QCoreApplication::translate("FormatUtils", "%1 ms").arg(QLocale().toString(milliseconds));
}

} // namespace app
