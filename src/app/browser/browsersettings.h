#pragma once

#include <QtCore/QString>
#include <QtCore/QStringList>
#include <QtCore/QVector>

#include <memory>

class QSettings;

namespace app {

struct PostgresConnectionProfile
{
    QString id;
    QString name;
    QString host = QStringLiteral("localhost");
    int port = 5432;
    QString database;
    QString userName;
};

class BrowserSettings
{
public:
    explicit BrowserSettings(const QString &iniFile = QString());
    ~BrowserSettings();

    BrowserSettings(const BrowserSettings &) = delete;
    BrowserSettings &operator=(const BrowserSettings &) = delete;

    QVector<PostgresConnectionProfile> postgresProfiles() const;
    bool savePostgresProfile(const PostgresConnectionProfile &profile);
    bool removePostgresProfile(const QString &id);
    bool hasPostgresProfileName(const QString &name,
                                const QString &exceptId = QString()) const;

    QStringList recentSqlitePaths() const;
    void addRecentSqlitePath(const QString &path);
    void removeRecentSqlitePath(const QString &path);

private:
    static bool isValidProfile(const PostgresConnectionProfile &profile);
    static QString normalizedPath(const QString &path);
    bool writeProfiles(const QVector<PostgresConnectionProfile> &profiles);
    void writeRecentPaths(const QStringList &paths);

    std::unique_ptr<QSettings> mSettings;
};

} // namespace app
