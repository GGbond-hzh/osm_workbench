// 文件图层树：文件可见性、要素类型开关、活动文件选择与图层顺序。
#pragma once

#include <QDockWidget>

QT_BEGIN_NAMESPACE
class QDragEnterEvent;
class QDropEvent;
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
    // layer 取值同 app::MapCanvasWidget::Layer（0=节点 1=路径 2=关系）
    void addFilesRequested();
    void fitLayerRequested(const QString &id);
    void browserFileDropped(const QString &path);

private slots:
    void refreshTree();
    void refreshSelection();
    void updateButtons();
    void onItemChanged(QTreeWidgetItem *item, int column);

private:
    AppController *m_ctrl = nullptr;
    QTreeWidget *m_tree = nullptr;
    QToolButton *m_add = nullptr;
    QToolButton *m_remove = nullptr;
    QToolButton *m_fit = nullptr;
    bool m_updating = false; // 防止刷新文本时把勾选变更当成用户操作回灌
};

} // namespace app
