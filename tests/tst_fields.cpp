// ============================================================================
// tst_fields.cpp —— core::Fields / Field / FieldType 单元测试
// 覆盖：追加与查找、顺序、convertValue（类型/NULL/错误）、类型名往返、相等。
// ============================================================================

#include "data/feature/Fields.h"

#include <QtTest>

class TestFields : public QObject
{
    Q_OBJECT

private slots:
    void appendAndLookup();
    void namesAndOrder();
    void convertValueTypes();
    void convertValueNullAndErrors();
    void constraints();
    void typeNameRoundTrip();
    void equality();
};

void TestFields::appendAndLookup()
{
    core::Fields fields;
    QCOMPARE(fields.append(core::Field(QStringLiteral("id"), core::FieldType::Int64)), 0);
    QCOMPARE(fields.append(core::Field(QStringLiteral("name"))), 1);   // 默认 String
    QCOMPARE(fields.append(core::Field(QStringLiteral("score"), core::FieldType::Double)), 2);

    QCOMPARE(fields.count(), 3);
    QCOMPARE(fields.at(0).name(), QStringLiteral("id"));
    QCOMPARE(fields.at(0).type(), core::FieldType::Int64);
    QCOMPARE(fields.indexOf(QStringLiteral("name")), 1);
    QCOMPARE(fields.indexOf(QStringLiteral("不存在")), -1);

    fields[2].setType(core::FieldType::String);
    QCOMPARE(fields.at(2).type(), core::FieldType::String);

    QVERIFY(fields.remove(1));
    QCOMPARE(fields.count(), 2);
    QCOMPARE(fields.indexOf(QStringLiteral("score")), 1);
    QVERIFY(!fields.remove(5));   // 越界
    fields.clear();
    QVERIFY(fields.isEmpty());
}

void TestFields::namesAndOrder()
{
    core::Fields fields;
    fields.append(core::Field(QStringLiteral("b")));
    fields.append(core::Field(QStringLiteral("a")));
    fields.append(core::Field(QStringLiteral("c")));
    QCOMPARE(fields.names(), QStringList({QStringLiteral("b"),
                                          QStringLiteral("a"),
                                          QStringLiteral("c")}));
}

void TestFields::convertValueTypes()
{
    core::Fields fields;
    const int i32 = fields.append(core::Field(QStringLiteral("i"), core::FieldType::Int32));
    const int d = fields.append(core::Field(QStringLiteral("d"), core::FieldType::Double));
    const int b = fields.append(core::Field(QStringLiteral("b"), core::FieldType::Bool));
    const int s = fields.append(core::Field(QStringLiteral("s")));
    const int date = fields.append(core::Field(QStringLiteral("dt"), core::FieldType::Date));

    QCOMPARE(fields.convertValue(i32, QStringLiteral("123")).toInt(), 123);
    QCOMPARE(fields.convertValue(d, QStringLiteral("3.5")).toDouble(), 3.5);
    QCOMPARE(fields.convertValue(b, QStringLiteral("true")).toBool(), true);
    QCOMPARE(fields.convertValue(s, QStringLiteral("abc")).toString(), QStringLiteral("abc"));
    QCOMPARE(fields.convertValue(date, QStringLiteral("2026-10-15")).toDate(),
             QDate(2026, 10, 15));
    // 已是目标类型的值原样通过
    QCOMPARE(fields.convertValue(i32, 456).toInt(), 456);
}

void TestFields::convertValueNullAndErrors()
{
    core::Fields fields;
    const int i32 = fields.append(core::Field(QStringLiteral("i"), core::FieldType::Int32));

    // 空字符串与无效 QVariant 统一映射为 NULL（见 Fields.h 的 NULL 约定）
    QVERIFY(!fields.convertValue(i32, QStringLiteral("")).isValid());
    QVERIFY(!fields.convertValue(i32, QVariant()).isValid());

    // 转换失败：返回 NULL 且给出错误原因
    QString error;
    const QVariant v = fields.convertValue(i32, QStringLiteral("abc"), &error);
    QVERIFY(!v.isValid());
    QVERIFY(!error.isEmpty());
}

void TestFields::constraints()
{
    core::Field f(QStringLiteral("name"));
    QVERIFY(!f.hasConstraint(core::FieldConstraint::NotNull));
    f.addConstraint(core::FieldConstraint::NotNull);
    f.addConstraint(core::FieldConstraint::Unique);
    QVERIFY(f.hasConstraint(core::FieldConstraint::NotNull));
    QVERIFY(f.hasConstraint(core::FieldConstraint::Unique));
    f.setConstraints(core::FieldConstraint::NotNull);
    QVERIFY(!f.hasConstraint(core::FieldConstraint::Unique));
}

void TestFields::typeNameRoundTrip()
{
    const core::FieldType types[] = {
        core::FieldType::Bool, core::FieldType::Int32, core::FieldType::Int64,
        core::FieldType::Double, core::FieldType::String, core::FieldType::Date,
        core::FieldType::DateTime, core::FieldType::Time, core::FieldType::Blob,
    };
    for (const core::FieldType t : types) {
        bool ok = false;
        QCOMPARE(core::fieldTypeFromName(core::fieldTypeName(t), &ok), t);
        QVERIFY(ok);
    }
    bool ok = true;
    core::fieldTypeFromName(QStringLiteral("完全未知"), &ok);
    QVERIFY(!ok);
}

void TestFields::equality()
{
    core::Fields a;
    a.append(core::Field(QStringLiteral("id"), core::FieldType::Int64));
    core::Fields b = a;                    // 深拷贝后相等
    QVERIFY(a == b);

    b[0].addConstraint(core::FieldConstraint::NotNull);
    QVERIFY(a != b);                       // 约束参与比较

    core::Fields c;
    c.append(core::Field(QStringLiteral("id"), core::FieldType::Int64));
    c.append(core::Field(QStringLiteral("name")));
    QVERIFY(a != c);                       // 数量不同
}

QTEST_GUILESS_MAIN(TestFields)
#include "tst_fields.moc"
