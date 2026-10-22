// ============================================================================
// osmparser.cpp —— 工厂实现：按扩展名分发到具体解析器
// 所属：src/core/parser（osm_core 静态库）
//
// 作用：createForPath()：.osm → XmlOsmParser，.pbf → PbfOsmParser，
//       其余返回 nullptr（调用方提示"不支持的文件格式"）。
// 思路：扩展名取 QFileInfo::suffix()（.osm.pbf 的 suffix 也是 "pbf"）；
//       新增格式只需在这里加一个分支，调用方零改动。
// 调用：被 CLI / ParseWorker / ExportWorker 经 osmparser.h 间接调用。
// ============================================================================

#include "io/parser/osmparser.h"
#include "io/parser/xmlparser.h"
#include "io/parser/pbf/osmpbfparser.h"

#include <QFileInfo>

namespace osm {

std::unique_ptr<OsmParser> OsmParser::createForPath(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("osm"))
        return std::make_unique<XmlOsmParser>();
    // [改动] 新增：支持 .pbf / .osm.pbf 二进制格式（PBF 解析器，加分项）
    if (suffix == QLatin1String("pbf"))
        return std::make_unique<PbfOsmParser>();
    return nullptr;
}

} // namespace osm
