// ============================================================================
// presetbar.cpp —— 编辑属性栏的实现
// 所属：src/app/ui/widgets（osm_workbench 可执行目标）
//
// 作用：见 presetbar.h 的契约。这里负责三件事：把预设列表塞进下拉（分组 +
//       搜索）、按当前预设生成字段控件（最多平铺 3 个）、把用户改动穿到
//       PresetTarget 上。
// 思路：
//   · 只在「用户真的选了地物」时才写数据；程序同步（syncFromTags /
//     choosePreset）一律静默，否则选中要素这个动作就会把标签改掉。
//   · 字段控件重建时统一清空 m_fieldWidgets，避免删一半留一半导致旧控件
//     还在往新预设里写值。
//   · 颜色块取的是样式集的类别色（layerstyle），和地图上画出来的颜色同源，
//     不是随手挑的色号。
// 调用：MainWindow、tests/tst_presetbar。
// ============================================================================

#include "presetbar.h"

#include "layerstyle.h"
#include "ui/thememanager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QDoubleValidator>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QSignalBlocker>
#include <QStandardItemModel>
#include <QToolButton>
#include <QWidgetAction>

namespace app {
namespace {

constexpr int kInlineFields = 3;

QString chipStyle(const QColor &fill, const QColor &stroke)
{
    return QStringLiteral("background:%1;border:1px solid %2;border-radius:3px;")
        .arg(fill.name(QColor::HexRgb), stroke.name(QColor::HexRgb));
}

} // namespace

PresetBar::PresetBar(const preset::Catalog *catalog, QWidget *parent)
    : QWidget(parent), m_catalog(catalog)
{
    setObjectName(QStringLiteral("PresetBar"));
    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(6, 0, 6, 0);
    layout->setSpacing(6);

    m_chip = new QLabel(this);
    m_chip->setObjectName(QStringLiteral("PresetChip"));
    m_chip->setFixedSize(14, 14);
    layout->addWidget(m_chip);

    m_combo = new QComboBox(this);
    m_combo->setObjectName(QStringLiteral("PresetCombo"));
    m_combo->setMinimumContentsLength(12);
    m_combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_combo->setEditable(true);
    m_combo->setInsertPolicy(QComboBox::NoInsert);
    m_combo->setMaxVisibleItems(22);
    m_combo->setToolTip(tr("选择地物：程序会按地物自动补标签、决定能用哪种几何"));
    if (m_combo->lineEdit())
        m_combo->lineEdit()->setPlaceholderText(tr("选择地物…"));
    layout->addWidget(m_combo);

    m_fieldHost = new QWidget(this);
    m_fieldLayout = new QHBoxLayout(m_fieldHost);
    m_fieldLayout->setContentsMargins(0, 0, 0, 0);
    m_fieldLayout->setSpacing(4);
    layout->addWidget(m_fieldHost);

    m_more = new QToolButton(this);
    m_more->setObjectName(QStringLiteral("PresetMore"));
    m_more->setText(tr("更多…"));
    m_more->setPopupMode(QToolButton::InstantPopup);
    m_moreMenu = new QMenu(m_more);
    m_more->setMenu(m_moreMenu);
    m_more->hide();
    layout->addWidget(m_more);

    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("PresetStatus"));
    m_status->hide();
    layout->addWidget(m_status);
    layout->addStretch(1);

    m_apply = new QToolButton(this);
    m_apply->setObjectName(QStringLiteral("PresetApply"));
    m_apply->setText(tr("应用"));
    m_apply->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_apply->setToolTip(tr("把当前表单应用到工作区（与编辑面板的「应用到工作区」相同，可撤销）"));
    layout->addWidget(m_apply);

    m_cancel = new QToolButton(this);
    m_cancel->setObjectName(QStringLiteral("PresetCancel"));
    m_cancel->setText(tr("取消"));
    m_cancel->setToolButtonStyle(Qt::ToolButtonTextOnly);
    m_cancel->setToolTip(tr("放弃当前表单内容（不写工作区）"));
    layout->addWidget(m_cancel);

    connect(m_apply, &QToolButton::clicked, this, &PresetBar::applyRequested);
    connect(m_cancel, &QToolButton::clicked, this, &PresetBar::cancelRequested);

    // 下拉里选中一项（含分组分隔项，它们是 disabled 的选不到）
    connect(m_combo, QOverload<int>::of(&QComboBox::activated), this, [this](int index) {
        if (m_rebuilding || index < 0)
            return;
        const QString id = m_combo->itemData(index).toString();
        if (id.isEmpty())
            return;
        activatePreset(id);
    });

    // 补全命中（用户敲字搜索）＝ 明确选择
    if (QCompleter *completer = m_combo->completer()) {
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        completer->setCompletionMode(QCompleter::PopupCompletion);
        connect(completer, QOverload<const QString &>::of(&QCompleter::activated),
                this, [this](const QString &text) {
                    if (!m_catalog)
                        return;
                    for (const preset::Preset *candidate : m_catalog->search(text)) {
                        if (candidate->name.compare(text.trimmed(), Qt::CaseInsensitive) == 0) {
                            activatePreset(candidate->id);
                            return;
                        }
                    }
                    // 敲的字对不上任何地物：把文本还原成当前选择，别留一段野文本
                    selectPreset(currentPreset(), false);
                });
    }
    if (m_combo->lineEdit()) {
        connect(m_combo->lineEdit(), &QLineEdit::editingFinished, this, [this] {
            const preset::Preset *preset = currentPreset();
            const QString expected = preset ? QStringLiteral("%1 · %2")
                                                  .arg(preset->name, preset->geometryText())
                                            : QString();
            if (m_combo->currentText() != expected)
                selectPreset(preset, false);
        });
    }

    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { refreshChip(); });

    rebuildPresetList();
    // 几何还没定时不预选地物：默认挂一条「一般线」会让「新建地物」永远按线走，
    // 用户既不知道能改，也找不到画面的入口。保持「无」，由用户挑或由几何菜单定。
    selectPreset(m_kind < 0 ? nullptr : fallbackFor(m_kind, m_area), false);
    refreshChip();
    updateEnabledState();
}

// ---------------------------------------------------------------- 对外

void PresetBar::setTarget(PresetTarget *target)
{
    m_target = target;
    if (m_target && m_loaded)
        syncFromTags(m_target->tags(), m_kind, m_area);
    else
        updateEnabledState();
}

void PresetBar::setGeometry(int kind, bool area)
{
    // 只有「几何没变、且当前地物确实支持这个几何」才什么都不做。否则会出现：
    // 属性栏是「无」（m_presetId 空）而 m_kind/m_area 恰好等于目标几何时直接返回，
    // 画完草稿属性栏仍显示「无」，点「新建区域」也永远补不上一般面。
    const preset::Preset *current = currentPreset();
    if (m_kind == kind && m_area == area
        && (kind < 0 || (current && current->supports(kind, area))))
        return;
    m_kind = kind;
    m_area = area;
    rebuildPresetList();
    // kind < 0：还没开始画，列表不按几何过滤，当前选择保持不动
    const preset::Preset *preset = currentPreset();
    if (kind >= 0 && (!preset || !preset->supports(m_kind, m_area)))
        selectPreset(fallbackFor(m_kind, m_area), false);
    else
        selectPreset(preset, false);
}

void PresetBar::setEditingEnabled(bool enabled)
{
    m_editing = enabled;
    updateEnabledState();
    refreshStatus();
}

void PresetBar::setFeatureLoaded(bool loaded)
{
    m_loaded = loaded;
    if (!loaded)
        m_notes.clear();
    updateEnabledState();
    refreshStatus();
}

void PresetBar::syncFromTags(const QVector<osm::Tag> &tags, int kind, bool area)
{
    if (m_selfWrite) {
        // 自己刚写出去的标签会经 tagsEdited 回声一次。此刻下拉与字段已经
        // 是正确状态，重新反查反而可能认回旧地物、清掉刚生成的提示。
        refreshStatus();
        return;
    }
    const bool geometryChanged = (kind != m_kind || area != m_area);
    if (geometryChanged) {
        m_kind = kind;
        m_area = area;
        rebuildPresetList();
    }
    double confidence = 0.0;
    const preset::Preset *preset = m_catalog ? m_catalog->identify(tags, &confidence) : nullptr;
    if (!preset && tags.isEmpty())
        preset = fallbackFor(kind, area);

    const QString resolvedId = preset ? preset->id : QString();
    const bool presetChanged = (resolvedId != m_presetId);
    // 只有「换了地物 / 换了几何」才清提示：字段打字、标签表回声都会走到这里，
    // 无条件清会把「保留了手工修改的 building=house」瞬间抹掉。
    if (presetChanged || geometryChanged)
        m_notes.clear();

    if (presetChanged || geometryChanged) {
        selectPreset(preset, false); // 内部按新预设重建字段
    } else {
        // 同一个地物：只把值灌回现有控件。EditorDock 每次 setTagValue 后都会
        // 发 tagsEdited，主窗口转回来调本函数；若在这里重建控件，用户在
        // 「名称」框敲第一个字时控件就被 delete，后面的字全丢。
        updateFieldValues(preset, tags);
        refreshChip();
        refreshStatus();
    }
    if (preset)
        m_combo->setToolTip(tr("%1（%2）%3\n识别置信度：%4")
                                .arg(preset->name, preset->tagSummary(), preset->geometryText(),
                                     QString::number(confidence, 'f', 2)));
}

void PresetBar::updateFieldValues(const preset::Preset *preset,
                                  const QVector<osm::Tag> &tags)
{
    if (!preset || preset->fields.isEmpty())
        return;
    // 平铺的字段在 m_fieldWidgets，溢出的在「更多」面板里，两边都要回灌。
    QVector<QWidget *> widgets = m_fieldWidgets;
    if (m_morePanel) {
        const auto children = m_morePanel->findChildren<QWidget *>();
        for (QWidget *child : children)
            widgets.append(child);
    }
    for (QWidget *widget : widgets) {
        const QString name = widget->objectName();
        if (!name.startsWith(QLatin1String("PresetField_")))
            continue;
        const preset::Field *field = preset->field(name.mid(12)); // 去掉 "PresetField_"
        if (!field)
            continue;
        const QString value = preset::tagValue(tags, field->key);
        QSignalBlocker blocker(widget); // 回灌不能触发 writeField，否则又是一次回声
        if (auto *edit = qobject_cast<QLineEdit *>(widget)) {
            // 用户正在这个框里打字：标签里的值本来就是它写出去的（可能被
            // trim 过），别动文本和光标，否则首尾空格会被吃掉、光标跳到末尾。
            if (!edit->hasFocus() && edit->text() != value)
                edit->setText(value);
        } else if (auto *combo = qobject_cast<QComboBox *>(widget)) {
            int index = combo->findData(value);
            if (index < 0 && !value.isEmpty()) {
                combo->addItem(value, value); // 数据里有自由值：保留并可见
                index = combo->count() - 1;
            }
            combo->setCurrentIndex(index < 0 ? 0 : index);
        } else if (auto *box = qobject_cast<QCheckBox *>(widget)) {
            const QString yes = field->defaultValue.isEmpty()
                                    ? QStringLiteral("yes") : field->defaultValue;
            box->setChecked(!value.isEmpty()
                            && value.compare(yes, Qt::CaseInsensitive) == 0);
        }
    }
}

void PresetBar::choosePreset(const QString &id)
{
    const preset::Preset *preset = m_catalog ? m_catalog->byId(id) : nullptr;
    if (!preset)
        return;
    selectPreset(preset, false);
}

void PresetBar::activatePreset(const QString &id)
{
    const preset::Preset *preset = m_catalog ? m_catalog->byId(id) : nullptr;
    if (!preset)
        return;
    // 已有要素时几何是定死的：把面要素改成「河流」这种线地物没有意义，
    // 直接拒绝并说明原因，比默默把 area 改成线更安全（那会写出自相矛盾的要素）。
    if (m_loaded && !preset->supports(m_kind, m_area)) {
        m_notes = {tr("「%1」是%2地物，当前要素是%3，换不了")
                       .arg(preset->name, preset->geometryText(),
                            preset::geometryText(quint8(m_kind == 0 ? preset::Point
                                                                    : m_area ? preset::Area : preset::Line)))};
        refreshStatus();
        return;
    }
    emit presetChosen(preset->id);
    selectPreset(preset, true);
}

QString PresetBar::presetId() const
{
    return m_presetId;
}

void PresetBar::clearPreset()
{
    // 已经是「无」且下拉没有残留文本：不重建字段（重建会让界面闪一下）
    if (m_presetId.isEmpty() && m_combo->currentText().isEmpty())
        return;
    m_notes.clear();
    selectPreset(nullptr, false);
}

QString PresetBar::statusText() const
{
    return m_status->isVisible() ? m_status->text() : QString();
}

// ---------------------------------------------------------------- 内部

const preset::Preset *PresetBar::currentPreset() const
{
    if (!m_catalog || m_presetId.isEmpty())
        return nullptr;
    return m_catalog->byId(m_presetId);
}

const preset::Preset *PresetBar::fallbackFor(int kind, bool area) const
{
    if (!m_catalog)
        return nullptr;
    if (kind == 0)
        return m_catalog->byId(QStringLiteral("generic-point"));
    return m_catalog->byId(area ? QStringLiteral("generic-area") : QStringLiteral("generic-line"));
}

void PresetBar::rebuildPresetList()
{
    if (!m_catalog)
        return;
    m_rebuilding = true;
    const QString previous = m_presetId;
    m_combo->clear();
    QString lastGroup;
    auto *model = qobject_cast<QStandardItemModel *>(m_combo->model());
    QStringList names;
    for (const preset::Preset *preset : m_catalog->forGeometry(m_kind, m_area)) {
        if (!preset->group.isEmpty() && preset->group != lastGroup) {
            m_combo->addItem(preset->group, QString());
            if (model) {
                if (QStandardItem *header = model->item(m_combo->count() - 1)) {
                    header->setEnabled(false);
                    header->setForeground(QColor(ThemeManager::instance().theme().text3));
                }
            }
            lastGroup = preset->group;
        }
        m_combo->addItem(QStringLiteral("%1 · %2").arg(preset->name, preset->geometryText()),
                         preset->id);
        names.append(preset->name);
    }
    m_combo->setCompleter(new QCompleter(names, m_combo));
    m_rebuilding = false;

    // 补全器每换一次列表就换了对象，信号得重新接
    if (QCompleter *completer = m_combo->completer()) {
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        completer->setFilterMode(Qt::MatchContains);
        completer->setCompletionMode(QCompleter::PopupCompletion);
        connect(completer, QOverload<const QString &>::of(&QCompleter::activated),
                this, [this](const QString &text) {
                    if (!m_catalog)
                        return;
                    for (const preset::Preset *candidate : m_catalog->search(text)) {
                        if (candidate->name.compare(text.trimmed(), Qt::CaseInsensitive) == 0) {
                            activatePreset(candidate->id);
                            return;
                        }
                    }
                    selectPreset(currentPreset(), false);
                });
    }

    if (!previous.isEmpty()) {
        const preset::Preset *preset = m_catalog->byId(previous);
        if (preset && preset->supports(m_kind, m_area))
            selectPreset(preset, false);
    }
}

void PresetBar::selectPreset(const preset::Preset *preset, bool applyToTarget)
{
    m_rebuilding = true;
    if (!preset) {
        m_presetId.clear();
        m_combo->setCurrentIndex(-1);
        if (m_combo->lineEdit())
            m_combo->lineEdit()->clear();
    } else {
        m_presetId = preset->id;
        int found = -1;
        for (int i = 0; i < m_combo->count(); ++i) {
            if (m_combo->itemData(i).toString() == m_presetId) {
                found = i;
                break;
            }
        }
        if (found >= 0) {
            m_combo->setCurrentIndex(found);
        } else {
            // 当前几何下没有这条地物（例如切了工具）：把文本先摆对，列表由
            // setGeometry 负责刷新——这里不清空，避免闪一下「未选择」
            if (m_combo->lineEdit())
                m_combo->lineEdit()->setText(
                    QStringLiteral("%1 · %2").arg(preset->name, preset->geometryText()));
        }
    }
    m_rebuilding = false;

    if (applyToTarget && preset)
        applyPresetToTarget(preset);

    rebuildFields();
    refreshChip();
    refreshStatus();
    updateEnabledState();
}

void PresetBar::applyPresetToTarget(const preset::Preset *preset)
{
    if (!m_target || !preset)
        return;
    const QVector<osm::Tag> current = m_target->tags();
    const preset::Preset *previous = m_catalog ? m_catalog->identify(current) : nullptr;
    preset::MergeResult merged = preset::mergePreset(preset, previous, current);

    // 只有新建草稿才套字段默认值：给已有要素补默认值等于凭空改数据
    if (m_target->isNewFeature()) {
        for (const preset::Field &field : preset->fields) {
            if (!field.defaultValue.isEmpty()
                && preset::tagValue(merged.tags, field.key).isEmpty())
                preset::setTagValue(merged.tags, field.key, field.defaultValue);
        }
    }
    m_notes = merged.notes;
    // EditorDock::setTags 会发 tagsEdited，主窗口随即回调 syncFromTags。
    // 这一轮回声必须忽略：标签里可能还留着用户手工改过的旧固定键，反查
    // 会把它认回旧地物，把用户刚选的新地物覆盖掉。
    m_selfWrite = true;
    m_target->setTags(merged.tags);
    m_selfWrite = false;
}

void PresetBar::rebuildFields()
{
    m_rebuilding = true;

    for (QWidget *widget : m_fieldWidgets) {
        m_fieldLayout->removeWidget(widget);
        // 立即 delete 而不是 deleteLater：延迟删除期间旧控件仍是 m_fieldHost 的
        // 子对象，按 objectName 找字段时会先命中也叫 PresetField_name 的旧控件，
        // 于是「改了字段却没写进标签」。重建只发生在换地物/切工具，不在字段
        // 自己的信号处理里，同步 delete 是安全的。
        delete widget;
    }
    m_fieldWidgets.clear();

    while (m_fieldLayout->count() > 0) {
        QLayoutItem *item = m_fieldLayout->takeAt(0);
        delete item; // 只剩 stretch/spacer
    }

    delete m_morePanel;
    m_morePanel = nullptr;
    m_moreMenu->clear();

    const preset::Preset *preset = currentPreset();
    const QVector<osm::Tag> tags = m_target ? m_target->tags() : QVector<osm::Tag>{};
    if (!preset || preset->fields.isEmpty()) {
        m_more->hide();
        m_rebuilding = false;
        return;
    }

    QVector<const preset::Field *> overflow;
    for (int i = 0; i < preset->fields.size(); ++i) {
        const preset::Field &field = preset->fields[i];
        if (i >= kInlineFields) {
            overflow.append(&field);
            continue;
        }
        auto *label = new QLabel(field.label, m_fieldHost);
        label->setObjectName(QStringLiteral("PresetFieldLabel"));
        label->setStyleSheet(QStringLiteral("color:%1;")
                                 .arg(ThemeManager::instance().theme().text2.name()));
        label->setToolTip(QStringLiteral("%1  %2%3")
                              .arg(field.label, field.key,
                                   field.unit.isEmpty() ? QString()
                                                        : QStringLiteral("（%1）").arg(field.unit)));
        m_fieldLayout->addWidget(label);
        m_fieldWidgets.append(label);
        if (QWidget *editor = makeFieldEditor(field, preset::tagValue(tags, field.key), m_fieldHost)) {
            m_fieldLayout->addWidget(editor);
            m_fieldWidgets.append(editor);
        }
    }

    if (overflow.isEmpty()) {
        m_more->hide();
        m_rebuilding = false;
        return;
    }

    m_morePanel = new QWidget(m_moreMenu);
    auto *form = new QFormLayout(m_morePanel);
    form->setContentsMargins(8, 6, 8, 6);
    for (const preset::Field *field : overflow) {
        if (QWidget *editor = makeFieldEditor(*field, preset::tagValue(tags, field->key), m_morePanel))
            form->addRow(field->label, editor);
    }
    auto *action = new QWidgetAction(m_moreMenu);
    action->setDefaultWidget(m_morePanel);
    m_moreMenu->addAction(action);
    m_more->setText(tr("更多 %1…").arg(overflow.size()));
    m_more->show();

    m_rebuilding = false;
}

QWidget *PresetBar::makeFieldEditor(const preset::Field &field, const QString &value, QWidget *parent)
{
    switch (field.type) {
    case preset::FieldType::Enum: {
        auto *combo = new QComboBox(parent);
        combo->setObjectName(QStringLiteral("PresetField_%1").arg(field.key));
        combo->addItem(tr("（空）"), QString());
        for (const QString &option : field.options)
            combo->addItem(option, option);
        if (!value.isEmpty() && !field.options.contains(value))
            combo->addItem(value, value); // 数据里有自由值：保留并可见
        const int index = combo->findData(value);
        combo->setCurrentIndex(index < 0 ? 0 : index);
        combo->setMinimumWidth(96);
        connect(combo, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
                [this, combo](int current) {
                    if (m_rebuilding)
                        return;
                    writeField(combo->property("presetKey").toString(),
                               combo->itemData(current).toString());
                });
        combo->setProperty("presetKey", field.key);
        return combo;
    }
    case preset::FieldType::Check: {
        auto *box = new QCheckBox(parent);
        box->setObjectName(QStringLiteral("PresetField_%1").arg(field.key));
        const QString yes = field.defaultValue.isEmpty() ? QStringLiteral("yes") : field.defaultValue;
        box->setChecked(!value.isEmpty() && value.compare(yes, Qt::CaseInsensitive) == 0);
        connect(box, &QCheckBox::toggled, this, [this, box, yes](bool checked) {
            if (m_rebuilding)
                return;
            writeField(box->property("presetKey").toString(), checked ? yes : QString());
        });
        box->setProperty("presetKey", field.key);
        box->setToolTip(field.key);
        return box;
    }
    case preset::FieldType::Number:
    case preset::FieldType::Text:
    default: {
        auto *edit = new QLineEdit(parent);
        edit->setObjectName(QStringLiteral("PresetField_%1").arg(field.key));
        edit->setText(value);
        if (field.type == preset::FieldType::Number) {
            auto *validator = new QDoubleValidator(edit);
            validator->setNotation(QDoubleValidator::StandardNotation);
            edit->setValidator(validator);
            edit->setMaximumWidth(84);
        } else {
            edit->setMaximumWidth(132);
        }
        edit->setPlaceholderText(field.placeholder.isEmpty() ? field.unit : field.placeholder);
        connect(edit, &QLineEdit::textEdited, this, [this, edit](const QString &text) {
            if (m_rebuilding)
                return;
            writeField(edit->property("presetKey").toString(), text.trimmed());
        });
        edit->setProperty("presetKey", field.key);
        return edit;
    }
    }
}

void PresetBar::writeField(const QString &key, const QString &value)
{
    if (!m_target || m_rebuilding || key.isEmpty())
        return;
    m_selfWrite = true;
    m_target->setTagValue(key, value);
    m_selfWrite = false;
    m_notes.clear(); // 用户自己动过手，之前的「保留提示」就过期了
    refreshStatus();
    updateEnabledState();
}

void PresetBar::refreshChip()
{
    const preset::Preset *preset = currentPreset();
    if (!preset) {
        // 「无」不能借用某个类别的颜色：那会让人误以为已经挑了地物。画成空心
        // 方块，只用主题的中性描边，和「已选地物」一眼能区分。
        const Theme &theme = ThemeManager::instance().theme();
        m_chip->setStyleSheet(chipStyle(theme.bg0, theme.text3));
        m_chip->setToolTip(tr("未选择地物"));
        return;
    }
    const bool dark = ThemeManager::instance().mode() == ThemeMode::Dark;
    const LayerStyle style = defaultLayerStyle(dark);
    const StyleSymbol &symbol = m_kind == 0 ? style.point : style.symbol(preset->styleCategory);
    const QColor fill = symbol.filled ? symbol.fill : symbol.stroke;
    m_chip->setStyleSheet(chipStyle(fill, symbol.stroke));
    m_chip->setToolTip(tr("%1 在地图上的颜色（按标签类别现算）").arg(preset->name));
}

void PresetBar::refreshStatus()
{
    QStringList messages;
    const preset::Preset *preset = currentPreset();
    if (!m_editing) {
        messages << tr("先开始编辑，才能选地物");
    } else if (!m_loaded) {
        messages << tr("选好地物后点节点/道路/区域工具开始绘制");
    } else if (preset) {
        const QVector<osm::Tag> tags = m_target ? m_target->tags() : QVector<osm::Tag>{};
        for (const preset::Field &field : preset->fields) {
            if (field.required && preset::tagValue(tags, field.key).isEmpty())
                messages << tr("%1为必填").arg(field.label);
        }
    } else if (m_target && !m_target->tags().isEmpty()) {
        messages << tr("未识别地物，可用「原始标签」手工补");
    }
    messages.append(m_notes);

    const bool warning = !messages.isEmpty();
    m_status->setText(messages.join(QStringLiteral("；")));
    const Theme &theme = ThemeManager::instance().theme();
    m_status->setStyleSheet(QStringLiteral("color:%1;")
                                .arg((warning ? theme.yellow : theme.text2).name()));
    m_status->setVisible(warning);
}

void PresetBar::updateEnabledState()
{
    const bool canEdit = m_editing && m_loaded && m_target;
    m_combo->setEnabled(m_editing);
    m_fieldHost->setEnabled(canEdit);
    m_more->setEnabled(canEdit);
    m_apply->setEnabled(canEdit);
    m_cancel->setEnabled(canEdit);
}

} // namespace app
