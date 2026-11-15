// ============================================================================
// labelmodel.h —— 地图标注的静态模型（候选抽取）
// 所属：src/app（GUI 渲染管线）
//
// 作用：定义「一个可显示的要素名称」——类别、优先级、最小缩放级别、锚点与
//       原始几何的引用；并提供 buildLabels()，在 prepareMapScene 阶段把所有
//       候选一次性抽出来，挂到 MapScene 上。
// 思路：标注是显示层概念，不进 core。候选只保存 featureIndex 而非 QPainterPath，
//       因为 MapScene 可能有百万级路径，复制一份内存翻倍；场景构建后几何不再
//       变动，按下标引用是安全的。
//       与 MapFeature::Style 分开定义 LabelClass，是因为绘制只需要知道「是不是
//       道路」，而标注还要区分道路等级、place 层级和 POI——两者的变化节奏不同。
// 调用：mapscene.cpp 的 buildMapScene → prepareMapScene → buildLabels；
//       labelplacer 按 labelCells 查询候选。
// ============================================================================

#pragma once

#include <QPointF>
#include <QRectF>
#include <QString>
#include <QVector>
#include <atomic>

namespace app {

struct MapScene;

// 标注类别：决定字号、颜色、最小缩放级别与优先级。
enum class LabelClass : quint8 {
    City,
    Town,
    Suburb,
    MajorRoad,
    MinorRoad,
    Water,
    Waterway,
    Land,
    Building,
    Poi,
    Count
};

struct LabelCandidate {
    enum Kind : quint8 { Point, Line, Area };

    qint64 featureId = 0;
    quint8 layer = 0;    // 0=节点 1=way 2=relation
    Kind kind = Point;
    LabelClass cls = LabelClass::Poi;
    quint8 minZoom = 0;
    qint16 rank = 0;
    // 指向 MapScene::features（way/relation）或 MapScene::points（node）的下标。
    // 几何按引用取用，不复制 QPainterPath。
    int source = -1;
    // 面：内部点（pole of inaccessibility）；点：节点坐标；线：路径中点，
    // 帧内会按屏幕几何重新求解。
    QPointF anchor;
    QRectF bounds;   // lon/lat 包围盒，视口粗筛用
    QString text;
};

// 类别 → 基础优先级与最小缩放级别。加载时写入候选，帧内按像素尺度修正。
int labelRank(LabelClass cls);
int labelMinZoom(LabelClass cls);

// 抽取候选、计算面要素内部点、填充 MapScene::labelCells / labelLarge。
// 必须在 MapScene 的几何与网格索引就绪后调用（prepareMapScene 末尾）。
// 返回 false 表示被取消。
bool buildLabels(MapScene &scene, std::atomic_bool *cancel = nullptr);

} // namespace app

Q_DECLARE_TYPEINFO(app::LabelCandidate, Q_RELOCATABLE_TYPE);
