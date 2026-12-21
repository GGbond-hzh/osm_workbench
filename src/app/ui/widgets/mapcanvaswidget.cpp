// ============================================================================
// 中央地图画布实现
// 自绘矢量地图，按视野过滤要素并缓存地图图像；鼠标移动只更新坐标与叠加层。
// ============================================================================

#include "mapcanvaswidget.h"

#include "browser/browserdrag.h"
#include "mapscale.h"

#include "ui/thememanager.h"

#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QLabel>
#include <QListWidget>
#include <QLocale>
#include <QMouseEvent>
#include <QKeyEvent>
#include <algorithm>
#include <limits>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QSignalBlocker>
#include <QStringList>
#include <QUrl>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

#include <cmath>

namespace app {

namespace {

constexpr double kMinSpan = 1e-7;   // 范围退化为一个点时使用的最小跨度，避免除零
constexpr double kMinZoom = 0.25;
constexpr double kMaxZoom = 65536.0;
constexpr double kPad = 46.0;       // 范围矩形四周留白（像素）

// 问题点标注
constexpr int kMaxMarkers = 8000;   // 上限，见 setIssueMarkers() 注释
constexpr double kMarkerRadius = 4.0;
constexpr double kFocusZoom = 16.0; // 双击定位时至少放大到该倍数
// 「定位到要素」时让要素占可用画布的比例。留出余量有两个用处：一眼能看出
// 要素周围还有什么，以及细长的道路不会顶满两边而看不出走向。
constexpr double kFocusFill = 0.72;
constexpr int kFocusRingRadius = 16;

// 问题点标注的取色。四种标记都必须一眼可分，所以刻意挑的是色板上互不相邻的
// 颜色：红=确认断链、黄=待确认、蓝=孤立节点、橙=重复节点。色板里没有紫色，
// 重复节点因此用橙色——它和「确认断链」的红在明度上差得足够远，不会看混。
QColor markerColor(const Theme &t, MapCanvasWidget::IssueKind kind)
{
    switch (kind) {
    case MapCanvasWidget::IssueKind::DanglingConfirmed:
        return t.red;
    case MapCanvasWidget::IssueKind::DanglingUnconfirmed:
        return t.yellow;
    case MapCanvasWidget::IssueKind::IsolatedNode:
        return t.blue;
    case MapCanvasWidget::IssueKind::DuplicateNode:
        return t.accent;
    case MapCanvasWidget::IssueKind::MissingRoadName:
        return t.purple;
    case MapCanvasWidget::IssueKind::RoadClassSuggestion:
        return t.cyan;
    case MapCanvasWidget::IssueKind::OnewayIssue:
        return t.yellow;
    }
    return t.text2;
}

QString markerLegend(MapCanvasWidget::IssueKind kind)
{
    switch (kind) {
    case MapCanvasWidget::IssueKind::DanglingConfirmed:
        return QCoreApplication::translate("MapCanvasWidget", "确认断链");
    case MapCanvasWidget::IssueKind::DanglingUnconfirmed:
        return QCoreApplication::translate("MapCanvasWidget", "待确认悬挂端点");
    case MapCanvasWidget::IssueKind::IsolatedNode:
        return QCoreApplication::translate("MapCanvasWidget", "孤立节点");
    case MapCanvasWidget::IssueKind::DuplicateNode:
        return QCoreApplication::translate("MapCanvasWidget", "重复节点组");
    case MapCanvasWidget::IssueKind::MissingRoadName:
        return QCoreApplication::translate("MapCanvasWidget", "道路缺名");
    case MapCanvasWidget::IssueKind::RoadClassSuggestion:
        return QCoreApplication::translate("MapCanvasWidget", "等级建议");
    case MapCanvasWidget::IssueKind::OnewayIssue:
        return QCoreApplication::translate("MapCanvasWidget", "单行待核实");
    }
    return {};
}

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
    case MapCanvasWidget::Tool::Pan:
        return QCoreApplication::translate("MapCanvasWidget", "平移工具：按住左键拖动地图");
    case MapCanvasWidget::Tool::ZoomIn:
        return QCoreApplication::translate("MapCanvasWidget", "放大工具：单击放大，拖框放大区域");
    case MapCanvasWidget::Tool::ZoomOut:
        return QCoreApplication::translate("MapCanvasWidget", "缩小工具：单击或拖框缩小");
    case MapCanvasWidget::Tool::Node:
        return QCoreApplication::translate("MapCanvasWidget", "节点工具");
    case MapCanvasWidget::Tool::Road:
        return QCoreApplication::translate("MapCanvasWidget", "道路工具");
    case MapCanvasWidget::Tool::Area:
        return QCoreApplication::translate("MapCanvasWidget", "区域工具");
    case MapCanvasWidget::Tool::Select:
        break;
    }
    return QCoreApplication::translate("MapCanvasWidget", "选择工具：单击查看要素，中键拖动，Esc 清除选择");
}

} // namespace

MapCanvasWidget::MapCanvasWidget(QWidget *parent)
    : QWidget(parent)
{
    // 最小宽度只是「窗口被压到极限时画布还能剩多少」。320 会把停靠区挤出窗口
    // 右缘（左侧工具列 + 图层面板已占掉约 310 逻辑像素），而本机逻辑分辨率只有
    // 1280×800，右侧那六个面板堆叠在窄屏上更值得优先保证；画布是占位实现，
    // 260 仍放得下图例与网格。
    setMinimumSize(260, 200);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setMouseTracking(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);

    m_pickPreview = new QFrame(this);
    m_pickPreview->setObjectName(QStringLiteral("MapPickPreview"));
    m_pickPreview->setFixedWidth(224);
    auto *previewLayout = new QVBoxLayout(m_pickPreview);
    previewLayout->setContentsMargins(10, 8, 10, 8);
    previewLayout->setSpacing(4);
    m_pickTitle = new QLabel(m_pickPreview);
    m_pickTitle->setObjectName(QStringLiteral("MapPickTitle"));
    m_pickTitle->setTextFormat(Qt::PlainText);
    previewLayout->addWidget(m_pickTitle);
    m_pickMetadata = new QLabel(m_pickPreview);
    m_pickMetadata->setObjectName(QStringLiteral("MapPickMetadata"));
    m_pickMetadata->setTextFormat(Qt::PlainText);
    previewLayout->addWidget(m_pickMetadata);
    m_pickList = new QListWidget(m_pickPreview);
    m_pickList->setObjectName(QStringLiteral("MapPickCandidates"));
    m_pickList->setAccessibleName(tr("地图候选要素"));
    m_pickList->setFocusPolicy(Qt::NoFocus);
    m_pickList->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    m_pickList->setUniformItemSizes(true);
    previewLayout->addWidget(m_pickList);
    connect(m_pickList, &QListWidget::currentRowChanged, this, &MapCanvasWidget::selectCandidate);
    m_pickPreview->hide();

    // 自绘控件不会随 QApplication::setPalette 自动重绘，必须显式刷新
    qRegisterMetaType<MapRenderRequest>();
    qRegisterMetaType<MapRenderFrame>();
    auto *renderer = new MapRenderWorker;
    renderer->moveToThread(&m_renderThread);
    connect(&m_renderThread, &QThread::finished, renderer, &QObject::deleteLater);
    connect(this, &MapCanvasWidget::renderRequested, renderer, &MapRenderWorker::render,
            Qt::QueuedConnection);
    connect(renderer, &MapRenderWorker::rendered, this, [this](MapRenderFrame frame) {
        if (frame.revision != m_latestRevision->load(std::memory_order_relaxed))
            return;
        m_mapCache = QPixmap::fromImage(std::move(frame.image));
        m_cachedTransform = frame.transform;
        m_renderPending = !frame.complete;
        m_generalizedFrame = frame.generalized;
        if (frame.complete)
            emit mapFrameReady();
        update();
    });
    m_renderDelay.setSingleShot(true);
    m_renderDelay.setInterval(35);
    connect(&m_renderDelay, &QTimer::timeout, this, [this] {
        if (m_requestValid)
            emit renderRequested(m_requestedFrame);
    });
    m_renderThread.start();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] {
        invalidateMap();
        update();
    });
}

MapCanvasWidget::~MapCanvasWidget()
{
    m_renderDelay.stop();
    m_latestRevision->fetch_add(1, std::memory_order_relaxed);
    m_renderThread.quit();
    m_renderThread.wait();
}

void MapCanvasWidget::invalidateMap()
{
    m_renderDelay.stop();
    m_latestRevision->fetch_add(1, std::memory_order_relaxed);
    m_requestValid = false;
    m_renderPending = false;
    m_generalizedFrame = false;
    m_requestedFrame = {};
    m_mapCache = QPixmap();
}

// ---------------------------------------------------------------- 状态设置

void MapCanvasWidget::setMapScene(std::shared_ptr<const MapScene> scene)
{
    if (!m_multiFileMode && m_scene == scene)
        return;
    invalidateMap();
    m_multiFileMode = false;
    m_fileLayers.clear();
    clearSelection();
    m_scene = std::move(scene);
    update();
}

void MapCanvasWidget::setMapLayers(const QVector<MapSceneLayer> &layers)
{
    if (m_multiFileMode && m_fileLayers == layers)
        return;
    invalidateMap();
    m_multiFileMode = true;
    m_scene.reset();
    clearSelection();
    m_fileLayers = layers;
    update();
}

void MapCanvasWidget::setAdaptiveDetail(bool enabled)
{
    if (m_adaptiveDetail == enabled)
        return;
    m_adaptiveDetail = enabled;
    invalidateMap();
    update();
}

void MapCanvasWidget::setEmptyMessage(QString title, QString description)
{
    m_emptyTitle = std::move(title);
    m_emptyDescription = std::move(description);
    update();
}

osm::Bounds MapCanvasWidget::extentAround(double centerLon, double centerLat, double spanMeters)
{
    osm::Bounds bounds;
    bounds.valid = true;
    const double span = qBound(10.0, spanMeters, 200000.0);
    const double lon = qBound(-180.0, centerLon, 180.0);
    const double lat = qBound(-90.0, centerLat, 90.0);
    const double halfLat = span * 0.5 / 111320.0;
    const double cosLat = qMax(0.05, std::cos(qDegreesToRadians(lat)));
    const double halfLon = span * 0.5 / (111320.0 * cosLat);
    bounds.minLon = qMax(-180.0, lon - halfLon);
    bounds.maxLon = qMin(180.0, lon + halfLon);
    bounds.minLat = qMax(-90.0, lat - halfLat);
    bounds.maxLat = qMin(90.0, lat + halfLat);
    return bounds;
}

void MapCanvasWidget::setViewExtent(double centerLon, double centerLat, double spanMeters)
{
    setBounds(extentAround(centerLon, centerLat, spanMeters));
}

void MapCanvasWidget::setBounds(const osm::Bounds &bounds)
{
    m_bounds = bounds;
    m_hasBounds = bounds.valid;
    m_zoom = 1.0;
    m_pan = QPointF(); // 换了范围，旧的平移量对应的是另一套坐标系
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::clearBounds()
{
    clearSelection();
    invalidateMap();
    m_bounds = osm::Bounds{};
    m_hasBounds = false;
    m_zoom = 1.0;
    m_pan = QPointF();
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

void MapCanvasWidget::setEditingEnabled(bool enabled)
{
    if (m_editingEnabled == enabled) return;
    m_editingEnabled = enabled;
    if (!enabled) {
        cancelDrawing();
        // 停止编辑：没应用过的草稿也不该继续挂在画布上，否则它看起来像已保存
        clearDraftGeometry();
        if (m_tool==Tool::Node||m_tool==Tool::Road||m_tool==Tool::Area) setTool(Tool::Select);
    }
}
void MapCanvasWidget::cancelDrawing() { m_draft.clear(); update(); }
void MapCanvasWidget::setDraftGeometry(int type, bool area, const QVector<QPointF> &coordinates)
{
    m_pendingGeometry = coordinates;
    m_pendingArea = area && type == 1;
    m_pendingType = type;
    // 正在画的点已经交接到「待应用」态：两边都画会让节点看起来多出一倍
    m_draft.clear();
    update();
}
void MapCanvasWidget::clearDraftGeometry()
{
    if (m_pendingGeometry.isEmpty()) return;
    m_pendingGeometry.clear();
    update();
}
void MapCanvasWidget::finishDrawing()
{
    if (m_draft.size() < (m_tool==Tool::Area?3:2)) return;
    auto points=m_draft; const bool area=m_tool==Tool::Area; m_draft.clear();
    emit drawingFinished(1,area,points); update();
}
void MapCanvasWidget::paintDraft(QPainter &p)
{
    // 两种状态画在同一处：
    //   · 正在画（m_draft）：虚线 + 末点连到光标，提示还能撤回/完成；
    //   · 已画完、尚未应用（m_pendingGeometry）：实线 + 更淡的填充，提示去点「应用」。
    // 后者是「右键完成后画布上什么都没有、看起来没画上」的正面对策：
    // 画布不参与提交，只负责在应用之前把这条要素摆在那里。
    const bool drawing = !m_draft.isEmpty();
    const QVector<QPointF> &geo = drawing ? m_draft : m_pendingGeometry;
    if (geo.isEmpty()) return;

    const auto &t=ThemeManager::instance().theme(); QPolygonF points;
    points.reserve(geo.size());
    for (const auto &point:geo) points << toPixel(point.x(),point.y());
    const bool area = drawing ? (m_tool==Tool::Area) : m_pendingArea;
    const bool closed = area && points.size()>=3;

    p.save();p.setRenderHint(QPainter::Antialiasing);
    p.setPen(QPen(t.accent,2,drawing?Qt::DashLine:Qt::SolidLine));
    if (closed) {
        auto fill=t.accentSoft;fill.setAlpha(drawing?80:56);p.setBrush(fill);p.drawPolygon(points);
    } else {
        p.setBrush(Qt::NoBrush);p.drawPolyline(points);
    }
    if (drawing && m_cursorValid) p.drawLine(points.last(),toPixel(m_cursorLon,m_cursorLat));
    p.setBrush(t.bg1);for(const auto &point:points)p.drawEllipse(point,4,4);
    const QString hint = drawing
        ? tr("草稿 %1 点 · Enter/右键完成 · Backspace 撤回 · Esc 取消").arg(points.size())
        : tr("已绘制 %1 点 · 尚未应用 · 点「应用」写入工作区").arg(points.size());
    const QRect rect(12,12,qMin(width()-24,p.fontMetrics().horizontalAdvance(hint)+20),30);
    p.fillRect(rect,t.bg1);
    // 未应用状态用强调色写字：它是「还要你再点一下」的提示，不该和灰提示混同
    p.setPen(drawing?t.text0:t.accent);
    p.drawText(rect.adjusted(8,0,-8,0),Qt::AlignVCenter,hint);p.restore();
}
void MapCanvasWidget::setTool(Tool tool)
{
    if (!m_editingEnabled&&(tool==Tool::Node||tool==Tool::Road||tool==Tool::Area)) return;
    if (m_tool == tool)
        return;
    m_pickPreview->hide();
    m_draft.clear();
    m_tool = tool;
    m_dragging = false;
    m_dragButton = Qt::NoButton;
    m_zoomBox = false;
    updateToolCursor();
    update();
}

void MapCanvasWidget::setLayerVisible(int layer, bool visible)
{
    if (layer < 0 || layer >= LayerCount || m_layers[layer] == visible)
        return;
    clearSelection();
    m_layers[layer] = visible;
    invalidateMap();
    update();
}

bool MapCanvasWidget::isLayerVisible(int layer) const
{
    return (layer >= 0 && layer < LayerCount) ? m_layers[layer] : false;
}

// ---------------------------------------------------------------- 问题点标注

void MapCanvasWidget::setIssueMarkers(const QVector<IssueMarker> &markers,
                                      const QVector<int> &totals)
{
    // 超出上限的尾巴直接丢掉。这里不做「均匀抽样」之类的挑选：调用方按 id 升序
    // 传进来，取前 kMaxMarkers 条是确定性的，同一个文件每次都是同一批点，
    // 截图与报告才对得上。
    if (markers.size() > kMaxMarkers)
        m_markers = markers.mid(0, kMaxMarkers);
    else
        m_markers = markers;
    m_markerTotals = totals;
    m_focusValid = false; // 换了一批点，旧的高亮环不再有意义
    update();
}

void MapCanvasWidget::clearIssueMarkers()
{
    if (m_markers.isEmpty() && m_markerTotals.isEmpty() && !m_focusValid)
        return;
    m_markers.clear();
    m_markerTotals.clear();
    m_focusValid = false;
    update();
}

void MapCanvasWidget::focusOn(double lon, double lat, const QString &label)
{
    if (!m_hasBounds)
        return; // 没有范围就没有坐标系，标了也是错的

    m_zoom = qBound(kMinZoom, qMax(m_zoom, kFocusZoom), kMaxZoom);
    // 先把当前该点的像素位置算出来，再补上「到画面中心」的差值。顺序不能反：
    // 缩放会改变换算结果，先调平移量再缩放就偏了。
    const QPointF current = toPixel(lon, lat);
    m_pan += canvasArea().center() - current;

    highlightIssue(lon, lat, label);
    emit zoomChanged(m_zoom);
}

void MapCanvasWidget::focusOnBounds(const osm::Bounds &bounds, const QString &label)
{
    if (!m_hasBounds || !bounds.valid)
        return;

    const QRectF area = canvasArea();
    if (area.width() < 8.0 || area.height() < 8.0)
        return;

    const double centerLon = (bounds.minLon + bounds.maxLon) * 0.5;
    const double centerLat = (bounds.minLat + bounds.maxLat) * 0.5;

    const double spanLon = qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double spanLat = qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    const double midLat = (m_bounds.minLat + m_bounds.maxLat) * 0.5;
    const QSizeF base = basePlotSize(area, spanLon, spanLat, midLat);
    if (base.width() <= 0.0 || base.height() <= 0.0)
        return;

    // 两个方向各算一个「刚好装下」的倍数，取较小者，两个方向就都装得下。
    // 某一方向没有长度（节点、水平/垂直的线）就跳过它——拿 0 去除会得到无穷。
    const double targetW = bounds.maxLon - bounds.minLon;
    const double targetH = bounds.maxLat - bounds.minLat;
    double zoomX = std::numeric_limits<double>::infinity();
    double zoomY = std::numeric_limits<double>::infinity();
    if (targetW > 0.0)
        zoomX = kFocusFill * area.width() * spanLon / (targetW * base.width());
    if (targetH > 0.0)
        zoomY = kFocusFill * area.height() * spanLat / (targetH * base.height());

    const double zoom = qMin(zoomX, zoomY);
    if (!std::isfinite(zoom)) {
        // 退化成一个点：交给 focusOn 的点定位语义（含 kFocusZoom 下限），
        // 否则「缩放到一个点」会算出一个天文倍数，画面直接变空白。
        focusOn(centerLon, centerLat, label);
        return;
    }

    m_zoom = qBound(kMinZoom, zoom, kMaxZoom);

    // 平移量解析求值：设目标倍数下绘制矩形的宽高为 W/H，中心点在整幅范围里的
    // 归一化位置为 kx/ky，要让该点落在画布中心，可得 pan = W*(0.5-kx), H*(ky-0.5)。
    // （toPixel 里 x 向右增、y 向上增，所以两个式子的符号相反。）
    const double w = base.width() * m_zoom;
    const double h = base.height() * m_zoom;
    const double kx = (centerLon - m_bounds.minLon) / spanLon;
    const double ky = (centerLat - m_bounds.minLat) / spanLat;
    m_pan = QPointF(w * (0.5 - kx), h * (ky - 0.5));

    highlightIssue(centerLon, centerLat, label);
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::highlightIssue(double lon, double lat, const QString &label)
{
    if (!m_hasBounds || !std::isfinite(lon) || !std::isfinite(lat)) {
        clearIssueHighlight();
        return;
    }
    m_pickPreview->hide();
    m_focusValid = true;
    m_focusLon = lon;
    m_focusLat = lat;
    m_focusLabel = label;
    update();
}

void MapCanvasWidget::clearIssueHighlight()
{
    if (!m_focusValid)
        return;
    m_focusValid = false;
    update();
}

// ---------------------------------------------------------------- 缩放

void MapCanvasWidget::zoomIn()
{
    double lon = 0, lat = 0;
    const bool anchored = toGeo(canvasArea().center(), &lon, &lat);
    m_zoom = qMin(m_zoom * 1.35, kMaxZoom);
    if (anchored)
        m_pan += canvasArea().center() - toPixel(lon, lat);
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::zoomOut()
{
    double lon = 0, lat = 0;
    const bool anchored = toGeo(canvasArea().center(), &lon, &lat);
    m_zoom = qMax(m_zoom / 1.35, kMinZoom);
    if (anchored)
        m_pan += canvasArea().center() - toPixel(lon, lat);
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::fitToBounds()
{
    m_zoom = 1.0;
    m_pan = QPointF(); // 「适应窗口」的语义就是把整个范围摆回正中
    emit zoomChanged(m_zoom);
    update();
}

// ---------------------------------------------------------------- 坐标换算

QRectF MapCanvasWidget::canvasArea() const
{
    return QRectF(rect()).adjusted(kPad, kPad, -kPad, -kPad);
}

QSizeF MapCanvasWidget::basePlotSize(const QRectF &area, double spanLon, double spanLat,
                                     double midLat) const
{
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
    return {w, h};
}

QRectF MapCanvasWidget::plotRect() const
{
    if (!m_hasBounds)
        return {};

    const QRectF area = canvasArea();
    if (area.width() < 8.0 || area.height() < 8.0)
        return {};

    const double spanLon = qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double spanLat = qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    const double midLat = (m_bounds.minLat + m_bounds.maxLat) * 0.5;

    const QSizeF base = basePlotSize(area, spanLon, spanLat, midLat);
    QRectF rect(0, 0, base.width() * m_zoom, base.height() * m_zoom);
    rect.moveCenter(area.center() + m_pan);
    return rect;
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

    if (m_multiFileMode && m_fileLayers.isEmpty() && m_hasData) {
        paintCenteredMessage(p, area, tr("没有可见图层"),
                             tr("在左侧图层面板勾选文件及其要素类型，即可恢复显示。"), QString());
    } else if (m_hasBounds) {
        const QRectF plot = plotRect();
        paintGrid(p, plot);
        paintMap(p);
        // 问题点画在网格之上、说明文字之下：标注是这层最需要看见的东西
        paintIssueMarkers(p);
        paintFocus(p);
        paintSelection(p);
    } else if (m_hasData) {
        // 数据已解析进来，只是源文件没带范围信息（PBF 的常见情况）。
        // 这里不能沿用「尚未加载数据」，那会让用户以为解析没成功。
        paintCenteredMessage(
            p, area, tr("已加载数据，但没有地理范围信息"),
            tr("该源文件未携带范围信息（PBF 格式常见），画布无法确定要显示的地理"
               "范围。已解析 %1 个节点、%2 条路径、%3 个关系。")
                .arg(QLocale().toString(m_nodeCount), QLocale().toString(m_wayCount),
                     QLocale().toString(m_relationCount)),
            tr("请检查文件是否包含有效的节点坐标。"));
    } else if (!m_emptyTitle.isEmpty()) {
        paintCenteredMessage(p, area, m_emptyTitle, m_emptyDescription, {});
    } else {
        paintCenteredMessage(
            p, area, tr("尚未加载数据"),
            tr("用「文件 → 打开 OSM 文件…」选择 .osm / .pbf / .osmx，"
               "或把文件直接拖到本窗口，然后按 F5 开始解析。"),
            tr("解析后显示道路、建筑与水域；箭头选择要素，小手平移，放大工具可拖框；滚轮缩放，中键拖动。"));
    }
    if (m_zoomBox) {
        p.setPen(QPen(t.blue, 1.5, Qt::DashLine));
        QColor fill = t.blue; fill.setAlpha(35); p.setBrush(fill);
        p.drawRect(QRectF(m_pressPosition, m_boxEnd).normalized());
    }
    paintOverlay(p);
    paintDraft(p);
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

    // Keep the grid but skip overlapping labels in narrow feature views.
    double nextLongitudeLabel = -std::numeric_limits<double>::infinity();
    for (double lon = std::ceil(m_bounds.minLon / stepLon) * stepLon;
         lon <= m_bounds.maxLon + 1e-12; lon += stepLon) {
        const double x = toPixel(lon, m_bounds.minLat).x();
        p.setPen(QPen(t.lineSoft, 1.0, Qt::DotLine));
        p.drawLine(QPointF(x, plot.top()), QPointF(x, plot.bottom()));
        const QString label = formatDeg(lon, stepLon);
        const double labelWidth = fm.horizontalAdvance(label) + 2;
        const double left = x - labelWidth / 2;
        if (left >= nextLongitudeLabel) {
            p.setPen(t.text3);
            p.drawText(QRectF(left, plot.bottom() + 4, labelWidth, 16), Qt::AlignHCenter | Qt::AlignTop, label);
            nextLongitudeLabel = left + labelWidth + 8;
        }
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

void MapCanvasWidget::paintMap(QPainter &p)
{
    if ((!m_scene && m_fileLayers.isEmpty()) || !m_hasBounds)
        return;
    const auto plot = plotRect();
    if (plot.isEmpty())
        return;
    const double sx = plot.width() / qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double sy = plot.height() / qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    const QTransform transform(sx, 0, 0, -sy,
                               plot.left() - m_bounds.minLon * sx,
                               plot.bottom() + m_bounds.minLat * sy);
    int layers = 0;
    for (int i = 0; i < LayerCount; ++i)
        if (m_layers[i])
            layers |= 1 << i;
    const bool dark = ThemeManager::instance().effectiveMode() == ThemeMode::Dark;
    if (!m_requestValid || m_requestedFrame.transform != transform
        || m_requestedFrame.size != size() || m_requestedFrame.layers != layers
        || m_requestedFrame.dark != dark
        || m_requestedFrame.devicePixelRatio != devicePixelRatioF()) {
        m_requestedFrame.scene = m_scene;
        m_requestedFrame.fileLayers = m_fileLayers;
        m_requestedFrame.latestRevision = m_latestRevision;
        m_requestedFrame.revision = m_latestRevision->fetch_add(1, std::memory_order_relaxed) + 1;
        m_requestedFrame.transform = transform;
        m_requestedFrame.size = size();
        m_requestedFrame.layers = layers;
        m_requestedFrame.dark = dark;
        m_requestedFrame.zoom = m_zoom;
        m_requestedFrame.devicePixelRatio = devicePixelRatioF();
        m_requestedFrame.needsOverview = m_mapCache.isNull();
        m_requestedFrame.adaptiveDetail = m_adaptiveDetail;
        m_requestValid = true;
        m_renderPending = true;
        // Coalesce rapid wheel/drag events. The UI paints a cheap transformed
        // preview immediately; expensive geometry stays on the render thread.
        // A first frame has nothing to reuse. Schedule it on the next event-loop
        // turn; subsequent navigation keeps the short coalescing delay.
        m_renderDelay.start(m_mapCache.isNull() ? 0 : 35);
    }
    if (!m_mapCache.isNull()) {
        p.save();
        const auto previewTransform = m_cachedTransform.inverted() * transform;
        p.setWorldTransform(previewTransform);
        p.setRenderHint(QPainter::SmoothPixmapTransform, !m_dragging);
        p.drawPixmap(0, 0, m_mapCache);
        p.restore();
    }
}

void MapCanvasWidget::paintIssueMarkers(QPainter &p)
{
    if (m_markers.isEmpty() || !m_hasBounds)
        return;

    const Theme &t = ThemeManager::instance().theme();
    // 缩放到省级范围时成千上万个标注会糊成一片，所以每个标记画成描边圈而不是
    // 实心点：重叠时仍能看出密度，单个标记也不会盖住网格与文字。
    const QRectF visible = QRectF(rect());
    const auto transform = mapTransform();
    p.setBrush(Qt::NoBrush);
    for (const IssueMarker &marker : m_markers) {
        const QPointF pt = transform.map(QPointF(marker.lon, marker.lat));
        // 超出视野的点（缩放/平移后占绝大多数）直接跳过，省下的绘制开销很可观
        if (!visible.contains(pt))
            continue;
        const QColor color = markerColor(t, marker.kind);
        p.setPen(QPen(color, 1.6));
        const double radius = marker.kind == IssueKind::DuplicateNode ? kMarkerRadius + 1.0
                                                                      : kMarkerRadius;
        p.drawEllipse(pt, radius, radius);
        // 孤立节点与重复节点是「点本身有问题」，中心再点一下以示实心
        if (marker.kind == IssueKind::IsolatedNode
            || marker.kind == IssueKind::DuplicateNode) {
            p.setPen(Qt::NoPen);
            p.setBrush(color);
            p.drawEllipse(pt, 1.6, 1.6);
            p.setBrush(Qt::NoBrush);
        }
    }
}

void MapCanvasWidget::paintFocus(QPainter &p)
{
    if (!m_focusValid || !m_hasBounds)
        return;

    const Theme &t = ThemeManager::instance().theme();
    const QPointF pt = toPixel(m_focusLon, m_focusLat);
    const QRectF visible = QRectF(rect()).adjusted(15, 15, -15, -15);
    if (!visible.contains(pt)) {
        const QPointF delta = pt - visible.center();
        const double ratio = qMax(qAbs(delta.x()) / (visible.width() / 2),
                                  qAbs(delta.y()) / (visible.height() / 2));
        const QPointF tip = visible.center() + delta / ratio;
        const QPointF direction = delta / std::hypot(delta.x(), delta.y());
        const QPointF side(-direction.y(), direction.x());
        const QPointF base = tip - direction * 16;
        p.setPen(QPen(t.bg2, 2));
        p.setBrush(t.accent);
        p.drawPolygon(QPolygonF{tip, base + side * 7, base - side * 7});
        return;
    }

    p.setBrush(Qt::NoBrush);
    p.setPen(QPen(t.text0, 1.4, Qt::DashLine));
    p.drawEllipse(pt, kFocusRingRadius, kFocusRingRadius);

    // 十字准星：圆环只说明「附近」，交叉点才指明确切位置
    p.setPen(QPen(t.text0, 1.0));
    constexpr int kCross = 7;
    p.drawLine(QPointF(pt.x() - kFocusRingRadius - kCross, pt.y()),
               QPointF(pt.x() - kFocusRingRadius + 2, pt.y()));
    p.drawLine(QPointF(pt.x() + kFocusRingRadius - 2, pt.y()),
               QPointF(pt.x() + kFocusRingRadius + kCross, pt.y()));
    p.drawLine(QPointF(pt.x(), pt.y() - kFocusRingRadius - kCross),
               QPointF(pt.x(), pt.y() - kFocusRingRadius + 2));
    p.drawLine(QPointF(pt.x(), pt.y() + kFocusRingRadius - 2),
               QPointF(pt.x(), pt.y() + kFocusRingRadius + kCross));

    if (m_focusLabel.isEmpty())
        return;
    QFont label = font();
    label.setPointSizeF(font().pointSizeF() * 0.85);
    p.setFont(label);
    const QFontMetrics fm(label);
    const int textWidth = fm.horizontalAdvance(m_focusLabel) + 16;
    // 贴近右/下边界时改为向左/向上展开，避免标签被裁掉
    const double x = pt.x() + kFocusRingRadius + 6;
    const double y = pt.y() - fm.height() / 2.0;
    const QRectF box(x + textWidth > width() ? pt.x() - kFocusRingRadius - 6 - textWidth : x,
                     qBound(4.0, y, height() - fm.height() - 12.0), textWidth, fm.height() + 8);
    p.setPen(Qt::NoPen);
    p.setBrush(t.bg2);
    p.drawRoundedRect(box, 4, 4);
    p.setPen(t.text0);
    p.drawText(box, Qt::AlignCenter, m_focusLabel);
}

void MapCanvasWidget::paintOverlay(QPainter &p)
{
    const Theme &t = ThemeManager::instance().theme();

    QFont meta = font();
    meta.setPointSizeF(font().pointSizeF() * 0.82);
    p.setFont(meta);

    // 左上角：当前工具（仅非选择工具时提示，避免占用视觉）
    if (m_tool != Tool::Select) {
        const QString text = tr("当前工具：%1").arg(toolName(m_tool));
        const QFontMetrics fm(meta);
        const QRectF box(10, 10, std::min(width() - 20, fm.horizontalAdvance(text) + 18), fm.height() + 8);
        p.setPen(Qt::NoPen);
        p.setBrush(t.accentSoft);
        p.drawRoundedRect(box, 4, 4);
        p.setPen(t.accent);
        p.drawText(box, Qt::AlignCenter, fm.elidedText(text, Qt::ElideRight, int(box.width()) - 12));
    }

    if (m_renderPending || m_generalizedFrame) {
        const QString message = m_renderPending
            ? (m_mapCache.isNull() ? tr("正在生成地图概览…") : tr("正在绘制地图细节…"))
            : tr("差异概览 · 放大查看细节");
        const QFontMetrics metrics(meta);
        const QRectF box(12, m_tool == Tool::Select ? 12 : metrics.height() + 28,
                         metrics.horizontalAdvance(message) + 20, metrics.height() + 12);
        p.setPen(Qt::NoPen);
        p.setBrush(t.bg2);
        p.drawRoundedRect(box, 4, 4);
        p.setPen(t.text0);
        p.drawText(box, Qt::AlignCenter, message);
    }

    // 右下角：缩放级别
    const QString zoomText = tr("缩放 %1×").arg(m_zoom, 0, 'f', 2);
    const QFontMetrics fm2(meta);
    p.setPen(t.text2);
    p.drawText(QRectF(width() - fm2.horizontalAdvance(zoomText) - 14, height() - 26,
                      fm2.horizontalAdvance(zoomText), 18),
               Qt::AlignRight | Qt::AlignVCenter, zoomText);

    // Place the ground-distance scale above the coordinate readout. Calculate
    // it from the current view, even while the background map is rendering.
    double scaleLatitude = 0;
    const QRectF plot = plotRect();
    if (!plot.isEmpty() && toGeo(QPointF(width() * .5, height() - 45), nullptr, &scaleLatitude)) {
        const auto scale = mapScale(qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan)
                                        / plot.width(), scaleLatitude,
                                    std::min(140.0, width() * .32));
        if (scale.pixels > 0) {
            const QString label = scale.meters >= 1000
                ? tr("%1 千米").arg(QLocale().toString(scale.meters / 1000, 'g', 4))
                : tr("%1 米").arg(QLocale().toString(scale.meters, 'g', 4));
            const double boxWidth = std::max(scale.pixels, double(fm2.horizontalAdvance(label))) + 20;
            const QRectF box(12, height() - 36 - fm2.height() - 20, boxWidth, fm2.height() + 20);
            p.setPen(Qt::NoPen);
            p.setBrush(t.bg1);
            p.drawRoundedRect(box, 4, 4);
            p.setPen(t.text0);
            p.drawText(box.adjusted(10, 2, -10, -12), Qt::AlignLeft | Qt::AlignVCenter, label);
            const double x = box.left() + 10, y = box.bottom() - 7;
            p.setPen(QPen(t.text0, 1.5));
            p.drawLine(QPointF(x, y), QPointF(x + scale.pixels, y));
            for (double part : {0.0, .5, 1.0})
                p.drawLine(QPointF(x + scale.pixels * part, y - 4),
                           QPointF(x + scale.pixels * part, y + 1));
        }
    }

    // 左下角：光标经纬度
    if (m_cursorValid) {
        const QString pos = QStringLiteral("%1, %2")
                                .arg(QString::number(m_cursorLat, 'f', 6),
                                     QString::number(m_cursorLon, 'f', 6));
        p.setPen(t.text2);
        p.drawText(QRectF(12, height() - 26, 260, 18), Qt::AlignLeft | Qt::AlignVCenter, pos);
    }

    // 右上角：问题点图例。颜色是唯一的语义载体，没有图例就只能猜
    {
        const IssueKind kinds[] = { IssueKind::DanglingConfirmed,
                                    IssueKind::DanglingUnconfirmed, IssueKind::IsolatedNode,
                                    IssueKind::DuplicateNode, IssueKind::MissingRoadName,
                                    IssueKind::RoadClassSuggestion, IssueKind::OnewayIssue };
        // 画出来的点数
        int drawn[IssueKindCount] = {};
        for (const IssueMarker &marker : m_markers)
            ++drawn[int(marker.kind)];
        // 图例要报的是「一共多少」，有权威计数时以它为准；画布只画得下前若干个
        int totals[IssueKindCount] = {};
        for (int i = 0; i < IssueKindCount; ++i)
            totals[i] = i < m_markerTotals.size() ? m_markerTotals.at(i) : drawn[i];

        bool any = false;
        for (int i = 0; i < IssueKindCount; ++i)
            any = any || totals[i] > 0;
        if (!any)
            return;   // 没有任何标注也没有计数，不画空图例

        const QFontMetrics fm(meta);
        const int rowH = fm.height() + 4;
        const QLocale locale;
        int textWidth = 0;
        QStringList labels;
        for (int i = 0; i < IssueKindCount; ++i) {
            const QString total = locale.toString(totals[i]);
            labels << (drawn[i] < totals[i]
                           // 截断时把「一共多少」和「画了多少」一起说清楚
                           ? tr("%1 %2（画布显示 %3）")
                                 .arg(markerLegend(kinds[i]), total, locale.toString(drawn[i]))
                           : QStringLiteral("%1 %2").arg(markerLegend(kinds[i]), total));
            textWidth = qMax(textWidth, fm.horizontalAdvance(labels.last()));
        }
        const int boxW = textWidth + 34;
        const int boxH = rowH * IssueKindCount + 10;
        const QRectF box(width() - boxW - 12, 10, boxW, boxH);

        p.setPen(Qt::NoPen);
        p.setBrush(t.bg2);
        p.drawRoundedRect(box, 4, 4);
        p.setPen(QPen(t.line, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(box, 4, 4);

        for (int i = 0; i < IssueKindCount; ++i) {
            const double cy = box.top() + 5 + rowH * i + rowH / 2.0;
            p.setPen(QPen(markerColor(t, kinds[i]), 1.6));
            p.setBrush(markerColor(t, kinds[i]));
            p.drawEllipse(QPointF(box.left() + 12, cy), 4.0, 4.0);
            p.setBrush(Qt::NoBrush);
            p.setPen(t.text1);
            p.drawText(QRectF(box.left() + 22, cy - rowH / 2.0, boxW - 26, rowH),
                       Qt::AlignLeft | Qt::AlignVCenter, labels.at(i));
        }
    }
}

// ---------------------------------------------------------------- 交互

QTransform MapCanvasWidget::mapTransform() const
{
    const auto plot = plotRect();
    if (plot.isEmpty()) return {};
    const double sx = plot.width() / qMax(m_bounds.maxLon - m_bounds.minLon, kMinSpan);
    const double sy = plot.height() / qMax(m_bounds.maxLat - m_bounds.minLat, kMinSpan);
    return QTransform(sx, 0, 0, -sy, plot.left() - m_bounds.minLon * sx,
                      plot.bottom() + m_bounds.minLat * sy);
}

void MapCanvasWidget::updateToolCursor()
{
    if (m_tool == Tool::Select) setCursor(Qt::ArrowCursor);
    else if (m_tool == Tool::Pan) setCursor(Qt::OpenHandCursor);
    else if (m_tool == Tool::ZoomIn || m_tool == Tool::ZoomOut) {
        QPixmap cursor(28, 28); cursor.fill(Qt::transparent);
        QPainter painter(&cursor);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(Qt::black, 2)); painter.setBrush(Qt::white);
        painter.drawEllipse(QRectF(2, 2, 16, 16));
        painter.drawLine(16, 16, 24, 24); painter.drawLine(6, 10, 14, 10);
        if (m_tool == Tool::ZoomIn) painter.drawLine(10, 6, 10, 14);
        painter.end(); setCursor(QCursor(cursor, 10, 10));
    } else setCursor(Qt::CrossCursor);
}

void MapCanvasWidget::zoomAt(const QPointF &pixel, double factor)
{
    if (!m_hasBounds) return;
    m_pickPreview->hide();
    double lon, lat;
    toGeo(pixel, &lon, &lat);
    m_zoom = qBound(kMinZoom, m_zoom * factor, kMaxZoom);
    m_pan += pixel - toPixel(lon, lat);
    emit zoomChanged(m_zoom);
    update();
}

void MapCanvasWidget::clearSelection()
{
    m_pickPreview->hide();
    if (m_candidates.isEmpty() && !m_selected.valid()) return;
    m_candidates.clear(); m_selected = {};
    m_pickIndex = -1;
    emit selectionChanged(); update();
}

void MapCanvasWidget::selectFeature(const MapSelection &selection)
{
    if(!selection.valid())return;
    if(m_multiFileMode) {
        bool visible=false;
        for(const auto &layer:m_fileLayers) if(layer.id==selection.fileId&&layer.scene==selection.scene&&
            (layer.elements&(1<<selection.layer))) {visible=true;break;}
        if(!visible)return;
    }
    m_pickPreview->hide();
    m_candidates={selection};m_selected=selection;m_pickIndex=0;emit selectionChanged();update();
}
void MapCanvasWidget::selectCandidate(int index)
{
    if (index < 0 || index >= m_candidates.size()) return;
    const auto &hit = m_candidates[index];
    if (hit.scene == m_selected.scene && hit.layer == m_selected.layer &&
        hit.index == m_selected.index && hit.fileId == m_selected.fileId) return;
    m_selected = hit;
    m_pickIndex = index;
    if (m_pickPreview->isVisible())
        updatePickPreview();
    emit selectionChanged(); update();
}

QString MapCanvasWidget::featureName(const MapSelection &selection)
{
    const auto tags = selection.tags();
    for (const auto *key : {"name", "name:zh", "name:en", "ref"}) {
        for (const auto &tag : tags) {
            if (tag.key == QLatin1String(key) && !tag.value.trimmed().isEmpty())
                return tag.value.simplified();
        }
    }
    return tr("未命名要素");
}

QString MapCanvasWidget::featureType(const MapSelection &selection)
{
    if (selection.layer == NodeLayer)
        return tr("节点");
    if (selection.layer == RelationLayer)
        return tr("关系");
    return tr("路径");
}

void MapCanvasWidget::showPickPreview(const QPoint &anchor)
{
    if (m_candidates.isEmpty())
        return;
    const QSignalBlocker blocker(m_pickList);
    m_pickList->clear();
    for (const auto &hit : std::as_const(m_candidates)) {
        const QString name = featureName(hit);
        const QString identity = tr("%1 · %2").arg(featureType(hit)).arg(hit.id());
        auto *item = new QListWidgetItem(tr("%1 · %2").arg(name, identity), m_pickList);
        item->setToolTip(tr("%1\n%2\n%3").arg(name, identity, QFileInfo(hit.fileId).fileName()));
    }
    const bool hasChoices = m_candidates.size() > 1;
    m_pickList->setVisible(hasChoices);
    if (hasChoices)
        m_pickList->setFixedHeight(qMin(5, int(m_candidates.size())) * m_pickList->sizeHintForRow(0) + 4);
    updatePickPreview();
    m_pickPreview->adjustSize();
    m_pickAnchor = anchor;
    positionPickPreview();
    m_pickPreview->show();
    m_pickPreview->raise();
}

void MapCanvasWidget::positionPickPreview()
{
    const QPoint anchor = m_pickAnchor;
    const QSize size = m_pickPreview->size();
    const int x = anchor.x() + 14 + size.width() > width() ? anchor.x() - size.width() - 14 : anchor.x() + 14;
    const int y = anchor.y() + 10 + size.height() > height() ? anchor.y() - size.height() - 10 : anchor.y() + 10;
    m_pickPreview->move(qBound(4, x, qMax(4, width() - size.width() - 4)),
                        qBound(4, y, qMax(4, height() - size.height() - 4)));
}

void MapCanvasWidget::updatePickPreview()
{
    if (!m_selected.valid())
        return;
    const QString name = featureName(m_selected);
    m_pickTitle->setText(m_pickTitle->fontMetrics().elidedText(name, Qt::ElideRight, m_pickPreview->width() - 20));
    m_pickTitle->setToolTip(name);
    m_pickMetadata->setText(tr("%1 · OSM ID %2").arg(featureType(m_selected)).arg(m_selected.id()));
    const QSignalBlocker blocker(m_pickList);
    m_pickList->setCurrentRow(m_pickIndex);
}
bool MapCanvasWidget::cursorGeo(double *lon, double *lat) const
{
    if (!m_cursorValid || !m_hasBounds) return false;
    if (lon) *lon = m_cursorLon;
    if (lat) *lat = m_cursorLat;
    return true;
}

bool MapCanvasWidget::rightClickGeo(double *lon, double *lat) const
{
    if (!m_rightClickValid) return false;
    if (lon) *lon = m_rightClickLon;
    if (lat) *lat = m_rightClickLat;
    return true;
}

void MapCanvasWidget::pickElement(const QPointF &pixel, bool preview)
{
    clearSelection();
    const auto transform = mapTransform();
    bool invertible = false;
    const auto inverse = transform.inverted(&invertible);
    if (!invertible) return;
    constexpr double tolerance = 7.0;
    const auto query = inverse.mapRect(QRectF(pixel - QPointF(tolerance, tolerance), QSizeF(14, 14)));
    const auto geo = inverse.map(pixel);
    struct Hit { MapSelection selection; double score; int order; };
    QVector<Hit> hits;
    const auto less = [](const Hit &a, const Hit &b) {
        if (a.score != b.score) return a.score < b.score;
        if (a.order != b.order) return a.order > b.order;
        return a.selection.id() < b.selection.id();
    };
    const auto add = [&](MapSelection selection, double score, int order) {
        Hit hit{std::move(selection), score, order};
        const auto pos = std::lower_bound(hits.begin(), hits.end(), hit, less);
        if (pos == hits.end() && hits.size() >= 32) return;
        hits.insert(pos, std::move(hit));
        if (hits.size() > 32) hits.removeLast();
    };
    auto layers = m_fileLayers;
    if (!m_multiFileMode && m_scene) layers = {{QString(), m_scene, 7}};
    for (int order = int(layers.size()) - 1; order >= 0; --order) {
        const auto &layer = layers[order];
        if (!layer.scene) continue;
        const auto &scene = *layer.scene;
        if ((layer.elements & 1) && m_layers[0] && (scene.densePoints || scene.points.size() < 2000 || m_zoom >= 8)) {
            for (int index : scene.queryPoints(query)) {
                if (index >= scene.pointIds.size() || !layer.includesPoint(index)) continue;
                const auto delta = transform.map(scene.points[index]) - pixel;
                const double distance = std::hypot(delta.x(), delta.y());
                if (distance <= tolerance) add({layer.id, layer.scene, 0, index}, distance, order);
            }
        }
        for (int index : scene.queryFeatures(query)) {
            const auto &feature = scene.features[index];
            if (!(layer.elements & (1 << feature.layer)) || !m_layers[feature.layer]
                || !layer.includesFeature(feature)) continue;
            const auto &b = feature.bounds;
            if (b.left() > query.right() || b.right() < query.left() ||
                b.top() > query.bottom() || b.bottom() < query.top()) continue;
            const auto screen = transform.mapRect(b);
            const double minimumSize = feature.area ? (feature.style == MapFeature::Building ? 1.5 : .7) : .7;
            if (screen.width() < minimumSize && screen.height() < minimumSize &&
                feature.style != MapFeature::MajorRoad && feature.style != MapFeature::Waterway) continue;
            double distance = std::numeric_limits<double>::max();
            QPointF previous;
            for (int i = 0; i < feature.path.elementCount(); ++i) {
                const auto e = feature.path.elementAt(i);
                const auto current = transform.map(QPointF(e.x, e.y));
                if (!e.isMoveTo()) {
                    const auto segment = current - previous;
                    const double length = segment.x() * segment.x() + segment.y() * segment.y();
                    const auto offset = pixel - previous;
                    const double t = length > 0 ? std::clamp((offset.x() * segment.x() + offset.y() * segment.y()) / length, 0.0, 1.0) : 0;
                    const auto delta = offset - segment * t;
                    distance = std::min(distance, std::hypot(delta.x(), delta.y()));
                }
                previous = current;
            }
            if (distance <= tolerance) add({layer.id, layer.scene, feature.layer, index}, 10 + distance, order);
            else if (feature.area && feature.path.contains(geo))
                add({layer.id, layer.scene, feature.layer, index}, 100, order);
        }
    }
    for (const auto &hit : hits) m_candidates.append(hit.selection);
    if (!m_candidates.isEmpty()) {
        m_selected = m_candidates.first();
        m_pickIndex = 0;
        if (preview)
            showPickPreview(pixel.toPoint());
    }
    emit selectionChanged(); update();
}

void MapCanvasWidget::paintSelection(QPainter &p)
{
    if (!m_selected.valid()) return;
    p.save();
    const QColor color("#00a6e8");
    if (m_selected.layer == 0) {
        const auto point = mapTransform().map(m_selected.scene->points[m_selected.index]);
        p.setPen(QPen(Qt::white, 5)); p.setBrush(Qt::NoBrush); p.drawEllipse(point, 7, 7);
        p.setPen(QPen(color, 2.5)); p.drawEllipse(point, 7, 7);
        p.drawLine(point + QPointF(-10, 0), point + QPointF(10, 0));
        p.drawLine(point + QPointF(0, -10), point + QPointF(0, 10));
    } else {
        const auto &feature = m_selected.scene->features[m_selected.index];
        p.setWorldTransform(mapTransform());
        QPen halo(Qt::white, 6); halo.setCosmetic(true);
        p.setPen(halo); p.setBrush(Qt::NoBrush); p.drawPath(feature.path);
        QPen outline(color, 3); outline.setCosmetic(true); p.setPen(outline);
        QColor fill = color; fill.setAlpha(45);
        if (feature.area) p.setBrush(fill);
        p.drawPath(feature.path);
    }
    p.restore();
}

void MapCanvasWidget::keyPressEvent(QKeyEvent *event)
{
    if (m_pickPreview->isVisible() && m_candidates.size() > 1 &&
        (event->key() == Qt::Key_Up || event->key() == Qt::Key_Down)) {
        selectCandidate(qBound(0, m_pickIndex + (event->key() == Qt::Key_Up ? -1 : 1), int(m_candidates.size()) - 1));
        event->accept();
        return;
    }
    if (m_editingEnabled && (m_tool==Tool::Road||m_tool==Tool::Area)) {
        if (event->key()==Qt::Key_Return||event->key()==Qt::Key_Enter) {finishDrawing();event->accept();return;}
        if (event->key()==Qt::Key_Backspace) {if(!m_draft.isEmpty())m_draft.removeLast();update();event->accept();return;}
    }
    if (event->key() == Qt::Key_Escape) {
        cancelDrawing();
        m_zoomBox = false; m_dragging = false; m_dragButton = Qt::NoButton;
        clearSelection(); updateToolCursor(); update(); event->accept(); return;
    }
    QWidget::keyPressEvent(event);
}

void MapCanvasWidget::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (m_pickPreview && m_pickPreview->isVisible())
        positionPickPreview();
}

void MapCanvasWidget::contextMenuEvent(QContextMenuEvent *event)
{
    // 右键刚刚用来结束绘制的那一次点击不再弹菜单：两个动作挤在同一次按键上，
    // 弹出来的菜单必然挡住用户正要看的草稿结果。
    if (m_suppressContextMenu) { m_suppressContextMenu = false; event->accept(); return; }
    if (!m_hasBounds) return; // 空画布上只有缩放类命令，弹出菜单只是干扰
    // 记下右键点击处的经纬度：菜单里的「粘贴」要落在鼠标指的地方
    m_rightClickValid = toGeo(event->pos(), &m_rightClickLon, &m_rightClickLat);
    // 选择工具下先选中鼠标下的要素：右键菜单里的复制/删除作用于「我点的那一个」，
    // 而不是上一次选择的某一个。点空白处即清空选择，菜单项随之禁用。
    if (m_editingEnabled && m_tool == Tool::Select)
        pickElement(event->pos());
    emit contextMenuRequested(event->globalPos());
    event->accept();
}

void MapCanvasWidget::mousePressEvent(QMouseEvent *event)
{
    m_pickPreview->hide();
    setFocus();
    if (m_editingEnabled && event->button()==Qt::RightButton && (m_tool==Tool::Road||m_tool==Tool::Area)) {
        m_suppressContextMenu = true; // 这次右键属于「完成草稿」，不弹菜单
        finishDrawing();event->accept();return;
    }
    if (!m_hasBounds) { QWidget::mousePressEvent(event); return; }
    m_pressPosition = event->position();
    if (event->button() == Qt::MiddleButton ||
        (event->button() == Qt::LeftButton && m_tool == Tool::Pan)) {
        m_zoomBox = false;
        m_dragging = true;
        m_dragButton = event->button();
        m_dragPosition = event->position();
        setCursor(Qt::ClosedHandCursor);
    } else if (event->button() == Qt::LeftButton && (m_tool == Tool::ZoomIn || m_tool == Tool::ZoomOut)) {
        m_zoomBox = true;
        m_boxEnd = event->position();
    }
    event->accept();
}

void MapCanvasWidget::mouseReleaseEvent(QMouseEvent *event)
{
    if (m_editingEnabled && event->button()==Qt::LeftButton && !m_dragging && m_hasBounds &&
        (m_tool==Tool::Node||m_tool==Tool::Road||m_tool==Tool::Area) &&
        (event->position()-m_pressPosition).manhattanLength()<6) {
        double lon=0,lat=0;
        if (toGeo(event->position(),&lon,&lat) && lon>=-180&&lon<=180&&lat>=-90&&lat<=90) {
            if (m_tool==Tool::Node) emit drawingFinished(0,false,QVector<QPointF>{{lon,lat}});
            else if (m_draft.isEmpty()||m_draft.last()!=QPointF(lon,lat)) m_draft.append({lon,lat});
        }
        update();event->accept();return;
    }
    if (m_dragging && event->button() == m_dragButton) {
        m_pan += event->position() - m_dragPosition;
        m_dragging = false;
        m_dragButton = Qt::NoButton;
        updateToolCursor();
    } else if (event->button() == Qt::LeftButton && m_hasBounds) {
        if (m_zoomBox) {
            m_zoomBox = false;
            const auto box = QRectF(m_pressPosition, event->position()).normalized();
            if (box.width() >= 6 && box.height() >= 6) {
                double lon, lat;
                toGeo(box.center(), &lon, &lat);
                const double ratio = std::max(1.0, std::min(width() / box.width(), height() / box.height()));
                const double factor = m_tool == Tool::ZoomOut ? 1.0 / ratio : ratio;
                m_zoom = qBound(kMinZoom, m_zoom * factor, kMaxZoom);
                m_pan += QPointF(width() / 2.0, height() / 2.0) - toPixel(lon, lat);
                emit zoomChanged(m_zoom);
            } else zoomAt(event->position(), m_tool == Tool::ZoomOut ? .5 : 2.0);
        }
        else if (m_tool == Tool::Select && (event->position() - m_pressPosition).manhattanLength() < 6) {
            pickElement(event->position(), true);
            // 点空白 = 不再打算改刚才那条要素。这里必须显式通知：pickElement()
            // 的 clearSelection() 在「本来就没选中」时不会发 selectionChanged，
            // 靠那个信号根本收不到这次点击。
            if (!m_selected.valid())
                emit blankClicked();
        }
    }
    update();
    event->accept();
}

void MapCanvasWidget::mouseMoveEvent(QMouseEvent *event)
{
    if (m_zoomBox) m_boxEnd = event->position();
    if (m_dragging) {
        m_pan += event->position() - m_dragPosition;
        m_dragPosition = event->position();
    }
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
    m_pickPreview->hide();
    if (!m_hasBounds) {
        QWidget::wheelEvent(event);
        return;
    }
    // 以 1.2 为底按滚轮步数连续缩放，避免一次滚动跳变过大
    double anchorLon = 0, anchorLat = 0;
    toGeo(event->position(), &anchorLon, &anchorLat);
    const double steps = event->angleDelta().y() / 120.0;
    m_zoom = qBound(kMinZoom, m_zoom * std::pow(1.2, steps), kMaxZoom);
    m_pan += event->position() - toPixel(anchorLon, anchorLat);
    emit zoomChanged(m_zoom);
    update();
    event->accept();
}

void MapCanvasWidget::dragEnterEvent(QDragEnterEvent *event)
{
    app::DatabaseTable table;
    if (databaseTableFromMimeData(event->mimeData(), &table)
        || !browserFileFromMimeData(event->mimeData()).isEmpty()
        || event->mimeData()->hasUrls())
        event->acceptProposedAction();
}

void MapCanvasWidget::dropEvent(QDropEvent *event)
{
    app::DatabaseTable table;
    if (databaseTableFromMimeData(event->mimeData(), &table)) {
        emit databaseTableDropped(table);
        event->acceptProposedAction();
        return;
    }
    const QString browserPath = browserFileFromMimeData(event->mimeData());
    if (!browserPath.isEmpty()) {
        emit browserFileDropped(browserPath);
        event->acceptProposedAction();
        return;
    }

    QStringList paths;
    for (const auto &url : event->mimeData()->urls())
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    if (!paths.isEmpty())
        emit filesDropped(paths);
    event->acceptProposedAction();
}

} // namespace app
