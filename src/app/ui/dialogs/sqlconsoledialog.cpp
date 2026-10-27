#include "ui/dialogs/sqlconsoledialog.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QFontDatabase>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QTableWidget>
#include <QVBoxLayout>

#include <utility>

namespace app {

SqlConsoleDialog::SqlConsoleDialog(const DatabaseTable &target, QWidget *parent)
    : QDialog(parent)
    , mTarget(target)
{
    setWindowTitle(tr("执行 SQL — %1").arg(target.sourceText()));
    setModal(true);
    resize(760, 520);

    auto *header = new QLabel(tr("数据源：%1\n支持多条语句（用分号分隔）；查询结果最多显示 %2 行。")
                                  .arg(target.sourceText())
                                  .arg(core::kMaxSqlRows),
                              this);
    header->setWordWrap(true);

    mEditor = new QPlainTextEdit(this);
    mEditor->setObjectName(QStringLiteral("SqlEditor"));
    mEditor->setPlaceholderText(QStringLiteral("SELECT * FROM \"%1\" LIMIT 100;")
                                    .arg(target.name));
    mEditor->setTabChangesFocus(false);
    QFont mono = QFontDatabase::systemFont(QFontDatabase::FixedFont);
    mono.setPointSizeF(qMax(8.0, mono.pointSizeF()));
    mEditor->setFont(mono);
    mEditor->setMinimumHeight(120);

    mRun = new QPushButton(tr("执行"), this);
    mRun->setObjectName(QStringLiteral("RunSqlButton"));
    mRun->setDefault(true);
    auto *clear = new QPushButton(tr("清空"), this);
    clear->setObjectName(QStringLiteral("ClearSqlButton"));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(mRun, &QPushButton::clicked, this, [this] { runScript(); });
    connect(clear, &QPushButton::clicked, this, [this] {
        mEditor->clear();
        mResults->clear();
        mResults->setRowCount(0);
        mResults->setColumnCount(0);
        updateStatus(QString(), false);
    });

    auto *actions = new QHBoxLayout;
    actions->addWidget(mRun);
    actions->addWidget(clear);
    actions->addStretch();
    actions->addWidget(buttons);

    mResults = new QTableWidget(this);
    mResults->setObjectName(QStringLiteral("SqlResultTable"));
    mResults->setEditTriggers(QAbstractItemView::NoEditTriggers);
    mResults->setSelectionMode(QAbstractItemView::ExtendedSelection);
    mResults->setAlternatingRowColors(true);
    mResults->horizontalHeader()->setStretchLastSection(true);
    mResults->verticalHeader()->setVisible(false);

    mStatus = new QLabel(this);
    mStatus->setObjectName(QStringLiteral("SqlStatusLabel"));
    mStatus->setWordWrap(true);

    auto *layout = new QVBoxLayout(this);
    layout->addWidget(header);
    layout->addWidget(mEditor);
    layout->addLayout(actions);
    layout->addWidget(mStatus);
    layout->addWidget(mResults, 1);
}

void SqlConsoleDialog::updateStatus(const QString &text, bool error)
{
    mStatus->setText(text);
    mStatus->setStyleSheet(error ? QStringLiteral("color:#c0392b") : QString());
}

bool SqlConsoleDialog::runScript()
{
    const QString script = mEditor->toPlainText();
    if (script.trimmed().isEmpty()) {
        updateStatus(tr("请输入要执行的 SQL"), true);
        return false;
    }

    QString error;
    const auto session = core::SqlSession::open(dataSourceUri(mTarget), &error);
    if (!session) {
        updateStatus(error, true);
        return false;
    }

    const QApplication *app = qApp;
    if (app)
        QApplication::setOverrideCursor(Qt::WaitCursor);
    QVector<core::SqlResultSet> results;
    const bool ok = core::executeScript(*session, script, &results, &error);
    if (app)
        QApplication::restoreOverrideCursor();
    session->close();
    if (!ok) {
        updateStatus(error, true);
        mResults->clear();
        mResults->setRowCount(0);
        mResults->setColumnCount(0);
        return false;
    }

    showResults(results);
    bool mutated = false;
    for (const core::SqlResultSet &result : std::as_const(results))
        if (!result.isQuery())
            mutated = true;
    if (mutated)
        emit schemaChanged();
    return true;
}

void SqlConsoleDialog::showResults(const QVector<core::SqlResultSet> &results)
{
    const core::SqlResultSet *query = nullptr;
    for (const core::SqlResultSet &result : results)
        if (result.isQuery())
            query = &result;

    if (!query) {
        qint64 affected = 0;
        for (const core::SqlResultSet &result : std::as_const(results))
            if (result.affectedRows > 0)
                affected += result.affectedRows;
        updateStatus(tr("执行成功：共 %1 条语句，影响 %2 行。")
                         .arg(results.size()).arg(affected), false);
        mResults->clear();
        mResults->setRowCount(0);
        mResults->setColumnCount(0);
        return;
    }

    mResults->clear();
    mResults->setColumnCount(query->columns.size());
    mResults->setHorizontalHeaderLabels(query->columns);
    mResults->setRowCount(query->rows.size());
    for (int row = 0; row < query->rows.size(); ++row) {
        const QVector<QVariant> &values = query->rows.at(row);
        for (int column = 0; column < values.size(); ++column) {
            const QVariant &value = values.at(column);
            const QString text = value.isNull() ? QStringLiteral("NULL") : value.toString();
            auto *item = new QTableWidgetItem(text);
            if (value.isNull())
                item->setForeground(QColor(0x88, 0x88, 0x88));
            mResults->setItem(row, column, item);
        }
    }
    mResults->resizeColumnsToContents();

    QString status = tr("查询返回 %1 行").arg(query->rows.size());
    if (query->truncated)
        status += tr("（结果超过 %1 行，已截断）").arg(core::kMaxSqlRows);
    if (results.size() > 1)
        status += tr("；共执行 %1 条语句").arg(results.size());
    updateStatus(status, false);
}

} // namespace app
