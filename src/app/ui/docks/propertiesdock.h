// ============================================================================
// propertiesdock.h —— 解析信息停靠面板
// 所属：src/app/ui/docks（osm_workbench 可执行目标）
//
// 作用：以「键 — 值」表单形式展示当前文件的全部可查信息：文件属性、解析
//       计数、耗时与内存、数据地理范围。仿 merkaartor 的 Properties 停靠面板。
// 思路：只读展示，refresh() 一次性从 AppController 的结构化 getter 取值填表；
//       文件路径等长文本用等宽字体并允许选中复制，方便写报告时引用。
// 调用：MainWindow 装配；filePathChanged/statsChanged/boundsChanged 触发刷新。
// ============================================================================

#pragma once

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QFormLayout;
class QLabel;
QT_END_NAMESPACE

class AppController;

namespace app {

class PropertiesDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit PropertiesDock(AppController *ctrl, QWidget *parent = nullptr);

public slots:
    void refresh();

private:
    QLabel *addRow(const QString &label, bool mono = false);

    AppController *m_ctrl = nullptr;
    QFormLayout *m_form = nullptr;
    QLabel *m_fileName = nullptr;
    QLabel *m_filePath = nullptr;
    QLabel *m_format = nullptr;
    QLabel *m_size = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_nodes = nullptr;
    QLabel *m_ways = nullptr;
    QLabel *m_relations = nullptr;
    QLabel *m_elapsed = nullptr;
    QLabel *m_memory = nullptr;
    QLabel *m_bounds = nullptr;
};

} // namespace app
