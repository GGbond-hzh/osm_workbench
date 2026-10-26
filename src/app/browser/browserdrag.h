#pragma once

#include <QString>

QT_BEGIN_NAMESPACE
class QMimeData;
QT_END_NAMESPACE

namespace app {

inline constexpr char kBrowserFileMimeType[] =
    "application/x-osm-workbench-browser-file";

// 规范化路径（绝对、cleanPath、正斜杠），UTF-8 编码；空路径返回 nullptr。
QMimeData *createBrowserFileMimeData(const QString &path);

// 没有该格式、载荷为空或不是合法 UTF-8 时返回空字符串。
QString browserFileFromMimeData(const QMimeData *mime);

} // namespace app
