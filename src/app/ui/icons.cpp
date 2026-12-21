// ============================================================================
// icons.cpp —— 图标绘制实现
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：在 24x24 逻辑坐标内为每个 key 绘制一枚图标。
// 思路：统一 1.8px 圆头描边；需要实心的图形（播放三角、节点圆点、区域
//       多边形）单独调用 fillPath。所有图形都留 2~4px 安全边距，避免缩放
//       后被裁切。
// 调用：makeIcon() 由 MainWindow 与各对话框调用。
// ============================================================================

#include "icons.h"

#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPolygonF>
#include <QtMath>

namespace app {

QIcon makeIcon(const QString &key, const QColor &color, int size)
{
    if (key.isEmpty() || size <= 0)
        return {};

    QPixmap pm(size, size);
    pm.fill(Qt::transparent);

    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.scale(size / 24.0, size / 24.0); // 之后一律按 24x24 逻辑坐标作画
    const QPen pen(color, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin);
    p.setPen(pen);
    p.setBrush(Qt::NoBrush);

    // ---- 文件类 ----
    if (key == QLatin1String("toolbox")) {
        p.drawRoundedRect(QRectF(3, 8, 18, 12), 3, 3);
        p.drawRoundedRect(QRectF(8, 4, 8, 5), 2, 2);
        p.drawLine(QPointF(3, 12), QPointF(21, 12));
        p.setBrush(color);
        p.drawRoundedRect(QRectF(10, 10.5, 4, 4), 1, 1);
    } else if (key == QLatin1String("search")) {
        p.drawEllipse(QRectF(4, 3, 12, 12));
        p.drawLine(QPointF(14, 14), QPointF(20, 20));
    } else if (key == QLatin1String("sparkle")) {
        QPainterPath star;
        star.moveTo(11, 3); star.quadTo(11, 11, 19, 11);
        star.quadTo(11, 11, 11, 19); star.quadTo(11, 11, 3, 11);
        star.quadTo(11, 11, 11, 3);
        p.drawPath(star);
        p.drawLine(QPointF(19, 3), QPointF(19, 7));
        p.drawLine(QPointF(17, 5), QPointF(21, 5));
    } else if (key == QLatin1String("check")) {
        p.drawRoundedRect(QRectF(3, 3, 18, 18), 3, 3);
        p.drawPolyline(QPolygonF({QPointF(6, 12), QPointF(10, 16), QPointF(18, 7)}));
    } else if (key == QLatin1String("new")) {
        // 一页纸 + 右上折角
        QPainterPath page;
        page.moveTo(6, 3);
        page.lineTo(14, 3);
        page.lineTo(19, 8);
        page.lineTo(19, 21);
        page.lineTo(6, 21);
        page.closeSubpath();
        p.drawPath(page);
        p.drawPolyline(QPolygonF({ QPointF(14, 3), QPointF(14, 8), QPointF(19, 8) }));
    } else if (key == QLatin1String("open")) {
        // 文件夹
        QPainterPath folder;
        folder.moveTo(3, 19);
        folder.lineTo(3, 6);
        folder.lineTo(9.5, 6);
        folder.lineTo(11.5, 9);
        folder.lineTo(21, 9);
        folder.lineTo(21, 19);
        folder.closeSubpath();
        p.drawPath(folder);
    } else if (key == QLatin1String("close")) {
        p.drawLine(QPointF(7, 7), QPointF(17, 17));
        p.drawLine(QPointF(17, 7), QPointF(7, 17));
    } else if (key == QLatin1String("export")) {
        // 向下箭头 + 托盘
        p.drawLine(QPointF(12, 3), QPointF(12, 15));
        p.drawPolyline(QPolygonF({ QPointF(8, 11), QPointF(12, 15), QPointF(16, 11) }));
        QPainterPath tray;
        tray.moveTo(4, 16);
        tray.lineTo(4, 20);
        tray.lineTo(20, 20);
        tray.lineTo(20, 16);
        p.drawPath(tray);
    } else if (key == QLatin1String("save")) {
        // 软盘：外框 + 内衬 + 底部滑片
        p.drawRoundedRect(QRectF(4, 4, 16, 16), 2, 2);
        p.drawRect(QRectF(8, 4, 8, 5.5));
        p.drawRect(QRectF(7.5, 13, 9, 7));
    }
    // ---- 执行控制类 ----
    else if (key == QLatin1String("parse")) {
        QPainterPath tri;
        tri.moveTo(8, 5);
        tri.lineTo(19, 12);
        tri.lineTo(8, 19);
        tri.closeSubpath();
        p.fillPath(tri, color);
    } else if (key == QLatin1String("cancel")) {
        p.setBrush(color);
        p.drawRoundedRect(QRectF(7, 7, 10, 10), 1.5, 1.5);
    }
    // ---- 视图类 ----
    else if (key == QLatin1String("theme")) {
        // 半边实心的圆：象征明暗切换
        const QRectF r(3, 3, 18, 18);
        p.drawEllipse(r);
        QPainterPath half;
        half.moveTo(12, 3);
        half.arcTo(r, 90, -180);
        half.closeSubpath();
        p.fillPath(half, color);
    } else if (key == QLatin1String("zoom-in") || key == QLatin1String("zoom-out")) {
        p.drawEllipse(QPointF(10.5, 10.5), 6.0, 6.0);
        p.drawLine(QPointF(15.0, 15.0), QPointF(20.5, 20.5));
        p.drawLine(QPointF(7.5, 10.5), QPointF(13.5, 10.5));
        if (key == QLatin1String("zoom-in"))
            p.drawLine(QPointF(10.5, 7.5), QPointF(10.5, 13.5));
    } else if (key == QLatin1String("zoom-fit")) {
        // 四角括号 + 中心矩形
        const double m = 3.0, s = 5.0, e = 24.0 - m;
        p.drawPolyline(QPolygonF({ QPointF(m, m + s), QPointF(m, m), QPointF(m + s, m) }));
        p.drawPolyline(QPolygonF({ QPointF(e - s, m), QPointF(e, m), QPointF(e, m + s) }));
        p.drawPolyline(QPolygonF({ QPointF(e, e - s), QPointF(e, e), QPointF(e - s, e) }));
        p.drawPolyline(QPolygonF({ QPointF(m + s, e), QPointF(m, e), QPointF(m, e - s) }));
        p.drawRect(QRectF(8.5, 8.5, 7, 7));
    } else if (key == QLatin1String("go-to")) {
        // 十字准星 + 中心点：定位到指定经纬度
        p.drawEllipse(QPointF(12, 12), 6.0, 6.0);
        p.drawLine(QPointF(12, 3.0), QPointF(12, 7.5));
        p.drawLine(QPointF(12, 16.5), QPointF(12, 21.0));
        p.drawLine(QPointF(3.0, 12), QPointF(7.5, 12));
        p.drawLine(QPointF(16.5, 12), QPointF(21.0, 12));
        p.setBrush(color);
        p.drawEllipse(QPointF(12, 12), 1.8, 1.8);
    } else if (key == QLatin1String("reset-layout")) {
        // 带左栏的窗口：象征恢复默认停靠布局
        p.drawRoundedRect(QRectF(3.5, 4.5, 17, 15), 1.5, 1.5);
        p.drawLine(QPointF(9.5, 4.5), QPointF(9.5, 19.5));
    } else if (key == QLatin1String("fullscreen")) {
        const double m = 3.0, s = 5.0, e = 24.0 - m;
        p.drawPolyline(QPolygonF({ QPointF(m + s, m), QPointF(m, m), QPointF(m, m + s) }));
        p.drawPolyline(QPolygonF({ QPointF(e - s, m), QPointF(e, m), QPointF(e, m + s) }));
        p.drawPolyline(QPolygonF({ QPointF(e, e - s), QPointF(e, e), QPointF(e - s, e) }));
        p.drawPolyline(QPolygonF({ QPointF(m, e - s), QPointF(m, e), QPointF(m + s, e) }));
    }
    // ---- 绘制工具类（仿 merkaartor 的 Node/Road/Area）----
    else if (key == QLatin1String("node")) {
        p.drawEllipse(QPointF(12, 12), 6.5, 6.5);
        p.setBrush(color);
        p.drawEllipse(QPointF(12, 12), 2.5, 2.5);
    } else if (key == QLatin1String("road")) {
        p.drawPolyline(QPolygonF({ QPointF(3.5, 19), QPointF(9, 9.5), QPointF(15, 14), QPointF(20.5, 5) }));
        p.setBrush(color);
        p.drawEllipse(QPointF(3.5, 19), 2.0, 2.0);
        p.drawEllipse(QPointF(20.5, 5), 2.0, 2.0);
    } else if (key == QLatin1String("area")) {
        QPainterPath poly;
        poly.moveTo(4, 7);
        poly.lineTo(12, 3);
        poly.lineTo(20, 7);
        poly.lineTo(20, 17);
        poly.lineTo(12, 21);
        poly.lineTo(4, 17);
        poly.closeSubpath();
        QColor fill = color;
        fill.setAlpha(70);
        p.fillPath(poly, fill);
        p.drawPath(poly);
    } else if (key == QLatin1String("pan")) {
        QPainterPath hand;
        hand.moveTo(7, 20); hand.lineTo(3, 13);
        hand.quadTo(2, 10, 5, 11); hand.lineTo(7, 14); hand.lineTo(7, 5);
        hand.quadTo(8.5, 2, 10, 5); hand.lineTo(10, 11); hand.lineTo(10, 3);
        hand.quadTo(11.5, 0, 13, 3); hand.lineTo(13, 11); hand.lineTo(13, 5);
        hand.quadTo(14.5, 2, 16, 5); hand.lineTo(16, 12); hand.lineTo(16, 8);
        hand.quadTo(18, 5, 19, 8); hand.lineTo(19, 16);
        hand.lineTo(17, 21); hand.lineTo(8, 21); hand.closeSubpath();
        p.drawPath(hand);
    } else if (key == QLatin1String("select")) {
        // 鼠标指针
        QPainterPath arrow;
        arrow.moveTo(6, 3);
        arrow.lineTo(6, 19);
        arrow.lineTo(10, 15);
        arrow.lineTo(13, 21);
        arrow.lineTo(15.5, 19.8);
        arrow.lineTo(12.6, 14);
        arrow.lineTo(18, 14);
        arrow.closeSubpath();
        p.fillPath(arrow, color);
    }
    // ---- 帮助类 ----
    else if (key == QLatin1String("about")) {
        p.drawEllipse(QPointF(12, 12), 9, 9);
        p.setBrush(color);
        p.drawEllipse(QPointF(12, 7.6), 1.2, 1.2);
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(12, 11), QPointF(12, 17));
    } else if (key == QLatin1String("plugin")) {
        // 拼图块：左上角一块 + 右侧凸起，用来表示"可插拔的扩展"
        QPainterPath piece;
        piece.moveTo(5, 5);
        piece.lineTo(12, 5);
        piece.arcTo(QRectF(12, 3, 4, 4), 90, -180);
        piece.lineTo(16, 12);
        piece.lineTo(19, 12);
        piece.lineTo(19, 19);
        piece.lineTo(5, 19);
        piece.closeSubpath();
        p.drawPath(piece);
        p.setBrush(color);
        p.drawEllipse(QPointF(9, 14), 1.1, 1.1);
    } else if (key == QLatin1String("help")) {
        p.drawEllipse(QPointF(12, 12), 9, 9);
        QPainterPath q;
        q.moveTo(9.0, 9.6);
        q.cubicTo(9.0, 6.2, 15.2, 6.2, 15.2, 9.4);
        q.cubicTo(15.2, 11.6, 12.0, 11.4, 12.0, 14.2);
        p.drawPath(q);
        p.setBrush(color);
        p.drawEllipse(QPointF(12, 17), 1.2, 1.2);
    } else if (key == QLatin1String("roadmap")) {
        // 折叠地图
        QPainterPath map;
        map.moveTo(3, 6.5);
        map.lineTo(9, 4);
        map.lineTo(15, 6.5);
        map.lineTo(21, 4);
        map.lineTo(21, 17.5);
        map.lineTo(15, 20);
        map.lineTo(9, 17.5);
        map.lineTo(3, 20);
        map.closeSubpath();
        p.drawPath(map);
        p.drawLine(QPointF(9, 4), QPointF(9, 17.5));
        p.drawLine(QPointF(15, 6.5), QPointF(15, 20));
    } else if (key == QLatin1String("keyboard")) {
        p.drawRoundedRect(QRectF(2.5, 7, 19, 10), 2, 2);
        p.setBrush(color);
        for (int i = 0; i < 4; ++i) {
            p.drawEllipse(QPointF(6.5 + i * 3.7, 10.2), 1.0, 1.0);
            p.drawEllipse(QPointF(6.5 + i * 3.7, 13.8), 1.0, 1.0);
        }
        p.drawRect(QRectF(7.5, 12, 9, 1.6));
    }
    // ---- Browser ----
    else if (key == QLatin1String("browser-drive")) {
        p.drawRoundedRect(QRectF(2.5, 6, 19, 12), 2, 2);
        p.drawLine(QPointF(2.5, 9.5), QPointF(21.5, 9.5));
        p.setBrush(color);
        p.drawEllipse(QPointF(18.5, 14.5), 1.0, 1.0);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-folder")) {
        QPainterPath folder;
        folder.moveTo(3, 7);
        folder.lineTo(9, 7);
        folder.lineTo(11, 9.5);
        folder.lineTo(21, 9.5);
        folder.lineTo(21, 19);
        folder.lineTo(3, 19);
        folder.closeSubpath();
        p.drawPath(folder);
    } else if (key == QLatin1String("browser-osm")) {
        QPainterPath page;
        page.moveTo(5, 3);
        page.lineTo(14, 3);
        page.lineTo(19, 8);
        page.lineTo(19, 21);
        page.lineTo(5, 21);
        page.closeSubpath();
        p.drawPath(page);
        p.drawLine(QPointF(14, 3), QPointF(14, 8));
        p.drawLine(QPointF(14, 8), QPointF(19, 8));
        p.setBrush(color);
        p.drawEllipse(QPointF(9, 14), 1.1, 1.1);
        p.drawEllipse(QPointF(15, 10.5), 1.1, 1.1);
        p.drawEllipse(QPointF(15, 17.5), 1.1, 1.1);
        p.setBrush(Qt::NoBrush);
        p.drawLine(QPointF(9.8, 13.6), QPointF(14.2, 10.9));
        p.drawLine(QPointF(9.8, 14.4), QPointF(14.2, 17.1));
    } else if (key == QLatin1String("browser-sqlite")) {
        p.drawEllipse(QRectF(4.5, 3.5, 15, 4.5));
        p.drawLine(QPointF(4.5, 5.75), QPointF(4.5, 18.25));
        p.drawLine(QPointF(19.5, 5.75), QPointF(19.5, 18.25));
        p.drawArc(QRectF(4.5, 16, 15, 4.5), 180 * 16, 180 * 16);
        p.drawArc(QRectF(4.5, 11, 15, 4.5), 180 * 16, 180 * 16);
    } else if (key == QLatin1String("browser-postgres")) {
        p.drawRoundedRect(QRectF(4, 3.5, 16, 5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(4, 9.5, 16, 5), 1.5, 1.5);
        p.drawRoundedRect(QRectF(4, 15.5, 16, 5), 1.5, 1.5);
        p.setBrush(color);
        p.drawEllipse(QPointF(7, 6), 0.9, 0.9);
        p.drawEllipse(QPointF(7, 12), 0.9, 0.9);
        p.drawEllipse(QPointF(7, 18), 0.9, 0.9);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-schema")) {
        p.drawRoundedRect(QRectF(3, 4, 18, 16), 2, 2);
        p.drawLine(QPointF(3, 8), QPointF(21, 8));
        p.drawLine(QPointF(8, 8), QPointF(8, 20));
        p.drawLine(QPointF(13, 11), QPointF(18, 11));
        p.drawLine(QPointF(13, 14.5), QPointF(18, 14.5));
        p.drawLine(QPointF(13, 18), QPointF(18, 18));
    } else if (key == QLatin1String("browser-point")) {
        // 点图层：三个实心圆，与 QGIS 的点符号一致
        p.setBrush(color);
        p.drawEllipse(QPointF(8, 8), 2.4, 2.4);
        p.drawEllipse(QPointF(16, 10), 2.0, 2.0);
        p.drawEllipse(QPointF(11, 16), 1.8, 1.8);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-line")) {
        // 线图层：折线 + 两个端点
        p.drawPolyline(QPolygonF({ QPointF(3.5, 18), QPointF(9.5, 9), QPointF(15, 14),
                                   QPointF(20.5, 5) }));
        p.setBrush(color);
        p.drawEllipse(QPointF(18.5, 8.5), 1.4, 1.4);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-polygon")) {
        // 面图层：带填充的多边形
        QPainterPath polygon;
        polygon.moveTo(5, 6);
        polygon.lineTo(18, 4);
        polygon.lineTo(21, 15);
        polygon.lineTo(12, 21);
        polygon.lineTo(3, 16);
        polygon.closeSubpath();
        QColor fill = color;
        fill.setAlpha(60);
        p.fillPath(polygon, fill);
        p.drawPath(polygon);
    } else if (key == QLatin1String("browser-table")) {
        p.drawRect(QRectF(3, 4, 18, 16));
        p.drawLine(QPointF(3, 9), QPointF(21, 9));
        p.drawLine(QPointF(3, 14.5), QPointF(21, 14.5));
        p.drawLine(QPointF(9, 4), QPointF(9, 20));
        p.drawLine(QPointF(15, 4), QPointF(15, 20));
    } else if (key == QLatin1String("browser-field")) {
        QPainterPath tag;
        tag.moveTo(3, 5);
        tag.lineTo(14, 5);
        tag.lineTo(21, 12);
        tag.lineTo(14, 19);
        tag.lineTo(3, 19);
        tag.closeSubpath();
        p.drawPath(tag);
        p.setBrush(color);
        p.drawEllipse(QPointF(7, 12), 1.4, 1.4);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-geometry")) {
        QPainterPath polygon;
        polygon.moveTo(4, 17);
        polygon.lineTo(7, 6);
        polygon.lineTo(15, 4);
        polygon.lineTo(20, 12);
        polygon.lineTo(13, 20);
        polygon.closeSubpath();
        p.drawPath(polygon);
        p.setBrush(color);
        p.drawEllipse(QPointF(7, 6), 1.2, 1.2);
        p.drawEllipse(QPointF(15, 4), 1.2, 1.2);
        p.drawEllipse(QPointF(20, 12), 1.2, 1.2);
        p.drawEllipse(QPointF(13, 20), 1.2, 1.2);
        p.setBrush(Qt::NoBrush);
    } else if (key == QLatin1String("browser-key")) {
        p.drawEllipse(QPointF(8, 8), 4, 4);
        p.drawLine(QPointF(10.8, 10.8), QPointF(20, 20));
        p.drawLine(QPointF(17, 17), QPointF(19.5, 14.5));
        p.drawLine(QPointF(14, 14), QPointF(16.5, 11.5));
    } else if (key == QLatin1String("browser-error")) {
        QPainterPath triangle;
        triangle.moveTo(12, 2.5);
        triangle.lineTo(22, 20.5);
        triangle.lineTo(2, 20.5);
        triangle.closeSubpath();
        p.drawPath(triangle);
        p.drawLine(QPointF(12, 8), QPointF(12, 14));
        p.setBrush(color);
        p.drawEllipse(QPointF(12, 17.5), 1.1, 1.1);
        p.setBrush(Qt::NoBrush);
    }
    // ---- 计划功能通用图标 ----
    else if (key == QLatin1String("gear")) {
        p.drawEllipse(QPointF(12, 12), 8, 8);
        p.drawEllipse(QPointF(12, 12), 3.2, 3.2);
        for (int i = 0; i < 8; ++i)
            p.drawLine(QPointF(12 + qCos(i * M_PI / 4) * 8, 12 + qSin(i * M_PI / 4) * 8),
                       QPointF(12 + qCos(i * M_PI / 4) * 10.5, 12 + qSin(i * M_PI / 4) * 10.5));
    }

    p.end();
    return QIcon(pm);
}

} // namespace app
