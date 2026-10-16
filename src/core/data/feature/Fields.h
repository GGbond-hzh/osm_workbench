// ============================================================================
// core/feature/Fields.h —— 字段定义集合（schema）
//
// 职责：字段名/类型/长度/精度/默认值/约束的定义列表，由 VectorLayer 持有；
//       Feature 的属性值按索引与它对齐，不持有它的拷贝。
// 类型系统：core 只定义存储层无关的抽象类型 FieldType 与「通用类型名」互转；
//       PostgreSQL/其它 Provider 的本地类型名（int4、varchar…）到 FieldType
//       的映射属于 Provider 职责（核心层不出现具体数据源的名字）。
// 线程安全：值语义；只读共享安全，修改需外部同步。
// ============================================================================

#pragma once

#include <QtCore/qflags.h>
#include <QtCore/qmetatype.h>
#include <QtCore/qstring.h>
#include <QtCore/qstringlist.h>
#include <QtCore/qvariant.h>
#include <QtCore/qvector.h>

namespace core {

/** 字段类型（存储层无关的抽象类型，Provider 负责把它映射到本地方案）。 */
enum class FieldType {
    Bool,       ///< 布尔
    Int32,      ///< 32 位整数
    Int64,      ///< 64 位整数
    Double,     ///< 双精度浮点
    String,     ///< 文本
    Date,       ///< 日期（QDate）
    DateTime,   ///< 时间戳（QDateTime）
    Time,       ///< 时刻（QTime）
    Blob,       ///< 二进制（QByteArray）
};

/** 字段约束（可按位组合）。 */
enum class FieldConstraint {
    NotNull = 0x1,  ///< 非空
    Unique  = 0x2,  ///< 唯一
};
Q_DECLARE_FLAGS(FieldConstraints, FieldConstraint)

/** 单个字段定义。值语义，拷贝即深拷贝。 */
class Field
{
public:
    Field() = default;
    /** @param length 0 表示无限制（仅对 String 有意义） */
    Field(QString name, FieldType type = FieldType::String, int length = 0, int precision = 0);

    QString name() const { return mName; }
    void setName(const QString &name) { mName = name; }

    FieldType type() const { return mType; }
    void setType(FieldType type) { mType = type; }

    int length() const { return mLength; }
    void setLength(int length) { mLength = length; }

    int precision() const { return mPrecision; }
    void setPrecision(int precision) { mPrecision = precision; }

    QVariant defaultValue() const { return mDefaultValue; }
    void setDefaultValue(const QVariant &value) { mDefaultValue = value; }

    FieldConstraints constraints() const { return mConstraints; }
    void setConstraints(FieldConstraints c) { mConstraints = c; }
    void addConstraint(FieldConstraint c) { mConstraints |= c; }
    bool hasConstraint(FieldConstraint c) const { return mConstraints.testFlag(c); }

    bool operator==(const Field &other) const;  ///< 全字段比较（含约束与默认值）
    bool operator!=(const Field &other) const { return !(*this == other); }

private:
    QString mName;
    FieldType mType = FieldType::String;
    int mLength = 0;
    int mPrecision = 0;
    QVariant mDefaultValue;
    FieldConstraints mConstraints;
};

/** 字段集合。值语义，拷贝即深拷贝（QVector<Field>）。 */
class Fields
{
public:
    int count() const { return mFields.size(); }
    bool isEmpty() const { return mFields.isEmpty(); }

    const Field &at(int index) const;
    Field &operator[](int index);
    const QVector<Field> &list() const { return mFields; }

    /** 按名称找索引；不存在返回 -1（大小写敏感，与 QGIS 一致）。 */
    int indexOf(const QString &name) const;
    QStringList names() const;

    int append(Field field);    ///< 返回新索引
    bool remove(int index);
    void clear();

    /**
     * 把 Provider 的原始值转换为第 index 字段类型的 QVariant。
     * 无效 QVariant 或空字符串 → 返回无效 QVariant（表示 NULL）。
     * 转换失败（如 "abc" → Int32）时 @a error 非空则写入原因，返回无效 QVariant。
     */
    QVariant convertValue(int index, const QVariant &value, QString *error = nullptr) const;

    bool operator==(const Fields &other) const;
    bool operator!=(const Fields &other) const { return !(*this == other); }

private:
    QVector<Field> mFields;
};

/** 类型 ↔ 通用名（Provider 在本地方案与通用名之间再做一层映射）。 */
QString fieldTypeName(FieldType type);
FieldType fieldTypeFromName(const QString &name, bool *ok = nullptr);
/** FieldType → QVariant 底层类型（convertValue / 表格模型要用）。 */
QMetaType::Type fieldTypeMetaType(FieldType type);

} // namespace core

Q_DECLARE_METATYPE(core::FieldType)
Q_DECLARE_OPERATORS_FOR_FLAGS(core::FieldConstraints)
