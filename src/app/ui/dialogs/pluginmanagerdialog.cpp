// ============================================================================
// ui/dialogs/pluginmanagerdialog.cpp —— 插件管理器的实现
//
// 作用：把 PluginManager 的加载结果 + 用户的启停意愿渲染成一张表，并提供
//       「从 ZIP 安装」「卸载」「打开插件目录」三个操作。
// 思路：所有会改变磁盘/配置的动作都只写"下次启动生效"的状态——
//   · 启用/禁用 → QSettings plugins/disabled（插件 id 列表）
//   · 卸载       → QSettings plugins/pendingRemove（文件路径），下次启动前删除
//   这样既不会在运行期动已加载的 DLL，也让用户可预期。
// ============================================================================

#include "ui/dialogs/pluginmanagerdialog.h"

#include "plugin/pluginmanager.h"
#include "ui/icons.h"
#include "ui/theme.h"
#include "ui/thememanager.h"

#include <QtGui/qdesktopservices.h>
#include <QtCore/qdir.h>
#include <QtCore/qfileinfo.h>
#include <QtCore/qprocess.h>
#include <QtCore/qsettings.h>
#include <QtCore/qurl.h>
#include <QtGui/qcolor.h>
#include <QtGui/qicon.h>
#include <QtWidgets/qdialogbuttonbox.h>
#include <QtWidgets/qfiledialog.h>
#include <QtWidgets/qboxlayout.h>
#include <QtWidgets/qlabel.h>
#include <QtWidgets/qlineedit.h>
#include <QtWidgets/qlistwidget.h>
#include <QtWidgets/qmessagebox.h>
#include <QtWidgets/qpushbutton.h>
#include <QtWidgets/qsplitter.h>
#include <QtWidgets/qtextbrowser.h>

namespace app {

namespace {

QString enabledKey() { return QStringLiteral("plugins/disabled"); }

QStringList readDisabled()
{
    QSettings settings;
    return settings.value(enabledKey()).toStringList();
}

void writeDisabled(const QStringList &ids)
{
    QSettings settings;
    settings.setValue(enabledKey(), ids);
}

QString statusColorName(const Theme &theme, PluginManager::Status status)
{
    switch (status) {
    case PluginManager::Status::Loaded:
        return theme.green.name();
    case PluginManager::Status::Disabled:
        return theme.text2.name();
    default:
        return theme.yellow.name();
    }
}

} // namespace

PluginManagerDialog::PluginManagerDialog(QWidget *parent)
    : QDialog(parent)
    , m_disabledIds(readDisabled())
{
    setObjectName(QStringLiteral("PluginManagerDialog"));
    setWindowTitle(tr("插件"));
    resize(880, 540);
    buildUi();
    reloadList();
}

void PluginManagerDialog::buildUi()
{
    const Theme &theme = ThemeManager::instance().theme();

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(8);

    // ---- 搜索 ----
    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("搜索…"));
    m_search->setClearButtonEnabled(true);
    connect(m_search, &QLineEdit::textChanged, this, [this] { reloadList(); });
    root->addWidget(m_search);

    m_summary = new QLabel(this);
    m_summary->setTextInteractionFlags(Qt::TextSelectableByMouse);
    root->addWidget(m_summary);

    // ---- 三栏 ----
    auto *splitter = new QSplitter(Qt::Horizontal, this);

    m_categories = new QListWidget(splitter);
    m_categories->setObjectName(QStringLiteral("PluginCategories"));
    m_categories->setMaximumWidth(170);
    const QList<QPair<Category, QString>> categories = {
        {Category::All, tr("全部")},
        {Category::Installed, tr("已安装")},
        {Category::FromZip, tr("从 ZIP 文件安装")},
        {Category::Settings, tr("设置")},
    };
    for (const auto &entry : categories) {
        auto *item = new QListWidgetItem(entry.second, m_categories);
        item->setData(Qt::UserRole, static_cast<int>(entry.first));
        item->setIcon(makeIcon(entry.first == Category::Settings ? QStringLiteral("toolbox")
                                                                 : QStringLiteral("plugin"),
                               theme.text0, 16));
    }
    connect(m_categories, &QListWidget::currentRowChanged, this, [this](int row) {
        if (row < 0)
            return;
        const auto category = static_cast<Category>(
            m_categories->item(row)->data(Qt::UserRole).toInt());
        if (category == Category::FromZip) {
            installFromZip();
            // 安装只是"放进去"，列表要等下次启动才变，所以退回上一个分类
            m_categories->setCurrentRow(0);
            return;
        }
        showCategory(category);
    });

    m_plugins = new QListWidget(splitter);
    m_plugins->setObjectName(QStringLiteral("PluginList"));
    m_plugins->setAlternatingRowColors(true);
    connect(m_plugins, &QListWidget::currentItemChanged, this,
            [this](QListWidgetItem *current, QListWidgetItem *) { showDetail(current); });
    connect(m_plugins, &QListWidget::itemChanged, this, [this](QListWidgetItem *item) {
        const QString id = item->data(Qt::UserRole).toString();
        if (id.isEmpty())
            return;
        setPluginEnabled(id, item->checkState() == Qt::Checked);
    });

    m_detail = new QTextBrowser(splitter);
    m_detail->setObjectName(QStringLiteral("PluginDetail"));
    m_detail->setOpenExternalLinks(false);

    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 2);
    splitter->setStretchFactor(2, 3);
    root->addWidget(splitter, 1);

    // ---- 底部按钮 ----
    auto *bottom = new QHBoxLayout;
    m_uninstallButton = new QPushButton(tr("卸载插件"), this);
    connect(m_uninstallButton, &QPushButton::clicked, this, &PluginManagerDialog::uninstallCurrent);
    bottom->addWidget(m_uninstallButton);

    auto *openFolder = new QPushButton(tr("打开插件目录"), this);
    connect(openFolder, &QPushButton::clicked, this, &PluginManagerDialog::openPluginFolder);
    bottom->addWidget(openFolder);

    bottom->addStretch(1);

    auto *installButton = new QPushButton(tr("从 ZIP 安装…"), this);
    connect(installButton, &QPushButton::clicked, this, &PluginManagerDialog::installFromZip);
    bottom->addWidget(installButton);

    auto *helpButton = new QPushButton(tr("帮助"), this);
    connect(helpButton, &QPushButton::clicked, this, [this] {
        QMessageBox::information(
            this, tr("插件帮助"),
            tr("<p><b>插件放在哪里</b><br/>"
               "程序目录下的 plugins/ 里，每个插件是一个 DLL。</p>"
               "<p><b>为什么改动要重启</b><br/>"
               "插件加载后会向主程序注册命令与数据源，而 Qt 无法安全地卸载正在使用"
               "的 DLL。所以勾选/取消勾选、安装、卸载都只改变「下次启动」的状态，"
               "不会当场生效——这是有意为之，不是没实现。</p>"
               "<p><b>加载失败怎么办</b><br/>"
               "看列表里状态与说明：ABI 不匹配说明插件与主程序的 Qt 版本、"
               "编译器或 Debug/Release 配置不一致，需要用相同环境重新编译插件。</p>"));
    });
    bottom->addWidget(helpButton);

    auto *closeButton = new QPushButton(tr("关闭"), this);
    closeButton->setDefault(true);
    connect(closeButton, &QPushButton::clicked, this, &QDialog::accept);
    bottom->addWidget(closeButton);

    root->addLayout(bottom);
}

void PluginManagerDialog::showCategory(Category category)
{
    m_category = category;
    reloadList();

    if (category == Category::Settings) {
        m_plugins->hide();
        m_detail->setHtml(tr("<h3>设置</h3>"
                             "<p><b>插件目录</b><br/>%1</p>"
                             "<p>可以用环境变量 <code>OSM_WB_PLUGIN_PATH</code> 追加搜索目录"
                             "（分号分隔）。</p>"
                             "<p><b>启用状态</b><br/>保存在用户配置里（plugins/disabled）。"
                             "取消勾选后重启程序生效。</p>")
                                .arg(PluginManager::pluginsDirectory().toHtmlEscaped()));
        return;
    }
    m_plugins->show();
}

void PluginManagerDialog::reloadList()
{
    if (m_category == Category::Settings)
        return;

    const QString filter = m_search->text().trimmed();
    m_plugins->blockSignals(true);
    m_plugins->clear();

    const QVector<PluginManager::Entry> &entries = PluginManager::instance().entries();
    int shown = 0;
    for (const PluginManager::Entry &entry : entries) {
        // 「已安装」只列真正被识别为插件的（非插件 DLL / 加载失败的归「全部」）
        if (m_category == Category::Installed && entry.id.isEmpty())
            continue;
        if (!filter.isEmpty() && !entry.name.contains(filter, Qt::CaseInsensitive)
            && !entry.id.contains(filter, Qt::CaseInsensitive)
            && !QFileInfo(entry.file).fileName().contains(filter, Qt::CaseInsensitive)) {
            continue;
        }

        auto *item = new QListWidgetItem(m_plugins);
        item->setText(entry.name.isEmpty() ? QFileInfo(entry.file).fileName() : entry.name);
        item->setData(Qt::UserRole, entry.id);
        item->setData(Qt::UserRole + 1, entry.file);
        item->setToolTip(entry.file);

        if (!entry.id.isEmpty()) {
            item->setFlags(item->flags() | Qt::ItemIsUserCheckable);
            item->setCheckState(m_disabledIds.contains(entry.id) ? Qt::Unchecked : Qt::Checked);
        }

        const bool ok = entry.status == PluginManager::Status::Loaded;
        if (!ok && !entry.id.isEmpty()) {
            item->setForeground(QColor(ThemeManager::instance().theme().text2));
            item->setToolTip(entry.message);
        }
        ++shown;
    }

    m_plugins->blockSignals(false);

    const int loaded = PluginManager::instance().loadedCount();
    if (entries.isEmpty()) {
        m_summary->setText(tr("未发现插件。把插件 DLL 放到 plugins/ 下，或用「从 ZIP 安装…」。"));
    } else {
        m_summary->setText(tr("共发现 %1 个 DLL，其中 %2 个已加载；当前列表显示 %3 条。"
                              "勾选状态在重启后生效。")
                               .arg(entries.size())
                               .arg(loaded)
                               .arg(shown));
    }

    if (m_plugins->count() > 0)
        m_plugins->setCurrentRow(0);
    else
        m_detail->clear();
}

void PluginManagerDialog::showDetail(QListWidgetItem *item)
{
    if (!item) {
        m_detail->clear();
        m_uninstallButton->setEnabled(false);
        return;
    }

    const QString file = item->data(Qt::UserRole + 1).toString();
    m_uninstallButton->setEnabled(!file.isEmpty());

    const QVector<PluginManager::Entry> &entries = PluginManager::instance().entries();
    for (const PluginManager::Entry &entry : entries) {
        if (entry.file != file)
            continue;
        const Theme &theme = ThemeManager::instance().theme();
        m_detail->setHtml(
            tr("<h3>%1</h3>"
               "<p style='color:%2'><b>%3</b></p>"
               "<p><b>标识</b>：%4<br/>"
               "<b>版本</b>：%5<br/>"
               "<b>提供者</b>：%6<br/>"
               "<b>文件</b>：%7</p>"
               "<p><b>构建标识</b><br/>%8</p>"
               "<p><b>说明</b><br/>%9</p>")
                .arg(entry.name.isEmpty() ? QFileInfo(entry.file).fileName()
                                          : entry.name.toHtmlEscaped())
                .arg(statusColorName(theme, entry.status))
                .arg(PluginManager::statusText(entry.status))
                .arg(entry.id.toHtmlEscaped())
                .arg(entry.version.toHtmlEscaped())
                .arg(entry.vendor.isEmpty() ? QStringLiteral("—") : entry.vendor.toHtmlEscaped())
                .arg(entry.file.toHtmlEscaped())
                .arg(entry.buildKey.toString().toHtmlEscaped())
                .arg(entry.message.toHtmlEscaped()));
        return;
    }
}

void PluginManagerDialog::setPluginEnabled(const QString &id, bool enabled)
{
    if (enabled)
        m_disabledIds.removeAll(id);
    else if (!m_disabledIds.contains(id))
        m_disabledIds.append(id);
    writeDisabled(m_disabledIds);

    // 立刻把状态反馈到详情里，明确"下次启动生效"
    m_detail->setHtml(tr("<p>已%s插件 <b>%1</b>。</p>"
                         "<p>重启程序后生效。</p>")
                          .arg(id.toHtmlEscaped())
                          .arg(enabled ? tr("启用") : tr("禁用")));
}

void PluginManagerDialog::uninstallCurrent()
{
    QListWidgetItem *item = m_plugins->currentItem();
    if (!item)
        return;
    const QString id = item->data(Qt::UserRole).toString();
    const QString file = item->data(Qt::UserRole + 1).toString();
    if (file.isEmpty())
        return;

    if (QMessageBox::question(this, tr("卸载插件"),
                              tr("确定卸载「%1」吗？\n\n文件会在下次启动时删除。")
                                  .arg(item->text()))
        != QMessageBox::Yes) {
        return;
    }

    // 先禁用，避免下次启动在删除前又把它加载起来
    if (!id.isEmpty()) {
        if (!m_disabledIds.contains(id))
            m_disabledIds.append(id);
        writeDisabled(m_disabledIds);
    }

    QSettings settings;
    QStringList pending = settings.value(QStringLiteral("plugins/pendingRemove")).toStringList();
    if (!pending.contains(file))
        pending.append(file);
    settings.setValue(QStringLiteral("plugins/pendingRemove"), pending);

    item->setCheckState(Qt::Unchecked);
    item->setForeground(ThemeManager::instance().theme().text2);
    m_detail->setHtml(tr("<p>已标记卸载：<b>%1</b></p><p>重启程序后文件会被删除。</p>")
                          .arg(file.toHtmlEscaped()));
}

void PluginManagerDialog::installFromZip()
{
    const QString zip = QFileDialog::getOpenFileName(
        this, tr("选择插件压缩包"), QString(), tr("插件包 (*.zip)"));
    if (zip.isEmpty())
        return;

    const QString target = PluginManager::pluginsDirectory();
    if (!QDir().mkpath(target)) {
        QMessageBox::warning(this, tr("安装失败"),
                             tr("无法创建插件目录：%1").arg(target));
        return;
    }

    // Windows 10+ 自带 bsdtar，可以直接解 zip；失败再退到 PowerShell。
    QProcess tar;
    tar.start(QStringLiteral("tar"), {QStringLiteral("-xf"), zip, QStringLiteral("-C"), target});
    bool ok = tar.waitForFinished(60000) && tar.exitCode() == 0;

    if (!ok) {
        QProcess ps;
        ps.start(QStringLiteral("powershell"),
                 {QStringLiteral("-NoProfile"), QStringLiteral("-Command"),
                  QStringLiteral("Expand-Archive -LiteralPath '%1' -DestinationPath '%2' -Force")
                      .arg(zip, target)});
        ok = ps.waitForFinished(60000) && ps.exitCode() == 0;
    }

    if (!ok) {
        QMessageBox::warning(this, tr("安装失败"),
                             tr("解压失败。请确认压缩包内直接包含插件 DLL，"
                                "或手动解压到：\n%1").arg(target));
        return;
    }

    QMessageBox::information(
        this, tr("安装完成"),
        tr("插件已解压到：\n%1\n\n重启程序后会在列表中显示。").arg(target));
    reloadList();
}

void PluginManagerDialog::openPluginFolder()
{
    const QString dir = PluginManager::pluginsDirectory();
    QDir().mkpath(dir);
    QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
}

} // namespace app
