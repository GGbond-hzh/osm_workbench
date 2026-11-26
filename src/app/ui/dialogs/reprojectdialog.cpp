// ============================================================================
// reprojectdialog.cpp —— 「重投影图层」对话框实现
// ============================================================================

#include "reprojectdialog.h"

#include "data/geometry/CoordinateTransform.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace app {

namespace {
// 目标下拉的条目：mode（0 基准面 / 1 投影）+ core::GeoDatum（投影时忽略）
struct TargetItem { const char *label; int mode; int datum; };
const TargetItem kTargets[] = {
    { "WGS84 经纬度", 0, int(core::GeoDatum::Wgs84) },
    { "GCJ02（火星坐标）", 0, int(core::GeoDatum::Gcj02) },
    { "BD09（百度坐标）", 0, int(core::GeoDatum::Bd09) },
    { "EPSG:3857（Web 墨卡托，米制）", 1, int(core::GeoDatum::Wgs84) },
};
} // namespace

ReprojectDialog::ReprojectDialog(QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("ReprojectDialog"));
    setWindowTitle(tr("重投影图层"));
    setMinimumWidth(460);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    m_layerCombo = new QComboBox(this);
    m_layerCombo->setObjectName(QStringLiteral("ReprojectLayerCombo"));
    m_layerCombo->setToolTip(tr("左侧已加载的文件图层；源坐标为 WGS84 经纬度"));
    form->addRow(tr("输入图层："), m_layerCombo);

    m_targetCombo = new QComboBox(this);
    m_targetCombo->setObjectName(QStringLiteral("ReprojectTargetCombo"));
    for (const auto &target : kTargets) {
        m_targetCombo->addItem(tr(target.label));
        const int row = m_targetCombo->count() - 1;
        m_targetCombo->setItemData(row, target.mode, Qt::UserRole);
        m_targetCombo->setItemData(row, target.datum, Qt::UserRole + 1);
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
    for (int i = 0; i < layers.size(); ++i)
        m_layerCombo->addItem(layers.at(i).label, layers.at(i).id);
    if (!layers.isEmpty())
        m_layerCombo->setCurrentIndex(0);
    updateState();
}

void ReprojectDialog::setPreferredTarget(int index)
{
    if (index >= 0 && index < m_targetCombo->count())
        m_targetCombo->setCurrentIndex(index);
    updateState();
}

QString ReprojectDialog::selectedLayerId() const
{
    return m_layerCombo->currentData().toString();
}

int ReprojectDialog::targetMode() const
{
    return m_targetCombo->currentData(Qt::UserRole).toInt();
}

int ReprojectDialog::fromDatum() const
{
    const int row = m_layerCombo->currentIndex();
    return row >= 0 && row < m_layers.size() ? m_layers.at(row).sourceDatum : -1;
}

int ReprojectDialog::toDatum() const
{
    return m_targetCombo->currentData(Qt::UserRole + 1).toInt();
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

    // 选中图层后，若当前目标与源相同，自动换到另一个基准面（常见默认 GCJ02）
    const bool sameDatum = targetMode() == 0 && source >= 0 && toDatum() == source;
    if (sameDatum) {
        for (int i = 0; i < m_targetCombo->count(); ++i) {
            if (m_targetCombo->itemData(i, Qt::UserRole).toInt() == 0
                && m_targetCombo->itemData(i, Qt::UserRole + 1).toInt() != source) {
                const QSignalBlocker blocker(m_targetCombo);
                m_targetCombo->setCurrentIndex(i);
                break;
            }
        }
    }

    const bool conflict = targetMode() == 0 && source >= 0 && toDatum() == source;
    if (m_okButton)
        m_okButton->setEnabled(hasLayer && source >= 0 && !conflict);

    QString note;
    if (source < 0) {
        note = tr("范围明显不是经纬度（多半是米制投影值），不能按经纬度重投影。");
    } else if (conflict) {
        note = tr("源坐标与目标坐标相同，没有可转换的内容，请换一个目标。");
    } else if (targetMode() == 1) {
        note = tr("结果是一张完整的只读内存图层：画布按经纬度绘制（与源图层位置重合），"
                  "数据里存的是 EPSG:3857 米制值；用左侧图层列表的「导出图层…」写盘。");
    } else {
        note = tr("结果是一张完整的只读内存图层，不抽样、不直接写盘；"
                  "需要保存时用左侧图层列表的「导出图层…」。");
    }
    m_noteLabel->setText(note);
}

} // namespace app
