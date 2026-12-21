#include "ui/dialogs/newosmfiledialog.h"

#include "ui/widgets/mapcanvaswidget.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGridLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QVBoxLayout>

#include <cmath>

namespace app {

namespace {
constexpr double kPi = 3.14159265358979323846;
constexpr double kDefaultLon = 116.3974;
constexpr double kDefaultLat = 39.9093;
constexpr double kDefaultSpanMeters = 400.0;
constexpr double kProjectedLimit = 20000000.0;
} // namespace

NewOsmFileDialog::NewOsmFileDialog(QWidget *parent) : QDialog(parent)
{
    setObjectName(QStringLiteral("NewOsmFileDialog"));
    setWindowTitle(tr("新建 OSM 文件（图层）"));
    setModal(true);
    resize(600, 480);

    auto *layout = new QVBoxLayout(this);
    auto *form = new QFormLayout;

    auto *pathRow = new QHBoxLayout;
    m_pathEdit = new QLineEdit(this);
    m_pathEdit->setObjectName(QStringLiteral("NewOsmPath"));
    m_pathEdit->setPlaceholderText(tr("例如 C:/Users/me/Documents/新建地图.osm"));
    m_pathEdit->setClearButtonEnabled(true);
    auto *browseButton = new QPushButton(tr("浏览…"), this);
    browseButton->setObjectName(QStringLiteral("NewOsmBrowse"));
    browseButton->setAutoDefault(false);
    pathRow->addWidget(m_pathEdit, 1);
    pathRow->addWidget(browseButton);
    form->addRow(tr("文件路径"), pathRow);

    m_pathHint = new QLabel(this);
    m_pathHint->setObjectName(QStringLiteral("NewOsmPathHint"));
    m_pathHint->setWordWrap(true);
    m_pathHint->setStyleSheet(QStringLiteral("color:#d9534f;"));
    m_pathHint->hide();
    form->addRow(QString(), m_pathHint);

    m_crsCombo = new QComboBox(this);
    m_crsCombo->setObjectName(QStringLiteral("NewOsmCrs"));
    m_crsCombo->setMaxVisibleItems(20);
    for (const auto &crs : core::crsCatalog())
        m_crsCombo->addItem(QStringLiteral("%1（%2）").arg(crs.name, crs.authId), crs.authId);
    form->addRow(tr("坐标参考系"), m_crsCombo);
    layout->addLayout(form);

    m_rangeGroup = new QGroupBox(tr("初始编辑范围"), this);
    m_rangeGroup->setObjectName(QStringLiteral("NewOsmRangeGroup"));
    auto *grid = new QGridLayout(m_rangeGroup);
    auto makeSpin = [this](const QString &name) {
        auto *spin = new QDoubleSpinBox(this);
        spin->setObjectName(name);
        spin->setKeyboardTracking(false);
        spin->setMinimumWidth(150);
        return spin;
    };
    m_west = makeSpin(QStringLiteral("NewOsmWest"));
    m_east = makeSpin(QStringLiteral("NewOsmEast"));
    m_south = makeSpin(QStringLiteral("NewOsmSouth"));
    m_north = makeSpin(QStringLiteral("NewOsmNorth"));
    m_westLabel = new QLabel(this);
    m_eastLabel = new QLabel(this);
    m_southLabel = new QLabel(this);
    m_northLabel = new QLabel(this);
    grid->addWidget(m_westLabel, 0, 0);
    grid->addWidget(m_west, 0, 1);
    grid->addWidget(m_eastLabel, 0, 2);
    grid->addWidget(m_east, 0, 3);
    grid->addWidget(m_southLabel, 1, 0);
    grid->addWidget(m_south, 1, 1);
    grid->addWidget(m_northLabel, 1, 2);
    grid->addWidget(m_north, 1, 3);
    auto *rangeButtons = new QHBoxLayout;
    m_useView = new QPushButton(tr("使用当前地图视野"), this);
    m_useView->setObjectName(QStringLiteral("NewOsmUseView"));
    m_useView->setAutoDefault(false);
    m_reset = new QPushButton(tr("恢复默认范围"), this);
    m_reset->setObjectName(QStringLiteral("NewOsmReset"));
    m_reset->setAutoDefault(false);
    rangeButtons->addWidget(m_useView);
    rangeButtons->addWidget(m_reset);
    rangeButtons->addStretch(1);
    grid->addLayout(rangeButtons, 2, 0, 1, 4);
    layout->addWidget(m_rangeGroup);

    m_preview = new QLabel(this);
    m_preview->setObjectName(QStringLiteral("NewOsmPreview"));
    m_preview->setWordWrap(true);
    m_preview->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(m_preview);

    auto *note = new QLabel(tr("说明：OSM 规范规定要素坐标恒为 WGS84 经纬度（EPSG:4326）；"
                               "此处选择的坐标参考系用于输入初始范围（地理坐标按度、投影坐标按米），"
                               "确认时自动换算为 WGS84 范围。"), this);
    note->setObjectName(QStringLiteral("NewOsmNote"));
    note->setWordWrap(true);
    layout->addWidget(note);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    buttons->setObjectName(QStringLiteral("NewOsmButtons"));
    m_ok = buttons->button(QDialogButtonBox::Ok);
    layout->addWidget(buttons);

    // 默认初始范围：默认城市中心附近约 400 米，等 setInitialBounds 覆盖。
    m_initialBounds = MapCanvasWidget::extentAround(kDefaultLon, kDefaultLat, kDefaultSpanMeters);
    {
        const QSignalBlocker blocker(m_crsCombo);
        const int index = m_crsCombo->findData(QStringLiteral("EPSG:4326"));
        if (index >= 0) m_crsCombo->setCurrentIndex(index);
    }
    rebuildFieldsForCrs(m_initialBounds);
    refreshPreview();

    connect(browseButton, &QPushButton::clicked, this, &NewOsmFileDialog::browse);
    connect(m_pathEdit, &QLineEdit::textChanged, this, &NewOsmFileDialog::refreshPreview);
    connect(m_crsCombo, qOverload<int>(&QComboBox::currentIndexChanged),
            this, &NewOsmFileDialog::onCrsChanged);
    for (QDoubleSpinBox *spin : {m_west, m_east, m_south, m_north})
        connect(spin, qOverload<double>(&QDoubleSpinBox::valueChanged),
                this, [this](double) { refreshPreview(); });
    connect(m_useView, &QPushButton::clicked, this, &NewOsmFileDialog::useCurrentView);
    connect(m_reset, &QPushButton::clicked, this, &NewOsmFileDialog::resetDefaults);
    connect(buttons, &QDialogButtonBox::accepted, this, &NewOsmFileDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
}

const core::CrsSpec *NewOsmFileDialog::currentCrs() const
{
    return core::findCrs(m_crsCombo->currentData().toString());
}

void NewOsmFileDialog::setDefaultDirectory(const QString &dir)
{
    m_defaultDirectory = dir;
}

void NewOsmFileDialog::setInitialBounds(const osm::Bounds &bounds)
{
    if (bounds.valid && bounds.minLon < bounds.maxLon && bounds.minLat < bounds.maxLat) {
        m_initialBounds = bounds;
        rebuildFieldsForCrs(m_initialBounds);
        refreshPreview();
    }
}

void NewOsmFileDialog::setPreferredCrs(const QString &authId)
{
    const int index = m_crsCombo->findData(authId);
    if (index < 0) return;
    if (index == m_crsCombo->currentIndex()) {
        rebuildFieldsForCrs(m_initialBounds);
        refreshPreview();
        return;
    }
    m_crsCombo->setCurrentIndex(index); // 触发 onCrsChanged()：把当前输入换算到新坐标系
}

void NewOsmFileDialog::setCurrentViewBounds(const osm::Bounds &bounds)
{
    if (!bounds.valid || !(bounds.minLon < bounds.maxLon) || !(bounds.minLat < bounds.maxLat))
        return;
    m_currentView = bounds;
    m_hasCurrentView = true;
    m_useView->setEnabled(true);
}

void NewOsmFileDialog::setFilePath(const QString &path)
{
    m_pathEdit->setText(path);
}

QString NewOsmFileDialog::filePath() const
{
    return m_pathEdit->text().trimmed();
}

QString NewOsmFileDialog::crsAuthId() const
{
    return m_crsCombo->currentData().toString();
}

bool NewOsmFileDialog::fieldsToWgs84For(const core::CrsSpec *crs, osm::Bounds *out,
                                       QString *error) const
{
    if (out) *out = osm::Bounds{};
    if (!crs) {
        if (error) *error = tr("未知的坐标参考系。");
        return false;
    }
    const double west = m_west->value();
    const double east = m_east->value();
    const double south = m_south->value();
    const double north = m_north->value();
    if (!(west < east) || !(south < north)) {
        if (error) {
            *error = crs->isProjected()
                ? tr("范围无效：西界必须小于东界、南界必须小于北界。")
                : tr("范围无效：西经度必须小于东经度、南纬度必须小于北纬度。");
        }
        return false;
    }

    osm::Bounds bounds;
    bounds.valid = true;
    if (crs->authId == QLatin1String("EPSG:4326")) {
        bounds.minLon = west;
        bounds.maxLon = east;
        bounds.minLat = south;
        bounds.maxLat = north;
    } else {
        core::LonLat a, b;
        if (!core::fromCrs(*crs, {west, south}, &a) || !core::fromCrs(*crs, {east, north}, &b)
            || !std::isfinite(a.lon) || !std::isfinite(a.lat)
            || !std::isfinite(b.lon) || !std::isfinite(b.lat)) {
            if (error)
                *error = tr("所选坐标无法换算到 WGS84 经纬度，请检查数值是否在 %1 的有效范围内。")
                             .arg(crs->name);
            return false;
        }
        bounds.minLon = qMin(a.lon, b.lon);
        bounds.maxLon = qMax(a.lon, b.lon);
        bounds.minLat = qMin(a.lat, b.lat);
        bounds.maxLat = qMax(a.lat, b.lat);
    }
    if (bounds.minLon < -180.0 || bounds.maxLon > 180.0
        || bounds.minLat < -90.0 || bounds.maxLat > 90.0
        || !(bounds.minLon < bounds.maxLon) || !(bounds.minLat < bounds.maxLat)) {
        if (error)
            *error = tr("换算后的 WGS84 范围超出经纬度有效区间（经度 -180～180，纬度 -90～90）。");
        return false;
    }
    if (out) *out = bounds;
    return true;
}

bool NewOsmFileDialog::wgs84Bounds(osm::Bounds *out, QString *error) const
{
    return fieldsToWgs84For(currentCrs(), out, error);
}

void NewOsmFileDialog::rebuildFieldsForCrs(const osm::Bounds &wgs84)
{
    const core::CrsSpec *crs = currentCrs();
    if (!crs) return;
    double west = wgs84.minLon, east = wgs84.maxLon;
    double south = wgs84.minLat, north = wgs84.maxLat;
    if (crs->authId != QLatin1String("EPSG:4326")) {
        core::CrsPoint sw, ne;
        if (core::toCrs(*crs, {wgs84.minLon, wgs84.minLat}, &sw)
            && core::toCrs(*crs, {wgs84.maxLon, wgs84.maxLat}, &ne)
            && std::isfinite(sw.x) && std::isfinite(sw.y) && std::isfinite(ne.x) && std::isfinite(ne.y)) {
            west = qMin(sw.x, ne.x);
            east = qMax(sw.x, ne.x);
            south = qMin(sw.y, ne.y);
            north = qMax(sw.y, ne.y);
        }
    }
    m_updating = true;
    const QSignalBlocker b1(m_west), b2(m_east), b3(m_south), b4(m_north);
    const bool projected = crs->isProjected();
    if (projected) {
        for (QDoubleSpinBox *spin : {m_west, m_east, m_south, m_north}) {
            spin->setDecimals(2);
            spin->setRange(-kProjectedLimit, kProjectedLimit);
            spin->setSuffix(tr(" 米"));
        }
        m_westLabel->setText(tr("西界 X"));
        m_eastLabel->setText(tr("东界 X"));
        m_southLabel->setText(tr("南界 Y"));
        m_northLabel->setText(tr("北界 Y"));
        m_rangeGroup->setTitle(tr("初始编辑范围（投影坐标，米 · %1）").arg(crs->name));
    } else {
        for (QDoubleSpinBox *spin : {m_west, m_east}) {
            spin->setDecimals(6);
            spin->setRange(-180.0, 180.0);
            spin->setSuffix(tr(" °"));
        }
        for (QDoubleSpinBox *spin : {m_south, m_north}) {
            spin->setDecimals(6);
            spin->setRange(-90.0, 90.0);
            spin->setSuffix(tr(" °"));
        }
        m_westLabel->setText(tr("西经度"));
        m_eastLabel->setText(tr("东经度"));
        m_southLabel->setText(tr("南纬度"));
        m_northLabel->setText(tr("北纬度"));
        m_rangeGroup->setTitle(tr("初始编辑范围（经纬度，度 · %1）").arg(crs->name));
    }
    m_west->setValue(west);
    m_east->setValue(east);
    m_south->setValue(south);
    m_north->setValue(north);
    m_shownCrsId = crs->authId;
    m_updating = false;
}

void NewOsmFileDialog::onCrsChanged()
{
    osm::Bounds current;
    QString error;
    const core::CrsSpec *previous = core::findCrs(m_shownCrsId);
    if (!previous || !fieldsToWgs84For(previous, &current, &error) || !current.valid)
        current = m_initialBounds;
    rebuildFieldsForCrs(current);
    refreshPreview();
}

bool NewOsmFileDialog::validateInputs(QString *pathError, QString *boundsError) const
{
    if (pathError) pathError->clear();
    if (boundsError) boundsError->clear();
    bool ok = true;
    const QString path = filePath();
    if (path.isEmpty()) {
        ok = false;
        if (pathError) *pathError = tr("请填写或选择保存路径。");
    } else {
        const QString suffix = QFileInfo(path).suffix();
        if (!suffix.isEmpty() && suffix.compare(QLatin1String("osm"), Qt::CaseInsensitive) != 0) {
            ok = false;
            if (pathError) *pathError = tr("新建文件图层仅支持 .osm 后缀。");
        }
    }
    osm::Bounds bounds;
    QString error;
    if (!wgs84Bounds(&bounds, &error)) {
        ok = false;
        if (boundsError) *boundsError = error;
    }
    return ok;
}

bool NewOsmFileDialog::inputsValid() const
{
    return validateInputs(nullptr, nullptr);
}

void NewOsmFileDialog::refreshPreview()
{
    if (m_updating) return;
    osm::Bounds bounds;
    QString error;
    if (fieldsToWgs84For(currentCrs(), &bounds, &error)) {
        const double midLat = (bounds.minLat + bounds.maxLat) * 0.5;
        const double cosLat = qMax(0.05, std::cos(midLat * kPi / 180.0));
        const double widthMeters = (bounds.maxLon - bounds.minLon) * 111320.0 * cosLat;
        const double heightMeters = (bounds.maxLat - bounds.minLat) * 111320.0;
        m_preview->setStyleSheet(QString());
        m_preview->setText(tr("换算为 WGS84：经度 %1 ~ %2，纬度 %3 ~ %4（约 %5 米 × %6 米）")
                               .arg(bounds.minLon, 0, 'f', 6).arg(bounds.maxLon, 0, 'f', 6)
                               .arg(bounds.minLat, 0, 'f', 6).arg(bounds.maxLat, 0, 'f', 6)
                               .arg(widthMeters, 0, 'f', 0).arg(heightMeters, 0, 'f', 0));
    } else {
        m_preview->setStyleSheet(QStringLiteral("color:#d9534f;"));
        m_preview->setText(error);
    }
    updateOkState();
}

void NewOsmFileDialog::updateOkState()
{
    QString pathError, boundsError;
    const bool ok = validateInputs(&pathError, &boundsError);
    m_ok->setEnabled(ok);
    if (pathError.isEmpty()) {
        m_pathHint->clear();
        m_pathHint->hide();
    } else {
        m_pathHint->setText(pathError);
        m_pathHint->show();
    }
}

void NewOsmFileDialog::accept()
{
    QString pathError, boundsError;
    if (!validateInputs(&pathError, &boundsError)) {
        if (!pathError.isEmpty()) {
            m_pathHint->setText(pathError);
            m_pathHint->show();
        }
        if (!boundsError.isEmpty()) {
            m_preview->setStyleSheet(QStringLiteral("color:#d9534f;"));
            m_preview->setText(boundsError);
        }
        updateOkState();
        return;
    }
    QDialog::accept();
}

void NewOsmFileDialog::browse()
{
    const QString current = filePath();
    const QString startDir = current.isEmpty() ? m_defaultDirectory : QFileInfo(current).absolutePath();
    const QString suggested = current.isEmpty()
        ? QDir(startDir).filePath(QStringLiteral("新建地图.osm")) : current;
    const QString path = QFileDialog::getSaveFileName(this, tr("新建 OSM 文件（图层）"), suggested,
                                                      tr("OSM XML 文件 (*.osm)"), nullptr,
                                                      QFileDialog::DontConfirmOverwrite);
    if (path.isEmpty()) return;
    QString chosen = path;
    if (QFileInfo(chosen).suffix().isEmpty()) chosen += QStringLiteral(".osm");
    setFilePath(chosen);
}

void NewOsmFileDialog::useCurrentView()
{
    if (!m_hasCurrentView) return;
    rebuildFieldsForCrs(m_currentView);
    refreshPreview();
}

void NewOsmFileDialog::resetDefaults()
{
    rebuildFieldsForCrs(m_initialBounds);
    refreshPreview();
}

} // namespace app
