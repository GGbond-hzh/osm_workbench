#include "parser/osmparser.h"
#include "parser/xmlparser.h"

#include <QFileInfo>

namespace osm {

std::unique_ptr<OsmParser> OsmParser::createForPath(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    if (suffix == QLatin1String("osm"))
        return std::make_unique<XmlOsmParser>();
    // .pbf 等格式暂不支持（PBF 解析器后置实现，走同一接口）
    return nullptr;
}

} // namespace osm
