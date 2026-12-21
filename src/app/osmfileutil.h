#pragma once

#include "data/osm/osmdata.h"

#include <QString>

namespace app {

// Creates a blank OSM XML file. By default an existing target is refused;
// pass overwrite=true only after an explicit user confirmation (UI save dialog).
bool writeBlankOsmFile(const QString &path, QString *error = nullptr, bool overwrite = false);

// 新建空白图层的初始编辑范围（WGS84）。保存在 QSettings 的
// view/editMinLon、view/editMaxLon、view/editMinLat、view/editMaxLat 中，
// 供画布在「已加载但没有任何要素」时建立经纬度换算（网格、缩放、定位、绘制）。
void saveDefaultEditBounds(const osm::Bounds &bounds);
// 读取已保存的初始范围；缺失或数值无效时返回 valid=false。
osm::Bounds loadDefaultEditBounds();

} // namespace app
