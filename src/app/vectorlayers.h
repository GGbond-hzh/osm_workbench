// ============================================================================
// app/vectorlayers.h —— 把「数据库里的一张空间表」变成可渲染的 MapScene
//
// 职责：唯一把 DataProvider 的要素转换成 QPainterPath / 点集的地方。
// 设计：
//   - 输出仍是 MapScene（经纬度 + 路径），于是渲染、缩放、拾取、图层开关、
//     「缩放到图层」全部复用 OSM 的既有实现，不新增第二套渲染路径；
//   - 无 PROJ：只换算 EPSG:4326/4490（经纬度直通）与 EPSG:3857/900913
//     （Web 墨卡托反算），其余坐标系明确拒绝并给出原因，不做“看起来对”的
//     近似；
//   - 纯函数、可脱离界面单测：给定 SQLite 表即可断言点数/线数/范围。
// ============================================================================

#pragma once

#include "databasetable.h"
#include "mapscene.h"

#include "data/geometry/CoordinateReferenceSystem.h"
#include "data/geometry/WkbType.h"

#include <QtCore/qrect.h>
#include <QtCore/qvector.h>
#include <QtGui/qpainterpath.h>

#include <atomic>
#include <functional>
#include <memory>

namespace core { class DataProviderRegistry; class DataProvider; }

namespace app {

/** 单表导入要素上限：超过后截断，避免一张百万行表把内存吃干净。 */
inline constexpr qint64 kMaxImportedFeatures = 500000;

/** 一次导入的结果；error 非空即失败，warning 非空表示成功但有提示。 */
struct VectorLayerResult
{
    QString layerId;
    QString displayName;
    QString sourceText;
    QString crsAuthId;
    QString geometryTypeName;
    qint64 featureCount = 0;     ///< Provider 报告的要素数；未知为 -1
    qint64 importedCount = 0;    ///< 实际转换出的要素数
    qint64 skippedCount = 0;     ///< 几何为空或解码失败的要素数
    QString error;
    QString warning;
    std::shared_ptr<const MapScene> scene;
    /**
     * 本次导入用的连接密码（仅内存）：图层要留给插件重新读取时用，
     * 由 MainWindow 存进 VectorLayer::sessionPassword，不写工程文件。
     */
    QString sessionPassword;
    /**
     * 导入所用的表引用（密码已清空）。保存工程时需要它把「图层来自哪张表」
     * 写成配置；不带上就得反解析 sourceText，既脆弱又拿不到 schema/key。
     */
    DatabaseTable table;
    /**
     * 发起这次读取的请求号（BrowserDock 分配）。打开工程恢复多个图层时靠它
     * 把「回来的结果」和「队列里正在等的那一张表」对上，而不是靠顺序猜。
     */
    quint64 requestId = 0;

    bool ok() const { return error.isEmpty() && scene != nullptr; }
};

/** 该坐标系能否在不引入重投影库的前提下换算到经纬度。 */
bool isSupportedCrs(const core::CoordinateReferenceSystem &crs);
/** 支持列表的中文说明（警告框正文用）。 */
QString supportedCrsList();
/** 坐标系数值是否直通（经纬度）。 */
bool isGeographicCrs(const core::CoordinateReferenceSystem &crs);

/** 该几何类型能否导入（点/线/面及其 Multi/Collection）。 */
bool isSupportedGeometryType(core::WkbType type);

/** 空字符串表示可以导入；否则是给用户看的拒绝原因。 */
QString unsupportedTableReason(const DatabaseTable &table);

/** WKB 解码产物：点进 points，线与环进 lines/areas（坐标已换算）。 */
struct WkbDecodeResult
{
    QVector<QPointF> points;
    QPainterPath lines;
    QPainterPath areas;
    bool hasArea = false;
    bool hasLine = false;
    bool boundsValid = false;
    double minLon = 0.0;
    double minLat = 0.0;
    double maxLon = 0.0;
    double maxLat = 0.0;

    /** 已解码坐标的包围盒；没有任何坐标时返回空矩形。 */
    QRectF bounds() const;
};

/**
 * 解析一条 OGC/ISO WKB（忽略 Z/M 附加坐标与 EWKB 的 SRID 头）。
 * @param transform 可选坐标换算（输入图层 CRS，输出经度/纬度）；为空即直通。
 */
bool decodeWkbGeometry(const QByteArray &wkb, WkbDecodeResult *result, QString *error = nullptr,
                       const std::function<QPointF(QPointF)> &transform = {});

/** 已导入工作区的数据库图层：只读显示快照，不参与解析/编辑/导出。 */
struct VectorLayer
{
    QString id;                 ///< DatabaseTable::layerId()，重复导入时覆盖
    QString name;               ///< schema.table
    QString source;             ///< 不含密码的数据源说明
    QString crsAuthId;
    QString geometryType;
    qint64 featureCount = 0;
    bool visible = true;
    std::shared_ptr<const MapScene> scene;
    /**
     * 来源表（密码为空）：保存工程时据此写出连接参数，打开工程时据此重连。
     * 空 providerKey 表示来源不明（例如旧版本导入的图层），这类图层不会被
     * 写进工程文件——宁可少存，也不要存一条打不开的条目。
     */
    DatabaseTable sourceTable;
    /** 图层的符号系统；空表示内置默认样式（数据库图层默认按几何类型取默认观感）。 */
    LayerStylePtr style;
    /**
     * 由重投影生成的内存图层（对应 QGIS 的 Reproject Layer 结果）：
     * 目标坐标系下的完整数据 + 完整场景。只读，不参与编辑、拓扑与属性分析，
     * 也不写进工程文件（重开工程时应按需重新重投影）。
     */
    bool derived = false;
    bool navigation = false; ///< 从 .osmnav 读取的只读导航图层
    /** 派生自哪个文件图层：源图层移除时一并移除。 */
    QString sourceLayerId;
    /** 目标坐标数据（导出用）；数据库图层为空。 */
    std::shared_ptr<const osm::OsmData> data;
    /**
     * 本次会话里导入时用的连接密码：只存在内存，不写工程、不写日志。
     * 插件要在同一会话里重新读取这张表（空间分析等）才需要它；进程退出即消失。
     */
    QString sessionPassword;
};

/** 读入导航文件，保留文件内道路与 POI 的记录和属性。 */
VectorLayerResult buildNavigationLayer(const QString &path, std::atomic_bool *cancel,
                                       const std::function<void(double)> &progress);

 /** 读取整张表并构造场景；不做任何界面交互（失败原因写在 result.error）。
  *
  *  registry 由调用方注入（通常是 AppController 持有的那一份）。这里刻意不给
  *  默认值，也不回退到 DataProviderRegistry::instance()：全局单例在插件 DLL
  *  场景下会出现"插件注册了、主程序看不见"的分裂。 */
VectorLayerResult buildVectorLayer(const DatabaseTable &table,
                                   const core::DataProviderRegistry &registry,
                                   std::atomic_bool *cancel = nullptr);

/** 同上，但数据源由调用方给定（插件把自己的结果包装成 Provider 后走这里）。
 *  只做「读要素 → 建 MapScene」，不碰注册表，也不负责把图层加进工作区。 */
VectorLayerResult buildVectorLayerFromProvider(std::unique_ptr<core::DataProvider> provider,
                                               const QString &displayName,
                                               const QString &sourceText,
                                               const QString &layerId,
                                               std::atomic_bool *cancel = nullptr);

} // namespace app

Q_DECLARE_METATYPE(app::VectorLayerResult)
