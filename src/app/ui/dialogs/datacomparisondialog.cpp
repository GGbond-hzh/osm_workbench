#include "datacomparisondialog.h"

#include "ui/thememanager.h"
#include "ui/widgets/mapcanvaswidget.h"

#include <QAbstractTableModel>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QProgressBar>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QTableView>
#include <QTabWidget>
#include <QThread>
#include <QVBoxLayout>
#include <algorithm>
#include <exception>
#include <limits>
#include <tuple>
#include <utility>

namespace app {
namespace {

using namespace osm::diff;

QString tr(const char *message)
{
    return QCoreApplication::translate("DataComparisonDialog", message);
}

int group(ChangeKind kind, ElementType type)
{
    return int(kind) * 3 + int(type);
}

QColor color(ComparisonLayer layer)
{
    const bool dark = ThemeManager::instance().effectiveMode() == ThemeMode::Dark;
    switch (layer) {
    case ComparisonLayer::Added: return QColor(dark ? "#4dc591" : "#08784a");
    case ComparisonLayer::Removed: return QColor(dark ? "#f27586" : "#bb3544");
    case ComparisonLayer::Previous: return QColor(dark ? "#75b1ff" : "#1c56bb");
    case ComparisonLayer::Modified: return QColor(dark ? "#ffac60" : "#bf5b0f");
    case ComparisonLayer::Shared: return QColor(dark ? "#8f9db0" : "#6e7682");
    case ComparisonLayer::Count: return QColor();
    }
    return QColor();
}

std::shared_ptr<const LayerStyle> layerStyle(ComparisonLayer layer, bool isolated = false)
{
    auto style = std::make_shared<LayerStyle>();
    const bool previous = layer == ComparisonLayer::Previous;
    style->customized = true;
    style->mode = SymbolMode::Single;
    const QColor ink = color(layer);
    style->single.stroke = ink;
    style->single.filled = false;
    style->single.width = isolated ? 1.5 : 1.0;
    style->single.lineStyle = previous ? Qt::DashLine : Qt::SolidLine;
    style->point.stroke = ink;
    style->point.pointSize = isolated ? (previous ? 7.0 : 10.0) : 2.2;
    return style;
}

enum class VersionView { Overlay, Before, After };

QString comparisonLegend(VersionView mode, bool isolated)
{
    const auto label = [](const QString &title, ComparisonLayer layer) {
        return QStringLiteral("<span style=\"color:%1;\">%2</span>").arg(color(layer).name(), title);
    };
    QStringList entries;
    if (mode != VersionView::After)
        entries.append(label(tr("旧版（蓝）"), ComparisonLayer::Previous));
    if (mode != VersionView::Before)
        entries.append(label(tr("新版（橙）"), ComparisonLayer::Modified));
    if (!isolated && mode == VersionView::Overlay) {
        entries.append(label(tr("几何相同"), ComparisonLayer::Shared));
        entries.append(tr("重合（%1%2）").arg(label(tr("蓝"), ComparisonLayer::Previous),
                                            label(tr("橙"), ComparisonLayer::Modified)));
    }
    if (!isolated && mode != VersionView::After)
        entries.append(label(tr("删除"), ComparisonLayer::Removed));
    if (!isolated && mode != VersionView::Before)
        entries.append(label(tr("新增"), ComparisonLayer::Added));
    return entries.join(QStringLiteral(" &nbsp; · &nbsp; "));
}

std::shared_ptr<const MapScene> singleObjectScene(const MapScene *source, const Change &change,
                                                  const osm::Bounds &bounds,
                                                  const std::optional<ComparisonMovement> &movement,
                                                  bool old)
{
    if (!bounds.valid)
        return {};

    auto result = std::make_shared<MapScene>();
    result->bounds = bounds;
    if (source)
        result->overviewTolerances = source->overviewTolerances;
    if (source && change.type == ElementType::Node) {
        const auto it = std::lower_bound(source->pointIds.cbegin(), source->pointIds.cend(), change.id);
        if (it != source->pointIds.cend() && *it == change.id) {
            result->points.append(source->points.at(it - source->pointIds.cbegin()));
            result->pointIds.append(change.id);
        }
    } else if (source) {
        const auto key = std::pair(int(change.type), change.id);
        const auto it = std::lower_bound(source->features.cbegin(), source->features.cend(), key,
            [](const MapFeature &feature, const auto &value) {
                return std::pair(feature.layer, feature.id) < value;
            });
        if (it != source->features.cend() && std::pair(it->layer, it->id) == key)
            result->features.append(*it);
    }

    if (movement && change.type != ElementType::Node) {
        result->pointIds.append(movement->nodeId);
        result->points.append(old ? movement->before : movement->after);
    }
    if (result->points.isEmpty() && result->features.isEmpty())
        return {};
    return result;
}

osm::Bounds movementBounds(const ComparisonMovement &movement)
{
    const auto minLon = std::min(movement.before.x(), movement.after.x());
    const auto minLat = std::min(movement.before.y(), movement.after.y());
    const auto maxLon = std::max(movement.before.x(), movement.after.x());
    const auto maxLat = std::max(movement.before.y(), movement.after.y());
    const auto padding = std::max(1e-6, 1.5 * std::max(maxLon - minLon, maxLat - minLat));
    return {true, minLat - padding, minLon - padding, maxLat + padding, maxLon + padding};
}

osm::Bounds unionBounds(const osm::Bounds &before, const osm::Bounds &after)
{
    if (!before.valid)
        return after;
    if (!after.valid)
        return before;
    return {true, std::min(before.minLat, after.minLat), std::min(before.minLon, after.minLon),
            std::max(before.maxLat, after.maxLat), std::max(before.maxLon, after.maxLon)};
}

osm::Bounds padded(osm::Bounds bounds)
{
    if (bounds.valid) {
        constexpr double minimum = 0.0002;
        const double lon = std::max(minimum, (bounds.maxLon - bounds.minLon) * .025);
        const double lat = std::max(minimum, (bounds.maxLat - bounds.minLat) * .025);
        bounds.minLon -= lon;
        bounds.maxLon += lon;
        bounds.minLat -= lat;
        bounds.maxLat += lat;
    }
    return bounds;
}

QString sideText(const ComparisonSide &side, ElementType type)
{
    if (!side.present)
        return tr("此版本无该要素。");
    QStringList lines{comparisonGeometryState(side)};
    if (!side.complete)
        lines.append(tr("存在缺失引用、无效面轮廓或未展开的嵌套成员。"));
    if (type == ElementType::Node && side.bounds.valid)
        lines.append(tr("经度 %1，纬度 %2").arg(QString::number(side.bounds.minLon, 'f', 9),
                                                QString::number(side.bounds.minLat, 'f', 9)));
    auto tags = side.tags;
    std::sort(tags.begin(), tags.end(), [](const osm::Tag &a, const osm::Tag &b) {
        return a.key == b.key ? a.value < b.value : a.key < b.key;
    });
    if (!tags.isEmpty())
        lines.append(QString{});
    for (const auto &tag : std::as_const(tags))
        lines.append(QStringLiteral("%1 = %2").arg(tag.key, tag.value));

    constexpr qsizetype visibleReferences = 150;
    if (!side.nodeIds.isEmpty()) {
        QStringList ids;
        for (qsizetype i = 0; i < std::min(visibleReferences, side.nodeIds.size()); ++i)
            ids.append(QString::number(side.nodeIds.at(i)));
        lines.append(tr("节点序列（%1）").arg(side.nodeIds.size()));
        lines.append(ids.join(QStringLiteral(" → ")));
    }
    if (!side.members.isEmpty()) {
        lines.append(tr("关系成员（%1）").arg(side.members.size()));
        for (qsizetype i = 0; i < std::min(visibleReferences, side.members.size()); ++i) {
            const auto &member = side.members.at(i);
            lines.append(tr("%1 %2  %3").arg(comparisonTypeName(member.type),
                                             QString::number(member.ref), member.role));
        }
    }
    if (side.nodeIds.size() > visibleReferences || side.members.size() > visibleReferences)
        lines.append(tr("此处预览前 %1 条引用。请在「引用差异」查看变更位置。").arg(visibleReferences));
    return lines.join(u'\n');
}

} // namespace

class ComparisonModel final : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    void reset(std::shared_ptr<const DataComparison> data, int kind, int type, int reason)
    {
        beginResetModel();
        m_data = std::move(data);
        m_reasonRows = m_data && reason >= 0 ? &m_data->reasonRows[size_t(reason)] : nullptr;
        m_ranges.clear();
        if (m_data) {
            const auto &changes = m_data->report.changes;
            for (int key = 0; key < 9; ++key) {
                if ((kind >= 0 && key / 3 != kind) || (type >= 0 && key % 3 != type))
                    continue;
                const auto lower = [&](int threshold) -> qsizetype {
                    const auto beforeGroup = [](const Change &change, int value) {
                        return group(change.kind, change.type) < value;
                    };
                    if (m_reasonRows) {
                        return std::lower_bound(m_reasonRows->cbegin(), m_reasonRows->cend(), threshold,
                            [&](qsizetype row, int value) { return beforeGroup(changes.at(row), value); })
                            - m_reasonRows->cbegin();
                    }
                    return std::lower_bound(changes.cbegin(), changes.cend(), threshold, beforeGroup)
                        - changes.cbegin();
                };
                const auto first = lower(key);
                const auto last = lower(key + 1);
                if (first != last)
                    m_ranges.append(Range{first, last});
            }
        }
        endResetModel();
    }

    int rowCount(const QModelIndex &parent = {}) const override
    {
        if (parent.isValid())
            return 0;
        qsizetype count = 0;
        for (const auto &range : m_ranges)
            count += range.end - range.begin;
        return int(std::min<qsizetype>(count, std::numeric_limits<int>::max()));
    }

    int columnCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : 4;
    }

    qsizetype changeIndex(int row) const
    {
        if (row < 0)
            return -1;
        qsizetype index = row;
        for (const auto &range : m_ranges) {
            const auto count = range.end - range.begin;
            if (index < count) {
                const auto position = range.begin + index;
                return m_reasonRows ? m_reasonRows->at(position) : position;
            }
            index -= count;
        }
        return -1;
    }

    int visibleRow(ChangeKind kind, ElementType type, qint64 id) const
    {
        if (!m_data)
            return -1;
        const auto key = std::tuple(kind, type, id);
        const auto &changes = m_data->report.changes;
        const auto found = std::lower_bound(changes.cbegin(), changes.cend(), key,
            [](const Change &change, const auto &value) {
                return std::tuple(change.kind, change.type, change.id) < value;
            });
        if (found == changes.cend() || std::tuple(found->kind, found->type, found->id) != key)
            return -1;
        qsizetype index = found - changes.cbegin();
        if (m_reasonRows) {
            const auto filtered = std::lower_bound(m_reasonRows->cbegin(), m_reasonRows->cend(), index);
            if (filtered == m_reasonRows->cend() || *filtered != index)
                return -1;
            index = filtered - m_reasonRows->cbegin();
        }
        qsizetype rows = 0;
        for (const auto &range : m_ranges) {
            if (index >= range.begin && index < range.end)
                return int(rows + index - range.begin);
            rows += range.end - range.begin;
        }
        return -1;
    }

    QVariant headerData(int section, Qt::Orientation direction, int role) const override
    {
        if (direction != Qt::Horizontal || role != Qt::DisplayRole)
            return {};
        switch (section) {
        case 0: return tr("变化");
        case 1: return tr("类型");
        case 2: return tr("OSM ID");
        case 3: return tr("原因");
        }
        return {};
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        const auto row = changeIndex(index.row());
        if (row < 0 || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
            return {};
        const auto &change = m_data->report.changes.at(row);
        switch (index.column()) {
        case 0:
            return change.kind == ChangeKind::Modified && !change.directlyModified()
                ? tr("修改（关联）") : comparisonKindName(change.kind);
        case 1: return comparisonTypeName(change.type);
        case 2: return QString::number(change.id);
        case 3: return comparisonReasons(change);
        }
        return {};
    }

private:
    struct Range { qsizetype begin; qsizetype end; };
    QVector<Range> m_ranges;
    const QVector<qsizetype> *m_reasonRows = nullptr;
    std::shared_ptr<const DataComparison> m_data;
};

class ReferenceComparisonModel final : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;

    void reset(std::shared_ptr<const DataComparison> data, qsizetype index)
    {
        beginResetModel();
        m_data = std::move(data);
        m_index = index;
        m_rows.clear();
        m_positionOnly = false;
        if (m_data && index >= 0) {
            const auto &change = m_data->report.changes.at(index);
            if (change.kind != ChangeKind::Modified || change.reasons.testFlag(Reason::References))
                m_rows = comparisonReferenceChanges(m_data->details.at(index), m_data->matchLocalIds, &m_positionOnly);
        }
        endResetModel();
    }

    int rowCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : int(std::min<qsizetype>(m_rows.size(), std::numeric_limits<int>::max()));
    }

    int columnCount(const QModelIndex &parent = {}) const override
    {
        return parent.isValid() ? 0 : 2;
    }

    QVariant headerData(int section, Qt::Orientation orientation, int role) const override
    {
        if (orientation != Qt::Horizontal || role != Qt::DisplayRole)
            return {};
        return section == 0 ? tr("旧版位置与引用") : tr("新版位置与引用");
    }

    QVariant data(const QModelIndex &index, int role) const override
    {
        if (!index.isValid() || (role != Qt::DisplayRole && role != Qt::ToolTipRole))
            return {};
        const auto &positions = m_rows.at(index.row());
        const auto &detail = m_data->details.at(m_index);
        const bool old = index.column() == 0;
        const auto position = old ? positions.before : positions.after;
        if (position < 0)
            return QStringLiteral("—");
        return tr("#%1 · %2").arg(position + 1).arg(comparisonReferenceText(
            old ? detail.before : detail.after, position));
    }

    bool positionOnly() const { return m_positionOnly; }

private:
    std::shared_ptr<const DataComparison> m_data;
    bool m_positionOnly = false;
    qsizetype m_index = -1;
    QVector<ReferenceChange> m_rows;
};

DataComparisonDialog::DataComparisonDialog(const QStringList &openFiles, QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("DataComparisonDialog"));
    setWindowTitle(tr("数据对比"));
    setWindowFlag(Qt::WindowMaximizeButtonHint);
    resize(1090, 690);

    auto *root = new QVBoxLayout(this);
    m_inputs = new QWidget(this);
    auto *form = new QFormLayout(m_inputs);
    form->setContentsMargins(0, 0, 0, 0);
    const auto input = [&](const QString &label, const QString &value, const char *name) {
        auto *line = new QLineEdit(value, m_inputs);
        line->setObjectName(QString::fromLatin1(name));
        auto *button = new QPushButton(tr("选择文件…"), m_inputs);
        connect(button, &QPushButton::clicked, this, [this, line] { browse(line); });
        connect(line, &QLineEdit::textChanged, this, [this] { updateActions(); });
        auto *row = new QHBoxLayout;
        row->addWidget(line, 1);
        row->addWidget(button);
        form->addRow(label, row);
        return line;
    };
    m_before = input(tr("旧版文件"), openFiles.value(0), "DiffBefore");
    m_after = input(tr("新版文件"), openFiles.value(1), "DiffAfter");
    m_matchLocal = new QCheckBox(tr("来自同一编辑工程，配对本地负 ID"), m_inputs);
    auto *swap = new QPushButton(tr("交换旧版与新版"), m_inputs);
    connect(swap, &QPushButton::clicked, this, [this] {
        const auto old = m_before->text();
        m_before->setText(m_after->text());
        m_after->setText(old);
    });
    auto *options = new QHBoxLayout;
    options->addWidget(m_matchLocal);
    options->addStretch();
    options->addWidget(swap);
    form->addRow(options);
    root->addWidget(m_inputs);

    m_summary = new QLabel(tr("请选择同一范围的 WGS84 快照。删除表示该要素只出现在旧版文件中。"), this);
    m_summary->setObjectName(QStringLiteral("DiffSummary"));
    m_summary->setWordWrap(true);
    m_summary->setTextFormat(Qt::PlainText);
    root->addWidget(m_summary);

    auto *split = new QSplitter(Qt::Horizontal, this);
    auto *mapPanel = new QWidget(split);
    auto *mapLayout = new QVBoxLayout(mapPanel);
    mapLayout->setContentsMargins(0, 0, 0, 0);
    auto *mapTools = new QHBoxLayout;
    m_mapLegend = new QLabel(comparisonLegend(VersionView::Overlay, false), mapPanel);
    mapTools->addWidget(m_mapLegend, 1);
    m_map = new MapCanvasWidget(mapPanel);
    m_map->setObjectName(QStringLiteral("DiffMap"));
    m_map->setAcceptDrops(false);
    m_map->setAdaptiveDetail(true);
    m_map->setEmptyMessage(tr("差异地图"), tr("选择旧版和新版文件，点击「开始对比」。"));
    auto *fit = new QPushButton(tr("全图"), mapPanel);
    connect(fit, &QPushButton::clicked, this, [this] {
        if (m_onlySelected->isChecked())
            m_onlySelected->setChecked(false);
        else
            m_map->fitToBounds();
    });
    mapTools->addWidget(fit);
    mapLayout->addLayout(mapTools);

    auto *selectionTools = new QHBoxLayout;
    m_onlySelected = new QCheckBox(tr("只看选中要素"), mapPanel);
    m_onlySelected->setObjectName(QStringLiteral("DiffOnlySelected"));
    m_onlySelected->setEnabled(false);
    m_versionView = new QComboBox(mapPanel);
    m_versionView->setObjectName(QStringLiteral("DiffVersionView"));
    m_versionView->setAccessibleName(tr("地图显示版本"));
    m_versionView->setToolTip(tr("概览中落在同一像素的旧、新几何用蓝橙交替显示。"
                                "放大后，旧版显示为蓝色虚线，新版显示为橙色细实线。"));
    m_versionView->addItem(tr("旧新叠加"), int(VersionView::Overlay));
    m_versionView->addItem(tr("只看旧版"), int(VersionView::Before));
    m_versionView->addItem(tr("只看新版"), int(VersionView::After));
    m_versionView->setEnabled(false);
    m_focusMovement = new QPushButton(tr("定位移动点"), mapPanel);
    m_focusMovement->setObjectName(QStringLiteral("DiffFocusMovement"));
    m_focusMovement->setToolTip(tr("只显示选中要素，放大并标出同一节点在两版中的位置。"));
    m_focusMovement->setEnabled(false);
    selectionTools->addWidget(m_onlySelected);
    selectionTools->addWidget(m_versionView);
    selectionTools->addStretch();
    selectionTools->addWidget(m_focusMovement);
    mapLayout->addLayout(selectionTools);
    connect(m_onlySelected, &QCheckBox::toggled, this, [this](bool checked) {
        m_showMovement = false;
        if (checked)
            fitSelectedObject();
        else if (m_result)
            m_map->setBounds(padded(m_result->bounds));
        updateMap();
    });
    connect(m_versionView, &QComboBox::currentIndexChanged, this, [this] { updateMap(); });
    connect(m_focusMovement, &QPushButton::clicked, this, &DataComparisonDialog::focusMovement);
    mapLayout->addWidget(m_map, 1);
    connect(m_map, &MapCanvasWidget::selectionChanged, this, [this] { selectOnMap(); });

    auto *resultsPanel = new QWidget(split);
    auto *results = new QVBoxLayout(resultsPanel);
    results->setContentsMargins(0, 0, 0, 0);
    auto *filters = new QHBoxLayout;
    m_kind = new QComboBox(resultsPanel);
    m_kind->setObjectName(QStringLiteral("DiffKindFilter"));
    m_kind->setAccessibleName(tr("变化类型"));
    m_kind->addItem(tr("全部变化"), -1);
    for (const auto kind : {ChangeKind::Added, ChangeKind::Removed, ChangeKind::Modified})
        m_kind->addItem(comparisonKindName(kind), int(kind));
    m_type = new QComboBox(resultsPanel);
    m_type->setObjectName(QStringLiteral("DiffTypeFilter"));
    m_type->setAccessibleName(tr("要素类型"));
    m_type->addItem(tr("全部要素"), -1);
    for (const auto type : {ElementType::Node, ElementType::Way, ElementType::Relation})
        m_type->addItem(comparisonTypeName(type), int(type));
    m_reason = new QComboBox(resultsPanel);
    m_reason->setObjectName(QStringLiteral("DiffReasonFilter"));
    m_reason->setAccessibleName(tr("变更原因"));
    m_reason->addItem(tr("全部原因"), -1);
    for (size_t i = 0; i < comparisonReasonFlags.size(); ++i)
        m_reason->addItem(comparisonReasonName(comparisonReasonFlags[i]), int(i));
    m_reason->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_reason->setMinimumContentsLength(8);
    filters->addWidget(m_kind);
    filters->addWidget(m_type);
    filters->addWidget(m_reason, 1);
    filters->addStretch();
    results->addLayout(filters);

    m_table = new QTableView(resultsPanel);
    m_table->setObjectName(QStringLiteral("DiffTable"));
    m_model = new ComparisonModel(m_table);
    m_table->setModel(m_model);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    m_table->setColumnWidth(0, 94);
    m_table->setColumnWidth(1, 66);
    m_table->setColumnWidth(2, 125);
    m_table->horizontalHeader()->setStretchLastSection(true);
    results->addWidget(m_table, 3);
    connect(m_kind, &QComboBox::currentIndexChanged, this, [this] { updateFilters(); });
    connect(m_type, &QComboBox::currentIndexChanged, this, [this] { updateFilters(); });
    connect(m_reason, &QComboBox::currentIndexChanged, this, [this] { updateFilters(); });
    connect(m_table->selectionModel(), &QItemSelectionModel::currentRowChanged, this,
            [this](const QModelIndex &index) { showDetail(index.row(), false); });
    connect(m_table, &QTableView::activated, this,
            [this](const QModelIndex &index) { showDetail(index.row(), true); });

    m_detail = new QLabel(tr("选择差异查看详情，双击在地图上定位。"), resultsPanel);
    m_detail->setObjectName(QStringLiteral("DiffSelectionDetail"));
    m_detail->setWordWrap(true);
    results->addWidget(m_detail);
    m_detailTabs = new QTabWidget(resultsPanel);
    auto *properties = new QWidget(m_detailTabs);
    auto *detailRow = new QHBoxLayout(properties);
    detailRow->setContentsMargins(0, 4, 0, 0);
    const auto detailBox = [&](const QString &label, const char *name) {
        auto *column = new QVBoxLayout;
        column->addWidget(new QLabel(label, properties));
        auto *box = new QPlainTextEdit(properties);
        box->setObjectName(QString::fromLatin1(name));
        box->setAccessibleName(label);
        box->setReadOnly(true);
        column->addWidget(box);
        detailRow->addLayout(column, 1);
        return box;
    };
    m_oldDetails = detailBox(tr("旧版"), "DiffOldDetail");
    m_newDetails = detailBox(tr("新版"), "DiffNewDetail");
    m_detailTabs->addTab(properties, tr("属性"));
    auto *referenceTable = new QTableView(m_detailTabs);
    referenceTable->setObjectName(QStringLiteral("DiffReferenceTable"));
    referenceTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    referenceTable->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    referenceTable->verticalHeader()->hide();
    m_referenceModel = new ReferenceComparisonModel(referenceTable);
    referenceTable->setModel(m_referenceModel);
    m_detailTabs->addTab(referenceTable, tr("引用差异"));
    m_detailTabs->setTabEnabled(1, false);
    results->addWidget(m_detailTabs, 2);
    split->setStretchFactor(0, 5);
    split->setStretchFactor(1, 4);
    root->addWidget(split, 1);

    auto *footer = new QHBoxLayout;
    m_status = new QLabel(this);
    m_status->setObjectName(QStringLiteral("DiffStatus"));
    m_status->setTextFormat(Qt::PlainText);
    m_status->setWordWrap(true);
    footer->addWidget(m_status, 1);
    m_progress = new QProgressBar(this);
    m_progress->setObjectName(QStringLiteral("DiffProgress"));
    m_progress->setAccessibleName(tr("任务进度"));
    m_progress->setTextVisible(false);
    m_progress->setFixedWidth(116);
    m_progress->hide();
    footer->addWidget(m_progress);
    m_progressPercent = new QLabel(this);
    m_progressPercent->setObjectName(QStringLiteral("DiffProgressPercent"));
    m_progressPercent->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_progressPercent->setMinimumWidth(m_progressPercent->fontMetrics().horizontalAdvance(QStringLiteral("100%")) + 6);
    m_progressPercent->hide();
    footer->addWidget(m_progressPercent);
    connect(m_progress, &QProgressBar::valueChanged, m_progressPercent, [this](int percent) {
        m_progressPercent->setText(QStringLiteral("%1%").arg(percent));
    });
    m_compare = new QPushButton(tr("开始对比"), this);
    m_compare->setObjectName(QStringLiteral("DiffStart"));
    footer->addWidget(m_compare);
    m_cancelButton = new QPushButton(tr("取消任务"), this);
    m_cancelButton->setObjectName(QStringLiteral("DiffCancel"));
    footer->addWidget(m_cancelButton);
    m_export = new QPushButton(tr("导出 CSV…"), this);
    m_export->setObjectName(QStringLiteral("DiffExport"));
    footer->addWidget(m_export);
    auto *close = new QPushButton(tr("关闭"), this);
    footer->addWidget(close);
    root->addLayout(footer);
    connect(m_compare, &QPushButton::clicked, this, [this] { startComparison(); });
    connect(m_cancelButton, &QPushButton::clicked, this, [this] {
        m_cancel.store(true);
        m_status->setText(tr("正在取消…"));
        updateActions();
    });
    connect(m_export, &QPushButton::clicked, this, [this] { exportCsv(); });
    connect(close, &QPushButton::clicked, this, &DataComparisonDialog::reject);
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, this, [this] { updateMap(); });
    updateActions();
}

DataComparisonDialog::~DataComparisonDialog()
{
    if (m_thread) {
        m_cancel.store(true);
        m_thread->wait();
    }
}

void DataComparisonDialog::reject()
{
    if (!m_thread) {
        QDialog::reject();
        return;
    }
    m_closeRequested = true;
    m_cancel.store(true);
    m_status->setText(tr("正在取消…"));
    updateActions();
}

void DataComparisonDialog::browse(QLineEdit *input)
{
    const auto file = QFileDialog::getOpenFileName(this, tr("选择版本快照"), input->text(),
        tr("OSM 快照 (*.osm *.pbf *.osmx)"));
    if (!file.isEmpty())
        input->setText(file);
}

void DataComparisonDialog::startTask(std::function<void()> run, std::function<void()> finished)
{
    m_cancel.store(false);
    auto *thread = QThread::create(std::move(run));
    m_thread = thread;
    thread->setParent(this);
    connect(thread, &QThread::finished, this, [this, thread, finished = std::move(finished)] {
        m_thread = nullptr;
        thread->deleteLater();
        setBusy(false);
        if (m_closeRequested)
            QDialog::reject();
        else
            finished();
    });
    setBusy(true);
    thread->start();
}

void DataComparisonDialog::setBusy(bool busy)
{
    m_inputs->setEnabled(!busy);
    m_progress->setVisible(busy);
    m_progressPercent->setVisible(busy && m_progress->maximum() > m_progress->minimum());
    updateActions();
}

void DataComparisonDialog::updateActions()
{
    m_compare->setEnabled(!m_thread && !m_before->text().isEmpty() && !m_after->text().isEmpty());
    m_cancelButton->setEnabled(m_thread && !m_cancel.load());
    m_export->setEnabled(!m_thread && m_result && !m_result->report.changes.isEmpty());
}

void DataComparisonDialog::startComparison()
{
    const auto before = m_before->text().trimmed();
    const auto after = m_after->text().trimmed();
    const bool sharedLocal = m_matchLocal->isChecked();
    auto outcome = std::make_shared<std::shared_ptr<const DataComparison>>();
    auto failure = std::make_shared<QString>();
    m_progress->setRange(0, 100);
    m_progress->setValue(0);
    m_status->clear();
    startTask([this, before, after, sharedLocal, outcome, failure] {
        int last = -1;
        QString lastStage;
        try {
            *outcome = compareFiles(before, after, sharedLocal, m_cancel, [&](int percent, const QString &stage) {
                if (percent == last && stage == lastStage)
                    return;
                last = percent;
                lastStage = stage;
                QMetaObject::invokeMethod(this, [this, percent, stage] {
                    if (m_thread && !m_cancel.load()) {
                        m_progress->setValue(percent);
                        m_status->setText(stage);
                    }
                }, Qt::QueuedConnection);
            });
        } catch (const std::exception &exception) {
            *failure = QString::fromLocal8Bit(exception.what());
        }
    }, [this, outcome, failure] {
        if (m_cancel.load() || (*outcome && (*outcome)->report.cancelled)) {
            m_status->setText(tr("已取消对比。"));
            return;
        }
        if (!*outcome || !(*outcome)->report.ok()) {
            m_status->setText(tr("对比失败：%1").arg(*outcome ? (*outcome)->report.error : *failure));
            return;
        }
        m_result = std::move(*outcome);
        const auto &report = m_result->report;
        m_summary->setText(tr("新增 %1 · 删除 %2 · 修改 %3（直接修改 %4 · 仅关联影响 %5）· 几何不完整 %6")
            .arg(report.added).arg(report.removed).arg(report.modified).arg(report.directlyModified)
            .arg(report.affectedOnly).arg(m_result->incompleteGeometry));
        m_summary->setToolTip(tr("旧版：%1\n新版：%2").arg(m_result->beforePath, m_result->afterPath));
        m_status->setText(m_result->differentExtent
            ? tr("两版数据的范围差异较大。边界附近的新增和删除可能来自提取范围的变化。")
            : tr("对比完成。双击清单中的要素可定位地图。"));
        m_map->setBounds(padded(m_result->bounds));
        updateFilters();
        updateActions();
    });
}

void DataComparisonDialog::updateFilters()
{
    const int kind = m_kind->currentData().toInt();
    const int type = m_type->currentData().toInt();
    const int reason = m_reason->currentData().toInt();
    m_model->reset(m_result, kind, type, reason);
    showDetail(-1, false);
    updateMap();
}

void DataComparisonDialog::updateMap()
{
    const bool isolated = m_result && m_selectedChange >= 0 && m_onlySelected->isChecked();
    const auto mode = VersionView(m_versionView->currentData().toInt());
    m_versionView->setEnabled(bool(m_result));
    m_mapLegend->setText(comparisonLegend(mode, isolated));
    QVector<MapSceneLayer> layers;
    if (isolated) {
        const auto &change = m_result->report.changes.at(m_selectedChange);
        const auto &detail = m_result->details.at(m_selectedChange);
        const auto marker = m_showMovement ? detail.movement : std::nullopt;
        const auto add = [&](bool old, ComparisonLayer source, const ComparisonSide &side) {
            if (!side.present)
                return;
            auto scene = singleObjectScene(m_result->scenes[size_t(source)].get(), change,
                                           side.bounds, marker, old);
            if (scene)
                layers.append({QString::number(int(change.kind)), std::move(scene), 7,
                    layerStyle(old ? ComparisonLayer::Previous : ComparisonLayer::Modified, true)});
        };
        if (mode != VersionView::Before) {
            const auto source = change.kind == ChangeKind::Added ? ComparisonLayer::Added
                : detail.sharedGeometry ? ComparisonLayer::Shared : ComparisonLayer::Modified;
            add(false, source, detail.after);
        }
        if (mode != VersionView::After) {
            const auto source = change.kind == ChangeKind::Removed ? ComparisonLayer::Removed
                : detail.sharedGeometry ? ComparisonLayer::Shared : ComparisonLayer::Previous;
            add(true, source, detail.before);
        }
    } else if (m_result) {
        const int kind = m_kind->currentData().toInt();
        const int type = m_type->currentData().toInt();
        const int reason = m_reason->currentData().toInt();
        const quint8 reasonMask = reason < 0 ? 0 : quint8(comparisonReasonFlags[size_t(reason)]);
        const int elements = type >= 0 ? (1 << type) : 7;
        for (const auto layer : {ComparisonLayer::Shared, ComparisonLayer::Added, ComparisonLayer::Removed,
                                 ComparisonLayer::Modified, ComparisonLayer::Previous}) {
            const bool oldOnly = layer == ComparisonLayer::Previous || layer == ComparisonLayer::Removed;
            const bool newOnly = layer == ComparisonLayer::Modified || layer == ComparisonLayer::Added;
            if ((mode == VersionView::Before && newOnly) || (mode == VersionView::After && oldOnly))
                continue;
            const int modelKind = layer == ComparisonLayer::Added ? int(ChangeKind::Added)
                : layer == ComparisonLayer::Removed ? int(ChangeKind::Removed) : int(ChangeKind::Modified);
            const auto &scene = m_result->scenes[size_t(layer)];
            if (!scene || (kind >= 0 && modelKind != kind))
                continue;
            const auto ink = layer != ComparisonLayer::Shared || mode == VersionView::Overlay ? layer
                : mode == VersionView::Before ? ComparisonLayer::Previous : ComparisonLayer::Modified;
            using Version = MapSceneLayer::Version;
            const auto version = layer == ComparisonLayer::Previous ? Version::Before
                : layer == ComparisonLayer::Modified ? Version::After : Version::None;
            layers.append({QString::number(modelKind), scene, elements, layerStyle(ink), reasonMask, version});
        }
    }
    if (layers.isEmpty())
        m_map->setMapScene(nullptr);
    else
        m_map->setMapLayers(layers);
}

void DataComparisonDialog::fitSelectedObject()
{
    if (!m_result || m_selectedChange < 0)
        return;
    const auto &detail = m_result->details.at(m_selectedChange);
    const auto bounds = unionBounds(detail.before.bounds, detail.after.bounds);
    if (bounds.valid)
        m_map->setBounds(padded(bounds));
}

void DataComparisonDialog::focusMovement()
{
    if (!m_result || m_selectedChange < 0)
        return;
    const auto &movement = m_result->details.at(m_selectedChange).movement;
    if (!movement)
        return;

    m_showMovement = true;
    const QSignalBlocker isolateSignals(m_onlySelected);
    const QSignalBlocker modeSignals(m_versionView);
    m_onlySelected->setChecked(true);
    m_versionView->setCurrentIndex(m_versionView->findData(int(VersionView::Overlay)));
    m_map->clearIssueHighlight();
    m_map->setBounds(movementBounds(*movement));
    updateMap();
}

void DataComparisonDialog::showDetail(int visible, bool locate)
{
    const auto row = m_model->changeIndex(visible);
    const bool selectionChanged = m_selectedChange != row;
    m_selectedChange = row;
    m_onlySelected->setEnabled(m_result && row >= 0);
    m_focusMovement->setEnabled(m_result && row >= 0 && m_result->details.at(row).movement.has_value());
    if (selectionChanged)
        m_showMovement = false;
    m_referenceModel->reset(m_result, row);
    const int differences = m_referenceModel->rowCount();
    m_detailTabs->setTabEnabled(1, differences > 0);
    m_detailTabs->setTabText(1, m_referenceModel->positionOnly() ? tr("位置对照 (%1)").arg(differences)
        : differences > 0 ? tr("引用差异 (%1)").arg(differences) : tr("引用差异"));
    m_detailTabs->setTabToolTip(1, m_referenceModel->positionOnly()
        ? tr("此序列的变化过多，显示首尾对齐后的逐位置对照。") : QString());
    if (row < 0 || !m_result) {
        if (m_onlySelected->isChecked())
            m_onlySelected->setChecked(false);
        m_map->clearIssueHighlight();
        m_detail->setText(tr("选择差异查看详情，双击在地图上定位。"));
        m_oldDetails->clear();
        m_newDetails->clear();
        return;
    }
    const auto &change = m_result->report.changes.at(row);
    const auto &detail = m_result->details.at(row);
    QString title = tr("%1 %2 · %3").arg(comparisonTypeName(change.type),
        QString::number(change.id), comparisonReasons(change));
    if (detail.movement) {
        const auto &point = *detail.movement;
        m_detail->setText(title + tr("\n节点 %1 位移 %2 米\n旧 %3, %4  →  新 %5, %6")
            .arg(point.nodeId).arg(point.meters, 0, 'f', 2)
            .arg(point.before.x(), 0, 'f', 8).arg(point.before.y(), 0, 'f', 8)
            .arg(point.after.x(), 0, 'f', 8).arg(point.after.y(), 0, 'f', 8));
    } else {
        m_detail->setText(title);
    }
    m_oldDetails->setPlainText(sideText(detail.before, change.type));
    m_newDetails->setPlainText(sideText(detail.after, change.type));
    m_detailTabs->setCurrentIndex(differences > 0 && change.reasons.testFlag(Reason::References) ? 1 : 0);
    if (locate && unionBounds(detail.before.bounds, detail.after.bounds).valid) {
        m_showMovement = false;
        const QSignalBlocker isolateSignals(m_onlySelected);
        const QSignalBlocker versionSignals(m_versionView);
        m_onlySelected->setChecked(true);
        m_versionView->setCurrentIndex(m_versionView->findData(int(VersionView::Overlay)));
        m_map->clearIssueHighlight();
        fitSelectedObject();
        updateMap();
    } else if (locate) {
        m_status->setText(tr("此要素缺少可定位的几何，请查看两侧成员信息。"));
    } else if (selectionChanged && m_onlySelected->isChecked()) {
        fitSelectedObject();
        updateMap();
    }
}

void DataComparisonDialog::selectOnMap()
{
    if (m_onlySelected->isChecked())
        return;
    const auto selection = m_map->selectedElement();
    if (!selection.valid())
        return;
    bool validKind = false;
    const int kind = selection.fileId.toInt(&validKind);
    if (!validKind)
        return;
    const auto row = m_model->visibleRow(ChangeKind(kind), ElementType(selection.layer), selection.id());
    if (row >= 0) {
        m_table->selectRow(row);
        m_table->scrollTo(m_model->index(row, 0));
    }
}

void DataComparisonDialog::exportCsv()
{
    if (!m_result)
        return;
    const auto path = QFileDialog::getSaveFileName(this, tr("导出全部差异"), tr("数据差异.csv"), tr("CSV 文件 (*.csv)"));
    if (path.isEmpty())
        return;
    const auto data = m_result;
    auto error = std::make_shared<QString>();
    m_progress->setRange(0, 0);
    m_status->setText(tr("正在导出差异清单…"));
    startTask([this, data, path, error] {
        if (!writeComparisonCsv(path, *data, *error, &m_cancel) && error->isEmpty())
            *error = tr("无法写入目标文件。");
    }, [this, error, path] {
        m_status->setText(error->isEmpty() ? tr("已导出 %1").arg(path) : tr("导出未完成：%1").arg(*error));
    });
}

} // namespace app
