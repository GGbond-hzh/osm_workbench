#include "osmfileutil.h"

#include <QFileInfo>
#include <QSaveFile>
#include <QSettings>

#include <cmath>

namespace app {

namespace {
constexpr double kPi = 3.14159265358979323846;
}

bool writeBlankOsmFile(const QString &path, QString *error, bool overwrite)
{
    if (error) error->clear();
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (absolute.isEmpty()) {
        if (error) *error = QStringLiteral("未指定文件路径。");
        return false;
    }
    if (!overwrite && QFileInfo::exists(absolute)) {
        if (error) *error = QStringLiteral("文件已存在：%1").arg(absolute);
        return false;
    }
    QSaveFile file(absolute);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error) *error = QStringLiteral("无法创建文件 %1：%2").arg(absolute, file.errorString());
        return false;
    }
    const QByteArray content =
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
        "<osm version=\"0.6\" generator=\"osm_workbench\">\n"
        "</osm>\n";
    if (file.write(content) != content.size() || !file.commit()) {
        if (error) *error = QStringLiteral("写入文件失败 %1：%2").arg(absolute, file.errorString());
        return false;
    }
    return true;
}

void saveDefaultEditBounds(const osm::Bounds &bounds)
{
    if (!bounds.valid || !(bounds.minLon < bounds.maxLon) || !(bounds.minLat < bounds.maxLat))
        return;
    QSettings settings;
    settings.setValue(QStringLiteral("view/editMinLon"), bounds.minLon);
    settings.setValue(QStringLiteral("view/editMaxLon"), bounds.maxLon);
    settings.setValue(QStringLiteral("view/editMinLat"), bounds.minLat);
    settings.setValue(QStringLiteral("view/editMaxLat"), bounds.maxLat);
    // 兼容旧键：中心与近似跨度（米），供未保存矩形范围的旧配置回退使用。
    const double midLon = (bounds.minLon + bounds.maxLon) * 0.5;
    const double midLat = (bounds.minLat + bounds.maxLat) * 0.5;
    const double cosLat = qMax(0.05, std::cos(midLat * kPi / 180.0));
    const double spanLatMeters = (bounds.maxLat - bounds.minLat) * 111320.0;
    const double spanLonMeters = (bounds.maxLon - bounds.minLon) * 111320.0 * cosLat;
    settings.setValue(QStringLiteral("view/editCenterLon"), midLon);
    settings.setValue(QStringLiteral("view/editCenterLat"), midLat);
    settings.setValue(QStringLiteral("view/editSpanMeters"), qMax(spanLatMeters, spanLonMeters));
}

osm::Bounds loadDefaultEditBounds()
{
    const QSettings settings;
    osm::Bounds bounds;
    if (!settings.contains(QStringLiteral("view/editMinLon"))
        || !settings.contains(QStringLiteral("view/editMaxLon"))
        || !settings.contains(QStringLiteral("view/editMinLat"))
        || !settings.contains(QStringLiteral("view/editMaxLat")))
        return bounds;
    bounds.minLon = settings.value(QStringLiteral("view/editMinLon")).toDouble();
    bounds.maxLon = settings.value(QStringLiteral("view/editMaxLon")).toDouble();
    bounds.minLat = settings.value(QStringLiteral("view/editMinLat")).toDouble();
    bounds.maxLat = settings.value(QStringLiteral("view/editMaxLat")).toDouble();
    bounds.valid = std::isfinite(bounds.minLon) && std::isfinite(bounds.maxLon)
                   && std::isfinite(bounds.minLat) && std::isfinite(bounds.maxLat)
                   && bounds.minLon < bounds.maxLon && bounds.minLat < bounds.maxLat
                   && bounds.minLon >= -180.0 && bounds.maxLon <= 180.0
                   && bounds.minLat >= -90.0 && bounds.maxLat <= 90.0;
    if (!bounds.valid)
        bounds = osm::Bounds{};
    return bounds;
}

} // namespace app
