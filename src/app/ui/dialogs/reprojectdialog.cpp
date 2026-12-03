// ============================================================================
// reprojectdialog.cpp —— 「重投影图层」对话框实现
//
// 目标坐标系用一棵分组树而不是一张平铺下拉：WGS 84 / CGCS2000 下再分
// Web 墨卡托、UTM 南北半球、3° 高斯-克吕格等子组，展开后才看到具体带号。
// ============================================================================

#include "reprojectdialog.h"

#include "data/geometry/CoordinateTransform.h"
#include "data/geometry/CrsCatalog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace app {

namespace {

QTreeWidgetItem *addLeaf(QTreeWidgetItem *parent, const QString &text,
                         const core::CrsSpec &crs)
{
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem;
    item->setText(0, text);
    item->setData(0, Qt::UserRole, crs.authId);
    item->setToolTip(0, QStringLiteral("%1\n%2").arg(crs.name, crs.authId));
    return item;
}

QTreeWidgetItem *addGroup(QTreeWidget *tree, QTreeWidgetItem *parent, const QString &text)
{
    auto *item = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(tree);
    item->setText(0, text);
    QFont font = item->font(0);
    font.setBold(true);
    item->setFont(0, font);
    item->setFlags(item->flags() & ~Qt::ItemIsSelectable);
    return item;
}

/** 在整棵树里按 authId 找叶子节点。 */
QTreeWidgetItem *findLeaf(QTreeWidgetItem *parent, const QString &authId)
{
    for (int i = 0; i < parent->childCount(); ++i) {
        auto *child = parent->child(i);
        if (child->data(0, Qt::UserRole).toString().compare(authId, Qt::CaseInsensitive) == 0)
            return child;
        if (auto *nested = findLeaf(child, authId))
            return nested;
    }
    return nullptr;
}

/** 按工具类型填目标树；返回需要默认展开的分组。 */
QVector<QTreeWidgetItem *> fillTargetTree(QTreeWidget *tree, ReprojectDialog::Tool tool)
{
    QVector<QTreeWidgetItem *> expand;
    if (tool == ReprojectDialog::Tool::DatumConversion) {
        // 基准面工具：四个地理坐标系直接作为一级条目
        for (const auto &crs : core::crsCatalog()) {
            if (crs.isProjected())
                continue;
            auto *item = new QTreeWidgetItem(tree);
            item->setText(0, crs.name);
            item->setData(0, Qt::UserRole, crs.authId);
            item->setToolTip(0, QStringLiteral("%1\n%2").arg(crs.name, crs.authId));
        }
        return expand;
    }

    auto *wgs84 = addGroup(tree, nullptr, QStringLiteral("WGS 84"));
    expand.append(wgs84);
    addLeaf(wgs84, QStringLiteral("Web 墨卡托（EPSG:3857）"), *core::findCrs(QStringLiteral("EPSG:3857")));
    addLeaf(wgs84, QStringLiteral("World Mercator（EPSG:3395）"), *core::findCrs(QStringLiteral("EPSG:3395")));

    auto *utmN = addGroup(tree, wgs84, QStringLiteral("UTM 北半球"));
    auto *utmS = addGroup(tree, wgs84, QStringLiteral("UTM 南半球"));
    for (int zone = 1; zone <= 60; ++zone) {
        const auto *north = core::findCrs(QStringLiteral("EPSG:%1").arg(32600 + zone));
        const auto *south = core::findCrs(QStringLiteral("EPSG:%1").arg(32700 + zone));
        if (north)
            addLeaf(utmN, QStringLiteral("WGS 84 / UTM %1N（EPSG:%2）")
                               .arg(zone).arg(32600 + zone), *north);
        if (south)
            addLeaf(utmS, QStringLiteral("WGS 84 / UTM %1S（EPSG:%2）")
                               .arg(zone).arg(32700 + zone), *south);
    }

    auto *cgcs = addGroup(tree, nullptr, QStringLiteral("CGCS2000"));
    expand.append(cgcs);
    auto *gk = addGroup(tree, cgcs, QStringLiteral("3° 高斯-克吕格"));
    for (int cm = 75, code = 4534; cm <= 135; cm += 3, ++code) {
        const auto *crs = core::findCrs(QStringLiteral("EPSG:%1").arg(code));
        if (crs)
            addLeaf(gk, QStringLiteral("CM %1E（EPSG:%2）").arg(cm).arg(code), *crs);
    }
    return expand;
}

} // namespace

ReprojectDialog::ReprojectDialog(Tool tool, QWidget *parent)
    : QDialog(parent)
    , m_tool(tool)
{
    setObjectName(QStringLiteral("ReprojectDialog"));
    setWindowTitle(tool == Tool::DatumConversion ? tr("坐标转换（基准面）")
                                                 : tr("投影转换"));
    setMinimumSize(520, 520);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    m_layerCombo = new QComboBox(this);
    m_layerCombo->setObjectName(QStringLiteral("ReprojectLayerCombo"));
    m_layerCombo->setToolTip(tr("左侧已加载的文件图层；源坐标为 WGS84 经纬度"));
    form->addRow(tr("输入图层："), m_layerCombo);

    m_targetTree = new QTreeWidget(this);
    m_targetTree->setObjectName(QStringLiteral("ReprojectTargetTree"));
    m_targetTree->setHeaderHidden(true);
    m_targetTree->setSelectionMode(QAbstractItemView::SingleSelection);
    m_targetTree->setRootIsDecorated(true);
    m_targetTree->setAlternatingRowColors(true);
    m_targetTree->setMinimumHeight(260);
    form->addRow(tr("目标坐标系："), m_targetTree);
    layout->addLayout(form);

    for (auto *item : fillTargetTree(m_targetTree, tool))
        item->setExpanded(true);

    m_sourceLabel = new QLabel(this);
    m_sourceLabel->setObjectName(QStringLiteral("ReprojectSourceLabel"));
    m_sourceLabel->setWordWrap(true);
    m_sourceLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(m_sourceLabel);

    m_noteLabel = new QLabel(this);
    m_noteLabel->setWordWrap(true);
    m_noteLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(m_noteLabel);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_okButton = buttons->button(QDialogButtonBox::Ok);
    m_okButton->setText(tr("确定"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("取消"));
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    connect(m_layerCombo, &QComboBox::currentIndexChanged, this, &ReprojectDialog::updateState);
    connect(m_targetTree, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem *, QTreeWidgetItem *) { updateState(); });
    // 默认选中第一个可用目标（基准面工具的各条直接可选；投影工具在 WGS84 下）
    if (m_targetTree->topLevelItemCount() > 0) {
        QTreeWidgetItem *first = m_targetTree->topLevelItem(0);
        while (first && !first->data(0, Qt::UserRole).isValid() && first->childCount() > 0)
            first = first->child(0);
        if (first)
            m_targetTree->setCurrentItem(first);
    }
    updateState();
}

void ReprojectDialog::setLayers(const QVector<LayerEntry> &layers)
{
    m_layers = layers;
    m_layerCombo->clear();
    for (const auto &layer : layers)
        m_layerCombo->addItem(layer.label, layer.id);
    if (!layers.isEmpty())
        m_layerCombo->setCurrentIndex(0);
    updateState();
}

void ReprojectDialog::setPreferredTarget(const QString &authId)
{
    for (int i = 0; i < m_targetTree->topLevelItemCount(); ++i) {
        if (auto *item = findLeaf(m_targetTree->topLevelItem(i), authId)) {
            for (auto *parent = item->parent(); parent; parent = parent->parent())
                parent->setExpanded(true);
            m_targetTree->setCurrentItem(item);
            m_targetTree->scrollToItem(item);
            break;
        }
    }
    updateState();
}

QString ReprojectDialog::selectedLayerId() const
{
    return m_layerCombo->currentData().toString();
}

QString ReprojectDialog::targetCrsId() const
{
    if (auto *item = m_targetTree->currentItem())
        return item->data(0, Qt::UserRole).toString();
    return {};
}

void ReprojectDialog::updateState()
{
    const int row = m_layerCombo->currentIndex();
    const bool hasLayer = row >= 0 && row < m_layers.size();
    const int source = hasLayer ? m_layers.at(row).sourceDatum : -1;

    if (!hasLayer) {
        m_sourceLabel->setText(tr("源坐标：没有可用的文件图层。请先在左侧加载 OSM 文件。"));
        m_noteLabel->clear();
        if (m_okButton) m_okButton->setEnabled(false);
        return;
    }

    m_sourceLabel->setText(source < 0
                               ? tr("源坐标：无法识别，不能重投影。%1").arg(m_layers.at(row).sourceText)
                               : tr("源坐标：%1（自动识别）。%2")
                                     .arg(core::CoordinateTransform::datumName(
                                              static_cast<core::GeoDatum>(source)),
                                          m_layers.at(row).sourceText));

    const QString authId = targetCrsId();
    const core::CrsSpec *target = authId.isEmpty() ? nullptr : core::findCrs(authId);
    const bool sameDatum = target && !target->isProjected() && source >= 0
                           && target->datum == static_cast<core::GeoDatum>(source);

    // 基准面工具里若当前目标与源相同，自动换到 GCJ02（没有就换第一个不同的）
    if (sameDatum && m_tool == Tool::DatumConversion) {
        QTreeWidgetItem *preferred = nullptr;
        QTreeWidgetItem *fallback = nullptr;
        for (int i = 0; i < m_targetTree->topLevelItemCount(); ++i) {
            auto *item = m_targetTree->topLevelItem(i);
            const core::CrsSpec *candidate = core::findCrs(item->data(0, Qt::UserRole).toString());
            if (!candidate || candidate->isProjected() || candidate->datum == target->datum)
                continue;
            if (candidate->datum == core::GeoDatum::Gcj02) {
                preferred = item;
                break;
            }
            if (!fallback)
                fallback = item;
        }
        if (QTreeWidgetItem *pick = preferred ? preferred : fallback) {
            const QSignalBlocker blocker(m_targetTree);
            m_targetTree->setCurrentItem(pick);
        }
    }

    const core::CrsSpec *chosen = core::findCrs(targetCrsId());
    const bool conflict = chosen && !chosen->isProjected() && source >= 0
                          && chosen->datum == static_cast<core::GeoDatum>(source);
    if (m_okButton)
        m_okButton->setEnabled(hasLayer && source >= 0 && chosen && !conflict);

    QString note;
    if (source < 0) {
        note = tr("范围明显不是经纬度（多半是米制投影值），不能按经纬度重投影。");
    } else if (!chosen) {
        note = tr("请展开分组并选择一个具体坐标系。");
    } else if (conflict) {
        note = tr("源坐标与目标坐标相同，没有可转换的内容，请换一个目标。");
    } else if (chosen->isProjected()) {
        note = tr("结果是一张完整的只读内存图层：画布按经纬度绘制（位置与源图层重合），"
                  "数据里存的是 %1 的米制坐标；用左侧图层列表的「导出」写盘。")
                   .arg(chosen->name);
    } else {
        note = tr("结果是一张完整的只读内存图层，不抽样、不直接写盘；"
                  "需要保存时用左侧图层列表的「导出」。");
    }
    m_noteLabel->setText(note);
}

} // namespace app
