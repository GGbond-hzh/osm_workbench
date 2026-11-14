// ============================================================================
// labelmodel.cpp —— 标注候选抽取、类别映射与面要素内部点
// 所属：src/app
//
// 作用：实现 buildLabels()：扫一遍 MapScene 的要素与带标签节点，按标签分类、
//       按回退链取名称、为面要素算内部点，最后写入标注网格索引。
// 思路：全部工作在加载阶段完成一次，渲染线程只做几何与碰撞。
//       面要素优先用包围盒中心（path.contains 命中率很高），未命中才跑
//       polylabel（Mapbox 的四叉细分 + 优先队列），避免为每个矩形建筑付迭代
//       代价。距离度量按 cos(lat) 缩放经度，否则高纬度地区的内部点会偏东。
// 调用：mapindex.cpp 的 prepareMapScene 末尾。
// ============================================================================

#include "labelmodel.h"
#include "mapscene.h"

#include <QPolygonF>
#include <QStringView>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <limits>
#include <queue>

namespace app {
namespace {

QStringView tagValue(const QVector<osm::Tag> &tags, const char *key)
{
    const QLatin1String wanted(key);
    for (const auto &tag : tags)
        if (tag.key == wanted)
            return QStringView(tag.value);
    return {};
}

bool same(QStringView value, const char *text)
{
    return value == QLatin1String(text);
}

bool meaningful(const QString &text)
{
    for (const QChar c : text)
        if (c.isLetterOrNumber())
            return true;
    return false;
}

QString labelText(const QVector<osm::Tag> &tags, LabelClass cls)
{
    const auto lookup = [&tags](const char *key) -> QString {
        const QLatin1String wanted(key);
        for (const auto &tag : tags) {
            if (tag.key != wanted)
                continue;
            const auto trimmed = tag.value.trimmed();
            return trimmed.size() <= 64 && meaningful(trimmed) ? trimmed : QString();
        }
        return {};
    };
    // name 在 OSM 惯例里是本地语言；中文数据常常 name 已是中文，name:zh 优先
    // 只是为了让「name 是藏文/英文、另有中文名」的要素也显示中文。
    for (const char *key : {"name:zh", "name", "name:en"}) {
        auto text = lookup(key);
        if (!text.isEmpty())
            return text;
    }
    // 编号只给道路用：建筑的 ref 是门牌，POI 的 ref 是内部编码，都不该当地名。
    if (cls == LabelClass::MajorRoad || cls == LabelClass::MinorRoad)
        return lookup("ref");
    return {};
}

LabelClass classify(const QVector<osm::Tag> &tags)
{
    const auto place = tagValue(tags, "place");
    if (!place.isEmpty()) {
        if (same(place, "city"))
            return LabelClass::City;
        if (same(place, "town") || same(place, "county") || same(place, "district")
            || same(place, "province") || same(place, "state"))
            return LabelClass::Town;
        return LabelClass::Suburb;
    }
    const auto highway = tagValue(tags, "highway");
    if (!highway.isEmpty()) {
        if (same(highway, "motorway") || same(highway, "trunk") || same(highway, "primary")
            || same(highway, "secondary") || highway.endsWith(QLatin1String("_link")))
            return LabelClass::MajorRoad;
        return LabelClass::MinorRoad;
    }
    const auto waterway = tagValue(tags, "waterway");
    if (!waterway.isEmpty())
        return same(waterway, "riverbank") ? LabelClass::Water : LabelClass::Waterway;
    if (same(tagValue(tags, "natural"), "water") || !tagValue(tags, "water").isEmpty())
        return LabelClass::Water;
    if (same(tagValue(tags, "railway"), "station") || same(tagValue(tags, "railway"), "halt"))
        return LabelClass::Poi;
    if (!tagValue(tags, "amenity").isEmpty() || !tagValue(tags, "shop").isEmpty()
        || !tagValue(tags, "tourism").isEmpty() || !tagValue(tags, "office").isEmpty()
        || !tagValue(tags, "healthcare").isEmpty())
        return LabelClass::Poi;
    if (!tagValue(tags, "leisure").isEmpty() || !tagValue(tags, "landuse").isEmpty()
        || !tagValue(tags, "natural").isEmpty())
        return LabelClass::Land;
    if (!tagValue(tags, "building").isEmpty() && !same(tagValue(tags, "building"), "no"))
        return LabelClass::Building;
    return LabelClass::Count;
}

double segmentDistanceSquared(const QPointF &p, const QPointF &a, const QPointF &b)
{
    double ax = a.x(), ay = a.y();
    const double dx = b.x() - ax, dy = b.y() - ay;
    if (dx != 0.0 || dy != 0.0) {
        const double t = ((p.x() - ax) * dx + (p.y() - ay) * dy) / (dx * dx + dy * dy);
        if (t > 1.0) {
            ax = b.x();
            ay = b.y();
        } else if (t > 0.0) {
            ax += dx * t;
            ay += dy * t;
        }
    }
    const double ex = p.x() - ax, ey = p.y() - ay;
    return ex * ex + ey * ey;
}

// 有符号距离：多边形内为正，外为负。判定用射线法，配合最近边距离。
double polygonDistance(const QPolygonF &ring, const QPointF &p)
{
    bool inside = false;
    double minimum = std::numeric_limits<double>::max();
    for (int i = 0, j = int(ring.size()) - 1; i < ring.size(); j = i++) {
        const auto a = ring[i];
        const auto b = ring[j];
        if ((a.y() > p.y()) != (b.y() > p.y())) {
            const double cross = (b.x() - a.x()) * (p.y() - a.y()) / (b.y() - a.y()) + a.x();
            if (p.x() < cross)
                inside = !inside;
        }
        minimum = std::min(minimum, segmentDistanceSquared(p, a, b));
    }
    return (inside ? 1.0 : -1.0) * std::sqrt(minimum);
}

struct Cell {
    double x = 0;
    double y = 0;
    double h = 0;
    double d = 0;
    double max = 0;
    bool operator<(const Cell &other) const { return max < other.max; }
};

// Mapbox polylabel：从铺满包围盒的格网出发，反复细分「可能更优」的格子。
QPointF poleOfInaccessibility(const QPolygonF &ring, double precision)
{
    const QRectF box = ring.boundingRect();
    const double cellSize = std::min(box.width(), box.height());
    if (!(cellSize > 0.0))
        return box.center();
    const double half = cellSize / 2.0;
    Cell best;
    best.x = box.center().x();
    best.y = box.center().y();
    best.d = polygonDistance(ring, box.center());
    std::priority_queue<Cell> queue;
    for (double x = box.left(); x < box.right(); x += cellSize)
        for (double y = box.top(); y < box.bottom(); y += cellSize) {
            Cell cell;
            cell.x = x + half;
            cell.y = y + half;
            cell.h = half;
            cell.d = polygonDistance(ring, QPointF(cell.x, cell.y));
            cell.max = cell.d + half * std::sqrt(2.0);
            queue.push(cell);
        }
    if (queue.empty())
        return box.center();
    // 迭代上限保证构建期不会因复杂多边形失控；精度 2% 对文字定位已足够。
    for (int iteration = 0; iteration < 40 && !queue.empty(); ++iteration) {
        const Cell cell = queue.top();
        queue.pop();
        if (cell.d > best.d)
            best = cell;
        if (cell.max - best.d <= precision)
            continue;
        const double child = cell.h / 2.0;
        for (int corner = 0; corner < 4; ++corner) {
            Cell next;
            next.x = cell.x + ((corner & 1) ? child : -child);
            next.y = cell.y + ((corner & 2) ? child : -child);
            next.h = child;
            next.d = polygonDistance(ring, QPointF(next.x, next.y));
            next.max = next.d + child * std::sqrt(2.0);
            queue.push(next);
        }
    }
    return QPointF(best.x, best.y);
}

// 只取第一个子路径：面积要素的洞不会让内部点跑出外环，而 polylabel 不处理洞
// 也只是让点略微偏向洞口，远好过退化为包围盒中心。
QPolygonF outerRing(const QPainterPath &path)
{
    QPolygonF ring;
    for (int i = 0; i < path.elementCount(); ++i) {
        const auto element = path.elementAt(i);
        if (element.type == QPainterPath::CurveToDataElement)
            continue;
        if (element.isMoveTo() && !ring.isEmpty())
            break;
        ring.append(QPointF(element.x, element.y));
    }
    if (ring.size() > 1 && ring.first() == ring.last())
        ring.removeLast();
    return ring;
}

QPointF interiorPoint(const QPainterPath &path, const QRectF &bounds)
{
    const QPointF center = bounds.center();
    if (path.isEmpty())
        return center;
    // 矩形建筑与规整行政区的包围盒中心几乎总在内部，这一条挡掉了绝大多数
    // polylabel 迭代。
    if (path.contains(center))
        return center;
    const auto ring = outerRing(path);
    if (ring.size() < 3 || ring.size() > 512)
        return center;
    // 经度 1° 的实地长度随纬度收缩，不修正会让内部点整体偏东。
    const double xScale = std::max(0.2, std::cos(qDegreesToRadians(center.y())));
    QPolygonF scaled;
    scaled.reserve(ring.size());
    for (const auto &point : ring)
        scaled.append(QPointF(point.x() * xScale, point.y()));
    const auto result = poleOfInaccessibility(
        scaled, std::max(bounds.width(), bounds.height()) * xScale * 0.02);
    return QPointF(result.x() / xScale, result.y());
}

void indexLabels(MapScene &scene)
{
    scene.labelCells.clear();
    scene.labelLarge.clear();
    if (!scene.bounds.valid)
        return;
    scene.labelCells.resize(MapScene::GridSize * MapScene::GridSize);
    for (int i = 0; i < scene.labels.size(); ++i) {
        const auto range = MapScene::cellsFor(scene.bounds, scene.labels[i].bounds);
        // 跨太多格的地名/长路走共享列表：逐个格写入会让索引膨胀到比候选本身还大。
        if (range.width() * range.height() > 16)
            scene.labelLarge.append(i);
        else
            for (int y = range.top(); y <= range.bottom(); ++y)
                for (int x = range.left(); x <= range.right(); ++x)
                    scene.labelCells[y * MapScene::GridSize + x].append(i);
    }
}
} // namespace

int labelRank(LabelClass cls)
{
    switch (cls) {
    case LabelClass::City: return 1000;
    case LabelClass::Town: return 900;
    case LabelClass::Suburb: return 820;
    case LabelClass::Water: return 720;
    case LabelClass::MajorRoad: return 700;
    case LabelClass::Waterway: return 690;
    case LabelClass::MinorRoad: return 500;
    case LabelClass::Land: return 450;
    case LabelClass::Building: return 350;
    case LabelClass::Poi: return 300;
    case LabelClass::Count: break;
    }
    return 0;
}

int labelMinZoom(LabelClass cls)
{
    switch (cls) {
    case LabelClass::City: return 3;
    case LabelClass::Town: return 8;
    case LabelClass::Suburb: return 11;
    case LabelClass::MajorRoad: return 11;
    case LabelClass::Water: return 12;
    case LabelClass::Waterway: return 12;
    case LabelClass::Land: return 13;
    case LabelClass::MinorRoad: return 14;
    case LabelClass::Building: return 16;
    case LabelClass::Poi: return 16;
    case LabelClass::Count: break;
    }
    return 16;
}

bool buildLabels(MapScene &scene, std::atomic_bool *cancel)
{
    scene.labels.clear();
    scene.labels.reserve(scene.features.size() / 8 + scene.pointTags.size());
    const auto cancelled = [cancel] {
        return cancel && cancel->load(std::memory_order_relaxed);
    };
    for (int i = 0; i < scene.features.size(); ++i) {
        if ((i & 8191) == 0 && cancelled())
            return false;
        const auto &feature = scene.features[i];
        if (feature.tags.isEmpty())
            continue;
        const auto cls = classify(feature.tags);
        if (cls == LabelClass::Count)
            continue;
        auto text = labelText(feature.tags, cls);
        if (text.isEmpty())
            continue;
        LabelCandidate candidate;
        candidate.featureId = feature.id;
        candidate.layer = quint8(feature.layer);
        candidate.cls = cls;
        candidate.minZoom = quint8(labelMinZoom(cls));
        candidate.rank = qint16(labelRank(cls));
        candidate.source = i;
        candidate.bounds = feature.bounds;
        candidate.text = std::move(text);
        if (feature.area) {
            candidate.kind = LabelCandidate::Area;
            candidate.anchor = interiorPoint(feature.path, feature.bounds);
        } else {
            // 线的锚点只在帧内按屏幕几何求解；这里先给包围盒中心，作为
            // 「这个候选离视口多远」的粗判依据。
            candidate.kind = LabelCandidate::Line;
            candidate.anchor = feature.bounds.center();
        }
        scene.labels.append(std::move(candidate));
    }
    int visited = 0;
    for (auto it = scene.pointTags.cbegin(); it != scene.pointTags.cend(); ++it) {
        if ((++visited & 8191) == 0 && cancelled())
            return false;
        const int index = it.key();
        if (index < 0 || index >= scene.points.size())
            continue;
        const auto cls = classify(it.value());
        if (cls == LabelClass::Count)
            continue;
        auto text = labelText(it.value(), cls);
        if (text.isEmpty())
            continue;
        LabelCandidate candidate;
        candidate.featureId = scene.pointIds.value(index);
        candidate.layer = 0;
        candidate.kind = LabelCandidate::Point;
        candidate.cls = cls;
        candidate.minZoom = quint8(labelMinZoom(cls));
        candidate.rank = qint16(labelRank(cls));
        candidate.source = index;
        candidate.anchor = scene.points[index];
        candidate.bounds = QRectF(candidate.anchor, QSizeF(0, 0));
        candidate.text = std::move(text);
        scene.labels.append(std::move(candidate));
    }
    indexLabels(scene);
    return true;
}
} // namespace app
