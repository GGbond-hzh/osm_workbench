// ============================================================================
// labelplacer.cpp —— 标注的屏幕空间布局、碰撞与绘制
// 所属：src/app
//
// 作用：把 LabelCandidate 摆成屏幕上的 PlacedLabel 并画出来。
// 思路：
//   1) 评分只依赖包围盒与文字宽度，先按分数排序；
//   2) 沿线标注的世界坐标路径映射到屏幕、按 4px 重采样，再滑窗找「放得下整串
//      且转角不大」的段——这一步每帧只对真正尝试放置的候选做，因此不会因为
//      视口内有上千条道路而变慢；
//   3) 碰撞用 32px 屏幕网格，贪心放置；
//   4) 绘制统一在屏幕坐标系，halo 走 strokePath + fillPath 两趟（沿线逐字时
//      先把所有字描边再统一填色，否则后一个字的白边会压掉前一个字的笔画）。
// 调用：maprenderer.cpp 的 renderMapFrame。
// ============================================================================

#include "labelplacer.h"
#include "mapscene.h"

#include <QCache>
#include <QDebug>
#include <QPainterPath>
#include <QtMath>
#include <algorithm>
#include <cmath>

namespace app {
namespace {

constexpr qreal kPi = 3.14159265358979323846;
constexpr qreal kHalfPi = kPi / 2.0;
constexpr int kStyleCount = int(LabelClass::Count);
constexpr qreal kSampleStep = 4.0;        // 沿线采样的屏幕步长
constexpr qreal kMaxSampleLength = 8192;  // 单条道路最多收集这么多可见路径
constexpr qreal kMaxSpread = 0.52;        // 窗口内允许的最大转角（30°）
constexpr int kMaxSamples = 4000;
// 视口每百万像素里「舒适」的候选数。低于它字号不缩；超过后按对数缩放。
// 取值参考：整屏武汉城区（z13~14）约 3000 个候选，1400×900 的视口正好铺满
// 且互相打架，所以基准压得比「肉眼刚好」更低一档，让密集区明显收一档。
constexpr double kReferenceDensity = 420.0;

struct StyleSpec {
    int pixelSize;
    bool italic;
    qreal haloWidth;
    QColor light;
    QColor dark;
    QColor haloLight;
    QColor haloDark;
};

const StyleSpec *styleSpecs()
{
    static const StyleSpec specs[kStyleCount] = {
        // City
        {20, false, 3.4, QColor("#333333"), QColor("#F2F2F2"), QColor("#FFFFFF"), QColor("#141414")},
        // Town
        {16, false, 3.0, QColor("#3A3A3A"), QColor("#EDEDED"), QColor("#FFFFFF"), QColor("#141414")},
        // Suburb
        {13, false, 2.6, QColor("#4A4A4A"), QColor("#E2E2E2"), QColor("#FFFFFF"), QColor("#141414")},
        // MajorRoad
        {13, false, 2.6, QColor("#2B2B2B"), QColor("#F5F5F5"), QColor("#FFFFFF"), QColor("#141414")},
        // MinorRoad
        {12, false, 2.4, QColor("#3C3C3C"), QColor("#E8E8E8"), QColor("#FFFFFF"), QColor("#141414")},
        // Water
        {12, true, 2.4, QColor("#3F719E"), QColor("#8CC2E8"), QColor("#FFFFFF"), QColor("#141414")},
        // Waterway
        {12, true, 2.4, QColor("#3F719E"), QColor("#8CC2E8"), QColor("#FFFFFF"), QColor("#141414")},
        // Land
        {12, false, 2.4, QColor("#46653A"), QColor("#A8C79A"), QColor("#FFFFFF"), QColor("#141414")},
        // Building
        {11, false, 2.2, QColor("#5A5A5A"), QColor("#CFCFCF"), QColor("#FFFFFF"), QColor("#141414")},
        // Poi
        {11, false, 2.2, QColor("#3A3A3A"), QColor("#DCDCDC"), QColor("#FFFFFF"), QColor("#141414")},
    };
    return specs;
}

QFont labelFont(const StyleSpec &spec, int pixelSize)
{
    QFont font;
    font.setFamilies(QStringList{QStringLiteral("Microsoft YaHei UI"),
                                 QStringLiteral("Noto Sans CJK SC"),
                                 QStringLiteral("PingFang SC"),
                                 QStringLiteral("Source Han Sans SC"),
                                 QStringLiteral("sans-serif")});
    // 用 pixelSize 而不是 pointSize：后者会再乘一次屏幕 DPI，125% 缩放下字号失控。
    // 这里传进来的已经是「逻辑像素」的最终字号——设备像素换算只发生在精灵光栅化，
    // 渲染目标本身已带 devicePixelRatio，再乘一次会让高分屏上的字大一圈。
    font.setPixelSize(std::max(6, pixelSize));
    font.setItalic(spec.italic);
    return font;
}

// 把「每像素多少度」换算成等价的 OSM 缩放级别：z0 时全世界是 256px 宽。
// 标注阈值按这个级别定，才能在不同数据范围的文件之间保持一致密度。
double labelLevelOfDetail(const QTransform &transform)
{
    const double scale = std::abs(transform.m11());
    if (!(scale > 0.0))
        return 0.0;
    const double degreesPerPixel = 1.0 / scale;
    return std::log2(360.0 / (256.0 * degreesPerPixel));
}

struct PathSample {
    QPointF point;
    qreal distance = 0;
    bool breakBefore = false;
};

// 只保留落在 clip 里的采样点。放大后一条长路往往只有一小段在屏幕上，
// 从路径起点开始攒采样点会把标注摆到屏幕外——所以采样阶段就按视口裁。
// 离开视口的那一段距离照常累计（离开再进来说明是两个不同的可见段），
// 重新进入时把 breakBefore 置真，窗口就不会跨过看不见的缺口。
bool clipSegment(const QPointF &a, const QPointF &delta, const QRectF &clip,
                 qreal &first, qreal &last)
{
    first = 0;
    last = 1;
    const auto edge = [&](qreal p, qreal q) {
        if (p == 0) return q >= 0;
        const qreal t = q / p;
        if (p < 0) first = std::max(first, t);
        else last = std::min(last, t);
        return first <= last;
    };
    return edge(-delta.x(), a.x() - clip.left())
        && edge(delta.x(), clip.right() - a.x())
        && edge(-delta.y(), a.y() - clip.top())
        && edge(delta.y(), clip.bottom() - a.y());
}

void sampleScreenPath(const QPainterPath &path, const QRectF &clip, QVector<PathSample> &samples,
                      const std::function<bool()> &cancelled)
{
    samples.clear();
    QPointF last;
    qreal total = 0;
    qreal kept = 0;
    bool haveLast = false;
    bool inRun = false;
    for (int i = 0; i < path.elementCount(); ++i) {
        if ((i & 255) == 0 && cancelled && cancelled()) break;
        if (samples.size() >= kMaxSamples || kept >= kMaxSampleLength)
            break;
        const auto element = path.elementAt(i);
        const QPointF point(element.x, element.y);
        const bool inside = clip.contains(point);
        if (element.isMoveTo()) {
            if (inside)
                samples.append({point, total, true});
            inRun = inside;
            last = point;
            haveLast = true;
            continue;
        }
        if (!haveLast) {
            last = point;
            haveLast = true;
            continue;
        }
        const qreal dx = point.x() - last.x();
        const qreal dy = point.y() - last.y();
        const qreal length = std::hypot(dx, dy);
        if (length < 0.05)
            continue;
        const QPointF delta(dx, dy);
        qreal first = 0, end = 1;
        if (!clipSegment(last, delta, clip, first, end)) {
            inRun = false;
            total += length;
            last = point;
            continue;
        }
        // Clip before sampling: work is proportional to visible pixels even
        // when both endpoints are millions of pixels outside the viewport.
        const qreal visibleLength = length * (end - first);
        const int steps = std::max(1, int(std::ceil(visibleLength / kSampleStep)));
        if (!inRun || first > 0)
            samples.append({last + delta * first, total + length * first, true});
        for (int step = 1; step <= steps; ++step) {
            const qreal t = first + (end - first) * qreal(step) / steps;
            samples.append({last + delta * t, total + length * t, false});
            kept += visibleLength / steps;
            if (samples.size() >= kMaxSamples || kept >= kMaxSampleLength)
                break;
        }
        inRun = inside;
        total += length;
        last = point;
    }
    if (samples.isEmpty())
        samples.append({QPointF(), 0, false});
}

int sampleIndex(const QVector<PathSample> &samples, qreal distance)
{
    int low = 0;
    int high = int(samples.size()) - 1;
    while (low < high) {
        const int mid = (low + high) / 2;
        if (samples[mid].distance < distance)
            low = mid + 1;
        else
            high = mid;
    }
    return low;
}

bool samplePoint(const QVector<PathSample> &samples, qreal distance, QPointF &point)
{
    if (samples.isEmpty())
        return false;
    const int index = std::clamp(sampleIndex(samples, distance), 0, int(samples.size()) - 1);
    if (index == 0) {
        point = samples[0].point;
        return true;
    }
    const auto &a = samples[index - 1];
    const auto &b = samples[index];
    const qreal span = b.distance - a.distance;
    if (span <= 1e-6) {
        point = b.point;
        return true;
    }
    const qreal t = std::clamp((distance - a.distance) / span, 0.0, 1.0);
    point = a.point + (b.point - a.point) * t;
    return true;
}

bool sampleDirection(const QVector<PathSample> &samples, qreal distance, QPointF &direction)
{
    if (samples.size() < 2)
        return false;
    const int index = std::clamp(sampleIndex(samples, distance), 1, int(samples.size()) - 1);
    const auto &a = samples[index - 1];
    const auto &b = samples[index];
    const qreal dx = b.point.x() - a.point.x();
    const qreal dy = b.point.y() - a.point.y();
    const qreal length = std::hypot(dx, dy);
    if (length < 1e-6)
        return false;
    direction = QPointF(dx / length, dy / length);
    return true;
}

bool spansBreak(const QVector<PathSample> &samples, qreal start, qreal end)
{
    for (int i = sampleIndex(samples, start); i < int(samples.size()) && samples[i].distance <= end; ++i)
        if (samples[i].breakBefore && samples[i].distance > start + 0.5)
            return true;
    return false;
}

// 窗口内 5 个采样点的方向差；转角过大说明这段路是弯的，整串字排上去会变形。
bool describeWindow(const QVector<PathSample> &samples, qreal start, qreal width,
                    qreal &spread, QPointF &average)
{
    QPointF directions[5];
    for (int k = 0; k < 5; ++k)
        if (!sampleDirection(samples, start + width * k / 4.0, directions[k]))
            return false;
    spread = 0;
    for (int k = 1; k < 5; ++k) {
        const qreal dot = directions[k - 1].x() * directions[k].x()
                        + directions[k - 1].y() * directions[k].y();
        const qreal cross = directions[k - 1].x() * directions[k].y()
                          - directions[k - 1].y() * directions[k].x();
        spread = std::max(spread, std::abs(std::atan2(cross, dot)));
    }
    average = QPointF();
    for (const auto &direction : directions)
        average += direction;
    return std::hypot(average.x(), average.y()) > 0.2;
}

// 逐字沿窗口排布。反向路径（画向与阅读方向相反）时字符顺序也要反着放，
// 否则每个字都转了 180°，看起来是倒着写的。
bool buildGlyphs(const QVector<PathSample> &samples, const QString &text,
                 const QFontMetrics &metrics, qreal start, qreal width, qreal base, bool flipped,
                 QVector<QPointF> &glyphs, QVector<qreal> &angles, QRectF &box)
{
    const qreal ascent = metrics.ascent();
    const qreal descent = metrics.descent();
    const qreal offset = (ascent - descent) / 2.0;
    glyphs.clear();
    angles.clear();
    box = QRectF();
    qreal consumed = 0;
    for (int i = 0; i < text.size(); ++i) {
        const qreal advance = metrics.horizontalAdvance(text.at(i));
        const qreal center = flipped ? (start + width - consumed - advance / 2.0)
                                     : (start + consumed + advance / 2.0);
        QPointF point;
        QPointF direction;
        if (!samplePoint(samples, center, point) || !sampleDirection(samples, center, direction))
            return false;
        qreal angle = std::atan2(direction.y(), direction.x());
        if (flipped)
            angle += kPi;
        // 屏幕 y 向下：切线为 (cos, sin) 时，指向文字上方的法向是 (sin, -cos)。
        const QPointF normal(std::sin(angle), -std::cos(angle));
        const QPointF baseline = point + normal * offset;
        glyphs.append(baseline);
        angles.append(angle);
        // 旋转后的字框：不加旋转时竖排道路名会低估横向占用，相邻标注能挤进来压字。
        QTransform rotation;
        rotation.rotateRadians(angle);
        const QRectF glyphBox = rotation
            .mapRect(QRectF(-advance / 2.0, -ascent, advance, ascent + descent))
            .translated(baseline);
        box = box.isNull() ? glyphBox : box.united(glyphBox);
        consumed += advance;
    }
    return !glyphs.isEmpty() && !box.isNull();
}

// 文字精灵缓存：QPainterPath::addText + strokePath 每帧都要重算字形轮廓和
// 描边轮廓，是标注 pass 里最贵的一步（实测占七成）。这里把「带 halo 的一行字」
// 预渲染成一张 ARGB 图，之后每帧只做一次 drawImage——地图渲染器的通用做法。
// thread_local 因为渲染在 worker 线程，而 QCache 不是线程安全的。
struct TextSprite {
    QImage image;
    QPointF offset;   // 图片左上角相对文字基线原点的偏移
};

QCache<QString, TextSprite> &spriteCache()
{
    static thread_local QCache<QString, TextSprite> cache(2048);
    return cache;
}

const TextSprite &cachedSprite(const QFont &font, int style, bool dark, const QColor &color,
                               const QColor &halo, qreal haloWidth, const QString &text, double dpr)
{
    auto &cache = spriteCache();
    // 字体像素尺寸 + dpr + dark 决定最终像素，都必须进 key，否则切换主题或
    // 拖动到显示器之间（dpr 变化）会命中上一张不匹配的图。
    const QString key = QStringLiteral("%1|%2|%3|%4|%5")
                            .arg(style)
                            .arg(font.pixelSize())
                            .arg(dpr, 0, 'f', 2)
                            .arg(dark ? 1 : 0)
                            .arg(text);
    if (const auto *hit = cache.object(key))
        return *hit;

    // 光栅化在设备像素空间做：字体、halo、留白都乘 dpr，画完再给 QImage 打上
    // devicePixelRatio。这样贴图时按逻辑尺寸绘制，200% 缩放下字是锐的，
    // 而不会连字号一起放大。
    QFont deviceFont = font;
    deviceFont.setPixelSize(std::max(1, int(std::lround(font.pixelSize() * dpr))));
    const QFontMetrics deviceMetrics(deviceFont);
    const QRectF bounds = deviceMetrics.boundingRect(text);
    const qreal pad = haloWidth * dpr + 1.0;
    auto *sprite = new TextSprite;
    sprite->image = QImage(QSize(qCeil(bounds.width() + pad * 2.0), qCeil(bounds.height() + pad * 2.0)),
                           QImage::Format_ARGB32_Premultiplied);
    sprite->image.fill(Qt::transparent);
    {
        QPainter painter(&sprite->image);
        painter.setRenderHint(QPainter::Antialiasing, true);
        painter.setRenderHint(QPainter::TextAntialiasing, true);
        painter.translate(-bounds.left() + pad, -bounds.top() + pad);
        QPainterPath path;
        path.addText(QPointF(0, 0), deviceFont, text);
        painter.strokePath(path, QPen(halo, haloWidth * dpr, Qt::SolidLine, Qt::RoundCap,
                                     Qt::RoundJoin));
        painter.fillPath(path, color);
    }
    sprite->image.setDevicePixelRatio(dpr);
    // 偏移按逻辑像素回算，绘制端只管 drawImage(基线 + offset)。
    sprite->offset = QPointF((bounds.left() - pad) / dpr, (bounds.top() - pad) / dpr);
    cache.insert(key, sprite);
    return *sprite;
}

class Occupancy {
public:
    explicit Occupancy(const QSize &viewport)
        : m_columns(std::max(1, (viewport.width() + kCell - 1) / kCell))
        , m_rows(std::max(1, (viewport.height() + kCell - 1) / kCell))
        , m_cells(std::max(1, m_columns * m_rows))
    {}

    bool free(const QRectF &rect) const
    {
        const QRect area = rect.toAlignedRect();
        int left = 0, right = 0, top = 0, bottom = 0;
        cellRange(area, left, right, top, bottom);
        for (int y = top; y <= bottom; ++y)
            for (int x = left; x <= right; ++x)
                for (int index : m_cells[y * m_columns + x])
                    if (m_rects[index].intersects(area))
                        return false;
        return true;
    }

    void insert(const QRectF &rect)
    {
        const QRect area = rect.toAlignedRect();
        const int slot = int(m_rects.size());
        m_rects.append(area);
        int left = 0, right = 0, top = 0, bottom = 0;
        cellRange(area, left, right, top, bottom);
        for (int y = top; y <= bottom; ++y)
            for (int x = left; x <= right; ++x)
                m_cells[y * m_columns + x].append(slot);
    }

private:
    static constexpr int kCell = 32;

    void cellRange(const QRect &area, int &left, int &right, int &top, int &bottom) const
    {
        left = std::clamp(area.left() / kCell, 0, m_columns - 1);
        right = std::clamp(area.right() / kCell, 0, m_columns - 1);
        top = std::clamp(area.top() / kCell, 0, m_rows - 1);
        bottom = std::clamp(area.bottom() / kCell, 0, m_rows - 1);
        if (left > right)
            left = right;
        if (top > bottom)
            top = bottom;
    }

    int m_columns = 1;
    int m_rows = 1;
    QVector<QRect> m_rects;
    QVector<QVector<int>> m_cells;
};
} // namespace

LabelPlacer::LabelPlacer(const QSize &viewport, double devicePixelRatio, const QTransform &transform,
                         const LabelPlacementOptions &options, bool dark,
                         std::function<bool()> cancelled)
    : m_viewport(viewport)
    , m_dpr(devicePixelRatio)
    , m_transform(transform)
    , m_options(options)
    , m_dark(dark)
    , m_cancelled(std::move(cancelled))
    , m_lod(labelLevelOfDetail(transform))
{
    // 字号要等 addScene 统计完候选数才能定（密度依赖候选数），这里只算基础倍率。
    m_sizeScale = m_options.fontScale * (m_options.dynamicSize ? zoomSizeScale() : 1.0);
}

int LabelPlacer::fontPixelSize(LabelClass cls) const
{
    const int index = int(cls);
    return index >= 0 && index < m_fonts.size() ? m_fonts[index].pixelSize() : 0;
}

double LabelPlacer::zoomSizeScale() const
{
    // 低缩小时整张地图被压紧，按基准字号画会显得过大；放大后路面更宽，字也
    // 该跟着长一点才协调。曲线在 z15~17 之间基本平（那是日常看图的区间），
    // 只在更小的级别明显收缩——拥挤程度另有 densitySizeScale 负责，两者叠加
    // 过头会把字压到读不清。
    struct Stop {
        double lod;
        double scale;
    };
    static constexpr Stop kCurve[] = {
        {10.0, 0.70}, {11.0, 0.76}, {12.0, 0.84}, {13.0, 0.92}, {14.0, 0.97},
        {15.0, 1.00}, {17.0, 1.04}, {19.0, 1.08},
    };
    constexpr int count = int(sizeof(kCurve) / sizeof(kCurve[0]));
    if (m_lod <= kCurve[0].lod)
        return kCurve[0].scale;
    for (int i = 1; i < count; ++i) {
        if (m_lod <= kCurve[i].lod) {
            const double span = kCurve[i].lod - kCurve[i - 1].lod;
            const double t = span > 0 ? (m_lod - kCurve[i - 1].lod) / span : 0.0;
            return kCurve[i - 1].scale + (kCurve[i].scale - kCurve[i - 1].scale) * t;
        }
    }
    return kCurve[count - 1].scale;
}

double LabelPlacer::densitySizeScale() const
{
    if (m_seen <= 0 || m_viewport.isEmpty())
        return 1.0;
    // 按「每百万屏幕像素的候选数」衡量拥挤程度：窗口变大时候选也会变多，
    // 直接用绝对数量会让字号随窗口尺寸跳。
    const double megapixels = std::max(0.12, double(m_viewport.width()) * m_viewport.height() / 1.0e6);
    const double perMpx = double(m_seen) / megapixels;
    if (perMpx <= kReferenceDensity)
        return 1.0;
    // 密度每翻一倍缩 10%，下限 0.86。再往下压就不是「排版更紧凑」而是「看不清」了，
    // 那种情况该由碰撞丢掉多余标注，而不是把字挤成蚂蚁。
    return std::clamp(std::pow(0.9, std::log2(perMpx / kReferenceDensity)), 0.86, 1.0);
}

void LabelPlacer::buildFonts()
{
    const auto *specs = styleSpecs();
    m_fonts.clear();
    m_metrics.clear();
    m_halos.clear();
    m_fonts.reserve(kStyleCount);
    m_metrics.reserve(kStyleCount);
    m_halos.reserve(kStyleCount);
    for (int i = 0; i < kStyleCount; ++i) {
        const StyleSpec &spec = specs[i];
        const int base = spec.pixelSize;
        // 每类各有上下限：缩得再狠也不能让「城市名」和「门牌」一样大，
        // 涨得再多也不能把一条小街的字画得比主干道还粗。
        const int low = std::max(9, int(std::lround(base * 0.70)));
        const int high = std::max(low, int(std::lround(base * 1.15)));
        const int px = std::clamp(int(std::lround(base * m_sizeScale)), low, high);
        m_fonts.append(labelFont(spec, px));
        m_metrics.append(QFontMetrics(m_fonts.last()));
        // halo 跟着字号走，否则小字裹一圈粗白边会糊成一团。
        m_halos.append(std::clamp(spec.haloWidth * (px / double(base)), 1.4, 4.2));
    }
}

void LabelPlacer::measure()
{
    for (auto &entry : m_entries) {
        if (m_cancelled && m_cancelled()) { m_entries.clear(); return; }
        const auto &metrics = m_metrics[int(entry.cls)];
        entry.textWidth = metrics.horizontalAdvance(entry.candidate->text);
        entry.textHeight = metrics.height();
    }
    // 一个名字比视口还宽时，它既放不下也抢不到位置，先剔除省掉后面的路径采样。
    const qreal maxWidth = m_viewport.width() * 0.55;
    m_entries.erase(std::remove_if(m_entries.begin(), m_entries.end(),
                                   [maxWidth](const Entry &entry) {
                                       return entry.textWidth < 1 || entry.textWidth > maxWidth;
                                   }),
                    m_entries.end());
}

void LabelPlacer::addScene(const MapScene &scene, int layers)
{
    if (scene.labels.isEmpty() || m_viewport.isEmpty() || (m_cancelled && m_cancelled()))
        return;
    bool invertible = false;
    const QTransform inverse = m_transform.inverted(&invertible);
    if (!invertible)
        return;
    const QRectF visible = inverse.mapRect(QRectF(QPointF(0, 0), QSizeF(m_viewport)));
    const QVector<int> indices = scene.queryLabels(visible);
    m_entries.reserve(m_entries.size() + std::min<qsizetype>(indices.size(), 4096));
    for (int index : indices) {
        if (m_cancelled && m_cancelled()) return;
        const auto &candidate = scene.labels[index];
        if (candidate.minZoom > m_lod)
            continue;
        if (!(layers & (1 << candidate.layer)))
            continue;
        // 水平/垂直道路的包围盒有一个维度是 0，而 QRectF::intersects 用严格
        // 小于比较，零面积矩形与任何矩形都不相交——不撑开会让整条横路被滤掉。
        QRectF probe = candidate.bounds;
        probe.setWidth(std::max<qreal>(probe.width(), 1e-9));
        probe.setHeight(std::max<qreal>(probe.height(), 1e-9));
        const bool visibleNow = candidate.kind == LabelCandidate::Point
            ? visible.contains(candidate.anchor)
            : visible.intersects(probe);
        if (!visibleNow || candidate.text.isEmpty())
            continue;
        // 只统计真正进入评分的候选：视口查询回来但被 zoom/图层过滤掉的，
        // 不该计入「参与放置的候选数」——密度就是靠这个数算的。
        ++m_seen;
        Entry entry;
        entry.candidate = &candidate;
        entry.cls = candidate.cls;
        entry.anchor = m_transform.map(candidate.anchor);
        const QRectF screenBounds = m_transform.mapRect(candidate.bounds);
        if (candidate.kind == LabelCandidate::Line) {
            if (candidate.source < 0 || candidate.source >= scene.features.size())
                continue;
            entry.feature = &scene.features[candidate.source];
        } else if (candidate.kind == LabelCandidate::Area && candidate.source >= 0
                   && candidate.source < scene.features.size()) {
            entry.feature = &scene.features[candidate.source];
        }
        // 像素尺度参与评分：同样是大路，屏幕上更长的那条更该显示。
        const qreal extent = candidate.kind == LabelCandidate::Line
            ? std::hypot(screenBounds.width(), screenBounds.height())
            : std::sqrt(std::max(1.0, screenBounds.width() * screenBounds.height()));
        entry.score = candidate.rank * (1.0 + std::log10(std::max(1.0, extent)))
                    / (1.0 + candidate.text.size() / 12.0);
        m_entries.append(entry);
    }
}

void LabelPlacer::buildLineSlots(const Entry &entry, QVector<Slot> &out) const
{
    if (!entry.feature || entry.feature->path.isEmpty())
        return;
    const QPainterPath screenPath = m_transform.map(entry.feature->path);
    QVector<PathSample> samples;
    sampleScreenPath(screenPath, QRectF(QPointF(0, 0), QSizeF(m_viewport)).adjusted(-24, -24, 24, 24),
                     samples, m_cancelled);
    // 采样已经裁到视口内，可用的排字区间是第一段可见路径的起止距离；
    // 用首尾采样点的距离而不是 0..总长，否则尝试位置有一半落在屏幕外。
    const qreal first = samples.first().distance;
    const qreal total = samples.last().distance;
    const qreal span = total - first;
    const qreal width = entry.textWidth;
    if (span < width + 2)
        return;
    const int tries = (span - width < 8) ? 1 : 24;
    const qreal denominator = std::max(1, tries - 1);
    qreal bestScore = -1e9;
    qreal bestStart = 0;
    bool found = false;
    for (int attempt = 0; attempt < tries; ++attempt) {
        const qreal start = first + (span - width) * qreal(attempt) / denominator;
        if (spansBreak(samples, start, start + width))
            continue;
        qreal spread = 0;
        QPointF average;
        if (!describeWindow(samples, start, width, spread, average))
            continue;
        if (spread > kMaxSpread)
            continue;
        // 越靠可见路段中间越优先，转角越小越优先。
        const qreal centered = std::abs(start + width / 2.0 - (first + span / 2.0))
                             / std::max<qreal>(1, span);
        const qreal score = -spread * 2.0 - centered;
        if (score > bestScore) {
            bestScore = score;
            bestStart = start;
            found = true;
        }
    }
    if (!found)
        return;
    qreal spread = 0;
    QPointF average;
    if (!describeWindow(samples, bestStart, width, spread, average))
        return;
    const qreal base = std::atan2(average.y(), average.x());
    const qreal normalized = std::remainder(base, 2.0 * kPi);
    const bool flipped = normalized > kHalfPi || normalized < -kHalfPi;
    Slot slot;
    if (!buildGlyphs(samples, entry.candidate->text, m_metrics[int(entry.cls)], bestStart, width,
                     base, flipped, slot.glyphs, slot.glyphAngles, slot.box))
        return;
    slot.angle = flipped ? base + kPi : base;
    slot.origin = slot.glyphs.first();
    out.append(slot);
}

void LabelPlacer::buildPointSlots(const Entry &entry, QVector<Slot> &out) const
{
    const QSizeF size(entry.textWidth, entry.textHeight);
    const qreal ascent = m_metrics[int(entry.cls)].ascent();
    const auto horizontal = [&out, ascent](const QRectF &box) {
        Slot slot;
        slot.box = box;
        slot.origin = QPointF(box.left(), box.top() + ascent);
        out.append(slot);
    };
    if (entry.candidate->kind == LabelCandidate::Area) {
        // 面标注必须落在面内：内部点被降级成包围盒中心时可能在外面。
        // 注意用世界坐标 anchor 测（candidate->anchor），entry.anchor 已经是屏幕坐标。
        if (entry.feature && !entry.feature->path.contains(entry.candidate->anchor))
            return;
        QRectF box(QPointF(0, 0), size);
        box.moveCenter(entry.anchor);
        horizontal(box);
        return;
    }
    const qreal gap = 4.0;
    const qreal dx = size.width() / 2.0 + gap;
    const qreal dy = size.height() / 2.0 + gap;
    const QPointF centers[8] = {
        entry.anchor + QPointF(dx, 0),   entry.anchor + QPointF(-dx, 0),
        entry.anchor + QPointF(0, -dy),  entry.anchor + QPointF(0, dy),
        entry.anchor + QPointF(dx, -dy), entry.anchor + QPointF(dx, dy),
        entry.anchor + QPointF(-dx, -dy), entry.anchor + QPointF(-dx, dy)
    };
    for (const auto &center : centers) {
        QRectF box(QPointF(0, 0), size);
        box.moveCenter(center);
        horizontal(box);
    }
}

QVector<PlacedLabel> LabelPlacer::solve()
{
    QVector<PlacedLabel> result;
    if (m_options.maxLabels <= 0 || (m_cancelled && m_cancelled())) return result;
    // 字号要在统计完候选数之后定：密度是「有多少标注在抢同一块屏幕」，
    // 和缩放级别一起决定这一帧整体用小字还是正常字。
    if (m_options.dynamicSize) {
        m_sizeScale = m_options.fontScale * zoomSizeScale() * densitySizeScale();
    }
    buildFonts();
    if (m_entries.isEmpty() || m_viewport.isEmpty())
        return result;
    measure();
    if (m_entries.isEmpty())
        return result;
    // 全序比较：分数相同时按 featureId，保证同一帧反复渲染结果一致，
    // 否则空间查询顺序会随视口平移变化，标注会跳。
    std::sort(m_entries.begin(), m_entries.end(), [](const Entry &a, const Entry &b) {
        if (a.score != b.score)
            return a.score > b.score;
        return a.candidate->featureId < b.candidate->featureId;
    });
    const int limit = std::max(0, std::min(m_options.maxLabels, int(m_entries.size())));
    if (limit == 0)
        return result;
    result.reserve(limit);
    Occupancy occupancy(m_viewport);
    const QRectF guard = QRectF(QPointF(0, 0), QSizeF(m_viewport)).adjusted(-8, -8, 8, 8);
    qsizetype noSlots = 0, offscreen = 0, blocked = 0;
    for (const auto &entry : m_entries) {
        if (m_cancelled && m_cancelled()) return {};
        if (result.size() >= limit)
            break;
        QVector<Slot> out;
        if (entry.candidate->kind == LabelCandidate::Line)
            buildLineSlots(entry, out);
        else
            buildPointSlots(entry, out);
        if (out.isEmpty())
            ++noSlots;
        for (const auto &slot : out) {
            if (!guard.contains(slot.box.center())) {
                ++offscreen;
                continue;
            }
            if (!occupancy.free(slot.box)) {
                ++blocked;
                continue;
            }
            occupancy.insert(slot.box);
            PlacedLabel placed;
            placed.featureId = entry.candidate->featureId;
            placed.layer = entry.candidate->layer;
            placed.style = quint8(entry.cls);
            placed.text = entry.candidate->text;
            placed.rect = slot.box;
            placed.anchor = entry.anchor;
            placed.angle = slot.angle;
            placed.glyphs = slot.glyphs;
            placed.glyphAngles = slot.glyphAngles;
            result.append(std::move(placed));
            break;
        }
    }
    if (qEnvironmentVariableIsSet("OSM_LABEL_DEBUG")) {
        qInfo() << "labels: lod" << m_lod << "seen" << m_seen << "entries" << m_entries.size()
                << "scale" << m_sizeScale << "placed" << result.size()
                << "noSlots" << noSlots << "offscreen" << offscreen << "blocked" << blocked
                << "poiPx" << fontPixelSize(LabelClass::Poi)
                << "roadPx" << fontPixelSize(LabelClass::MinorRoad);
    }
    return result;
}

void LabelPlacer::draw(QPainter &painter, const QVector<PlacedLabel> &placed) const
{
    // 字体在 solve() 里按当帧倍率重建；没跑过 solve 就没有可用的字体。
    if (placed.isEmpty() || m_fonts.size() < kStyleCount)
        return;
    const auto *specs = styleSpecs();
    painter.save();
    painter.setWorldTransform(QTransform());
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);
    for (const auto &label : placed) {
        if (m_cancelled && m_cancelled()) return;
        const int index = std::min<int>(label.style, kStyleCount - 1);
        const auto &spec = specs[index];
        const auto &font = m_fonts[index];
        const qreal haloWidth = m_halos.value(index, spec.haloWidth);
        const QColor color = m_dark ? spec.dark : spec.light;
        if (label.glyphs.isEmpty()) {
            const auto &sprite = cachedSprite(font, index, m_dark, color,
                                              m_dark ? spec.haloDark : spec.haloLight,
                                              haloWidth, label.text, m_dpr);
            const QPointF baseline(std::floor(label.rect.left()) + 0.5,
                                   std::floor(label.rect.top()) + 0.5 + m_metrics[index].ascent());
            painter.drawImage(baseline + sprite.offset, sprite.image);
            continue;
        }
        // 沿线逐字贴图。整串先描边再填色的问题在预渲染方案里自动消失：
        // 每张精灵自带 halo，相邻字的白边不会吃掉前一个字。
        for (int i = 0; i < label.glyphs.size() && i < label.text.size(); ++i) {
            const QString glyph = label.text.mid(i, 1);
            const auto &sprite = cachedSprite(font, index, m_dark, color,
                                              m_dark ? spec.haloDark : spec.haloLight,
                                              haloWidth, glyph, m_dpr);
            painter.save();
            painter.translate(std::floor(label.glyphs[i].x()) + 0.5,
                              std::floor(label.glyphs[i].y()) + 0.5);
            painter.rotate(qRadiansToDegrees(label.glyphAngles.value(i)));
            painter.drawImage(sprite.offset, sprite.image);
            painter.restore();
        }
    }
    painter.restore();
}
} // namespace app
