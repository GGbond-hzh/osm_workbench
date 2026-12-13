// ============================================================================
// usermanualdialog.cpp —— 用户手册查看器实现
// 所属：src/app/ui/dialogs（osm_workbench 可执行目标）
//
// 作用：装配目录/正文/搜索三部分，并实现跨章节查找。
// 思路：每章单独 setMarkdown，QTextBrowser 自带查找与高亮；跨章搜索按章节
//       顺序扫描并在命中后切换目录项。反向查找在刚切换的章节里先把光标放到
//       文末，否则从文首向后找永远找不到。
// 调用：MainWindow::actShowManual()。
// ============================================================================

#include "ui/dialogs/usermanualdialog.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSplitter>
#include <QTextBrowser>
#include <QTextCursor>
#include <QTextDocument>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

namespace app {

UserManualDialog::UserManualDialog(QWidget *parent)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("UserManualDialog"));
    setWindowTitle(tr("使用说明 — OSM Workbench"));
    setAttribute(Qt::WA_DeleteOnClose);
    setMinimumSize(860, 560);
    resize(1020, 700);
    buildUi();

    m_chapters = UserManual::chapters();
    for (int i = 0; i < m_chapters.size(); ++i) {
        auto *item = new QTreeWidgetItem(m_toc, QStringList{ m_chapters.at(i).title });
        item->setData(0, Qt::UserRole, i);
        item->setToolTip(0, m_chapters.at(i).title);
    }
    if (!m_chapters.isEmpty()) {
        m_toc->setCurrentItem(m_toc->topLevelItem(0));
        loadChapter(0);
    }
}

void UserManualDialog::buildUi()
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(8);

    auto *searchRow = new QHBoxLayout;
    auto *searchLabel = new QLabel(tr("搜索手册："), this);
    m_search = new QLineEdit(this);
    m_search->setObjectName(QStringLiteral("ManualSearch"));
    m_search->setPlaceholderText(tr("输入关键字后按回车，例如“导出”“快捷键”“GCJ02”"));
    m_search->setClearButtonEnabled(true);
    auto *previous = new QPushButton(tr("上一处"), this);
    previous->setObjectName(QStringLiteral("ManualFindPrevious"));
    auto *next = new QPushButton(tr("下一处"), this);
    next->setObjectName(QStringLiteral("ManualFindNext"));
    m_searchState = new QLabel(this);
    m_searchState->setObjectName(QStringLiteral("ManualSearchState"));
    m_searchState->setMinimumWidth(130);
    searchRow->addWidget(searchLabel);
    searchRow->addWidget(m_search, 1);
    searchRow->addWidget(previous);
    searchRow->addWidget(next);
    searchRow->addWidget(m_searchState);
    layout->addLayout(searchRow);

    auto *splitter = new QSplitter(Qt::Horizontal, this);
    m_toc = new QTreeWidget(splitter);
    m_toc->setObjectName(QStringLiteral("ManualToc"));
    m_toc->setHeaderHidden(true);
    m_toc->setMinimumWidth(210);
    m_toc->setMaximumWidth(330);
    m_toc->setRootIsDecorated(false);
    m_view = new QTextBrowser(splitter);
    m_view->setObjectName(QStringLiteral("ManualView"));
    m_view->setOpenExternalLinks(true);
    m_view->setMinimumWidth(520);
    splitter->addWidget(m_toc);
    splitter->addWidget(m_view);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    layout->addWidget(splitter, 1);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    if (auto *close = buttons->button(QDialogButtonBox::Close))
        close->setText(tr("关闭"));
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::close);
    connect(m_toc, &QTreeWidget::currentItemChanged, this,
            [this](QTreeWidgetItem *current, QTreeWidgetItem *) {
                if (current)
                    loadChapter(current->data(0, Qt::UserRole).toInt());
            });
    connect(m_search, &QLineEdit::returnPressed, this, [this] { search(true); });
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) {
        if (text.trimmed().isEmpty())
            m_searchState->clear();
    });
    connect(next, &QPushButton::clicked, this, [this] { search(true); });
    connect(previous, &QPushButton::clicked, this, [this] { search(false); });
}

void UserManualDialog::loadChapter(int index)
{
    if (index < 0 || index >= m_chapters.size())
        return;
    m_current = index;
    m_freshChapter = true;
    // 图片用相对路径 images/…，基准 URL 指向资源目录
    m_view->document()->setBaseUrl(QUrl(QStringLiteral("qrc:/docs/")));
    m_view->setMarkdown(m_chapters.at(index).markdown);
    m_view->verticalScrollBar()->setValue(0);

    if (m_toc->currentItem() != m_toc->topLevelItem(index))
        m_toc->setCurrentItem(m_toc->topLevelItem(index));
}

bool UserManualDialog::findInCurrent(const QString &query, bool forward)
{
    if (m_freshChapter && !forward)
        m_view->moveCursor(QTextCursor::End);
    const QTextDocument::FindFlags flags = forward ? QTextDocument::FindFlags()
                                                   : QTextDocument::FindBackward;
    const bool found = m_view->find(query, flags);
    m_freshChapter = false;
    return found;
}

void UserManualDialog::search(bool forward)
{
    const QString query = m_search->text().trimmed();
    if (query.isEmpty() || m_chapters.isEmpty()) {
        m_searchState->setText(tr("请输入关键字"));
        return;
    }

    if (query != m_lastQuery) {
        m_lastQuery = query;
        // 新关键字从当前章开头找，避免沿用上一处的光标位置
        loadChapter(m_current < 0 ? 0 : m_current);
    }

    if (findInCurrent(query, forward)) {
        m_searchState->setText(tr("第 %1 章").arg(m_current + 1));
        return;
    }

    for (int step = 1; step <= m_chapters.size(); ++step) {
        const int delta = forward ? step : -step;
        const int index = ((m_current + delta) % m_chapters.size()
                           + m_chapters.size()) % m_chapters.size();
        if (index == m_current)
            continue;
        loadChapter(index);
        if (findInCurrent(query, forward)) {
            m_search->setFocus();
            m_searchState->setText(tr("第 %1 章").arg(index + 1));
            return;
        }
    }

    m_searchState->setText(tr("未找到"));
}

} // namespace app
