// ============================================================================
// core/io/provider/DataSourceURI.cpp —— DataSourceURI 实现
// 说明见 DataSourceURI.h。解析委托给 QUrl/QUrlQuery，本文件只处理
// Windows 盘符路径与重复参数的保留。
// ============================================================================

#include "io/provider/DataSourceURI.h"

#include <QtCore/qdir.h>
#include <QtCore/qurlquery.h>

namespace core {

DataSourceURI::DataSourceURI(const QString &uri)
    : mUrl(uri)
{
    if (!mUrl.isValid() || mUrl.scheme().isEmpty())
        mUrl = QUrl();   // 统一成无效 URL
}

bool DataSourceURI::isValid() const
{
    return mUrl.isValid() && !mUrl.scheme().isEmpty();
}

QString DataSourceURI::providerKey() const
{
    return mUrl.scheme().toLower();
}

QString DataSourceURI::path() const
{
    if (!isValid() || !mUrl.host().isEmpty())
        return QString();

    QString local = mUrl.toLocalFile();
    if (!local.isEmpty())
        return local;

    // 兜底：某些 QUrl 版本不会为自定义 scheme 识别本地路径
    QString p = mUrl.path();
#ifdef Q_OS_WIN
    if (p.size() >= 3 && p.at(0) == QLatin1Char('/')
        && p.at(1).isLetter() && p.at(2) == QLatin1Char(':'))
        p.remove(0, 1);
#endif
    return p;
}

bool DataSourceURI::hasParam(const QString &key) const
{
    const QUrlQuery query(mUrl);
    for (const auto &item : query.queryItems(QUrl::FullyDecoded)) {
        if (item.first == key)
            return true;
    }
    return false;
}

QString DataSourceURI::param(const QString &key, const QString &defaultValue) const
{
    const QUrlQuery query(mUrl);
    for (const auto &item : query.queryItems(QUrl::FullyDecoded)) {
        if (item.first == key)
            return item.second;
    }
    return defaultValue;
}

QStringList DataSourceURI::params(const QString &key) const
{
    QStringList out;
    const QUrlQuery query(mUrl);
    for (const auto &item : query.queryItems(QUrl::FullyDecoded)) {
        if (item.first == key)
            out.append(item.second);
    }
    return out;
}

QStringList DataSourceURI::paramKeys() const
{
    QStringList out;
    const QUrlQuery query(mUrl);
    for (const auto &item : query.queryItems(QUrl::FullyDecoded)) {
        if (!out.contains(item.first))
            out.append(item.first);
    }
    return out;
}

void DataSourceURI::setProviderKey(const QString &key)
{
    mUrl.setScheme(key);
}

void DataSourceURI::setPath(const QString &path)
{
    QString native = QDir::fromNativeSeparators(path);
#ifdef Q_OS_WIN
    // QUrl 需要 /D:/... 形式的路径才能正确还原盘符
    if (native.size() >= 2 && native.at(1) == QLatin1Char(':')
        && !native.startsWith(QLatin1Char('/')))
        native.prepend(QLatin1Char('/'));
#endif
    mUrl.setPath(native);
}

void DataSourceURI::setParam(const QString &key, const QString &value)
{
    QUrlQuery query(mUrl);
    query.removeAllQueryItems(key);
    query.addQueryItem(key, value);
    mUrl.setQuery(query);
}

void DataSourceURI::addParam(const QString &key, const QString &value)
{
    QUrlQuery query(mUrl);
    query.addQueryItem(key, value);
    mUrl.setQuery(query);
}

QString DataSourceURI::toString() const
{
    return mUrl.toString(QUrl::FullyEncoded);
}

QString DataSourceURI::toMaskedString() const
{
    QUrl masked = mUrl;
    if (!masked.password().isEmpty())
        masked.setPassword(QStringLiteral("***"));
    return masked.toString(QUrl::FullyEncoded);
}

} // namespace core
