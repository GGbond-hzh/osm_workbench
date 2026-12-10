// ============================================================================
// tst_searchbar.cpp —— 画布查找栏控件的单元测试
//
// 作用：守住控件的对外契约——回车发查询、翻页发 ±1、计数与提示怎么显示、
//       Esc/× 收起时通知外部、始终贴在宿主右上角。
//       结果集不在这里：控件不持有命中，主窗口才有，所以测试也只验「发信号」。
// ============================================================================

#include "ui/widgets/searchbar.h"

#include <QCoreApplication>
#include <QLabel>
#include <QLineEdit>
#include <QSignalSpy>
#include <QToolButton>
#include <QWidget>
#include <QtTest>

using app::SearchBar;

class TestSearchBar : public QObject {
    Q_OBJECT
private slots:
    void init();
    void cleanup();

    void startsHidden();
    void showBarFocusesAndSelectsInput();
    void returnKeyRequestsSearch();
    void goButtonRequestsSearch();
    void navigationButtonsEmitDelta();
    void resultInfoShowsCounterAndEnablesNavigation();
    void singleResultDisablesNavigation();
    void messageDisablesNavigation();
    void escapeDismissesAndNotifies();
    void closeButtonDismisses();
    void followsHostResizeTopRight();

private:
    QWidget *m_host = nullptr;
    SearchBar *m_bar = nullptr;
    QLineEdit *m_input = nullptr;
    QLabel *m_status = nullptr;
    QToolButton *m_prev = nullptr;
    QToolButton *m_next = nullptr;
};

void TestSearchBar::init()
{
    m_host = new QWidget;
    m_host->resize(800, 600);
    m_bar = new SearchBar(m_host);
    m_input = m_bar->findChild<QLineEdit *>(QStringLiteral("FindInput"));
    m_status = m_bar->findChild<QLabel *>(QStringLiteral("FindStatus"));
    m_prev = m_bar->findChild<QToolButton *>(QStringLiteral("FindPrev"));
    m_next = m_bar->findChild<QToolButton *>(QStringLiteral("FindNext"));
    QVERIFY(m_input && m_status && m_prev && m_next);
    m_host->show();
}

void TestSearchBar::cleanup()
{
    delete m_host;
    m_host = nullptr;
    m_bar = nullptr;
}

void TestSearchBar::startsHidden()
{
    QVERIFY(!m_bar->isVisible());
}

void TestSearchBar::showBarFocusesAndSelectsInput()
{
    m_input->setText(QStringLiteral("人民路"));
    m_bar->showBar();
    QVERIFY(m_bar->isVisible());
    QCOMPARE(m_bar->query(), QStringLiteral("人民路"));
    // 再次 Ctrl+F：把已有内容全选，直接打字就是替换
    QCOMPARE(m_input->selectedText(), QStringLiteral("人民路"));
}

void TestSearchBar::returnKeyRequestsSearch()
{
    QSignalSpy spy(m_bar, &SearchBar::searchRequested);
    m_bar->showBar();
    QTest::keyClicks(m_input, QStringLiteral("main"));
    QTest::keyClick(m_input, Qt::Key_Return);
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().at(0).toString(), QStringLiteral("main"));
}

void TestSearchBar::goButtonRequestsSearch()
{
    // 需求原话是「输入名称点击查找」，所以按钮必须真的能发起检索，
    // 并且与回车走同一个信号（规则只有一份）。
    auto *go = m_bar->findChild<QToolButton *>(QStringLiteral("FindGo"));
    QVERIFY(go);
    QSignalSpy spy(m_bar, &SearchBar::searchRequested);
    m_bar->showBar();
    m_input->setText(QStringLiteral("place"));
    go->click();
    QCOMPARE(spy.count(), 1);
    QCOMPARE(spy.first().at(0).toString(), QStringLiteral("place"));

    // 空查询也照样发：清空、提示这类决定归主窗口，控件不自己吞掉。
    m_input->clear();
    go->click();
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(1).at(0).toString(), QString());
}

void TestSearchBar::navigationButtonsEmitDelta()
{
    QSignalSpy spy(m_bar, &SearchBar::navigateRequested);
    m_bar->showBar();
    m_bar->setResultInfo(0, 3);
    m_next->click();
    m_prev->click();
    QCOMPARE(spy.count(), 2);
    QCOMPARE(spy.at(0).at(0).toInt(), 1);
    QCOMPARE(spy.at(1).at(0).toInt(), -1);
}

void TestSearchBar::resultInfoShowsCounterAndEnablesNavigation()
{
    m_bar->setResultInfo(1, 5);
    QCOMPARE(m_status->text(), QStringLiteral("2/5"));
    QVERIFY(m_prev->isEnabled());
    QVERIFY(m_next->isEnabled());

    // 下标越界时按夹紧显示，不显示 6/5 这种
    m_bar->setResultInfo(9, 5);
    QCOMPARE(m_status->text(), QStringLiteral("5/5"));

    // 附带说明（命中上限）与计数同一行
    m_bar->setResultInfo(0, 5, QStringLiteral("仅前 5 条"));
    QVERIFY(m_status->text().contains(QStringLiteral("1/5")));
    QVERIFY(m_status->text().contains(QStringLiteral("仅前 5 条")));
}

void TestSearchBar::singleResultDisablesNavigation()
{
    m_bar->setResultInfo(0, 1);
    QCOMPARE(m_status->text(), QStringLiteral("1/1"));
    QVERIFY(!m_prev->isEnabled());
    QVERIFY(!m_next->isEnabled());
}

void TestSearchBar::messageDisablesNavigation()
{
    m_bar->setResultInfo(0, 4);
    QVERIFY(m_next->isEnabled());

    m_bar->setMessage(QStringLiteral("未找到「x」"));
    QCOMPARE(m_status->text(), QStringLiteral("未找到「x」"));
    QVERIFY(!m_prev->isEnabled());
    QVERIFY(!m_next->isEnabled());
}

void TestSearchBar::escapeDismissesAndNotifies()
{
    QSignalSpy closed(m_bar, &SearchBar::closed);
    m_bar->showBar();
    // Esc 落在输入框上也要生效：输入框自己不处理 Esc，靠事件过滤器收口
    QTest::keyClick(m_input, Qt::Key_Escape);
    QVERIFY(!m_bar->isVisible());
    QCOMPARE(closed.count(), 1);
}

void TestSearchBar::closeButtonDismisses()
{
    auto *close = m_bar->findChild<QToolButton *>(QStringLiteral("FindClose"));
    QVERIFY(close);
    QSignalSpy closed(m_bar, &SearchBar::closed);
    m_bar->showBar();
    close->click();
    QVERIFY(!m_bar->isVisible());
    QCOMPARE(closed.count(), 1);
}

void TestSearchBar::followsHostResizeTopRight()
{
    m_bar->showBar();
    m_bar->setResultInfo(0, 2);
    QCoreApplication::processEvents();

    auto expectedX = [this] { return m_host->width() - m_bar->width() - 16; };
    QCOMPARE(m_bar->x(), expectedX());
    QCOMPARE(m_bar->y(), 16);

    m_host->resize(520, 400);
    QCoreApplication::processEvents();
    QCOMPARE(m_bar->x(), expectedX());
    QCOMPARE(m_bar->y(), 16);
    QVERIFY2(m_bar->x() > 0, "宿主变小后查找栏不能被挤到左边界之外");
}

QTEST_MAIN(TestSearchBar)

#include "tst_searchbar.moc"
