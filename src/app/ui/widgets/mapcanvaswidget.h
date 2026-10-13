// ============================================================================
// mapcanvaswidget.h —— 中央地图画布（本阶段为自绘占位实现）
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：占据主窗口中央区域，展示数据的地理范围——经纬度网格、边界矩形与
//       四角坐标、当前工具与缩放级别。
// 思路：仿 merkaartor 的中央画布位置。本阶段只做「范围可视化 + 交互骨架」，
//       真正的要素几何渲染留待后续版本（见文件末尾的 TODO 标记）。所有坐标
//       换算集中在中缀函数 toPixel()/toGeo()，替换渲染实现时无需改交互代码。
// 注意：「是否已加载数据」与「是否有地理范围」是两件独立的事，因此这里维护
//       两个标志位、画布有三种状态：
//         · 未加载数据         → 引导用户打开文件的空态
//         · 已加载但无范围     → 说明该源文件没带范围信息（PBF 解析器不产出
//                                bounds，只有 XML 解析器与 .osmx 读取会设置），
//                                并列出已解析的要素数，证明数据确实读进来了
//         · 已加载且有范围     → 经纬度网格 + 范围矩形
//       把前两者合并成一句话会让用户解析完上千万个节点后仍看到「尚未加载数据」。
//       另：m_hasBounds 为 false 时绝不可进入坐标换算，否则会除零或得到 NaN。
// 调用：MainWindow 作为 setCentralWidget()；「视图」菜单的缩放动作转发至此。
// ============================================================================

#pragma once

#include "model/osmdata.h"

#include <QWidget>

namespace app {

class MapCanvasWidget : public QWidget
{
    Q_OBJECT
public:
    // 绘制工具：与功能目录中 tool.* 条目一一对应（目前仅影响光标与角标显示）
    enum class Tool {
        Select,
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

    explicit MapCanvasWidget(QWidget *parent = nullptr);

    void setBounds(const osm::Bounds &bounds);
    void clearBounds();
    bool hasBounds() const { return m_hasBounds; }

    // 告知画布「数据是否已加载」以及要素计数。与 setBounds() 相互独立：
    // 解析 PBF 会得到「已加载 + 无范围」，关闭文件则回到「未加载」。
    void setDataSummary(bool loaded, qint64 nodes, qint64 ways, qint64 relations);
    bool hasData() const { return m_hasData; }

    void setTool(Tool tool);
    Tool tool() const { return m_tool; }

    void setLayerVisible(int layer, bool visible);
    bool isLayerVisible(int layer) const;

    double zoom() const { return m_zoom; }

public slots:
    void zoomIn();
    void zoomOut();
    void fitToBounds();

signals:
    void fileDropped(const QString &localPath);
    void cursorMoved(double lon, double lat);
    void zoomChanged(double zoom);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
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
    void paintWatermark(QPainter &p, const QRectF &plot);
    void paintOverlay(QPainter &p);

    osm::Bounds m_bounds;
    bool m_hasBounds = false;
    bool m_hasData = false;
    qint64 m_nodeCount = 0;
    qint64 m_wayCount = 0;
    qint64 m_relationCount = 0;
    double m_zoom = 1.0;
    Tool m_tool = Tool::Select;
    bool m_layers[LayerCount] = { true, true, true };
    bool m_cursorValid = false;
    double m_cursorLon = 0.0;
    double m_cursorLat = 0.0;
};

} // namespace app
