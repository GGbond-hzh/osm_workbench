// ============================================================================
// core/io/provider/DataProviderCatalog.h —— 只读目录发现接口
//
// 职责：按数据源 URI 枚举可打开的空间层（一个“表 + 几何列”一项），供 Browser
//       等界面展示；不读取要素、不统计要素数、不执行任何写操作。
// 设计：Catalog 与 DataProvider 分离，GUI 不写数据库方言 SQL；工厂创建时只
//       校验/保存参数，真正连接与查询在 listLayers() 中完成。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include "data/geometry/CoordinateReferenceSystem.h"
#include "data/geometry/WkbType.h"

#include <QtCore/qmetatype.h>
#include <QtCore/qstring.h>
#include <QtCore/qvector.h>

namespace core {

struct DataProviderLayerInfo
{
    QString schema;            ///< PostgreSQL schema；SQLite 为空
    QString name;              ///< 表名
    QString geometryColumn;    ///< 几何列名
    QString keyColumn;         ///< 整数主键/单列整数唯一索引；空表示不可打开
    WkbType wkbType = WkbType::Unknown;
    CoordinateReferenceSystem crs;
    QString issue;             ///< 非空表示该层无法由 Provider 打开的原因
    /**
     * 是否空间表（含几何列）。false 表示普通属性表：它可以出现在 Browser 里
     * 供用户识别数据库内容、执行 SQL，但不能作为图层打开。
     * 缺省 true 保持既有调用点的语义不变。
     */
    bool spatial = true;
};

class OSM_CORE_EXPORT DataProviderCatalog
{
public:
    virtual ~DataProviderCatalog() = default;

    /**
     * 枚举所有可浏览空间层。
     * @param layers 输出列表；成功时替换内容，失败时清空。
     * @param error 失败原因；成功时清空。
     * @return 是否成功读取目录（单个图层 issue 不影响返回值）。
     */
    virtual bool listLayers(QVector<DataProviderLayerInfo> *layers, QString *error) = 0;
};

} // namespace core

Q_DECLARE_METATYPE(core::DataProviderLayerInfo)
Q_DECLARE_METATYPE(QVector<core::DataProviderLayerInfo>)
