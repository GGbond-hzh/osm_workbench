#include "browser/browsersettings.h"

#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QVariant>

#include <algorithm>
#include <utility>

namespace app {

namespace {

const QString kConnectionsKey = QStringLiteral("browser/postgres/connections");
const QString kRecentKey = QStringLiteral("browser/sqlite/recent");
constexpr int kMaxRecentPaths = 20;

} // namespace

BrowserSettings::BrowserSettings(const QString &iniFile)
    : mSettings(iniFile.isEmpty()
                    ? std::make_unique<QSettings>()
                    : std::make_unique<QSettings>(iniFile, QSettings::IniFormat))
{
}

BrowserSettings::~BrowserSettings() = default;

bool BrowserSettings::isValidProfile(const PostgresConnectionProfile &profile)
{
    return !profile.id.trimmed().isEmpty()
        && !profile.name.trimmed().isEmpty()
        && !profile.host.trimmed().isEmpty()
        && profile.port >= 1
        && profile.port <= 65535
        && !profile.database.trimmed().isEmpty()
        && !profile.userName.trimmed().isEmpty();
}

QVector<PostgresConnectionProfile> BrowserSettings::postgresProfiles() const
{
    QVector<PostgresConnectionProfile> profiles;
    const int size = mSettings->beginReadArray(kConnectionsKey);
    for (int i = 0; i < size; ++i) {
        mSettings->setArrayIndex(i);
        PostgresConnectionProfile profile;
        profile.id = mSettings->value(QStringLiteral("id")).toString().trimmed();
        profile.name = mSettings->value(QStringLiteral("name")).toString().trimmed();
        profile.host = mSettings->value(QStringLiteral("host")).toString().trimmed();
        profile.port = mSettings->value(QStringLiteral("port"), 5432).toInt();
        profile.database = mSettings->value(QStringLiteral("database")).toString().trimmed();
        profile.userName = mSettings->value(QStringLiteral("username")).toString().trimmed();
        if (isValidProfile(profile))
            profiles.append(profile);
    }
    mSettings->endArray();
    return profiles;
}

bool BrowserSettings::writeProfiles(const QVector<PostgresConnectionProfile> &profiles)
{
    mSettings->remove(kConnectionsKey);
    mSettings->beginWriteArray(kConnectionsKey, profiles.size());
    for (int i = 0; i < profiles.size(); ++i) {
        const PostgresConnectionProfile &profile = profiles.at(i);
        mSettings->setArrayIndex(i);
        mSettings->setValue(QStringLiteral("id"), profile.id.trimmed());
        mSettings->setValue(QStringLiteral("name"), profile.name.trimmed());
        mSettings->setValue(QStringLiteral("host"), profile.host.trimmed());
        mSettings->setValue(QStringLiteral("port"), profile.port);
        mSettings->setValue(QStringLiteral("database"), profile.database.trimmed());
        mSettings->setValue(QStringLiteral("username"), profile.userName.trimmed());
    }
    mSettings->endArray();
    mSettings->sync();
    return mSettings->status() == QSettings::NoError;
}

bool BrowserSettings::savePostgresProfile(const PostgresConnectionProfile &profile)
{
    PostgresConnectionProfile normalized = profile;
    normalized.id = profile.id.trimmed();
    normalized.name = profile.name.trimmed();
    normalized.host = profile.host.trimmed();
    normalized.database = profile.database.trimmed();
    normalized.userName = profile.userName.trimmed();
    if (!isValidProfile(normalized))
        return false;

    QVector<PostgresConnectionProfile> profiles = postgresProfiles();
    bool replaced = false;
    for (PostgresConnectionProfile &existing : profiles) {
        if (existing.id == normalized.id) {
            existing = normalized;
            replaced = true;
            break;
        }
    }
    if (!replaced)
        profiles.append(normalized);
    return writeProfiles(profiles);
}

bool BrowserSettings::removePostgresProfile(const QString &id)
{
    QVector<PostgresConnectionProfile> profiles = postgresProfiles();
    const auto it = std::find_if(profiles.begin(), profiles.end(),
                                 [&id](const PostgresConnectionProfile &profile) {
                                     return profile.id == id;
                                 });
    if (it == profiles.end())
        return false;
    profiles.erase(it);
    return writeProfiles(profiles);
}

bool BrowserSettings::hasPostgresProfileName(const QString &name,
                                             const QString &exceptId) const
{
    const QString normalized = name.trimmed();
    if (normalized.isEmpty())
        return false;
    for (const PostgresConnectionProfile &profile : postgresProfiles()) {
        if (profile.id == exceptId)
            continue;
        if (profile.name.compare(normalized, Qt::CaseInsensitive) == 0)
            return true;
    }
    return false;
}

QString BrowserSettings::normalizedPath(const QString &path)
{
    const QString native = QDir::fromNativeSeparators(path.trimmed());
    if (native.isEmpty())
        return QString();
    return QDir::cleanPath(QFileInfo(native).absoluteFilePath());
}

QStringList BrowserSettings::recentSqlitePaths() const
{
    QStringList result;
    for (const QString &raw : mSettings->value(kRecentKey).toStringList()) {
        const QString path = normalizedPath(raw);
        if (path.isEmpty())
            continue;
        bool duplicate = false;
        for (const QString &existing : std::as_const(result)) {
            if (existing.compare(path, Qt::CaseInsensitive) == 0) {
                duplicate = true;
                break;
            }
        }
        if (!duplicate)
            result.append(path);
        if (result.size() >= kMaxRecentPaths)
            break;
    }
    return result;
}

void BrowserSettings::writeRecentPaths(const QStringList &paths)
{
    mSettings->setValue(kRecentKey, paths);
    mSettings->sync();
}

void BrowserSettings::addRecentSqlitePath(const QString &path)
{
    const QString normalized = normalizedPath(path);
    if (normalized.isEmpty())
        return;

    QStringList updated;
    updated.append(normalized);
    for (const QString &existing : recentSqlitePaths()) {
        if (existing.compare(normalized, Qt::CaseInsensitive) == 0)
            continue;
        updated.append(existing);
        if (updated.size() >= kMaxRecentPaths)
            break;
    }
    writeRecentPaths(updated);
}

void BrowserSettings::removeRecentSqlitePath(const QString &path)
{
    const QString normalized = normalizedPath(path);
    if (normalized.isEmpty())
        return;

    QStringList updated;
    for (const QString &existing : recentSqlitePaths()) {
        if (existing.compare(normalized, Qt::CaseInsensitive) != 0)
            updated.append(existing);
    }
    writeRecentPaths(updated);
}

} // namespace app
