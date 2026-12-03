// ============================================================================
// labelplacer.h —— 地图标注的帧内放置与绘制
// 所属：src/app
//
// 作用：给定一批 MapScene 与相机变换，把标注按优先级贪心摆到屏幕上并画出来；
//       同时把落位结果（PlacedLabel）交给调用方，供主线程做点击拾取。
// 思路：分两阶段。addScene 只做「筛 + 评分」，几何布局推迟到 solve，因为
//       沿线标注要把世界坐标路径映射到屏幕再采样，代价远高于一次评分——
//       先排序再布局，可以把每帧的路径变换数量从「视口内全部候选」压到
//       「实际尝试放置的那几百个」。
//       放置用屏幕空间网格做碰撞，贪心不通求全局最优（地图标注的最优解是
//       NP-hard 的 maximum independent set，工业实现都用贪心 + 优先级）。
// 调用：maprenderer.cpp 的 renderMapFrame 末尾（所有图层绘制完成后）。
// ============================================================================

#pragma once

#include "labelmodel.h"

#include <QFont>
#include <QFontMetrics>
#include <QPainter>
#include <QSize>
#include <QTransform>
#include <QVector>
#include <functional>

namespace app {

struct MapScene;
struct MapFeature;

struct LabelPlacementOptions {
    bool enabled = true;
    int maxLabels = 200;
    // 用户偏好倍率（设置项）。默认 1.0，动态字号在此基础上再乘。
    double fontScale = 1.0;
    // 字号随缩放级别与要素密度自适应。关掉后所有级别都用 StyleSpec 的基准字号，
    // 只在做回归对比时有用。
    bool dynamicSize = true;
};

// 一个已经落位的标注。只带屏幕几何与文字，不带 QPainterPath，
// 因此可以低成本地随 MapRenderFrame 回传主线程。
struct PlacedLabel {
    qint64 featureId = 0;
    quint8 layer = 0;
    quint8 style = 0;   // LabelClass
    QString text;
    QRectF rect;        // 轴对齐碰撞框（逻辑像素）
    QPointF anchor;
    qreal angle = 0;    // 沿线时的基线角；水平放置为 0
    // 沿线逐字排布：每字的基线起点与旋转角。水平放置时为空。
    QVector<QPointF> glyphs;
    QVector<qreal> glyphAngles;
};

class LabelPlacer {
public:
    LabelPlacer(const QSize &viewport, double devicePixelRatio, const QTransform &transform,
                const LabelPlacementOptions &options, bool dark,
                std::function<bool()> cancelled = {});

    // 收集一个图层（或独立场景）的可见候选。多图层共用同一个 placer，
    // 才能做到跨图层统一排序、互不压盖。
    void addScene(const MapScene &scene, int layers);

    QVector<PlacedLabel> solve();
    void draw(QPainter &painter, const QVector<PlacedLabel> &placed) const;

    qsizetype candidateCount() const { return m_seen; }
    // 当前帧实际采用的缩放倍率（字号 = 基准字号 × 该倍率）。
    double sizeScale() const { return m_sizeScale; }
    // 某类标注最终的光栅字号（逻辑像素），供测试与诊断。
    int fontPixelSize(LabelClass cls) const;

private:
    struct Slot {
        QRectF box;
        QPointF origin;   // 水平放置时的基线左端
        qreal angle = 0;
        QVector<QPointF> glyphs;
        QVector<qreal> glyphAngles;
    };

    struct Entry {
        const LabelCandidate *candidate = nullptr;
        const MapFeature *feature = nullptr;
        LabelClass cls = LabelClass::Poi;
        QPointF anchor;
        qreal textWidth = 0;
        qreal textHeight = 0;
        double score = 0;
    };

    double zoomSizeScale() const;
    double densitySizeScale() const;
    void buildFonts();
    void measure();

    void buildLineSlots(const Entry &entry, QVector<Slot> &out) const;
    void buildPointSlots(const Entry &entry, QVector<Slot> &out) const;

    QSize m_viewport;
    double m_dpr = 1.0;
    QTransform m_transform;
    LabelPlacementOptions m_options;
    bool m_dark = false;
    std::function<bool()> m_cancelled;
    // 等价 OSM 缩放级别，由屏幕尺度换算而来。不能用画布的 zoom 倍数：
    // 那是「相对全图适配」的放大倍数，同一个倍数在 3km 城区和 400km 省域
    // 意味着完全不同的比例尺，拿它跟 minZoom 比会在小范围文件上满屏 POI。
    double m_lod = 0;
    double m_sizeScale = 1.0;
    qsizetype m_seen = 0;
    QVector<Entry> m_entries;
    QVector<QFont> m_fonts;
    QVector<QFontMetrics> m_metrics;
    QVector<qreal> m_halos;
};

} // namespace app

Q_DECLARE_TYPEINFO(app::PlacedLabel, Q_RELOCATABLE_TYPE);
