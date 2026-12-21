// ============================================================================
// 中央地图画布
// 显示后台生成的 OSM 线面几何和节点，支持图层开关、缩放和平移；
// 拓扑问题标记与地图使用同一经纬度坐标变换。
// ============================================================================

#pragma once

#include "data/osm/osmdata.h"
#include "databasetable.h"
#include "mapscene.h"
#include "maprenderer.h"

#include <QString>
#include <QPixmap>
#include <QVector>
#include <QWidget>
#include <QThread>
#include <QTimer>

class QFrame;
class QLabel;
class QListWidget;

namespace app {

class MapCanvasWidget : public QWidget
{
    Q_OBJECT
public:
    // 地图浏览工具与预留的绘制工具
    enum class Tool {
        Select,
        Pan,
        ZoomIn,
        ZoomOut,
        Node,
        Road,
        Area,
    };

    // 图层编号，与 LayersDock 的三行一一对应
    enum Layer {
        NodeLayer = 0,
        WayLayer,
        RelationLayer,
        LayerCount
    };

    // 问题点类型。刻意不复用 osm::qa::IssueType：那是算法层的口径（三类问题），
    // 而画布需要区分的是「确认断链」与「待确认」——这是视觉上的四种标记，
    // 让画布去理解算法枚举的语义只会把两层绑死。
    enum class IssueKind {
        DanglingConfirmed,   // 确认断链（红）
        DanglingUnconfirmed, // 待确认的悬挂端点（黄）
        IsolatedNode,        // 孤立节点（蓝）
        DuplicateNode,       // 重复节点组（橙）
        MissingRoadName,     // 道路名称缺失（紫）
        RoadClassSuggestion, // 道路等级建议（青）
        OnewayIssue,         // 单行标识待核实（黄）
    };
    static constexpr int IssueKindCount = 7;

    // 一个待标注的问题点
    struct IssueMarker {
        double lon = 0.0;
        double lat = 0.0;
        IssueKind kind = IssueKind::DanglingConfirmed;
    };

    explicit MapCanvasWidget(QWidget *parent = nullptr);
    ~MapCanvasWidget() override;
    bool isMapRendering() const { return m_renderPending; }
    bool isMapOverview() const { return m_generalizedFrame; }
    void setAdaptiveDetail(bool enabled);
    void setEmptyMessage(QString title, QString description);

    void setMapScene(std::shared_ptr<const MapScene> scene);
    void setMapLayers(const QVector<MapSceneLayer> &layers);
    void setBounds(const osm::Bounds &bounds);
    // 新建的空白图层还没有任何要素，工作区算不出地理范围；但画布上的网格、
    // 坐标换算（经纬度↔像素）与绘制工具都依赖范围，没有范围就什么也做不了。
    // 按中心点与范围边长（米）构造一个 WGS84 经纬度范围并应用到画布。
    static osm::Bounds extentAround(double centerLon, double centerLat, double spanMeters);
    void setViewExtent(double centerLon, double centerLat, double spanMeters);
    osm::Bounds viewBounds() const { return m_bounds; }
    void clearBounds();
    bool hasBounds() const { return m_hasBounds; }

    // ---- 问题点标注（拓扑检查结果）----
    // 超出 kMaxMarkers 的部分被丢弃：标注是给人看的视觉提示，几十万个点既画
    // 不动也看不清；调用方按 id 升序手工数出前若干个，截断因此是确定性的。
    //
    // totals 是图例用的权威计数，按 IssueKind 下标给出（空表示不提供）。画布上
    // 只画得下前若干个点，但图例必须说「一共有多少个」：否则面板写着确认断链
    // 24618、图例却按实际画出的点写 387，两边对不上，用户会以为结果不可信。
    // 有 totals 时图例按它显示，并注明画布实际画了多少。
    void setIssueMarkers(const QVector<IssueMarker> &markers,
                         const QVector<int> &totals = QVector<int>());
    void clearIssueMarkers();
    void highlightIssue(double lon, double lat, const QString &label);
    void clearIssueHighlight();
    bool hasIssueMarkers() const { return !m_markers.isEmpty(); }
    int issueMarkerCount() const { return m_markers.size(); }
    // 把某个经纬度移到视野中央并放大到可辨识的倍数，同时用高亮环标出它
    void focusOn(double lon, double lat, const QString &label);
    // 把一整条要素（路径/关系）缩放到视野里：按矩形算倍数与平移量，中心对齐。
    // 退化矩形（节点、水平/垂直的线）沿用 focusOn 的点定位语义。
    void focusOnBounds(const osm::Bounds &bounds, const QString &label);

    // 告知画布「数据是否已加载」以及要素计数。与 setBounds() 相互独立：
    // 解析 PBF 会得到「已加载 + 无范围」，关闭文件则回到「未加载」。
    void setDataSummary(bool loaded, qint64 nodes, qint64 ways, qint64 relations);
    bool hasData() const { return m_hasData; }

    void setEditingEnabled(bool enabled);
    void cancelDrawing();
    void setTool(Tool tool);
    Tool tool() const { return m_tool; }

    // ---- 待应用的草稿几何 ----
    // 绘制完成（右键/Enter）到点「应用」之间这段，要素还没写进工作区，但必须
    // 立刻在画布上看得见：否则用户会以为没画上，转头又点一次绘制工具。
    // 画布只负责「摆在那里」，不参与提交；应用/取消/新建都由外面显式清除。
    void setDraftGeometry(int type, bool area, const QVector<QPointF> &coordinates);
    void clearDraftGeometry();
    bool hasDraftGeometry() const { return !m_pendingGeometry.isEmpty(); }
    /** 正在画、还没落到草稿几何上的点。查找跳转时用它判断要不要提示
     *  「你画到一半」——半张草稿不能因为跳到别处就静默清掉。 */
    bool hasDraft() const { return !m_draft.isEmpty(); }

    void setLayerVisible(int layer, bool visible);
    bool isLayerVisible(int layer) const;

    double zoom() const { return m_zoom; }
    // 鼠标所在经纬度（已换算到地理坐标）。鼠标不在画布上或没有范围时返回
    // false——右键「粘贴到此处」靠它决定落点。
    bool cursorGeo(double *lon, double *lat) const;
    // 最近一次右键菜单点击处的经纬度；菜单里「粘贴」用它当落点。菜单关闭后
    // 该值失效，不会影响之后用 Ctrl+V 的粘贴位置。
    bool rightClickGeo(double *lon, double *lat) const;
    const QVector<MapSelection> &selectionCandidates() const { return m_candidates; }
    MapSelection selectedElement() const { return m_selected; }
    static QString featureName(const MapSelection &selection);
    static QString featureType(const MapSelection &selection);
    void selectCandidate(int index);
    void selectFeature(const app::MapSelection &selection);
    void clearSelection();

public slots:
    void zoomIn();
    void zoomOut();
    void fitToBounds();

signals:
    void fileDropped(const QString &localPath);
    void filesDropped(const QStringList &paths);
    void browserFileDropped(const QString &path);
    /** 数据库表格被拖到画布上：由主窗口确认后导入为图层。 */
    void databaseTableDropped(const app::DatabaseTable &table);
    void cursorMoved(double lon, double lat);
    void zoomChanged(double zoom);
    void renderRequested(app::MapRenderRequest request);
    void mapFrameReady();
    void selectionChanged();
    void drawingFinished(int type, bool area, const QVector<QPointF> &coordinates);
    /** 选择工具下左键点在空白处（没点中任何要素）。主窗口据此把「当前地物」
     *  重置为「无」：点空白就是「我不打算改那条要素了」，否则下一次「应用」
     *  会把上一条要素的标签又写一遍。 */
    void blankClicked();
    // 右键菜单：画布只负责「在哪儿、点到了什么」，菜单内容与动作归主窗口，
    // 这样菜单项与菜单栏共用同一批 QAction（快捷键与启用状态天然一致）。
    void contextMenuRequested(const QPoint &globalPos);

protected:
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void contextMenuEvent(QContextMenuEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    // 范围矩形在控件坐标系中的位置（已应用缩放）；无有效范围时返回空矩形
    QRectF plotRect() const;
    QPointF toPixel(double lon, double lat) const;
    bool toGeo(const QPointF &pixel, double *lon, double *lat) const;

    void paintCenteredMessage(QPainter &p, const QRectF &area, const QString &title,
                              const QString &hint, const QString &footer);
    void paintGrid(QPainter &p, const QRectF &plot);
    void paintMap(QPainter &p);
    void invalidateMap();
    QPixmap m_mapCache;
    QTransform m_cachedTransform;
    MapRenderRequest m_requestedFrame;
    bool m_requestValid = false;
    bool m_renderPending = false;
    bool m_adaptiveDetail = false;
    bool m_generalizedFrame = false;
    QString m_emptyTitle;
    QString m_emptyDescription;
    QTimer m_renderDelay;
    QThread m_renderThread;
    std::shared_ptr<std::atomic<quint64>> m_latestRevision =
        std::make_shared<std::atomic<quint64>>(0);
    std::shared_ptr<const MapScene> m_scene;
    QVector<MapSceneLayer> m_fileLayers;
    bool m_multiFileMode = false;
    QVector<MapSelection> m_candidates;
    MapSelection m_selected;
    void pickElement(const QPointF &pixel, bool preview = false);
    void showPickPreview(const QPoint &anchor);
    void updatePickPreview();
    void positionPickPreview();
    QFrame *m_pickPreview = nullptr;
    QLabel *m_pickTitle;
    QLabel *m_pickMetadata;
    QListWidget *m_pickList;
    int m_pickIndex = -1;
    QPoint m_pickAnchor;
    void paintSelection(QPainter &p);
    QTransform mapTransform() const;
    void updateToolCursor();
    void zoomAt(const QPointF &pixel, double factor);
    bool m_zoomBox = false;
    QPointF m_pressPosition;
    QPointF m_boxEnd;
    Qt::MouseButton m_dragButton = Qt::NoButton;
    bool m_dragging = false;
    QPointF m_dragPosition;
    void paintIssueMarkers(QPainter &p);
    void paintFocus(QPainter &p);
    void paintOverlay(QPainter &p);

    // 范围矩形四周的可用区域（去掉留白），plotRect() 与 focusOn() 共用
    QRectF canvasArea() const;
    // 倍数 1、平移 0 时绘制矩形的大小（已按 cos(纬度) 做纵横比修正）。
    // plotRect() 与 focusOnBounds() 共用，避免两处各写一份纵横比规则。
    QSizeF basePlotSize(const QRectF &area, double spanLon, double spanLat, double midLat) const;

    osm::Bounds m_bounds;
    bool m_hasBounds = false;
    bool m_hasData = false;
    qint64 m_nodeCount = 0;
    qint64 m_wayCount = 0;
    qint64 m_relationCount = 0;
    double m_zoom = 1.0;
    // 范围矩形的平移量（像素）。normalize 后范围矩形不再总是居中，
    // fitToBounds() 会把平移量归零。
    QPointF m_pan;
    QVector<IssueMarker> m_markers;
    QVector<int> m_markerTotals;   // 图例用的权威计数，见 setIssueMarkers()
    bool m_focusValid = false;
    double m_focusLon = 0.0;
    double m_focusLat = 0.0;
    QString m_focusLabel;
    Tool m_tool = Tool::Select;
    bool m_editingEnabled = false;
    bool m_suppressContextMenu = false;
    bool m_rightClickValid = false;
    double m_rightClickLon = 0.0;
    double m_rightClickLat = 0.0;
    QVector<QPointF> m_draft;
    QVector<QPointF> m_pendingGeometry;  // 已画完、尚未应用的草稿
    bool m_pendingArea = false;
    int m_pendingType = 1;
    void finishDrawing();
    void paintDraft(QPainter &p);
    bool m_layers[LayerCount] = { true, true, true };
    bool m_cursorValid = false;
    double m_cursorLon = 0.0;
    double m_cursorLat = 0.0;
};

} // namespace app
