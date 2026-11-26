#include "layerpropertiesdialog.h"

#include "data/geometry/CrsCatalog.h"
#include "ui/theme.h"
#include "ui/thememanager.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSlider>
#include <QTableWidget>
#include <QTabWidget>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace app {
namespace {

/** 颜色按钮：底色是所选颜色，文字按亮度取黑/白，保证两种颜色下都读得出来。 */
QString colorButtonCss(const QColor &color)
{
    const bool light = color.lightnessF() > 0.55;
    return QStringLiteral("background-color: %1; color: %2; border: 1px solid #8a8a8a;"
                          " border-radius: 3px;")
        .arg(color.name(QColor::HexRgb),
             light ? QStringLiteral("#1a1a1a") : QStringLiteral("#f2f2f2"));
}

QString elementSummary(int elements)
{
    QStringList parts;
    if (elements & 1) parts << QObject::tr("节点");
    if (elements & 2) parts << QObject::tr("路径");
    if (elements & 4) parts << QObject::tr("关系");
    return parts.isEmpty() ? QObject::tr("全部隐藏") : parts.join(QStringLiteral(" / "));
}

QString boundsText(const osm::Bounds &bounds)
{
    if (!bounds.valid)
        return QObject::tr("未提供（源文件没有范围信息）");
    return QObject::tr("上 %1 、下 %2 、左 %3 、右 %4")
        .arg(bounds.maxLat, 0, 'f', 6)
        .arg(bounds.minLat, 0, 'f', 6)
        .arg(bounds.minLon, 0, 'f', 6)
        .arg(bounds.maxLon, 0, 'f', 6);
}

/** 分类表里用的小符号图标：色块 + 一条线，足以区分不同类别。 */
QPixmap symbolPixmap(const StyleSymbol &symbol, int width, int height)
{
    QPixmap pixmap(width, height);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing);
    const QRectF box(1.0, 1.0, width - 2.0, height - 2.0);
    if (symbol.filled) {
        painter.setBrush(symbol.fill);
    } else {
        painter.setBrush(Qt::NoBrush);
    }
    QPen pen(symbol.stroke, std::max(1.0, symbol.width), symbol.lineStyle);
    painter.setPen(pen);
    painter.drawRoundedRect(box.adjusted(1, 1, -1, -1), 2, 2);
    painter.end();
    return pixmap;
}

QIcon symbolIcon(const StyleSymbol &symbol)
{
    return QIcon(symbolPixmap(symbol, 40, 18));
}

} // namespace

// ---------------------------------------------------------------- SymbolSwatch

SymbolSwatchWidget::SymbolSwatchWidget(QWidget *parent)
    : QWidget(parent)
{
    setCursor(Qt::PointingHandCursor);
    setToolTip(tr("单击修改描边颜色；右键打开更多选项"));
    setMinimumSize(84, 34);
}

void SymbolSwatchWidget::setSymbol(const StyleSymbol &symbol, bool drawArea, bool drawLine,
                                   bool drawPoint)
{
    m_symbol = symbol;
    m_area = drawArea;
    m_line = drawLine;
    m_point = drawPoint;
    update();
}

void SymbolSwatchWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const Theme &theme = ThemeManager::instance().theme();
    painter.fillRect(rect(), theme.bg2);
    painter.setPen(QPen(theme.line, 1));
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
    // 内容按固定尺寸居中：控件被拉宽时符号不该跟着摊成一条长线
    const double contentWidth = std::min<double>(rect().width() - 12.0, 120.0);
    const QRectF box(rect().center().x() - contentWidth / 2.0, rect().top() + 5.0,
                     contentWidth, rect().height() - 10.0);
    QPen pen(m_symbol.stroke, std::max(1.0, m_symbol.width), m_symbol.lineStyle, Qt::RoundCap,
             Qt::RoundJoin);
    painter.setPen(pen);
    if (m_area) {
        // 面画在左半边、线横穿右半边：同一个符号的两种用法一眼都能看到
        const QRectF area(box.left(), box.top(), box.width() * 0.42, box.height() * 0.72);
        painter.setBrush(m_symbol.filled ? QBrush(m_symbol.fill) : QBrush(Qt::NoBrush));
        painter.drawRoundedRect(area, 2, 2);
        painter.setBrush(Qt::NoBrush);
    }
    if (m_line) {
        const double left = m_area ? box.left() + box.width() * 0.42 + 4 : box.left();
        painter.drawLine(QPointF(left, box.center().y() + 2),
                         QPointF(box.right() - 2, box.center().y() + 2));
    }
    if (m_point) {
        const QColor color = m_symbol.filled ? m_symbol.fill : m_symbol.stroke;
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        painter.drawEllipse(QPointF(box.right() - 2, box.top() + 4),
                            std::max(1.5, m_symbol.pointSize * 0.5),
                            std::max(1.5, m_symbol.pointSize * 0.5));
    }
}

void SymbolSwatchWidget::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        emit clicked();
}

// ---------------------------------------------------------------- 预览缩略图

StylePreviewMapWidget::StylePreviewMapWidget(QWidget *parent)
    : QWidget(parent)
{
    setMinimumSize(150, 100);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
}

void StylePreviewMapWidget::setContent(std::shared_ptr<const MapScene> scene,
                                       const LayerStyle &style, bool dark)
{
    m_scene = std::move(scene);
    m_style = style;
    m_dark = dark;
    update();
}

void StylePreviewMapWidget::paintEvent(QPaintEvent *)
{
    QPainter painter(this);
    painter.setRenderHint(QPainter::Antialiasing);
    const Theme &theme = ThemeManager::instance().theme();
    painter.fillRect(rect(), m_dark ? QColor(QStringLiteral("#0e1318"))
                                    : QColor(QStringLiteral("#f7f7f3")));
    if (!m_scene) {
        painter.setPen(theme.text3);
        painter.drawText(rect(), Qt::AlignCenter, tr("该图层没有可预览的几何"));
        return;
    }
    const auto &bounds = m_scene->bounds;
    if (!bounds.valid) {
        painter.setPen(theme.text3);
        painter.drawText(rect(), Qt::AlignCenter, tr("该图层没有地理范围"));
        return;
    }
    const double spanLon = std::max(bounds.maxLon - bounds.minLon, 1e-9);
    const double spanLat = std::max(bounds.maxLat - bounds.minLat, 1e-9);
    const QRectF area = QRectF(rect()).adjusted(6, 6, -6, -6);
    const double scale = std::min(area.width() / spanLon, area.height() / spanLat);
    const QTransform transform(scale, 0, 0, -scale,
                               area.center().x() - scale * (bounds.minLon + bounds.maxLon) * 0.5,
                               area.center().y() + scale * (bounds.minLat + bounds.maxLat) * 0.5);
    const LayerStyle style = resolveLayerStyle(m_style, m_dark);
    const auto &scene = *m_scene;
    // 缩略图是「看一眼」的东西：最多画两千个要素，超出的按步长抽稀
    const int count = int(scene.features.size());
    const int step = std::max(1, (count + 1999) / 2000);
    painter.setWorldTransform(transform);
    for (int i = 0; i < count; i += step) {
        const auto &feature = scene.features[i];
        const int category = std::clamp(int(feature.style), 0, kStyleCategoryCount - 1);
        const auto &symbol = style.symbol(category);
        if (!symbol.visible)
            continue;
        // 世界坐标单位是「度」，cosmetic 画笔在这里不起作用，因此按屏幕像素给线宽
        QPen pen(symbol.stroke, std::max(1.0, symbol.width), symbol.lineStyle);
        pen.setCosmetic(true);
        painter.setPen(pen);
        painter.setBrush(feature.area && symbol.filled ? QBrush(symbol.fill) : QBrush(Qt::NoBrush));
        painter.drawPath(feature.path);
    }
    painter.resetTransform();
    if (style.point.visible) {
        const QColor color = style.point.filled ? style.point.fill : style.point.stroke;
        painter.setPen(Qt::NoPen);
        painter.setBrush(color);
        const int pointCount = int(scene.points.size());
        const int pointStep = std::max(1, (pointCount + 400) / 400);
        for (int i = 0; i < pointCount; i += pointStep)
            painter.drawEllipse(transform.map(scene.points[i]), 1.2, 1.2);
    }
    painter.setPen(QPen(theme.line, 1));
    painter.setBrush(Qt::NoBrush);
    painter.drawRect(rect().adjusted(0, 0, -1, -1));
}

// ---------------------------------------------------------------- 对话框

LayerPropertiesDialog::LayerPropertiesDialog(LayerPropertiesInput input, bool dark, QWidget *parent)
    : QDialog(parent), m_input(std::move(input)), m_style(m_input.style), m_dark(dark)
{
    setObjectName(QStringLiteral("LayerPropertiesDialog"));
    setWindowTitle(tr("图层属性 — %1").arg(m_input.name));
    // 未自定义的样式先按当前主题解析一次：颜色按钮上显示的值必须和地图上的一致，
    // 否则深色主题下会看到「按钮是浅绿、画出来是深绿」
    if (!m_style.customized)
        m_style = resolveLayerStyle(m_style, m_dark);
    if (m_style.mode == SymbolMode::Categorized)
        m_target = 0;
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    m_tabs = new QTabWidget(this);
    m_tabs->setObjectName(QStringLiteral("LayerPropertiesTabs"));
    m_tabs->addTab(buildGeneralPage(), tr("常规"));
    m_tabs->addTab(buildSourcePage(), tr("数据源"));
    m_tabs->addTab(buildDisplayPage(), tr("显示"));
    m_tabs->addTab(buildSymbologyPage(), tr("符号系统"));
    m_tabs->addTab(buildFieldsPage(), tr("字段"));
    m_tabs->setCurrentIndex(3);
    layout->addWidget(m_tabs, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_apply = buttons->addButton(tr("应用"), QDialogButtonBox::ApplyRole);
    m_apply->setObjectName(QStringLiteral("LayerPropertiesApply"));
    buttons->button(QDialogButtonBox::Ok)->setText(tr("确定"));
    buttons->button(QDialogButtonBox::Cancel)->setText(tr("取消"));
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        applyNow();
        accept();
    });
    connect(m_apply, &QPushButton::clicked, this, &LayerPropertiesDialog::applyNow);

    refreshSymbolEditors();
    refreshCategoryTable();
    refreshPreview();
    resize(860, 700);
}

QWidget *LayerPropertiesDialog::buildGeneralPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    auto *form = new QFormLayout;
    form->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);

    auto *name = new QLabel(m_input.name, page);
    name->setTextInteractionFlags(Qt::TextSelectableByMouse);
    name->setObjectName(QStringLiteral("LayerPropertiesName"));
    form->addRow(tr("图层名称"), name);
    form->addRow(tr("数据源类型"), new QLabel(m_input.kindText, page));
    auto *source = new QLabel(m_input.sourceText, page);
    source->setWordWrap(true);
    source->setTextInteractionFlags(Qt::TextSelectableByMouse);
    form->addRow(tr("数据源"), source);
    form->addRow(tr("几何类型"), new QLabel(m_input.geometryType.isEmpty() ? tr("未知")
                                                                         : m_input.geometryType, page));
    form->addRow(tr("当前坐标系"),
                 new QLabel(m_input.crsAuthId.isEmpty()
                                ? tr("未声明")
                                : core::crsDisplayName(m_input.crsAuthId), page));
    form->addRow(tr("要素数"), new QLabel(m_input.featureCount < 0
                                              ? QStringLiteral("--")
                                              : QLocale().toString(m_input.featureCount), page));
    form->addRow(tr("地理范围"), new QLabel(boundsText(m_input.bounds), page));
    form->addRow(tr("显示的要素类型"), new QLabel(elementSummary(m_input.elements), page));
    layout->addLayout(form);

    // ---- 坐标参考系统：像 QGIS 的图层属性一样显示当前 CRS，并允许换一个
    //      坐标系查看坐标预览，或直接重投影成一张新图层
    auto *crsBox = new QGroupBox(tr("坐标参考系统（CRS）"), page);
    auto *crsForm = new QFormLayout(crsBox);
    crsForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    crsForm->addRow(tr("当前"),
                    new QLabel(m_input.crsAuthId.isEmpty()
                                   ? tr("未声明（OSM 文件按 WGS84 处理）")
                                   : core::crsDisplayName(m_input.crsAuthId), crsBox));
    if (m_input.bounds.valid) {
        crsForm->addRow(
            tr("图层中心（经纬度）"),
            new QLabel(QStringLiteral("%1°, %2°")
                           .arg((m_input.bounds.minLon + m_input.bounds.maxLon) / 2.0, 0, 'f', 6)
                           .arg((m_input.bounds.minLat + m_input.bounds.maxLat) / 2.0, 0, 'f', 6),
                       crsBox));
    }
    m_crsCombo = new QComboBox(crsBox);
    m_crsCombo->setObjectName(QStringLiteral("LayerCrsCombo"));
    m_crsCombo->setToolTip(tr("选择用于预览和重投影的坐标系"));
    int currentIndex = 0;
    for (const auto &crs : core::crsCatalog()) {
        const QString suffix = crs.isProjected() ? tr("（投影，米）") : tr("（经纬度，度）");
        m_crsCombo->addItem(crs.name + suffix, crs.authId);
        if (crs.authId.compare(m_input.crsAuthId, Qt::CaseInsensitive) == 0)
            currentIndex = m_crsCombo->count() - 1;
    }
    if (m_crsCombo->count() > 0)
        m_crsCombo->setCurrentIndex(currentIndex);
    crsForm->addRow(tr("目标坐标系"), m_crsCombo);
    m_crsSample = new QLabel(crsBox);
    m_crsSample->setObjectName(QStringLiteral("LayerCrsPreview"));
    m_crsSample->setWordWrap(true);
    m_crsSample->setTextFormat(Qt::PlainText);
    crsForm->addRow(tr("坐标预览"), m_crsSample);
    m_crsApply = new QPushButton(tr("重投影为新图层…"), crsBox);
    m_crsApply->setObjectName(QStringLiteral("ReprojectLayerFromProperties"));
    m_crsApply->setToolTip(tr("按所选坐标系生成一张完整的只读内存图层；之后可用「导出」写盘"));
    crsForm->addRow(QString(), m_crsApply);
    auto *crsHint = new QLabel(
        m_input.canReproject
            ? tr("预览只换算图层中心点；点「重投影为新图层…」会对全部要素执行转换，"
                 "原图层与源文件都不变。")
            : tr("当前图层不能重投影（只有已加载的 OSM 文件图层可以）；"
                 "这里仍可查看它在其它坐标系下的坐标。"),
        crsBox);
    crsHint->setWordWrap(true);
    crsHint->setStyleSheet(QStringLiteral("color: palette(mid);"));
    crsForm->addRow(crsHint);
    layout->addWidget(crsBox);
    connect(m_crsCombo, &QComboBox::currentIndexChanged, this,
            &LayerPropertiesDialog::refreshCrsPreview);
    connect(m_crsApply, &QPushButton::clicked, this, [this] {
        // 若用户同时改了符号系统，先落样式再带着重投影请求关闭
        if (m_changed)
            applyNow();
        m_requestedCrs = m_crsCombo->currentData().toString();
        m_crsRequested = true;
        accept();
    });
    refreshCrsPreview();

    auto *hint = new QLabel(tr("要素类型的显隐在左侧图层面板勾选（节点 / 路径 / 关系），"
                               "这里只显示当前状态。\n"
                               "符号系统页决定「长什么样」，图层名称与数据源由导入时确定。"),
                            page);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: palette(mid);"));
    layout->addWidget(hint);
    layout->addStretch();
    return page;
}

void LayerPropertiesDialog::refreshCrsPreview()
{
    if (!m_crsCombo || !m_crsSample || !m_crsApply)
        return;
    const QString authId = m_crsCombo->currentData().toString();
    const core::CrsSpec *crs = core::findCrs(authId);
    if (!crs) {
        m_crsSample->clear();
        m_crsApply->setEnabled(false);
        return;
    }
    const core::LonLat center = m_input.bounds.valid
                                    ? core::LonLat{ (m_input.bounds.minLon + m_input.bounds.maxLon) / 2.0,
                                                    (m_input.bounds.minLat + m_input.bounds.maxLat) / 2.0 }
                                    : core::LonLat{ 116.3912757, 39.9062170 };
    core::CrsPoint out;
    QString text;
    if (core::toCrs(*crs, center, &out)) {
        text = crs->isProjected()
                   ? tr("图层中心 %1：E %2 m，N %3 m")
                         .arg(crs->name)
                         .arg(out.x, 0, 'f', 3)
                         .arg(out.y, 0, 'f', 3)
                   : tr("图层中心 %1：经度 %2°，纬度 %3°")
                         .arg(crs->name)
                         .arg(out.x, 0, 'f', 8)
                         .arg(out.y, 0, 'f', 8);
    } else {
        text = tr("无法把图层中心换算到 %1").arg(crs->name);
    }
    m_crsSample->setText(text);

    const bool same = authId.compare(m_input.crsAuthId, Qt::CaseInsensitive) == 0;
    m_crsApply->setEnabled(m_input.canReproject && !same);
    m_crsApply->setToolTip(same ? tr("当前已使用该坐标系")
                                : m_input.canReproject
                                      ? tr("按所选坐标系生成一张完整的只读内存图层")
                                      : tr("只有已加载的 OSM 文件图层可以重投影"));
}

QWidget *LayerPropertiesDialog::buildSourcePage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);

    auto *extent = new QGroupBox(tr("范围"), page);
    auto *extentForm = new QFormLayout(extent);
    extentForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto extentField = [&](double value, const QString &objectName) {
        auto *edit = new QLineEdit(m_input.bounds.valid ? QString::number(value, 'f', 6)
                                                        : QStringLiteral("--"), extent);
        edit->setReadOnly(true);
        edit->setObjectName(objectName);
        return edit;
    };
    extentForm->addRow(tr("上"), extentField(m_input.bounds.maxLat, QStringLiteral("LayerExtentTop")));
    extentForm->addRow(tr("右"), extentField(m_input.bounds.maxLon, QStringLiteral("LayerExtentRight")));
    extentForm->addRow(tr("下"), extentField(m_input.bounds.minLat, QStringLiteral("LayerExtentBottom")));
    extentForm->addRow(tr("左"), extentField(m_input.bounds.minLon, QStringLiteral("LayerExtentLeft")));
    auto *updateExtent = new QPushButton(tr("更新范围"), extent);
    updateExtent->setEnabled(false);
    updateExtent->setToolTip(tr("范围由数据本身决定：重新导入或重新解析后自动刷新"));
    extentForm->addRow(QString(), updateExtent);
    layout->addWidget(extent);

    auto *dataSource = new QGroupBox(tr("数据源"), page);
    auto *sourceForm = new QFormLayout(dataSource);
    sourceForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    sourceForm->addRow(tr("数据类型"), new QLabel(m_input.kindText, dataSource));
    sourceForm->addRow(tr("数据库"), new QLabel(m_input.databaseText.isEmpty()
                                                    ? m_input.sourceText : m_input.databaseText,
                                                dataSource));
    sourceForm->addRow(tr("要素类型"), new QLabel(m_input.geometryType.isEmpty()
                                                      ? tr("未知") : m_input.geometryType,
                                                  dataSource));
    sourceForm->addRow(tr("地理坐标系"), new QLabel(m_input.crsAuthId.isEmpty()
                                                        ? tr("未声明") : m_input.crsAuthId,
                                                    dataSource));
    sourceForm->addRow(tr("坐标带 Z 值"), new QLabel(tr("否"), dataSource));
    sourceForm->addRow(tr("坐标带 M 值"), new QLabel(tr("否"), dataSource));
    sourceForm->addRow(tr("要素数"), new QLabel(m_input.featureCount < 0
                                                    ? QStringLiteral("--")
                                                    : QLocale().toString(m_input.featureCount),
                                                dataSource));
    auto *changeQuery = new QPushButton(tr("更改查询…"), dataSource);
    changeQuery->setEnabled(false);
    changeQuery->setToolTip(tr("定义查询尚未实现：当前版本按整张表/整个文件绘制"));
    sourceForm->addRow(QString(), changeQuery);
    layout->addWidget(dataSource);

    layout->addStretch();
    return page;
}

QWidget *LayerPropertiesDialog::buildDisplayPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);

    auto *opacityBox = new QGroupBox(tr("图层透明度"), page);
    auto *opacityLayout = new QHBoxLayout(opacityBox);
    m_layerOpacity = new QSlider(Qt::Horizontal, opacityBox);
    m_layerOpacity->setRange(0, 100);
    m_layerOpacity->setValue(int(std::lround(m_style.opacity * 100)));
    m_layerOpacity->setObjectName(QStringLiteral("LayerOpacity"));
    auto *opacityValue = new QLabel(QStringLiteral("%1%").arg(m_layerOpacity->value()), opacityBox);
    opacityValue->setMinimumWidth(44);
    opacityLayout->addWidget(m_layerOpacity, 1);
    opacityLayout->addWidget(opacityValue);
    connect(m_layerOpacity, &QSlider::valueChanged, this, [this, opacityValue](int value) {
        m_style.opacity = value / 100.0;
        m_changed = true;
        opacityValue->setText(QStringLiteral("%1%").arg(value));
        refreshPreview();
    });
    layout->addWidget(opacityBox);

    auto *zoomBox = new QGroupBox(tr("可见缩放范围"), page);
    auto *zoomForm = new QFormLayout(zoomBox);
    zoomForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    const auto zoomField = [&](double value, const QString &objectName, const QString &tip) {
        auto *spin = new QDoubleSpinBox(zoomBox);
        spin->setRange(0.0, 1000.0);
        spin->setDecimals(2);
        spin->setSingleStep(0.5);
        spin->setValue(value);
        spin->setSpecialValueText(tr("不限"));
        spin->setToolTip(tip);
        spin->setObjectName(objectName);
        return spin;
    };
    m_minZoom = zoomField(m_style.minZoom, QStringLiteral("LayerMinZoom"),
                          tr("缩放到该倍数以下时不再绘制此图层；0 表示不限制"));
    m_maxZoom = zoomField(m_style.maxZoom, QStringLiteral("LayerMaxZoom"),
                          tr("缩放到该倍数以上时不再绘制此图层；0 表示不限制"));
    zoomForm->addRow(tr("最小缩放"), m_minZoom);
    zoomForm->addRow(tr("最大缩放"), m_maxZoom);
    connect(m_minZoom, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        m_style.minZoom = value;
        m_changed = true;
        refreshPreview();
    });
    connect(m_maxZoom, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        m_style.maxZoom = value;
        m_changed = true;
        refreshPreview();
    });
    layout->addWidget(zoomBox);

    auto *hint = new QLabel(tr("缩放倍数指画布右下角「缩放 n×」显示的值：1× 时整幅范围恰好铺满窗口。\n"
                               "透明度与缩放范围只影响显示，不改变数据，也不影响导出与质检。"),
                            page);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: palette(mid);"));
    layout->addWidget(hint);
    layout->addStretch();
    return page;
}

QWidget *LayerPropertiesDialog::buildSymbologyPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QHBoxLayout(page);

    // ---- 左：绘制口径 + 缩略预览（与 ArcGIS 的 Show 列表 + 图例预览同构）
    auto *left = new QVBoxLayout;
    left->addWidget(new QLabel(tr("显示："), page));
    m_modeTree = new QTreeWidget(page);
    m_modeTree->setObjectName(QStringLiteral("LayerSymbolModeTree"));
    m_modeTree->setHeaderHidden(true);
    m_modeTree->setRootIsDecorated(true);
    m_modeTree->setFixedWidth(180);
    auto *root = new QTreeWidgetItem(m_modeTree, { tr("要素") });
    auto *singleItem = new QTreeWidgetItem(root, { tr("单一符号") });
    auto *categoryItem = new QTreeWidgetItem(root, { tr("分类") });
    Q_UNUSED(singleItem);
    Q_UNUSED(categoryItem);
    root->setExpanded(true);
    left->addWidget(m_modeTree, 1);
    m_preview = new StylePreviewMapWidget(page);
    left->addWidget(m_preview);
    layout->addLayout(left);

    // ---- 右：样式集、符号、图例
    auto *right = new QVBoxLayout;
    m_modeHint = new QLabel(page);
    m_modeHint->setWordWrap(true);
    m_modeHint->setObjectName(QStringLiteral("LayerSymbolModeHint"));
    right->addWidget(m_modeHint);

    auto *presetRow = new QHBoxLayout;
    presetRow->addWidget(new QLabel(tr("样式集："), page));
    m_preset = new QComboBox(page);
    m_preset->setObjectName(QStringLiteral("LayerStylePreset"));
    for (const auto &preset : stylePresets(m_dark))
        m_preset->addItem(preset.name, preset.id);
    presetRow->addWidget(m_preset, 1);
    right->addLayout(presetRow);
    m_attribution = new QLabel(page);
    m_attribution->setWordWrap(true);
    m_attribution->setStyleSheet(QStringLiteral("color: palette(mid);"));
    m_attribution->setObjectName(QStringLiteral("LayerStyleAttribution"));
    right->addWidget(m_attribution);

    auto *symbolBox = new QGroupBox(tr("符号"), page);
    auto *symbolLayout = new QVBoxLayout(symbolBox);
    auto *swatchRow = new QHBoxLayout;
    m_swatch = new SymbolSwatchWidget(symbolBox);
    m_swatch->setObjectName(QStringLiteral("LayerSymbolSwatch"));
    // 符号框固定宽度：它显示的是「一个符号」，拉宽只会变成大片空白
    m_swatch->setFixedWidth(200);
    m_advanced = new QToolButton(symbolBox);
    m_advanced->setText(tr("高级"));
    m_advanced->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(m_advanced);
    menu->addAction(tr("填充颜色…"), this, &LayerPropertiesDialog::chooseFillColor);
    menu->addAction(tr("描边颜色…"), this, &LayerPropertiesDialog::chooseStrokeColor);
    menu->addSeparator();
    menu->addAction(tr("重置为样式集默认"), this, [this] {
        bool found = false;
        const LayerStyle preset = presetStyle(m_style.presetId, m_dark, &found);
        if (m_target >= 0)
            m_style.categories[size_t(m_target)] = preset.categories[size_t(m_target)];
        else
            m_style.single = preset.single;
        m_style.customized = true;
        refreshSymbolEditors();
        refreshCategoryTable();
        refreshPreview();
    });
    m_advanced->setMenu(menu);
    swatchRow->addWidget(m_swatch);
    swatchRow->addStretch();
    swatchRow->addWidget(m_advanced);
    symbolLayout->addLayout(swatchRow);

    auto *grid = new QGridLayout;
    m_fillEnabled = new QCheckBox(tr("填充"), symbolBox);
    m_fillEnabled->setObjectName(QStringLiteral("LayerSymbolFilled"));
    m_fillButton = new QPushButton(symbolBox);
    m_fillButton->setObjectName(QStringLiteral("LayerSymbolFill"));
    m_fillButton->setFixedHeight(22);
    m_strokeButton = new QPushButton(symbolBox);
    m_strokeButton->setObjectName(QStringLiteral("LayerSymbolStroke"));
    m_strokeButton->setFixedHeight(22);
    m_width = new QDoubleSpinBox(symbolBox);
    m_width->setRange(0.1, 40.0);
    m_width->setDecimals(1);
    m_width->setSingleStep(0.2);
    m_width->setSuffix(tr(" px"));
    m_width->setObjectName(QStringLiteral("LayerSymbolWidth"));
    m_lineStyle = new QComboBox(symbolBox);
    for (auto style : penStyles())
        m_lineStyle->addItem(penStyleName(style), int(style));
    m_lineStyle->setObjectName(QStringLiteral("LayerSymbolLineStyle"));
    m_pointSize = new QDoubleSpinBox(symbolBox);
    m_pointSize->setRange(1.0, 40.0);
    m_pointSize->setDecimals(1);
    m_pointSize->setSuffix(tr(" px"));
    m_pointSize->setObjectName(QStringLiteral("LayerSymbolPointSize"));
    grid->addWidget(m_fillEnabled, 0, 0);
    grid->addWidget(m_fillButton, 0, 1);
    grid->addWidget(new QLabel(tr("填充色"), symbolBox), 0, 2);
    grid->addWidget(new QLabel(tr("描边色"), symbolBox), 1, 0);
    grid->addWidget(m_strokeButton, 1, 1);
    grid->addWidget(new QLabel(tr("线宽"), symbolBox), 2, 0);
    grid->addWidget(m_width, 2, 1);
    grid->addWidget(new QLabel(tr("线型"), symbolBox), 3, 0);
    grid->addWidget(m_lineStyle, 3, 1);
    grid->addWidget(new QLabel(tr("点符号直径"), symbolBox), 4, 0);
    grid->addWidget(m_pointSize, 4, 1);
    grid->setColumnStretch(1, 1);
    symbolLayout->addLayout(grid);
    right->addWidget(symbolBox);

    m_categoryTable = new QTableWidget(kStyleCategoryCount, 3, page);
    m_categoryTable->setObjectName(QStringLiteral("LayerCategoryTable"));
    m_categoryTable->setHorizontalHeaderLabels({ tr("类别"), tr("符号"), tr("显示") });
    m_categoryTable->verticalHeader()->setVisible(false);
    m_categoryTable->verticalHeader()->setDefaultSectionSize(24);
    m_categoryTable->setIconSize(QSize(30, 12));
    m_categoryTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_categoryTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_categoryTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_categoryTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_categoryTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_categoryTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_categoryTable->setMaximumHeight(260);
    right->addWidget(m_categoryTable, 1);

    auto *legendBox = new QGroupBox(tr("图例"), page);
    auto *legendForm = new QFormLayout(legendBox);
    legendForm->setFieldGrowthPolicy(QFormLayout::AllNonFixedFieldsGrow);
    m_legend = new QLineEdit(m_style.legendLabel, legendBox);
    m_legend->setPlaceholderText(tr("显示在图例符号旁边的名称"));
    m_legend->setObjectName(QStringLiteral("LayerSymbolLegend"));
    m_description = new QLineEdit(m_style.description, legendBox);
    m_description->setPlaceholderText(tr("可选的附加说明"));
    m_description->setObjectName(QStringLiteral("LayerSymbolDescription"));
    legendForm->addRow(tr("符号名称"), m_legend);
    legendForm->addRow(tr("说明"), m_description);
    right->addWidget(legendBox);
    layout->addLayout(right, 1);

    // ---- 连接
    connect(m_modeTree, &QTreeWidget::itemSelectionChanged, this, [this] {
        auto *item = m_modeTree->currentItem();
        if (!item || !item->parent())
            return;
        selectMode(item->text(0) == tr("单一符号") ? SymbolMode::Single : SymbolMode::Categorized);
    });
    connect(m_categoryTable, &QTableWidget::itemSelectionChanged, this, [this] {
        if (m_refreshing)
            return;
        const int row = m_categoryTable->currentRow();
        if (row >= 0)
            setTarget(row);
    });
    connect(m_categoryTable, &QTableWidget::itemChanged, this, [this](QTableWidgetItem *item) {
        if (m_refreshing || !item || item->column() != 2)
            return;
        const int row = item->row();
        if (row < 0 || row >= kStyleCategoryCount)
            return;
        m_style.categories[size_t(row)].visible = item->checkState() == Qt::Checked;
        markCustomized();
        refreshCategoryTable();
        refreshPreview();
    });
    connect(m_preset, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_refreshing)
            return;
        applyPreset(index);
    });
    connect(m_swatch, &SymbolSwatchWidget::clicked, this, &LayerPropertiesDialog::chooseStrokeColor);
    connect(m_fillButton, &QPushButton::clicked, this, &LayerPropertiesDialog::chooseFillColor);
    connect(m_strokeButton, &QPushButton::clicked, this, &LayerPropertiesDialog::chooseStrokeColor);
    connect(m_fillEnabled, &QCheckBox::toggled, this, [this](bool checked) {
        if (m_refreshing)
            return;
        if (auto *symbol = currentSymbol()) {
            symbol->filled = checked;
            markCustomized();
            refreshSymbolEditors();
            refreshCategoryTable();
            refreshPreview();
        }
    });
    connect(m_width, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_refreshing)
            return;
        if (auto *symbol = currentSymbol()) {
            symbol->width = value;
            markCustomized();
            refreshCategoryTable();
            refreshPreview();
        }
    });
    connect(m_lineStyle, &QComboBox::currentIndexChanged, this, [this](int index) {
        if (m_refreshing || index < 0)
            return;
        if (auto *symbol = currentSymbol()) {
            symbol->lineStyle = Qt::PenStyle(m_lineStyle->itemData(index).toInt());
            markCustomized();
            refreshCategoryTable();
            refreshPreview();
        }
    });
    connect(m_pointSize, &QDoubleSpinBox::valueChanged, this, [this](double value) {
        if (m_refreshing)
            return;
        m_style.point.pointSize = value;
        markCustomized();
        refreshPreview();
    });
    connect(m_legend, &QLineEdit::textEdited, this, [this](const QString &text) {
        m_style.legendLabel = text;
        m_changed = true;
    });
    connect(m_description, &QLineEdit::textEdited, this, [this](const QString &text) {
        m_style.description = text;
        m_changed = true;
    });
    return page;
}

QWidget *LayerPropertiesDialog::buildFieldsPage()
{
    auto *page = new QWidget(this);
    auto *layout = new QVBoxLayout(page);
    auto *table = new QTableWidget(qMax(1, int(m_input.fieldNames.size())), 2, page);
    table->setObjectName(QStringLiteral("LayerFieldsTable"));
    table->setHorizontalHeaderLabels({ tr("字段（标签键）"), tr("说明") });
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    if (m_input.fieldNames.isEmpty()) {
        // 空表容易让人以为「读不到」，明确写出原因
        auto *empty = new QTableWidgetItem(tr("（该图层没有可取用的字段）"));
        empty->setFlags(Qt::ItemIsEnabled);
        table->setItem(0, 0, empty);
    }
    for (int row = 0; row < m_input.fieldNames.size(); ++row) {
        table->setItem(row, 0, new QTableWidgetItem(m_input.fieldNames.at(row)));
        table->setItem(row, 1, new QTableWidgetItem(row < m_input.fieldDetails.size()
                                                        ? m_input.fieldDetails.at(row)
                                                        : QString()));
    }
    layout->addWidget(table, 1);
    auto *hint = new QLabel(tr("OSM 图层的字段就是标签键，出现次数越多排得越靠前；"
                               "数据库图层的字段来自导入时读取的表结构。"),
                            page);
    hint->setWordWrap(true);
    hint->setStyleSheet(QStringLiteral("color: palette(mid);"));
    layout->addWidget(hint);
    return page;
}

// ---------------------------------------------------------------- 交互

StyleSymbol *LayerPropertiesDialog::currentSymbol()
{
    if (m_style.mode == SymbolMode::Single)
        return &m_style.single;
    if (m_target < 0 || m_target >= kStyleCategoryCount)
        return nullptr;
    return &m_style.categories[size_t(m_target)];
}

void LayerPropertiesDialog::markCustomized()
{
    // 一旦动过具体数值就不再跟随主题重新解析预设——否则切换深色主题会把
    // 用户挑的颜色悄悄换掉
    m_style.customized = true;
    m_changed = true;
}

void LayerPropertiesDialog::selectMode(SymbolMode mode)
{
    if (m_style.mode == mode)
        return;
    m_style.mode = mode;
    m_changed = true;
    if (mode == SymbolMode::Categorized && m_target < 0)
        m_target = 0;
    m_categoryTable->setVisible(mode == SymbolMode::Categorized);
    refreshSymbolEditors();
    refreshCategoryTable();
    refreshPreview();
}

void LayerPropertiesDialog::applyPreset(int index)
{
    const auto presets = stylePresets(m_dark);
    if (index < 0 || index >= presets.size())
        return;
    const auto &preset = presets.at(index);
    const SymbolMode mode = m_style.mode;
    const QString legend = m_style.legendLabel;
    const QString description = m_style.description;
    const double opacity = m_style.opacity;
    const double minZoom = m_style.minZoom;
    const double maxZoom = m_style.maxZoom;
    m_style = preset.style;
    m_style.mode = mode;
    m_style.legendLabel = legend;
    m_style.description = description;
    m_style.opacity = opacity;
    m_style.minZoom = minZoom;
    m_style.maxZoom = maxZoom;
    m_style.presetId = preset.id;
    m_style.customized = false;
    m_changed = true;
    if (m_target < 0)
        m_target = 0;
    refreshSymbolEditors();
    refreshCategoryTable();
    refreshPreview();
}

void LayerPropertiesDialog::setTarget(int category)
{
    m_target = category;
    refreshSymbolEditors();
}

void LayerPropertiesDialog::refreshSymbolEditors()
{
    m_refreshing = true;
    const StyleSymbol *symbol = currentSymbol();
    const StyleSymbol fallback;
    if (!symbol)
        symbol = &fallback;
    // 一个图层的符号既可能落在面上也可能落在线上（OSM 的 water 既是面又是线），
    // 预览里两笔都画，用户不必猜「这个颜色用在哪」
    m_swatch->setSymbol(*symbol, true, true, true);
    m_fillEnabled->setChecked(symbol->filled);
    m_fillButton->setStyleSheet(colorButtonCss(symbol->fill));
    m_fillButton->setText(symbol->fill.name(QColor::HexRgb).toUpper());
    m_fillButton->setEnabled(symbol->filled);
    m_strokeButton->setStyleSheet(colorButtonCss(symbol->stroke));
    m_strokeButton->setText(symbol->stroke.name(QColor::HexRgb).toUpper());
    m_width->setValue(symbol->width);
    const int lineIndex = m_lineStyle->findData(int(symbol->lineStyle));
    m_lineStyle->setCurrentIndex(lineIndex < 0 ? 0 : lineIndex);
    m_pointSize->setValue(m_style.point.pointSize);
    m_legend->setText(m_style.legendLabel);
    m_description->setText(m_style.description);

    const bool categorized = m_style.mode == SymbolMode::Categorized;
    m_modeHint->setText(categorized
        ? tr("按类别绘制要素：每类要素使用各自的符号，可在下面的表里逐类调整。")
        : tr("用一个符号绘制所有要素。"));
    for (int i = 0; i < m_preset->count(); ++i) {
        if (m_preset->itemData(i).toString() == m_style.presetId) {
            m_preset->setCurrentIndex(i);
            m_attribution->setText(stylePresets(m_dark).at(i).attribution);
            break;
        }
    }
    // 同步左侧选择树（不触发递归）
    const auto items = m_modeTree->findItems(QStringLiteral("*"), Qt::MatchWildcard | Qt::MatchRecursive);
    for (auto *item : items) {
        if (!item->parent())
            continue;
        const bool single = item->text(0) == tr("单一符号");
        if (single == !categorized)
            m_modeTree->setCurrentItem(item);
    }
    m_refreshing = false;
}

void LayerPropertiesDialog::refreshCategoryTable()
{
    m_refreshing = true;
    m_categoryTable->setRowCount(kStyleCategoryCount);
    for (int row = 0; row < kStyleCategoryCount; ++row) {
        const auto &symbol = m_style.categories[size_t(row)];
        auto *name = m_categoryTable->item(row, 0);
        if (!name) {
            name = new QTableWidgetItem;
            m_categoryTable->setItem(row, 0, name);
        }
        name->setText(styleCategoryName(row));
        auto *swatch = m_categoryTable->item(row, 1);
        if (!swatch) {
            swatch = new QTableWidgetItem;
            m_categoryTable->setItem(row, 1, swatch);
        }
        swatch->setIcon(symbolIcon(symbol));
        swatch->setText(tr("%1 px%2").arg(symbol.width, 0, 'f', 1)
                            .arg(symbol.filled ? tr("、填充") : QString()));
        auto *visible = m_categoryTable->item(row, 2);
        if (!visible) {
            visible = new QTableWidgetItem;
            visible->setFlags(Qt::ItemIsUserCheckable | Qt::ItemIsEnabled | Qt::ItemIsSelectable);
            m_categoryTable->setItem(row, 2, visible);
        }
        visible->setCheckState(symbol.visible ? Qt::Checked : Qt::Unchecked);
    }
    m_categoryTable->setVisible(m_style.mode == SymbolMode::Categorized);
    if (m_style.mode == SymbolMode::Categorized && m_target >= 0)
        m_categoryTable->selectRow(m_target);
    m_refreshing = false;
}

void LayerPropertiesDialog::refreshPreview()
{
    if (m_preview)
        m_preview->setContent(m_input.scene, m_style, m_dark);
}

void LayerPropertiesDialog::chooseFillColor()
{
    auto *symbol = currentSymbol();
    if (!symbol)
        return;
    const QColor color = QColorDialog::getColor(symbol->fill, this, tr("选择填充颜色"),
                                                QColorDialog::ShowAlphaChannel);
    if (!color.isValid())
        return;
    symbol->fill = color;
    symbol->filled = true;
    markCustomized();
    refreshSymbolEditors();
    refreshCategoryTable();
    refreshPreview();
}

void LayerPropertiesDialog::chooseStrokeColor()
{
    auto *symbol = currentSymbol();
    if (!symbol)
        return;
    const QColor color = QColorDialog::getColor(symbol->stroke, this, tr("选择描边颜色"),
                                                QColorDialog::ShowAlphaChannel);
    if (!color.isValid())
        return;
    symbol->stroke = color;
    markCustomized();
    refreshSymbolEditors();
    refreshCategoryTable();
    refreshPreview();
}

void LayerPropertiesDialog::applyNow()
{
    // 「打开看一眼 → 确定」不该把工程标记成未保存，也不该触发一次重绘
    if (!m_changed)
        return;
    m_changed = false;
    emit styleApplied(m_style);
}

} // namespace app
