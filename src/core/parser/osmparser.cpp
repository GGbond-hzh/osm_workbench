#include "parser/osmparser.h"
#include "parser/xmlparser.h"
#include "parser/pbf/osmpbfparser.h"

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
