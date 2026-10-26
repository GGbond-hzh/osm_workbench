#include "browser/browserfiletypes.h"

#include <QFileInfo>

namespace app {

namespace {

QString lowerSuffix(const QString &path)
{
    return QFileInfo(path).suffix().toLower();
}

} // namespace

bool isOsmMapFile(const QString &path)
{
    const QString suffix = lowerSuffix(path);
    return suffix == QLatin1String("osm")
        || suffix == QLatin1String("pbf")
        || suffix == QLatin1String("osmx");
}

bool isSqliteDatabaseFile(const QString &path)
{
    const QString suffix = lowerSuffix(path);
    return suffix == QLatin1String("sqlite")
        || suffix == QLatin1String("sqlite3")
        || suffix == QLatin1String("db");
}

} // namespace app
