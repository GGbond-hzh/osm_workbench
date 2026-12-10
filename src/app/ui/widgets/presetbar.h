// ============================================================================
// presetbar.h —— 编辑属性栏：选地物、填字段、应用
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：把「这条要素是什么地物」变成一行可操作的控件：地物下拉 + 该地物的
//       字段 + 应用/取消。放在顶部工具栏，绘制前后都不用把视线挪到右侧面板。
// 思路：
//   · 属性栏**不持有草稿状态**：所有标签都落在编辑面板的标签表上，通过
//     PresetTarget 接口读写。两份状态必然漂移，所以只留一份，属性栏只是它的
//     一个视图。这同时保证了「应用」永远和面板的「应用到工作区」是同一个动作、
//     同一个撤销步。
//   · 下拉列出当前几何可用的地物，按分组插不可选的分隔项；可编辑以支持搜索，
//     但只有真正激活（下拉选中或补全命中）才会动数据。
//   · 字段最多平铺 3 个，其余的收进「更多…」弹出面板——顶部工具栏的高度不能
//     随地物字段数抖动。
// 调用：MainWindow::buildToolBars() 装进 ToolBar_presets；EditorDock 实现
//       PresetTarget 并提供草稿；tests/tst_presetbar 用假 Target 离屏驱动。
// ============================================================================

#pragma once

#include "preset/presetcatalog.h"

#include <QVector>
#include <QWidget>
#include <QString>

QT_BEGIN_NAMESPACE
class QComboBox;
class QLabel;
class QMenu;
class QToolButton;
class QHBoxLayout;
QT_END_NAMESPACE

namespace app {

/**
 * 属性栏读写的目标。由 EditorDock 实现；测试里用假对象即可，不需要界面。
 * 刻意做成最小接口（4 个方法）：接口越窄，属性栏与面板越不容易耦合。
 */
class PresetTarget
{
public:
    virtual ~PresetTarget() = default;
    /** 当前草稿/要素的全部标签（属性栏据此反查地物、回填字段）。 */
    virtual QVector<osm::Tag> tags() const = 0;
    /** 整体替换标签（换地物时用）。 */
    virtual void setTags(const QVector<osm::Tag> &tags) = 0;
    /** 改一个键的值；空值表示删除该键。 */
    virtual void setTagValue(const QString &key, const QString &value) = 0;
    /** 当前是否是「还没提交的新要素」——决定要不要套字段默认值。 */
    virtual bool isNewFeature() const = 0;
};

class PresetBar : public QWidget
{
    Q_OBJECT
public:
    explicit PresetBar(const preset::Catalog *catalog, QWidget *parent = nullptr);

    void setTarget(PresetTarget *target);
    /** (kind, area)：0 节点 / 1 线 / 1+area 面；只影响候选地物，不改数据。 */
    void setGeometry(int kind, bool area);
    /** 编辑会话是否可用（编辑中且没有后台任务）。 */
    void setEditingEnabled(bool enabled);
    /** 当前有没有草稿/要素可填字段。 */
    void setFeatureLoaded(bool loaded);
    /** 按给定标签反查并显示地物（选中要素、应用完成、撤销后都走这里）。 */
    void syncFromTags(const QVector<osm::Tag> &tags, int kind, bool area);
    /** 只改下拉选择，不写数据（工具切换时的兜底地物用它）。 */
    void choosePreset(const QString &id);
    /**
     * 等同于用户在下拉里选中这条地物：写标签 + 发 presetChosen。
     * 菜单项「地物 → 水体」这类入口也走这里，避免出现第二条写入路径。
     */
    void activatePreset(const QString &id);
    /**
     * 把地物选择清成「无」：下拉留空、字段清空、不写任何标签。
     * 点画布空白处时调用——它是「我不再改这条要素了」的表达，
     * 留着上一条的地物只会让人下一次「应用」误伤上一条要素。
     */
    void clearPreset();

    QString presetId() const;
    /** 当前状态行的文字（空串表示没有提示）。 */
    QString statusText() const;

signals:
    /** 用户明确选了地物（主窗口据此记住「下次新建要素用什么」并刷新工具可用性）。 */
    void presetChosen(const QString &id);
    void applyRequested();
    void cancelRequested();

private:
    void rebuildPresetList();
    void rebuildFields();
    QWidget *makeFieldEditor(const preset::Field &field, const QString &value, QWidget *parent);
    void selectPreset(const preset::Preset *preset, bool applyToTarget);
    void applyPresetToTarget(const preset::Preset *preset);
    /** 同一个地物内只回灌字段值，不重建控件（字段打字的标签回声走这里）。 */
    void updateFieldValues(const preset::Preset *preset, const QVector<osm::Tag> &tags);
    void writeField(const QString &key, const QString &value);
    void refreshChip();
    void refreshStatus();
    void updateEnabledState();
    const preset::Preset *currentPreset() const;
    const preset::Preset *fallbackFor(int kind, bool area) const;

    const preset::Catalog *m_catalog = nullptr;
    PresetTarget *m_target = nullptr;

    QComboBox *m_combo = nullptr;
    QLabel *m_chip = nullptr;
    QWidget *m_fieldHost = nullptr;
    QHBoxLayout *m_fieldLayout = nullptr;
    QToolButton *m_more = nullptr;
    QMenu *m_moreMenu = nullptr;
    QWidget *m_morePanel = nullptr;
    QLabel *m_status = nullptr;
    QToolButton *m_apply = nullptr;
    QToolButton *m_cancel = nullptr;

    QVector<QWidget *> m_fieldWidgets; // 含标签在内的所有字段控件，重建时统一删
    QStringList m_notes;              // 换地物时「保留了手工修改」之类的提示
    QString m_presetId;
    // -1 = 还没开始画、几何未定。不能默认 1（线）：那样属性栏一出生就挂着
    // 「一般线」，用户点「新建地物」永远只能画线，面连入口都没有。
    int m_kind = -1;
    bool m_area = false;
    bool m_editing = false;
    bool m_loaded = false;
    bool m_rebuilding = false;
    bool m_selfWrite = false;     // 自己写标签期间的 tagsEdited 回声，不做反查/重建
};

} // namespace app
