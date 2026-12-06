// ============================================================================
// statcardwidget.h —— 概览统计卡片
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：显示单个统计指标的三行卡片——小字标题 / 大字数值 / 弱色注释。
// 思路：卡片背景与左侧色条用 paintEvent 自绘（不写局部 QSS，避免主题切换
//       时局部样式表覆盖全局样式）；三行文字用 QLabel，颜色在 applyTheme()
//       里按当前主题重新写入调色板，并连到 ThemeManager::themeChanged。
// 调用：OverviewDock 用它摆出「节点 / 路径 / 关系 / 耗时」四个卡片。
// ============================================================================

#pragma once

#include <QColor>
#include <QFrame>
#include <QString>
#include <QVariantAnimation>

QT_BEGIN_NAMESPACE
class QLabel;
QT_END_NAMESPACE

namespace app {

class StatCardWidget : public QFrame
{
    Q_OBJECT
public:
    explicit StatCardWidget(const QString &title, QWidget *parent = nullptr);

    // 设置主数值；color 无效时用主题的主文字色，有效时作为数值与色条颜色
    void setValue(const QString &text, const QColor &color = QColor());
    void setNote(const QString &note);
    // 未加载数据时显示占位符（数值退为最弱文字色）
    void setPlaceholder(const QString &text);

protected:
    void paintEvent(QPaintEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;

private slots:
    void applyTheme();

private:
    QLabel *m_title = nullptr;
    QLabel *m_value = nullptr;
    QLabel *m_note = nullptr;
    QColor m_valueColor; // 无效表示使用主题默认色
    QPointF m_lightPosition;
    QVariantAnimation m_light;
};

} // namespace app
