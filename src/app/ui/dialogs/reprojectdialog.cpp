// ============================================================================
// reprojectdialog.cpp —— 「重投影图层」对话框实现
// ============================================================================

#include "reprojectdialog.h"

#include "data/geometry/CoordinateTransform.h"
#include "data/geometry/CrsCatalog.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

namespace app {

namespace {

QVector<core::CrsSpec> targetsFor(ReprojectDialog::Tool tool)
{
    const core::CrsKind wanted = tool == ReprojectDialog::Tool::DatumConversion
                                     ? core::CrsKind::Geographic
                                     : core::CrsKind::Projected;
    QVector<core::CrsSpec> result;
    for (const auto &crs : core::crsCatalog())
        if (crs.kind == wanted)
            result.append(crs);
    return result;
}

} // namespace

ReprojectDialog::ReprojectDialog(Tool tool, QWidget *parent)
    : QDialog(parent)
    , m_tool(tool)
{
    setObjectName(QStringLiteral("ReprojectDialog"));
    setWindowTitle(tool == Tool::DatumConversion ? tr("坐标转换（基准面）")
                                                 : tr("投影转换"));
    setMinimumWidth(480);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    m_layerCombo = new QComboBox(this);
    m_layerCombo->setObjectName(QStringLiteral("ReprojectLayerCombo"));
    m_layerCombo->setToolTip(tr("左侧已加载的文件图层；源坐标为 WGS84 经纬度"));
    form->addRow(tr("输入图层："), m_layerCombo);

    m_targetCombo = new QComboBox(this);
    m_targetCombo->setObjectName(QStringLiteral("ReprojectTargetCombo"));
    for (const auto &crs : targetsFor(tool)) {
        m_targetCombo->addItem(crs.name, crs.authId);
        const int row = m_targetCombo->count() - 1;
        m_targetCombo->setItemData(row, crs.isProjected(), Qt::UserRole + 1);
    }
    form->addRow(tr("目标坐标系："), m_targetCombo);
    layout->addLayout(form);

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
    connect(m_targetCombo, &QComboBox::currentIndexChanged, this, &ReprojectDialog::updateState);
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
    const int index = m_targetCombo->findData(authId);
    if (index >= 0) {
        const QSignalBlocker blocker(m_targetCombo);
        m_targetCombo->setCurrentIndex(index);
    }
    updateState();
}

QString ReprojectDialog::selectedLayerId() const
{
    return m_layerCombo->currentData().toString();
}

QString ReprojectDialog::targetCrsId() const
{
    return m_targetCombo->currentData().toString();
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

    const core::CrsSpec *target = core::findCrs(targetCrsId());
    const bool sameDatum = target && !target->isProjected() && source >= 0
                           && target->datum == static_cast<core::GeoDatum>(source);

    // 选中图层后，若当前目标与源相同，自动换到本工具里另一个坐标系。
    // 基准面工具优先落到 GCJ02（最常用的演示目标），而不是同样近似恒等的
    // CGCS2000；没有 GCJ02 时取第一个不同的地理坐标系。
    if (sameDatum) {
        int preferred = -1;
        int fallback = -1;
        for (int i = 0; i < m_targetCombo->count(); ++i) {
            const core::CrsSpec *candidate =
                core::findCrs(m_targetCombo->itemData(i).toString());
            if (!candidate || candidate->isProjected()
                || candidate->datum == target->datum)
                continue;
            if (candidate->datum == core::GeoDatum::Gcj02) {
                preferred = i;
                break;
            }
            if (fallback < 0)
                fallback = i;
        }
        const int pick = preferred >= 0 ? preferred : fallback;
        if (pick >= 0) {
            const QSignalBlocker blocker(m_targetCombo);
            m_targetCombo->setCurrentIndex(pick);
        }
    }

    const core::CrsSpec *chosen = core::findCrs(targetCrsId());
    const bool conflict = chosen && !chosen->isProjected() && source >= 0
                          && chosen->datum == static_cast<core::GeoDatum>(source);
    if (m_okButton)
        m_okButton->setEnabled(hasLayer && source >= 0 && !conflict);

    QString note;
    if (source < 0) {
        note = tr("范围明显不是经纬度（多半是米制投影值），不能按经纬度重投影。");
    } else if (conflict) {
        note = tr("源坐标与目标坐标相同，没有可转换的内容，请换一个目标。");
    } else if (chosen && chosen->isProjected()) {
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
