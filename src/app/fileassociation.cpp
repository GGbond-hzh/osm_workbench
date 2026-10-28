// ============================================================================
// fileassociation.cpp —— Windows 用户级文件关联（HKCU\Software\Classes）
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：见头文件。这里只做三件事——拼命令串、写注册表、通知 Shell。
// 思路：
//   · 注册表值名用 QSettings 的 "Default" 表示「未命名默认值」，写入路径用
//     '/' 分隔（QSettings 在 Windows 原生格式下自动换成 '\'）。
//   · 每次写完全量比对一次，避免「写成功了但写错位置」这类静默失败。
//   · SHChangeNotify(SHCNE_ASSOCCHANGED) 让资源管理器立刻刷新图标与关联，
//     否则用户要注销/重启才看到效果。
//   · 撤销前先确认 .osmwp 当前确实指向我们的 ProgID：用户可能后来把它关联到
//     别的程序，那种情况下不该动人家的设置。
// ============================================================================

#include "fileassociation.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QSettings>
#include <QStringList>

#ifdef Q_OS_WIN
#include <windows.h>
#include <shlobj.h>
#endif

namespace app {

namespace {

constexpr char kProgId[] = "OSMWorkbench.Project";
constexpr char kExtensionKey[] = ".osmwp";
constexpr char kContentType[] = "application/x-osm-workbench-project";
constexpr char kTypeName[] = "OSM Workbench 工程文件";

QSettings classesDb()
{
    // NativeFormat + HKEY_CURRENT_USER 前缀 = 用户级关联，无需管理员
    return QSettings(QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes"),
                     QSettings::NativeFormat);
}

#ifdef Q_OS_WIN
// 注册表里的命令行里路径要写成 Windows 形式（反斜杠），带引号以容纳空格
QString nativeExecutablePath()
{
    return QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
}

// exe 文件名（不含目录），用于「打开方式」列表里的 Applications\<exe> 键
QString executableFileName()
{
    return QFileInfo(QCoreApplication::applicationFilePath()).fileName();
}

void notifyShell()
{
    // 通知外壳「关联变了」，否则资源管理器要等下一次登录才刷新图标与双击行为。
    // 该 API 返回 void，失败也无从判断——它只影响图标刷新的早晚，不影响关联本身。
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}
#endif

} // namespace

QString projectProgId()
{
    return QString::fromLatin1(kProgId);
}

QString projectOpenCommand()
{
    // 与资源管理器约定的形式完全一致：程序路径 "空格" 目标文件
    return QStringLiteral("\"%1\" \"%2\"")
        .arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()),
             QStringLiteral("%1"));
}

bool isProjectAssociationRegistered()
{
#ifdef Q_OS_WIN
    QSettings classes = classesDb();
    const QString extension = classes.value(QStringLiteral(".osmwp/Default")).toString();
    const QString command =
        classes.value(QStringLiteral("OSMWorkbench.Project/shell/open/command/Default")).toString();
    return extension == projectProgId() && command == projectOpenCommand();
#else
    return false;
#endif
}

bool registerProjectAssociation(QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
#ifdef Q_OS_WIN
    QSettings classes = classesDb();
    const QString command = projectOpenCommand();
    const QString exe = nativeExecutablePath();

    // 扩展名 → ProgID（系统据此判断该文件由谁打开）
    classes.setValue(QStringLiteral(".osmwp/Default"), projectProgId());
    classes.setValue(QStringLiteral(".osmwp/Content Type"), QString::fromLatin1(kContentType));
    classes.setValue(QStringLiteral(".osmwp/PerceivedType"), QStringLiteral("document"));
    classes.setValue(QStringLiteral(".osmwp/OpenWithProgids/OSMWorkbench.Project"), QString());
    // ProgID 本体：类型名、图标（取 exe 内嵌图标 0 号）、打开命令
    classes.setValue(QStringLiteral("OSMWorkbench.Project/Default"), QString::fromLatin1(kTypeName));
    classes.setValue(QStringLiteral("OSMWorkbench.Project/DefaultIcon/Default"),
                     QStringLiteral("%1,0").arg(exe));
    classes.setValue(QStringLiteral("OSMWorkbench.Project/shell/open/command/Default"), command);
    // 「打开方式」列表里也能看到本程序（Applications\<exe>\SupportedTypes）
    const QString applications = QStringLiteral("Applications/%1").arg(executableFileName());
    classes.setValue(applications + QStringLiteral("/shell/open/command/Default"), command);
    classes.setValue(applications + QStringLiteral("/SupportedTypes/.osmwp"), QString());
    classes.sync();

    if (classes.status() != QSettings::NoError)
        return fail(QStringLiteral("写入注册表失败（HKEY_CURRENT_USER\\Software\\Classes）。"));

    // 全量回读校验：写成功但内容不对（被策略覆盖等）要如实报错
    if (!isProjectAssociationRegistered())
        return fail(QStringLiteral("关联已写入，但回读校验不一致：%1\n可能是安全软件阻止了注册表修改。")
                        .arg(classes.fileName()));

    notifyShell();   // 失败也不必报错：不影响关联本身，只是外壳要晚一点刷新
    if (error)
        error->clear();
    return true;
#else
    Q_UNUSED(error)
    return fail(QStringLiteral("文件关联目前只支持 Windows。"));
#endif
}

bool unregisterProjectAssociation(QString *error)
{
    const auto fail = [error](const QString &message) {
        if (error)
            *error = message;
        return false;
    };
#ifdef Q_OS_WIN
    QSettings classes = classesDb();
    // 只有扩展名确实指向我们的 ProgID 时才动它
    if (classes.value(QStringLiteral(".osmwp/Default")).toString() != projectProgId())
        return fail(QStringLiteral("当前 .osmwp 已关联到其他程序，未做修改。"));
    classes.remove(QStringLiteral(".osmwp"));
    classes.remove(QStringLiteral("OSMWorkbench.Project"));
    classes.remove(QStringLiteral("Applications/%1")
                       .arg(executableFileName()));
    classes.sync();
    notifyShell();
    if (error)
        error->clear();
    return true;
#else
    Q_UNUSED(error)
    return fail(QStringLiteral("文件关联目前只支持 Windows。"));
#endif
}

} // namespace app
