// ============================================================================
// coordinatedock.cpp —— 坐标转换面板实现
//
// 两页共用同一套交互：粘贴/取光标 → 转换 → 表格展示 → 双击定位。
// 所有数值计算都委托给 core::CoordinateTransform，面板只负责解析输入与排版。
// ============================================================================

#include "coordinatedock.h"

#include "data/geometry/CoordinateTransform.h"

#include <QComboBox>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPointF>
#include <QProgressBar>
#include <QPushButton>
#include <QRegularExpression>
#include <QSignalBlocker>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextCursor>
#include <QVBoxLayout>
#include <QVariant>

#include <cmath>

namespace app {
namespace {

// 表格统一外观：只读、整行选择、首列按内容收窄
void setupTable(QTableWidget *table, const QStringList &headers, QWidget *parent)
{
    table->setColumnCount(headers.size());
    table->setHorizontalHeaderLabels(headers);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->setAlternatingRowColors(true);
    table->setWordWrap(false);
    table->verticalHeader()->hide();
    // 按内容定宽：坐标列有 7 位小数，Stretch 均分会把值省略成「116.391…」
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
}

QString formatDegree(double value)
{
    // 6 位小数约 0.1 m：足够核对 GCJ02/BD09 的几百米偏移，又能让六列表格
    // 在右侧面板里完整显示；CLI 与 CSV 仍保留 8 位小数。
    return QString::number(value, 'f', 6);
}

QString formatMeter(double value)
{
    return QString::number(value, 'f', 4);
}

} // namespace

CoordinateDock::CoordinateDock(QWidget *parent)
    : QDockWidget(tr("坐标转换"), parent)
{
    setObjectName(QStringLiteral("CoordinateDock"));
    setMinimumWidth(380);

    m_tabs = new QTabWidget(this);
    m_tabs->addTab(buildDatumTab(), tr("基准面转换"));
    m_tabs->addTab(buildProjectionTab(), tr("投影转换"));
    setWidget(m_tabs);
}

void CoordinateDock::setCurrentTab(int index)
{
    if (index >= 0 && index < m_tabs->count())
        m_tabs->setCurrentIndex(index);
}

void CoordinateDock::setCursorPosition(double lon, double lat)
{
    m_cursorValid = true;
    m_cursorLon = lon;
    m_cursorLat = lat;
}

// ---------------------------------------------------------------------------
// 整层转换（对应 QGIS 的「重投影图层」：产生新数据，不动源文件，
// 也不像 Set Layer CRS 那样只换个标签）
// ---------------------------------------------------------------------------

CoordinateDock::LayerSection *CoordinateDock::sectionForMode(int mode)
{
    return mode == 1 ? &m_projectionSection : &m_datumSection;
}

QWidget *CoordinateDock::buildLayerSection(QWidget *parent, LayerSection *section, int mode)
{
    auto *box = new QGroupBox(tr("整层转换（对已加载图层的全部节点）"), parent);
    auto *layout = new QVBoxLayout(box);
    layout->setContentsMargins(8, 6, 8, 6);
    layout->setSpacing(4);

    section->mode = mode;
    auto *row = new QHBoxLayout;
    section->layerCombo = new QComboBox(box);
    section->layerCombo->setToolTip(tr("只列出左侧已加载的文件图层"));
    auto *refresh = new QPushButton(tr("刷新"), box);
    refresh->setToolTip(tr("重新读取已加载的图层列表"));
    row->addWidget(section->layerCombo, 1);
    row->addWidget(refresh);
    layout->addLayout(row);

    // 源坐标系不用用户选：OSM 的 lat/lon 规范上就是 WGS84，直接从文件识别；
    // 识别不出来（比如米制值被塞进 .osm）就把原因写在这里并禁用转换
    section->sourceLabel = new QLabel(box);
    section->sourceLabel->setWordWrap(true);
    section->sourceLabel->setTextFormat(Qt::PlainText);
    layout->addWidget(section->sourceLabel);

    section->convertButton = new QPushButton(tr("转换整层并导出 CSV，并叠加到中心地图…"), box);
    layout->addWidget(section->convertButton);

    section->progress = new QProgressBar(box);
    section->progress->setRange(0, 100);
    section->progress->setTextVisible(true);
    section->progress->hide();
    layout->addWidget(section->progress);

    section->status = new QLabel(tr("尚未转换。源文件不会被改写，结果另存为 CSV。"), box);
    section->status->setWordWrap(true);
    section->status->setTextFormat(Qt::PlainText);
    layout->addWidget(section->status);

    // 对象名给自动化测试用（tst_projectworkflow 按名字找控件）；两页各一套
    const QString prefix = mode == 0 ? QStringLiteral("Datum") : QStringLiteral("Projection");
    section->sourceLabel->setObjectName(prefix + QStringLiteral("LayerSource"));
    section->layerCombo->setObjectName(prefix + QStringLiteral("LayerCombo"));
    section->convertButton->setObjectName(prefix + QStringLiteral("LayerConvert"));
    section->progress->setObjectName(prefix + QStringLiteral("LayerProgress"));
    section->status->setObjectName(prefix + QStringLiteral("LayerStatus"));

    connect(refresh, &QPushButton::clicked, this, &CoordinateDock::layersRefreshRequested);
    connect(section->layerCombo, &QComboBox::currentIndexChanged, this,
            [this, section] { updateLayerSource(section); });
    connect(section->convertButton, &QPushButton::clicked, this, [this, section, mode] {
        const QString id = section->layerCombo->currentData().toString();
        const int source = selectedSourceDatum(section);
        if (id.isEmpty() || source < 0)
            return;
        // 基准面页的「源坐标」下拉只服务于手动点表；整层的源是文件识别出来的
        const int target = mode == 1 ? 0 : m_toDatum->currentData().toInt();
        m_runningMode = mode;
        emit layerConvertRequested(id, mode, source, target);
    });

    refreshLayerCombo(section);
    return box;
}

void CoordinateDock::refreshLayerCombo(LayerSection *section)
{
    if (!section->layerCombo)
        return;
    const QString previous = section->layerCombo->currentData().toString();
    {
        const QSignalBlocker blocker(section->layerCombo);
        section->layerCombo->clear();
        for (const auto &layer : m_layers) {
            section->layerCombo->addItem(layer.label, layer.id);
            const int row = section->layerCombo->count() - 1;
            section->layerCombo->setItemData(row, layer.sourceDatum, Qt::UserRole + 1);
            section->layerCombo->setItemData(row, layer.sourceText, Qt::UserRole + 2);
        }
        const int index = section->layerCombo->findData(previous);
        if (index >= 0)
            section->layerCombo->setCurrentIndex(index);
    }
    updateLayerSource(section);
}

void CoordinateDock::setLayers(const QVector<LayerInfo> &layers)
{
    m_layers = layers;
    refreshLayerCombo(&m_datumSection);
    refreshLayerCombo(&m_projectionSection);
}

int CoordinateDock::selectedSourceDatum(LayerSection *section) const
{
    if (!section->layerCombo || section->layerCombo->currentIndex() < 0)
        return -1;
    return section->layerCombo->currentData(Qt::UserRole + 1).toInt();
}

void CoordinateDock::updateLayerSource(LayerSection *section)
{
    const int source = selectedSourceDatum(section);
    const QString reason = section->layerCombo->currentData(Qt::UserRole + 2).toString();
    QString text;
    if (section->layerCombo->count() == 0) {
        text = tr("源坐标：尚未加载图层。先在左侧打开 OSM 文件。");
    } else if (source < 0) {
        text = tr("源坐标：无法按经纬度识别，不能转换。%1").arg(reason);
    } else {
        const QString name = core::CoordinateTransform::datumName(
            static_cast<core::GeoDatum>(source));
        text = section->mode == 1
                   ? tr("源坐标：%1 经纬度 → 输出 EPSG:3857 米制\n%2").arg(name, reason)
                   : tr("源坐标：%1（自动识别，无需选择）\n%2").arg(name, reason);
        if (section->mode == 0) {
            // 目标与源相同就等于没转换：识别出源之后顺手挑一个「另一个坐标系」
            int target = m_toDatum->currentData().toInt();
            if (target == source) {
                target = source == int(core::GeoDatum::Wgs84) ? int(core::GeoDatum::Gcj02)
                                                              : int(core::GeoDatum::Wgs84);
                const QSignalBlocker blocker(m_toDatum);
                const int index = m_toDatum->findData(target);
                if (index >= 0)
                    m_toDatum->setCurrentIndex(index);
            }
        }
    }
    section->sourceLabel->setText(text);
    const bool canConvert = source >= 0 && m_runningMode < 0;
    section->convertButton->setEnabled(canConvert);
    section->convertButton->setToolTip(canConvert ? QString() : tr("没有可转换的图层"));
}

void CoordinateDock::setLayerConvertBusy(bool busy)
{
    if (busy) {
        m_runningMode = m_runningMode < 0 ? 0 : m_runningMode;
        for (LayerSection *section : { &m_datumSection, &m_projectionSection }) {
            section->convertButton->setEnabled(false);
            if (section == sectionForMode(m_runningMode)) {
                section->progress->setValue(0);
                section->progress->show();
                section->status->setText(tr("正在转换…"));
            }
        }
        return;
    }
    m_runningMode = -1;
    for (LayerSection *section : { &m_datumSection, &m_projectionSection }) {
        section->progress->hide();
        updateLayerSource(section);
    }
}

void CoordinateDock::setLayerConvertProgress(int percent)
{
    LayerSection *section = sectionForMode(m_runningMode);
    section->progress->setValue(percent);
    section->status->setText(tr("正在转换… %1%").arg(percent));
}

void CoordinateDock::setLayerConvertFinished(const QString &path, qint64 nodes,
                                             double elapsedMs, double minOffsetMeters,
                                             double maxOffsetMeters, qint64 clamped,
                                             qint64 peakMemoryBytes, int mode)
{
    LayerSection *section = sectionForMode(mode);
    const QString seconds = elapsedMs >= 60000.0
                                ? tr("%1 分钟").arg(elapsedMs / 60000.0, 0, 'f', 1)
                                : tr("%1 秒").arg(elapsedMs / 1000.0, 0, 'f', 1);
    // 与解析/清洗/拓扑的「峰值内存」同一口径：进程历史峰值工作集，含 GUI 自身开销
    const QString memory = peakMemoryBytes >= 0
                               ? tr("，峰值内存 %1 MB")
                                     .arg(QString::number(peakMemoryBytes / 1048576.0, 'f', 0))
                               : QString();
    QString text;
    if (mode == 1) {
        text = tr("已转换 %1 个节点，用时 %2%3；纬度截断 %4 个。\n结果：%5")
                   .arg(nodes)
                   .arg(seconds, memory)
                   .arg(clamped)
                   .arg(path);
    } else {
        text = tr("已转换 %1 个节点，用时 %2%3；偏移 %4–%5 m（境外点原值返回，偏移为 0）。\n结果：%6")
                   .arg(nodes)
                   .arg(seconds, memory)
                   .arg(minOffsetMeters, 0, 'f', 1)
                   .arg(maxOffsetMeters, 0, 'f', 1)
                   .arg(path);
    }
    section->status->setText(text);
    section->progress->hide();
    m_runningMode = -1;
    for (LayerSection *s : { &m_datumSection, &m_projectionSection })
        updateLayerSource(s);
}

void CoordinateDock::setLayerConvertFailed(const QString &message)
{
    LayerSection *section = m_runningMode >= 0 ? sectionForMode(m_runningMode) : &m_datumSection;
    section->status->setText(message);
    section->progress->hide();
    m_runningMode = -1;
    for (LayerSection *s : { &m_datumSection, &m_projectionSection })
        updateLayerSource(s);
}

QWidget *CoordinateDock::buildDatumTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto *datumRow = new QHBoxLayout;
    datumRow->addWidget(new QLabel(tr("源坐标"), page));
    m_fromDatum = new QComboBox(page);
    m_fromDatum->addItem(QStringLiteral("WGS84"), int(core::GeoDatum::Wgs84));
    m_fromDatum->addItem(QStringLiteral("GCJ02"), int(core::GeoDatum::Gcj02));
    m_fromDatum->addItem(QStringLiteral("BD09"), int(core::GeoDatum::Bd09));
    datumRow->addWidget(m_fromDatum);
    datumRow->addSpacing(8);
    datumRow->addWidget(new QLabel(tr("目标坐标"), page));
    m_toDatum = new QComboBox(page);
    m_toDatum->addItem(QStringLiteral("WGS84"), int(core::GeoDatum::Wgs84));
    m_toDatum->addItem(QStringLiteral("GCJ02"), int(core::GeoDatum::Gcj02));
    m_toDatum->addItem(QStringLiteral("BD09"), int(core::GeoDatum::Bd09));
    m_toDatum->setCurrentIndex(1);   // 默认 WGS84 → GCJ02
    datumRow->addWidget(m_toDatum);
    datumRow->addStretch(1);
    layout->addLayout(datumRow);

    auto *hint = new QLabel(tr("每行一个点：经度,纬度（逗号、空格或分号分隔；空行与 # 注释跳过）"), page);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    m_datumInput = new QPlainTextEdit(page);
    m_datumInput->setPlaceholderText(QStringLiteral("116.3912757,39.9062170"));
    m_datumInput->setMaximumHeight(90);
    layout->addWidget(m_datumInput);

    auto *buttons = new QHBoxLayout;
    auto *convert = new QPushButton(tr("转换"), page);
    auto *cursor = new QPushButton(tr("取画布光标"), page);
    cursor->setToolTip(tr("把画布上最后一次鼠标位置的经纬度追加到输入框"));
    auto *clear = new QPushButton(tr("清空"), page);
    buttons->addWidget(convert);
    buttons->addWidget(cursor);
    buttons->addWidget(clear);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    m_datumStatus = new QLabel(tr("等待输入"), page);
    m_datumStatus->setWordWrap(true);
    m_datumStatus->setTextFormat(Qt::PlainText);
    layout->addWidget(m_datumStatus);

    m_datumTable = new QTableWidget(0, 4, page);
    setupTable(m_datumTable,
               { tr("序号"), tr("输入(经度,纬度)"), tr("输出(经度,纬度)"),
                 tr("偏移(m)") },
               page);
    layout->addWidget(m_datumTable, 1);

    auto *footer = new QLabel(
        tr("GCJ02 仅在中国大陆范围偏移，境外原值返回；BD09 在 GCJ02 基础上再加"
           "固定偏移，因此境外也会偏移约 1 km。双击结果行可在画布定位。"),
        page);
    footer->setWordWrap(true);
    layout->addWidget(footer);

    layout->addWidget(buildLayerSection(page, &m_datumSection, 0));

    connect(convert, &QPushButton::clicked, this, &CoordinateDock::runDatumConversion);
    connect(cursor, &QPushButton::clicked, this, &CoordinateDock::fillCursor);
    connect(clear, &QPushButton::clicked, this, [this] {
        m_datumInput->clear();
        m_datumTable->setRowCount(0);
        m_datumStatus->setText(tr("等待输入"));
    });
    connect(m_datumTable, &QTableWidget::cellDoubleClicked, this, [this](int row) {
        QTableWidgetItem *item = m_datumTable->item(row, 0);
        if (!item)
            return;
        const QPointF point = item->data(Qt::UserRole).toPointF();
        emit locateRequested(point.x(), point.y(),
                             item->data(Qt::UserRole + 1).toString());
    });

    return page;
}

QWidget *CoordinateDock::buildProjectionTab()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    layout->setContentsMargins(8, 8, 8, 8);
    layout->setSpacing(6);

    auto *directionRow = new QHBoxLayout;
    directionRow->addWidget(new QLabel(tr("转换方向"), page));
    m_direction = new QComboBox(page);
    m_direction->addItem(tr("经纬度 → EPSG:3857"), 0);
    m_direction->addItem(tr("EPSG:3857 → 经纬度"), 1);
    directionRow->addWidget(m_direction, 1);
    layout->addLayout(directionRow);

    auto *hint = new QLabel(tr("每行一个点：经度,纬度 或 E,N（单位米；空行与 # 注释跳过）"), page);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    m_projectionInput = new QPlainTextEdit(page);
    m_projectionInput->setPlaceholderText(QStringLiteral("116.3912757,39.9062170"));
    m_projectionInput->setMaximumHeight(90);
    layout->addWidget(m_projectionInput);

    auto *buttons = new QHBoxLayout;
    auto *convert = new QPushButton(tr("转换"), page);
    auto *cursor = new QPushButton(tr("取画布光标"), page);
    auto *clear = new QPushButton(tr("清空"), page);
    buttons->addWidget(convert);
    buttons->addWidget(cursor);
    buttons->addWidget(clear);
    buttons->addStretch(1);
    layout->addLayout(buttons);

    m_projectionStatus = new QLabel(tr("等待输入"), page);
    m_projectionStatus->setWordWrap(true);
    m_projectionStatus->setTextFormat(Qt::PlainText);
    layout->addWidget(m_projectionStatus);

    m_projectionTable = new QTableWidget(0, 3, page);
    setupTable(m_projectionTable,
               { tr("序号"), tr("输入"), tr("输出") },
               page);
    layout->addWidget(m_projectionTable, 1);

    auto *footer = new QLabel(
        tr("Web 墨卡托使用球体 R = 6378137 m，纬度超过 ±85.05112878° 会被截断"
           "并在输出值后标注「已截断」。双击结果行可在画布定位。"),
        page);
    footer->setWordWrap(true);
    layout->addWidget(footer);

    layout->addWidget(buildLayerSection(page, &m_projectionSection, 1));

    connect(convert, &QPushButton::clicked, this, &CoordinateDock::runProjectionConversion);
    connect(cursor, &QPushButton::clicked, this, &CoordinateDock::fillCursor);
    connect(clear, &QPushButton::clicked, this, [this] {
        m_projectionInput->clear();
        m_projectionTable->setRowCount(0);
        m_projectionStatus->setText(tr("等待输入"));
    });
    connect(m_projectionTable, &QTableWidget::cellDoubleClicked, this, [this](int row) {
        QTableWidgetItem *item = m_projectionTable->item(row, 0);
        if (!item)
            return;
        const QPointF point = item->data(Qt::UserRole).toPointF();
        emit locateRequested(point.x(), point.y(),
                             item->data(Qt::UserRole + 1).toString());
    });

    return page;
}

QVector<core::LonLat> CoordinateDock::parsePoints(const QString &text,
                                                  QStringList *problems) const
{
    QVector<core::LonLat> points;
    const QStringList lines = text.split(QLatin1Char('\n'));
    for (int i = 0; i < lines.size(); ++i) {
        const QString line = lines.at(i).trimmed();
        if (line.isEmpty() || line.startsWith(QLatin1Char('#')))
            continue;
        const QStringList parts =
            line.split(QRegularExpression(QStringLiteral("[,\\s;]+")), Qt::SkipEmptyParts);
        bool okA = false;
        bool okB = false;
        double a = 0.0;
        double b = 0.0;
        if (parts.size() == 2) {
            a = parts.at(0).toDouble(&okA);
            b = parts.at(1).toDouble(&okB);
        }
        if (!okA || !okB || !std::isfinite(a) || !std::isfinite(b)) {
            problems->append(tr("第 %1 行格式无效").arg(i + 1));
            continue;
        }
        points.append({ a, b });
    }
    return points;
}

void CoordinateDock::appendRow(QTableWidget *table, const QStringList &values,
                               const core::LonLat &locate, const QString &label)
{
    const int row = table->rowCount();
    table->insertRow(row);
    for (int column = 0; column < values.size(); ++column) {
        auto *item = new QTableWidgetItem(values.at(column));
        if (column == 0) {
            item->setData(Qt::UserRole, QVariant::fromValue(QPointF(locate.lon, locate.lat)));
            item->setData(Qt::UserRole + 1, label);
        }
        table->setItem(row, column, item);
    }
}

void CoordinateDock::runDatumConversion()
{
    const auto from = static_cast<core::GeoDatum>(m_fromDatum->currentData().toInt());
    const auto to = static_cast<core::GeoDatum>(m_toDatum->currentData().toInt());

    QStringList problems;
    const QVector<core::LonLat> points = parsePoints(m_datumInput->toPlainText(), &problems);

    m_datumTable->setRowCount(0);
    for (int i = 0; i < points.size(); ++i) {
        const core::LonLat source = points.at(i);
        const core::LonLat target = core::CoordinateTransform::convert(source, from, to);
        const double offset = core::CoordinateTransform::distanceMeters(source, target);
        appendRow(m_datumTable,
                  { QString::number(i + 1),
                    QStringLiteral("%1,%2").arg(formatDegree(source.lon),
                                               formatDegree(source.lat)),
                    QStringLiteral("%1,%2").arg(formatDegree(target.lon),
                                               formatDegree(target.lat)),
                    QString::number(offset, 'f', 3) },
                  target,
                  QStringLiteral("%1 %2,%3")
                      .arg(core::CoordinateTransform::datumName(to),
                           formatDegree(target.lon), formatDegree(target.lat)));
    }

    QString status = tr("已转换 %1 个点（%2 → %3）")
                         .arg(points.size())
                         .arg(core::CoordinateTransform::datumName(from),
                              core::CoordinateTransform::datumName(to));
    if (!problems.isEmpty())
        status += tr("；%1 行被忽略：%2").arg(problems.size()).arg(problems.join(tr("；")));
    if (points.isEmpty())
        status = tr("没有可转换的坐标。%1").arg(problems.join(tr("；")));
    m_datumStatus->setText(status);
}

void CoordinateDock::runProjectionConversion()
{
    const bool toMercator = m_direction->currentData().toInt() == 0;

    QStringList problems;
    const QVector<core::LonLat> points = parsePoints(m_projectionInput->toPlainText(), &problems);

    m_projectionTable->setRowCount(0);
    for (int i = 0; i < points.size(); ++i) {
        const core::LonLat source = points.at(i);
        QString inputText;
        QStringList values;
        QString note;
        core::LonLat locate;

        if (toMercator) {
            bool clamped = false;
            const core::WebMercatorPoint target =
                core::CoordinateTransform::toWebMercator(source, &clamped);
            locate = core::CoordinateTransform::fromWebMercator(target);
            inputText = QStringLiteral("%1,%2")
                            .arg(formatDegree(source.lon), formatDegree(source.lat));
            if (clamped)
                note = tr("（已截断）");   // 完整规则写在面板底部
            values = { QString::number(i + 1), inputText,
                       QStringLiteral("%1,%2%3").arg(formatMeter(target.x),
                                                    formatMeter(target.y), note) };
        } else {
            const core::LonLat target = core::CoordinateTransform::fromWebMercator(
                { source.lon, source.lat });
            locate = target;
            inputText = QStringLiteral("%1,%2")
                            .arg(formatMeter(source.lon), formatMeter(source.lat));
            values = { QString::number(i + 1), inputText,
                       QStringLiteral("%1,%2").arg(formatDegree(target.lon),
                                                  formatDegree(target.lat)) };
        }

        appendRow(m_projectionTable, values, locate,
                  QStringLiteral("EPSG:3857 %1,%2")
                      .arg(formatDegree(locate.lon), formatDegree(locate.lat)));
    }

    QString status = tr("已转换 %1 个点（%2）")
                         .arg(points.size())
                         .arg(toMercator ? tr("经纬度 → EPSG:3857")
                                         : tr("EPSG:3857 → 经纬度"));
    if (!problems.isEmpty())
        status += tr("；%1 行被忽略：%2").arg(problems.size()).arg(problems.join(tr("；")));
    if (points.isEmpty())
        status = tr("没有可转换的坐标。%1").arg(problems.join(tr("；")));
    m_projectionStatus->setText(status);
}

void CoordinateDock::fillCursor()
{
    const int tab = m_tabs->currentIndex();
    if (!m_cursorValid) {
        QLabel *status = tab == 0 ? m_datumStatus : m_projectionStatus;
        status->setText(tr("画布上还没有光标位置，请先把鼠标移到地图上。"));
        return;
    }

    double a = m_cursorLon;
    double b = m_cursorLat;
    if (tab == 1 && m_direction->currentData().toInt() == 1) {
        // 反算页的输入是 E,N：把画布光标先正投影过去
        const core::WebMercatorPoint point =
            core::CoordinateTransform::toWebMercator({ m_cursorLon, m_cursorLat });
        a = point.x;
        b = point.y;
    }

    QPlainTextEdit *input = tab == 0 ? m_datumInput : m_projectionInput;
    QString text = input->toPlainText();
    if (!text.isEmpty() && !text.endsWith(QLatin1Char('\n')))
        text += QLatin1Char('\n');
    text += QStringLiteral("%1,%2").arg(formatDegree(a), formatDegree(b));
    input->setPlainText(text);
    input->moveCursor(QTextCursor::End);
}

} // namespace app
