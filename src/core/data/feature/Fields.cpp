// ============================================================================
// core/feature/Fields.cpp —— Fields/Field 实现
// 说明见 Fields.h；本文件只有 convertValue 与类型名映射两处非平凡逻辑。
// ============================================================================

#include "data/feature/Fields.h"

#include <utility>

namespace core {

// ---- Field ----

Field::Field(QString name, FieldType type, int length, int precision)
    : mName(std::move(name))
    , mType(type)
    , mLength(length)
    , mPrecision(precision)
{
}

bool Field::operator==(const Field &other) const
{
    return mName == other.mName && mType == other.mType && mLength == other.mLength
        && mPrecision == other.mPrecision && mDefaultValue == other.mDefaultValue
        && mConstraints == other.mConstraints;
}

// ---- Fields ----

const Field &Fields::at(int index) const
{
    return mFields.at(index);
}

Field &Fields::operator[](int index)
{
    return mFields[index];
}

int Fields::indexOf(const QString &name) const
{
    for (int i = 0; i < mFields.size(); ++i) {
        if (mFields.at(i).name() == name)
            return i;
    }
    return -1;
}

QStringList Fields::names() const
{
    QStringList out;
    out.reserve(mFields.size());
    for (const Field &f : mFields)
        out.append(f.name());
    return out;
}

int Fields::append(Field field)
{
    mFields.append(std::move(field));
    return mFields.size() - 1;
}

bool Fields::remove(int index)
{
    if (index < 0 || index >= mFields.size())
        return false;
    mFields.removeAt(index);
    return true;
}

void Fields::clear()
{
    mFields.clear();
}

QVariant Fields::convertValue(int index, const QVariant &value, QString *error) const
{
    const Field &f = at(index);
    // NULL 约定：无效 QVariant 与空字符串统一映射为 NULL。这条约定必须与
    // Provider 导入链路完全一致（见 Fields.h），否则 PostGIS 的 '' 与 NULL
    // 会互相污染——导入 bug 的头号来源。
    if (!value.isValid()
        || (value.type() == QMetaType::QString && value.toString().isEmpty()))
        return QVariant();

    QVariant v = value;
    if (!v.convert(fieldTypeMetaType(f.type()))) {
        if (error)
            *error = QStringLiteral("字段 %1 无法把值转换为 %2")
                         .arg(f.name(), fieldTypeName(f.type()));
        return QVariant();
    }
    return v;
}

bool Fields::operator==(const Fields &other) const
{
    return mFields == other.mFields;
}

// ---- 类型名映射（通用名，非 PostgreSQL 专属；pg 的 int4/varchar 映射在 Provider 侧） ----

QString fieldTypeName(FieldType type)
{
    switch (type) {
    case FieldType::Bool:     return QStringLiteral("boolean");
    case FieldType::Int32:    return QStringLiteral("int32");
    case FieldType::Int64:    return QStringLiteral("int64");
    case FieldType::Double:   return QStringLiteral("double");
    case FieldType::String:   return QStringLiteral("string");
    case FieldType::Date:     return QStringLiteral("date");
    case FieldType::DateTime: return QStringLiteral("datetime");
    case FieldType::Time:     return QStringLiteral("time");
    case FieldType::Blob:     return QStringLiteral("blob");
    }
    return QStringLiteral("string");
}

FieldType fieldTypeFromName(const QString &name, bool *ok)
{
    const QString n = name.trimmed().toLower();
    if (ok)
        *ok = true;
    if (n == QLatin1String("boolean") || n == QLatin1String("bool"))
        return FieldType::Bool;
    if (n == QLatin1String("int32") || n == QLatin1String("integer") || n == QLatin1String("int"))
        return FieldType::Int32;
    if (n == QLatin1String("int64") || n == QLatin1String("long") || n == QLatin1String("bigint"))
        return FieldType::Int64;
    if (n == QLatin1String("double") || n == QLatin1String("real") || n == QLatin1String("float"))
        return FieldType::Double;
    if (n == QLatin1String("string") || n == QLatin1String("text"))
        return FieldType::String;
    if (n == QLatin1String("date"))
        return FieldType::Date;
    if (n == QLatin1String("datetime") || n == QLatin1String("timestamp"))
        return FieldType::DateTime;
    if (n == QLatin1String("time"))
        return FieldType::Time;
    if (n == QLatin1String("blob") || n == QLatin1String("binary") || n == QLatin1String("bytea"))
        return FieldType::Blob;
    if (ok)
        *ok = false;
    return FieldType::String;
}

QMetaType::Type fieldTypeMetaType(FieldType type)
{
    switch (type) {
    case FieldType::Bool:     return QMetaType::Bool;
    case FieldType::Int32:    return QMetaType::Int;
    case FieldType::Int64:    return QMetaType::LongLong;
    case FieldType::Double:   return QMetaType::Double;
    case FieldType::String:   return QMetaType::QString;
    case FieldType::Date:     return QMetaType::QDate;
    case FieldType::DateTime: return QMetaType::QDateTime;
    case FieldType::Time:     return QMetaType::QTime;
    case FieldType::Blob:     return QMetaType::QByteArray;
    }
    return QMetaType::QString;
}

} // namespace core
