#include "browser/browserdrag.h"

#include <QByteArray>
#include <QDir>
#include <QFileInfo>
#include <QMimeData>

namespace app {

namespace {

QString normalizedPath(const QString &path)
{
    return QDir::cleanPath(
        QFileInfo(QDir::fromNativeSeparators(path)).absoluteFilePath());
}

} // namespace

QMimeData *createBrowserFileMimeData(const QString &path)
{
    if (path.trimmed().isEmpty())
        return nullptr;

    auto *mime = new QMimeData;
    mime->setData(QString::fromLatin1(kBrowserFileMimeType),
                  normalizedPath(path).toUtf8());
    return mime;
}

QString browserFileFromMimeData(const QMimeData *mime)
{
    if (!mime)
        return {};

    const QString format = QString::fromLatin1(kBrowserFileMimeType);
    if (!mime->hasFormat(format))
        return {};

    const QByteArray raw = mime->data(format);
    if (raw.isEmpty())
        return {};

    const QString path = QString::fromUtf8(raw);
    // QString::fromUtf8() 会把非法字节替换成 U+FFFD；重新编码后与原载荷
    // 不一致即可判定载荷损坏，避免把替换字符当成路径继续传下去。
    if (path.trimmed().isEmpty() || path.toUtf8() != raw)
        return {};
    return path;
}

} // namespace app
