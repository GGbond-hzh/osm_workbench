#include "ui/dialogs/newtabledialog.h"

#include "io/provider/SqlSession.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QVBoxLayout>

namespace app {

namespace {

struct GeometryChoice
{
    const char *label;
    core::WkbType type;   ///< Unknown = 不建几何列
};

const GeometryChoice kGeometryChoices[] = {
    {"点（Point）", core::WkbType::Point},
    {"线（LineString）", core::WkbType::LineString},
    {"面（Polygon）", core::WkbType::Polygon},
    {"多点（MultiPoint）", core::WkbType::MultiPoint},
    {"多线（MultiLineString）", core::WkbType::MultiLineString},
    {"多面（MultiPolygon）", core::WkbType::MultiPolygon},
    {"无几何（属性表）", core::WkbType::Unknown},
};

} // namespace

NewTableDialog::NewTableDialog(const DatabaseTable &target, QWidget *parent)
    : QDialog(parent)
    , mTarget(target)
{
    setWindowTitle(tr("新建表格 — %1").arg(target.sourceText()));
    setModal(true);
    resize(520, 460);

    auto *header = new QLabel(tr("数据源：%1").arg(target.sourceText()), this);
    header->setWordWrap(true);

    mNameEdit = new QLineEdit(this);
    mNameEdit->setObjectName(QStringLiteral("NewTableNameEdit"));
    mNameEdit->setPlaceholderText(tr("例如 roads"));

    mGeometryCombo = new QComboBox(this);
    mGeometryCombo->setObjectName(QStringLiteral("NewTableGeometryCombo"));
    for (const GeometryChoice &choice : kGeometryChoices)
        mGeometryCombo->addItem(tr(choice.label), int(choice.type));

    mSridSpin = new QSpinBox(this);
    mSridSpin->setObjectName(QStringLiteral("NewTableSridSpin"));
    mSridSpin->setRange(-1, 999999);
    mSridSpin->setValue(4326);
    mSridSpin->setSpecialValueText(tr("未指定"));

    mGeometryColumnEdit = new QLineEdit(QStringLiteral("geom"), this);
    mGeometryColumnEdit->setObjectName(QStringLiteral("NewTableGeometryColumnEdit"));

    auto *form = new QFormLayout;
    form->addRow(tr("表名"), mNameEdit);
    form->addRow(tr("几何类型"), mGeometryCombo);
    form->addRow(tr("SRID"), mSridSpin);
    form->addRow(tr("几何列名"), mGeometryColumnEdit);

    mFields = new QTableWidget(0, 2, this);
    mFields->setObjectName(QStringLiteral("NewTableFields"));
    mFields->setHorizontalHeaderLabels({tr("字段名"), tr("类型")});
    mFields->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    mFields->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    mFields->verticalHeader()->setVisible(false);
    mFields->setSelectionBehavior(QAbstractItemView::SelectRows);

    auto *addField = new QPushButton(tr("添加字段"), this);
    addField->setObjectName(QStringLiteral("AddFieldButton"));
    auto *removeField = new QPushButton(tr("删除字段"), this);
    removeField->setObjectName(QStringLiteral("RemoveFieldButton"));
    auto *fieldButtons = new QHBoxLayout;
    fieldButtons->addWidget(addField);
    fieldButtons->addWidget(removeField);
    fieldButtons->addStretch();

    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("NewTableStatusLabel"));
    mStatus->setWordWrap(true);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    mCreate = buttons->addButton(tr("创建"), QDialogButtonBox::AcceptRole);
    mCreate->setObjectName(QStringLiteral("CreateTableButton"));
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(mCreate, &QPushButton::clicked, this, &NewTableDialog::createTable);
    connect(addField, &QPushButton::clicked, this, [this] { addFieldRow(); });
    connect(removeField, &QPushButton::clicked, this, [this] {
        const int row = mFields->currentRow();
        if (row >= 0)
            mFields->removeRow(row);
    });

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(header);
    layout->addLayout(form);
    layout->addWidget(new QLabel(tr("属性字段："), this));
    layout->addWidget(mFields, 1);
    layout->addLayout(fieldButtons);
    layout->addWidget(mStatus);
    layout->addWidget(buttons);

    addFieldRow(QStringLiteral("name"), QStringLiteral("文本"));
}

void NewTableDialog::addFieldRow(const QString &name, const QString &type)
{
    const int row = mFields->rowCount();
    mFields->insertRow(row);
    mFields->setItem(row, 0, new QTableWidgetItem(name));

    auto *combo = new QComboBox(mFields);
    combo->setObjectName(QStringLiteral("FieldTypeCombo"));
    for (core::SqlFieldType candidate : {core::SqlFieldType::Text, core::SqlFieldType::Integer,
                                         core::SqlFieldType::Real, core::SqlFieldType::Boolean,
                                         core::SqlFieldType::Date}) {
        combo->addItem(core::sqlFieldTypeName(candidate), int(candidate));
    }
    core::SqlFieldType parsed = core::SqlFieldType::Text;
    if (core::sqlFieldTypeFromName(type, &parsed))
        combo->setCurrentIndex(int(parsed));
    mFields->setCellWidget(row, 1, combo);
}

QStringList NewTableDialog::fieldNames() const
{
    QStringList names;
    for (int row = 0; row < mFields->rowCount(); ++row) {
        QTableWidgetItem *item = mFields->item(row, 0);
        if (item && !item->text().trimmed().isEmpty())
            names.append(item->text().trimmed());
    }
    return names;
}

void NewTableDialog::createTable()
{
    core::TableDefinition definition;
    definition.schema = mTarget.schema;
    definition.name = mNameEdit->text().trimmed();
    const auto type = core::WkbType(mGeometryCombo->currentData().toInt());
    definition.spatial = type != core::WkbType::Unknown;
    if (definition.spatial) {
        definition.geometryType = type;
        definition.srid = mSridSpin->value();
        definition.geometryColumn = mGeometryColumnEdit->text().trimmed();
    }

    QStringList seen;
    for (int row = 0; row < mFields->rowCount(); ++row) {
        QTableWidgetItem *item = mFields->item(row, 0);
        const QString name = item ? item->text().trimmed() : QString();
        if (name.isEmpty())
            continue;
        if (seen.contains(name, Qt::CaseInsensitive)) {
            mError = tr("字段名重复：%1").arg(name);
            mStatus->setText(mError);
            return;
        }
        seen.append(name);
        core::TableFieldDefinition field;
        field.name = name;
        const auto *combo = qobject_cast<QComboBox *>(mFields->cellWidget(row, 1));
        field.type = combo ? core::SqlFieldType(combo->currentData().toInt())
                           : core::SqlFieldType::Text;
        definition.fields.append(field);
    }

    if (definition.name.isEmpty()) {
        mError = tr("请填写表名");
        mStatus->setText(mError);
        mNameEdit->setFocus();
        return;
    }
    if (definition.spatial && !seen.isEmpty()
        && seen.contains(definition.geometryColumn, Qt::CaseInsensitive)) {
        mError = tr("几何列名与属性字段重名：%1").arg(definition.geometryColumn);
        mStatus->setText(mError);
        return;
    }

    mCreate->setEnabled(false);
    QString error;
    const bool ok = core::createTable(dataSourceUri(mTarget), definition, &error);
    mCreate->setEnabled(true);

    if (!ok) {
        mError = error;
        mStatus->setText(tr("创建失败：%1").arg(error));
        return;
    }

    QMessageBox::information(
        this, tr("新建表格"),
        definition.spatial
            ? tr("已创建空间表「%1」（%2，SRID %3）。\n可以右键选择「导入到图层」查看它。")
                  .arg(definition.name, core::wkbTypeName(definition.geometryType))
                  .arg(definition.srid)
            : tr("已创建属性表「%1」。").arg(definition.name));
    emit schemaChanged();
    QDialog::accept();
}

} // namespace app
