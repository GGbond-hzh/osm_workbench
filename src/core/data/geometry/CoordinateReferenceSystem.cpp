// ============================================================================
// core/geometry/CoordinateReferenceSystem.cpp —— CRS 实现
// 说明与解析规则见 CoordinateReferenceSystem.h。
// ============================================================================

#include "data/geometry/CoordinateReferenceSystem.h"

namespace core {

CoordinateReferenceSystem CoordinateReferenceSystem::fromAuthId(const QString &authId)
{
    const int sep = authId.indexOf(QLatin1Char(':'));
    if (sep <= 0 || sep == authId.size() - 1)
        return CoordinateReferenceSystem();   // 缺冒号 / auth 空 / code 空
    const QString auth = authId.left(sep).trimmed().toUpper();
    const QString code = authId.mid(sep + 1).trimmed();
    if (auth.isEmpty() || code.isEmpty())
        return CoordinateReferenceSystem();
    return CoordinateReferenceSystem(auth + QLatin1Char(':') + code);
}

CoordinateReferenceSystem CoordinateReferenceSystem::fromEpsgCode(long code)
{
    return fromAuthId(QStringLiteral("EPSG:%1").arg(code));
}

QString CoordinateReferenceSystem::auth() const
{
    const int sep = mAuthId.indexOf(QLatin1Char(':'));
    return sep > 0 ? mAuthId.left(sep) : QString();
}

QString CoordinateReferenceSystem::code() const
{
    const int sep = mAuthId.indexOf(QLatin1Char(':'));
    return sep > 0 ? mAuthId.mid(sep + 1) : QString();
}

long CoordinateReferenceSystem::epsgCode() const
{
    if (auth() != QLatin1String("EPSG"))
        return 0;
    bool ok = false;
    const long value = code().toLong(&ok);
    return ok ? value : 0;
}

} // namespace core
