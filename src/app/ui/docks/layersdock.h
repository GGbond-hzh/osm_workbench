// 文件图层树：文件可见性、要素类型开关、活动文件选择与图层顺序。
// 数据库图层（只读显示快照）以无子项的顶层条目出现在同一个树里：它们画在
// 文件图层之上，列表顺序也与绘制顺序一致。
#pragma once

#include "databasetable.h"

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QDragEnterEvent;
class QDropEvent;
class QMimeData;
class QTreeWidget;
class QTreeWidgetItem;
class QToolButton;
QT_END_NAMESPACE

class AppController;

namespace app {

class LayersDock : public QDockWidget
{
    Q_OBJECT
public:
    explicit LayersDock(AppController *ctrl, QWidget *parent = nullptr);

protected:
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

signals:
    void removeLayerRequested(const QString &id);
    /** 右键「属性…」：由主窗口打开图层属性对话框（符号系统在这里改）。 */
    void layerPropertiesRequested(const QString &id);
    // layer 取值同 app::MapCanvasWidget::Layer（0=节点 1=路径 2=关系）
    void addFilesRequested();
    void fitLayerRequested(const QString &id);
    /** 重投影得到的派生图层：请求导出到磁盘（.csv / .osmx / .json）。 */
    void exportLayerRequested(const QString &id);
    /** 右键「导出」子菜单：format = osmx/json/osmnav/csv，只导出当前图层。 */
    void exportLayerFormatRequested(const QString &layerId, const QString &format);
    /** 右键菜单里的格式说明 / 规划中格式：交给功能目录统一处理。 */
    void featureRequested(const QString &featureId);
    void browserFileDropped(const QString &path);
    /** 数据库表格被拖进图层面板；由主窗口统一确认并导入。 */
    void databaseTableDropped(const app::DatabaseTable &table);

private slots:
    void refreshTree();
    void refreshSelection();
    void updateButtons();
    void onItemChanged(QTreeWidgetItem *item, int column);

private:
    bool isVectorItem(QTreeWidgetItem *item) const;

    AppController *m_ctrl = nullptr;
    QTreeWidget *m_tree = nullptr;
    QToolButton *m_add = nullptr;
    QToolButton *m_remove = nullptr;
    QToolButton *m_fit = nullptr;
    QToolButton *m_export = nullptr;
    bool m_updating = false; // 防止刷新文本时把勾选变更当成用户操作回灌
};

} // namespace app
