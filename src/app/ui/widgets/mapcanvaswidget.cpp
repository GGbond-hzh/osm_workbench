// ============================================================================
// mapcanvaswidget.cpp —— 中央地图画布实现（自绘占位）
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：绘制空态提示、经纬度网格、范围矩形与四角坐标、水印与状态角标；
//       处理滚轮缩放、鼠标经纬度跟踪与文件拖放。
// 思路：把「经纬度 → 像素」统一在 toPixel() 里，绘制与命中测试共用同一套
//       换算，避免两处各写一遍导致对不齐。范围矩形按 cos(中纬度) 修正经度
//       跨度以保持视觉比例不失真。
//       网格步长用「1/2/5 × 10^n」的 nice number 选取，保证标签是整数好读。
// 调用：MainWindow 装配；zoomIn/zoomOut/fitToBounds 由视图菜单与工具栏触发。
// ============================================================================

#include "mapcanvaswidget.h"

#include "ui/thememanager.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFontMetrics>
#include <QLocale>
#include <QMouseEvent>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QUrl>
#include <QWheelEvent>
#include <QtMath>

#include <cmath>

namespace app {

namespace {

constexpr double kMinSpan = 1e-7;   // 范围退化为一个点时使用的最小跨度，避免除零
constexpr double kMinZoom = 0.25;
constexpr double kMaxZoom = 64.0;
constexpr double kPad = 46.0;       // 范围矩形四周留白（像素）

// 取「1 / 2 / 5 × 10^n」中最接近 span/target 的步长
double niceStep(double span, int targetLines)
{
    if (span <= 0.0 || targetLines <= 0)
        return 1.0;
    const double raw = span / targetLines;
    const double magnitude = std::pow(10.0, std::floor(std::log10(raw)));
    const double norm = raw / magnitude;
    double nice = 10.0;
    if (norm <= 1.5)
        nice = 1.0;
    else if (norm <= 3.5)
        nice = 2.0;
    else if (norm <= 7.5)
        nice = 5.0;
    return nice * magnitude;
}

// 按小数位数格式化经/纬度，避免出现 39.900000000000006 这样的浮点噪声
QString formatDeg(double value, double step)
{
    int decimals = 0;
    if (step < 1.0)
        decimals = qBound(0, int(std::ceil(-std::log10(step))) + 1, 7);
    return QString::number(value, 'f', decimals);
}

QString toolName(MapCanvasWidget::Tool tool)
{
    switch (tool) {
    case MapCanvasWidget::Tool::Node:
        return QCoreApplication::translate("MapCanvasWidget", "节点工具");
    case MapCanvasWidget::Tool::Road:
        return QCoreApplication::translate("MapCanvasWidget", "道路工具");
    case MapCanvasWidget::Tool::Area:
        return QCoreApplication::translate("MapCanvasWidget", "区域工具");
    case MapCanvasWidget::Tool::Select:
        break;
    }
    return QCoreApplication::translate("MapCanvasWidget", "选择工具");
}

} // namespace

MapCanvasWidget::MapCanvasWidget(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(320, 240);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);

    // 自绘控件不会随 QApplication::setPalette 自动重绘，必须显式刷新
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged,
            this, qOverload<>(&QWidget::update));
}

// ---------------------------------------------------------------- 状态设置

void MapCanvasWidget::setBounds(const osm::Bounds &bounds)
{
    m_bounds = bounds;
    m_hasBounds = bounds.valid;
    m_zoom = 1.0;
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::clearBounds()
{
    m_bounds = osm::Bounds{};
    m_hasBounds = false;
    m_zoom = 1.0;
    m_cursorValid = false;
    // 刻意不动 m_hasData：范围与数据是两个独立状态，调用方各自更新。
    // 解析完 PBF 后 onBoundsChanged() 会走这里（PBF 无 bounds），
    // 若在此把 m_hasData 也清掉，刚解析出来的数据就会被当成「未加载」。
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::setDataSummary(bool loaded, qint64 nodes, qint64 ways, qint64 relations)
{
    if (m_hasData == loaded && m_nodeCount == nodes && m_wayCount == ways
        && m_relationCount == relations)
        return;
    m_hasData = loaded;
    m_nodeCount = nodes;
    m_wayCount = ways;
    m_relationCount = relations;
    update();
}

void MapCanvasWidget::setTool(Tool tool)
{
    if (m_tool == tool)
        return;
    m_tool = tool;
    setCursor(tool == Tool::Select ? Qt::ArrowCursor : Qt::CrossCursor);
    update();
}

void MapCanvasWidget::setLayerVisible(int layer, bool visible)
{
    if (layer < 0 || layer >= LayerCount || m_layers[layer] == visible)
        return;
    m_layers[layer] = visible;
    update();
}

bool MapCanvasWidget::isLayerVisible(int layer) const
{
    return (layer >= 0 && layer < LayerCount) ? m_layers[layer] : false;
}

// ---------------------------------------------------------------- 缩放

void MapCanvasWidget::zoomIn()
{
    m_zoom = qMin(m_zoom * 1.35, kMaxZoom);
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::zoomOut()
{
    m_zoom = qMax(m_zoom / 1.35, kMinZoom);
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::fitToBounds()
{
    m_zoom = 1.0;
    emit zoomChanged(m_zoom);
    update();
}

// ---------------------------------------------------------------- 坐标换算

QRectF MapCanvasWidget::plotRect() const
{
    if (!m_hasBounds)
        return {};

    QRectF area = QRectF(rect()).adjusted(kPad, kPad, -kPad, -kPad);
    if (area.width() < 8.0 || area.height() < 8.0)
        return {};

    const double spanLon = qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double spanLat = qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    const double midLat = (m_bounds.minLat + m_bounds.maxLat) * 0.5;

    // 经度跨度按 cos(纬度) 收缩，使高纬度地区的显示比例接近实际
    const double aspect = (spanLon * qCos(qDegreesToRadians(midLat))) / spanLat;
    double w = area.width();
    double h = area.height();
    if (aspect > 0.0 && std::isfinite(aspect)) {
        if (w / h > aspect)
            w = h * aspect;
        else
            h = w / aspect;
    }

    QRectF base(0, 0, w * m_zoom, h * m_zoom);
    base.moveCenter(area.center());
    return base;
}

QPointF MapCanvasWidget::toPixel(double lon, double lat) const
{
    const QRectF r = plotRect();
    if (r.isEmpty())
        return {};
    const double spanLon = qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double spanLat = qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    const double x = r.left() + (lon - m_bounds.minLon) / spanLon * r.width();
    const double y = r.bottom() - (lat - m_bounds.minLat) / spanLat * r.height();
    return { x, y };
}

bool MapCanvasWidget::toGeo(const QPointF &pixel, double *lon, double *lat) const
{
    const QRectF r = plotRect();
    if (r.isEmpty() || r.width() <= 0.0 || r.height() <= 0.0)
        return false;
    const double spanLon = qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double spanLat = qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    if (lon)
        *lon = m_bounds.minLon + (pixel.x() - r.left()) / r.width() * spanLon;
    if (lat)
        *lat = m_bounds.minLat + (r.bottom() - pixel.y()) / r.height() * spanLat;
    return true;
}

// ---------------------------------------------------------------- 绘制

void MapCanvasWidget::paintEvent(QPaintEvent *event)
{
    Q_UNUSED(event);
    const Theme &t = ThemeManager::instance().theme();

    QPainter p(this);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.fillRect(rect(), t.bg0);

    const QRectF area = QRectF(rect()).adjusted(kPad, kPad, -kPad, -kPad);

    if (m_hasBounds) {
        const QRectF plot = plotRect();
        paintGrid(p, plot);
        paintWatermark(p, plot);
    } else if (m_hasData) {
        // 数据已解析进来，只是源文件没带范围信息（PBF 的常见情况）。
        // 这里不能沿用「尚未加载数据」，那会让用户以为解析没成功。
        paintCenteredMessage(
            p, area, tr("已加载数据，但没有地理范围信息"),
            tr("该源文件未携带范围信息（PBF 格式常见），画布无法确定要显示的地理"
               "范围。已解析 %1 个节点、%2 条路径、%3 个关系。")
                .arg(QLocale().toString(m_nodeCount), QLocale().toString(m_wayCount),
                     QLocale().toString(m_relationCount)),
            tr("后续版本接入要素几何渲染后，画布将直接从要素坐标自行推算显示范围。"));
    } else {
        paintCenteredMessage(
            p, area, tr("尚未加载数据"),
            tr("用「文件 → 打开 OSM 文件…」选择 .osm / .pbf / .osmx，"
               "或把文件直接拖到本窗口，然后按 F5 开始解析。"),
            tr("解析完成后这里会显示数据的地理范围与经纬度网格。"));
    }
    paintOverlay(p);
}

// 三种画布状态里有两种是「居中一段说明文字」，量算与排布逻辑完全一致，
// 抽成一个函数，避免第二份拷贝走样（尤其是「先量后画」这段）。
void MapCanvasWidget::paintCenteredMessage(QPainter &p, const QRectF &area,
                                           const QString &title, const QString &hint,
                                           const QString &footer)
{
    const Theme &t = ThemeManager::instance().theme();

    // 虚线占位框
    QPen dash(t.line, 1.0, Qt::DashLine);
    p.setPen(dash);
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(area.adjusted(0.5, 0.5, -0.5, -0.5), 6, 6);

    // 文本宽度受画布实际宽度约束。原先写死 560px，画布被停靠面板挤窄之后
    // 两端会被裁掉，看起来像渲染错位。
    const int textWidth = qBound(120, int(area.width()) - 40, 560);
    if (textWidth < 120 || area.height() < 80)
        return; // 画布太小就不再画文字，否则糊成一团

    const int flags = Qt::AlignHCenter | Qt::AlignTop | Qt::TextWordWrap;

    QFont big = font();
    big.setPointSizeF(font().pointSizeF() * 1.15);
    big.setBold(true);
    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.94);

    // 先量后画：换行行数随宽度与 DPI 变化，写死行高在中文字体下必然重叠
    const QFontMetrics fmBig(big);
    const QFontMetrics fmSmall(small);
    const int titleH = fmBig.boundingRect(QRect(0, 0, textWidth, 1000), flags, title).height();
    const int hintH = fmSmall.boundingRect(QRect(0, 0, textWidth, 1000), flags, hint).height();
    const int footerH = fmSmall.boundingRect(QRect(0, 0, textWidth, 1000), flags, footer).height();

    constexpr int kGap = 14;
    const int totalH = titleH + kGap + hintH + kGap + footerH;
    const int left = int(area.center().x() - textWidth / 2.0);
    int y = int(area.center().y() - totalH / 2.0);

    p.setFont(big);
    p.setPen(t.text2);
    p.drawText(QRect(left, y, textWidth, titleH), flags, title);
    y += titleH + kGap;

    p.setFont(small);
    p.setPen(t.text3);
    p.drawText(QRect(left, y, textWidth, hintH), flags, hint);
    y += hintH + kGap;
    p.drawText(QRect(left, y, textWidth, footerH), flags, footer);
}

void MapCanvasWidget::paintGrid(QPainter &p, const QRectF &plot)
{
    if (plot.isEmpty())
        return;
    const Theme &t = ThemeManager::instance().theme();

    const double spanLon = qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double spanLat = qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    const double stepLon = niceStep(spanLon, 5);
    const double stepLat = niceStep(spanLat, 5);

    QFont grid = font();
    grid.setPointSizeF(font().pointSizeF() * 0.78);
    p.setFont(grid);
    const QFontMetrics fm(grid);

    // 经线：从 minLon 向上取整到步长的整数倍开始
    p.setPen(QPen(t.lineSoft, 1.0, Qt::DotLine));
    for (double lon = std::ceil(m_bounds.minLon / stepLon) * stepLon;
         lon <= m_bounds.maxLon + 1e-12; lon += stepLon) {
        const double x = toPixel(lon, m_bounds.minLat).x();
        p.setPen(QPen(t.lineSoft, 1.0, Qt::DotLine));
        p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        p.setPen(t.text3);
        const QString label = formatDeg(lon, stepLon);
        p.drawText(QRectF(x - 60, plot.bottom() + 4, 120, 16), Qt::AlignHCenter | Qt::AlignTop, label);
    }

    // 纬线
    for (double lat = std::ceil(m_bounds.minLat / stepLat) * stepLat;
         lat <= m_bounds.maxLat + 1e-12; lat += stepLat) {
        const double y = toPixel(m_bounds.minLon, lat).y();
        p.setPen(QPen(t.lineSoft, 1.0, Qt::DotLine));
        p.drawLine(QPointF(plot.left(), y), QPointF(plot.right(), y));
        p.setPen(t.text3);
        const QString label = formatDeg(lat, stepLat);
        p.drawText(QRectF(plot.left() - 68, y - fm.height() / 2.0, 62, fm.height()),
                   Qt::AlignRight | Qt::AlignVCenter, label);
    }

    // 范围矩形
    p.setPen(QPen(t.accent, 1.6));
    p.setBrush(Qt::NoBrush);
    p.drawRect(plot);

    // 范围四角坐标标注（西北角在左上，东南角在右下）
    QFont corner = font();
    corner.setPointSizeF(font().pointSizeF() * 0.8);
    p.setFont(corner);
    p.setPen(t.text2);
    p.drawText(QRectF(plot.left(), plot.top() - 20, 340, 16), Qt::AlignLeft | Qt::AlignVCenter,
               tr("西北 %1, %2").arg(formatDeg(m_bounds.maxLat, stepLat),
                                     formatDeg(m_bounds.minLon, stepLon)));
    p.drawText(QRectF(plot.right() - 340, plot.bottom() + 22, 340, 16),
               Qt::AlignRight | Qt::AlignVCenter,
               tr("东南 %1, %2").arg(formatDeg(m_bounds.minLat, stepLat),
                                     formatDeg(m_bounds.maxLon, stepLon)));
}

void MapCanvasWidget::paintWatermark(QPainter &p, const QRectF &plot)
{
    if (plot.isEmpty())
        return;
    const Theme &t = ThemeManager::instance().theme();

    QFont big = font();
    big.setPointSizeF(font().pointSizeF() * 1.2);
    big.setBold(true);
    p.setFont(big);
    p.setPen(t.text3);

    const QRectF center(plot.center().x() - 240, plot.center().y() - 28, 480, 28);
    p.drawText(center, Qt::AlignCenter, tr("地图画布占位"));

    QFont small = font();
    small.setPointSizeF(font().pointSizeF() * 0.9);
    p.setFont(small);
    p.setPen(t.text3);
    p.drawText(QRectF(plot.center().x() - 260, plot.center().y() + 2, 520, 20), Qt::AlignCenter,
               tr("要素几何渲染将在后续版本接入（拓扑检查的问题点也会标注在这里）"));
}

void MapCanvasWidget::paintOverlay(QPainter &p)
{
    const Theme &t = ThemeManager::instance().theme();

    QFont meta = font();
    meta.setPointSizeF(font().pointSizeF() * 0.82);
    p.setFont(meta);

    // 左上角：当前工具（仅非选择工具时提示，避免占用视觉）
    if (m_tool != Tool::Select) {
        const QString text = tr("当前工具：%1（该工具尚未实现）").arg(toolName(m_tool));
        const QFontMetrics fm(meta);
        const QRectF box(10, 10, fm.horizontalAdvance(text) + 18, fm.height() + 8);
        p.setPen(Qt::NoPen);
        p.setBrush(t.accentSoft);
        p.drawRoundedRect(box, 4, 4);
        p.setPen(t.accent);
        p.drawText(box, Qt::AlignCenter, text);
    }

    // 右下角：缩放级别
    const QString zoomText = tr("缩放 %1×").arg(m_zoom, 0, 'f', 2);
    const QFontMetrics fm2(meta);
    p.setPen(t.text2);
    p.drawText(QRectF(width() - fm2.horizontalAdvance(zoomText) - 14, height() - 26,
                      fm2.horizontalAdvance(zoomText), 18),
               Qt::AlignRight | Qt::AlignVCenter, zoomText);

    // 左下角：光标经纬度
    if (m_cursorValid) {
        const QString pos = QStringLiteral("%1, %2")
                                .arg(QString::number(m_cursorLat, 'f', 6),
                                     QString::number(m_cursorLon, 'f', 6));
        p.setPen(t.text2);
        p.drawText(QRectF(12, height() - 26, 260, 18), Qt::AlignLeft | Qt::AlignVCenter, pos);
    }
}

// ---------------------------------------------------------------- 交互

void MapCanvasWidget::mouseMoveEvent(QMouseEvent *event)
{
    double lon = 0.0;
    double lat = 0.0;
    if (toGeo(QPointF(event->pos()), &lon, &lat)) {
        m_cursorValid = true;
        m_cursorLon = lon;
        m_cursorLat = lat;
        emit cursorMoved(lon, lat);
    } else {
        m_cursorValid = false;
    }
    update();
    QWidget::mouseMoveEvent(event);
}

void MapCanvasWidget::leaveEvent(QEvent *event)
{
    m_cursorValid = false;
    update();
    QWidget::leaveEvent(event);
}

void MapCanvasWidget::wheelEvent(QWheelEvent *event)
{
    if (!m_hasBounds) {
        QWidget::wheelEvent(event);
        return;
    }
    // 以 1.2 为底按滚轮步数连续缩放，避免一次滚动跳变过大
    const double steps = event->angleDelta().y() / 120.0;
    m_zoom = qBound(kMinZoom, m_zoom * std::pow(1.2, steps), kMaxZoom);
    emit zoomChanged(m_zoom);
    update();
    event->accept();
}

void MapCanvasWidget::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void MapCanvasWidget::dropEvent(QDropEvent *event)
{
    const QList<QUrl> urls = event->mimeData()->urls();
    for (const QUrl &url : urls) {
        if (url.isLocalFile()) {
            emit fileDropped(url.toLocalFile());
            break; // 一次只接受一个文件作为当前工作文件
        }
    }
    event->acceptProposedAction();
}

// TODO(后续版本)：新增 setOsmData(std::shared_ptr<osm::OsmData>)，在 paintEvent
// 中按 m_layers 开关绘制节点/路径/关系几何；并接收质检模块输出的问题点集合，
// 按问题类型着色叠加标注。

} // namespace app
