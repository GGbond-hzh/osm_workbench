#pragma once

#include <QString>

namespace app {

// 可被 OSM 解析器加载的源文件扩展名（大小写不敏感）。
// .xml 不在此列：OsmParser::createForPath() 没有对应实现。
bool isOsmMapFile(const QString &path);

// Browser 视为 SQLite 数据库的扩展名（大小写不敏感）。
bool isSqliteDatabaseFile(const QString &path);

} // namespace app
