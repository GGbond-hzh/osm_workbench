// ============================================================================
// plannedfeaturedialog.cpp —— 规划说明对话框实现
// 所属：src/app/ui（osm_workbench 可执行目标）
//
// 作用：用 QFormLayout 排布「功能区 / 状态 / 计划算法 / 预期输出 / 依赖模块」。
// 思路：算法描述可能较长，用只读 QTextEdit 承载并设固定高度，避免把对话框
//       撑得过宽；依赖模块用等宽字体展示路径。底部只放一个「关闭」按钮。
// 调用：MainWindow 与 RoadmapDock 构造后 exec()。
// ============================================================================

#include "plannedfeaturedialog.h"

#include "featurecatalog.h"
#include "thememanager.h"

#include <QDialogButtonBox>
#include <QFont>
#include <QFontDatabase>
#include <QFormLayout>
#include <QLabel>
#include <QPushButton>
#include <QTextEdit>
#include <QVBoxLayout>

namespace app {

namespace {

// 给标签上色。统一走 QPalette 而不是局部 setStyleSheet：局部样式表不会被
// 全局主题切换覆盖，会导致切到浅色后这段文字仍是深色主题的颜色。
void tintLabel(QLabel *label, const QColor &color)
{
    QPalette p = label->palette();
    p.setColor(QPalette::WindowText, color);
    label->setPalette(p);
}

// 生成一枚小的「状态」标签：已实现为绿色，规划中为强调色（橙）
QLabel *statusBadge(const FeatureSpec &spec)
{
    auto *label = new QLabel(FeatureCatalog::statusText(spec.status));
    const Theme &t = ThemeManager::instance().theme();
    QFont f = label->font();
    f.setBold(true);
    label->setFont(f);
    tintLabel(label, spec.status == FeatureStatus::Implemented ? t.green : t.accent);
    QObject::connect(&ThemeManager::instance(), &ThemeManager::themeChanged, label,
                     [label, status = spec.status] {
                         const Theme &th = ThemeManager::instance().theme();
                         tintLabel(label, status == FeatureStatus::Implemented ? th.green
                                                                               : th.accent);
                     });
    return label;
}

QLabel *pathLabel(const QString &text)
{
    auto *label = new QLabel(text.isEmpty() ? QObject::tr("（无）") : text);
    label->setTextInteractionFlags(Qt::TextSelectableByMouse);
    label->setWordWrap(true);
    QFont f = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    f.setPointSizeF(f.pointSizeF() * 0.95);
    label->setFont(f);
    return label;
}

} // namespace

PlannedFeatureDialog::PlannedFeatureDialog(const FeatureSpec &spec, QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("功能规划 · %1").arg(spec.title));
    setMinimumSize(560, 440);

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(16, 14, 16, 12);
    layout->setSpacing(10);

    // 顶部标题 + 状态徽标
    auto *header = new QLabel(spec.title);
    QFont hf = header->font();
    hf.setPointSizeF(hf.pointSizeF() * 1.25);
    hf.setBold(true);
    header->setFont(hf);
    header->setWordWrap(true);
    layout->addWidget(header);
    layout->addWidget(statusBadge(spec));

    auto *form = new QFormLayout;
    form->setLabelAlignment(Qt::AlignRight | Qt::AlignTop);
    form->setFormAlignment(Qt::AlignLeft | Qt::AlignTop);
    form->setHorizontalSpacing(14);
    form->setVerticalSpacing(9);

    form->addRow(tr("所属作业"), new QLabel(FeatureCatalog::jobTitle(spec.job)));
    if (!spec.summary.isEmpty()) {
        auto *summary = new QLabel(spec.summary);
        summary->setWordWrap(true);
        form->addRow(tr("功能说明"), summary);
    }
    if (!spec.shortcut.isEmpty())
        form->addRow(tr("快捷键"), new QLabel(spec.shortcut.toString(QKeySequence::NativeText)));

    if (!spec.algorithm.isEmpty()) {
        auto *algo = new QTextEdit;
        algo->setPlainText(spec.algorithm);
        algo->setReadOnly(true);
        algo->setMinimumHeight(160);
        form->addRow(tr("计划算法"), algo);
    }
    if (!spec.expectedOutput.isEmpty()) {
        auto *out = new QLabel(spec.expectedOutput);
        out->setWordWrap(true);
        form->addRow(tr("预期输出"), out);
    }
    form->addRow(tr("依赖模块"), pathLabel(spec.dependencies.join(QStringLiteral("、"))));
    layout->addLayout(form);
    layout->addStretch(1);

    // 底部提示 + 关闭按钮
    auto *hint = new QLabel(tr("该功能已列入开发计划，界面按钮先行占位；算法模块实现后"
                               "接入此处即可启用。"));
    hint->setWordWrap(true);
    QFont hfont = hint->font();
    hfont.setPointSizeF(hfont.pointSizeF() * 0.92);
    hint->setFont(hfont);
    tintLabel(hint, ThemeManager::instance().theme().text2);
    // 颜色走调色板而非局部样式表：局部 QSS 不会被全局主题切换覆盖
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this, hint] {
        tintLabel(hint, ThemeManager::instance().theme().text2);
    });
    layout->addWidget(hint);

    // 按钮文案自己写死中文：Qt 的 zh_CN 翻译（qtbase_zh_CN.qm）并非所有 Qt
    // 安装包都附带，本机就没有，用 QDialogButtonBox::Close 会显示成英文 Close。
    auto *buttons = new QDialogButtonBox;
    QPushButton *closeButton = buttons->addButton(tr("关闭"), QDialogButtonBox::RejectRole);
    closeButton->setDefault(true);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);
}

} // namespace app
