// ============================================================================
// searchbar.h —— 画布右上角的查找栏
//
// 作用：输入名称 / ID / 键=值，回车或点「查找」发起检索；命中多条时用
//       ▲/▼ 循环翻，每次翻都由主窗口重新定位。栏本身不持有结果，只显示
//       「2/8」这样的计数——结果归主窗口，避免出现两份真值。
// 思路：浮层子控件挂在宿主（画布）上，靠事件过滤器跟随宿主尺寸变化贴在右上角。
//       画布已有 MapPickPreview 这类浮层先例，做法一致，不必改主窗口布局。
//       查询**只在回车/按钮时**发起，不做输入即搜：扫一遍场景虽然只要几毫秒，
//       但每敲一个字符就跳一次视野，反而不好用。
// 调用：MainWindow（创建、接线）；测试见 tests/tst_searchbar.cpp。
// ============================================================================

#pragma once

#include <QFrame>
#include <QString>

class QLabel;
class QLineEdit;
class QToolButton;

namespace app {

class SearchBar : public QFrame {
    Q_OBJECT
public:
    /** host 是浮层要贴靠的控件（画布）。SearchBar 会成为它的子控件。 */
    explicit SearchBar(QWidget *host);

    /** 显示并把输入框聚焦、全选——Ctrl+F 再次按下时就是这个效果。 */
    void showBar();
    /** 收起并通知外部（清高亮等）。Esc 与 × 走这里。 */
    void dismiss();

    /** 命中计数：index 从 0 起。total <= 0 时只显示 note。 */
    void setResultInfo(int index, int total, const QString &note = QString());
    /** 纯提示（无结果、未加载图层、编辑未应用…），翻页按钮一并置灰。 */
    void setMessage(const QString &text);

    QString query() const;

signals:
    void searchRequested(const QString &query);
    /** delta 只会是 ±1，由主窗口取模循环。 */
    void navigateRequested(int delta);
    void closed();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;

private:
    void reposition();

    QWidget *m_host = nullptr;
    QLineEdit *m_input = nullptr;
    // 「查找」按钮：用户明确要求「输入名称点击查找」，所以不能只靠回车。
    QToolButton *m_go = nullptr;
    QToolButton *m_prev = nullptr;
    QToolButton *m_next = nullptr;
    QToolButton *m_close = nullptr;
    QLabel *m_status = nullptr;
    int m_index = -1;
    int m_total = 0;
};

} // namespace app
