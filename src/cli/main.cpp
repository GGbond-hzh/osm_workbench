// ============================================================================
// main.cpp（CLI）—— 命令行程序 osm_cli 的入口
// 所属：src/cli（osm_cli 可执行目标）
//
// 作用：解析命令行参数（-o 写 .osmx、--json 写 JSON、--stats 打印统计）；
//       读取 .osm/.pbf（经解析器）或 .osmx（经读取器）；QSaveFile 原子写产物；
//       打印元素计数、标签分布 Top20、处理耗时与峰值内存；退出码 0/1/2。
// 思路：Windows 下先 SetConsoleOutputCP(CP_UTF8) 防中文乱码；计时在解析/
//       读取结束后立即取样（写文件不计入"处理耗时"）；统计复用 osm_core。
// 调用：程序启动入口；与 GUI 共用 osm_core，也是回归测试与性能压测载体。
// ============================================================================

#include "io/osmbinaryreader.h"
#include "io/osmbinarywriter.h"
#include "io/osmjsonexporter.h"
#include "model/osmdata.h"
#include "parser/osmparser.h"
#include "stats/osmstats.h"

#include <QCommandLineParser>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTextStream>

#ifdef Q_OS_WIN
#include <windows.h> // 必须先于 psapi.h（后者依赖 WINAPI/BOOL 定义）
#include <psapi.h>
#endif

using QL1S = QLatin1String;

static qint64 peakMemoryBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}

static void printStats(QTextStream &out, const osm::OsmStats &stats, qint64 elapsedMs)
{
    out << "节点数: " << stats.nodeCount << '\n'
        << "路径数: " << stats.wayCount << '\n'
        << "关系数: " << stats.relationCount << '\n'
        << "标签分布 (Top 20):\n";
    for (int i = 0; i < stats.tagKeyCounts.size() && i < 20; ++i)
        out << "  " << stats.tagKeyCounts[i].key << ": " << stats.tagKeyCounts[i].count << '\n';
    out << "处理耗时: " << elapsedMs << " ms\n";
    const qint64 peak = peakMemoryBytes();
    if (peak >= 0)
        out << "峰值内存: " << QString::number(peak / 1048576.0, 'f', 2) << " MB\n";
    else
        out << "峰值内存: 不可用\n";
}

int main(int argc, char *argv[])
{
#ifdef Q_OS_WIN
    // 将控制台输入/输出代码页设为 UTF-8，避免中文在默认 GBK 控制台下显示为乱码
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
#endif
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName(QStringLiteral("osm_cli"));
    QCoreApplication::setApplicationVersion(QStringLiteral("0.1.0"));

    QCommandLineParser parser;
    parser.setApplicationDescription(QStringLiteral("OSM 数据解析命令行工具"));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(QStringLiteral("input"),
                                 QStringLiteral("输入文件（.osm XML 或 .osmx 中间格式）"));
    const QCommandLineOption outputOpt({QStringLiteral("o"), QStringLiteral("output")},
                                       QStringLiteral("输出 .osmx 中间格式文件"), QStringLiteral("file"));
    const QCommandLineOption jsonOpt(QStringLiteral("json"),
                                     QStringLiteral("同时导出 JSON 调试文件"), QStringLiteral("file"));
    const QCommandLineOption statsOpt(QStringLiteral("stats"),
                                      QStringLiteral("打印统计信息（节点/路径/关系数、标签分布、耗时、峰值内存）"));
    parser.addOption(outputOpt);
    parser.addOption(jsonOpt);
    parser.addOption(statsOpt);
    parser.process(app);

    const QStringList args = parser.positionalArguments();
    if (args.size() != 1) {
        QTextStream(stderr) << parser.helpText();
        return 2;
    }

    const QString inputPath = args.first();
    QFile in(inputPath);
    if (!in.open(QIODevice::ReadOnly)) {
        QTextStream(stderr) << "无法打开输入文件: " << inputPath << '\n';
        return 1;
    }

    osm::OsmData data;
    QString error;
    QElapsedTimer timer;
    timer.start();

    if (QFileInfo(inputPath).suffix().compare(QL1S("osmx"), Qt::CaseInsensitive) == 0) {
        osm::io::OsmBinaryReader reader;
        if (!reader.read(in, data, &error)) {
            QTextStream(stderr) << "读取中间格式失败: " << error << '\n';
            return 1;
        }
    } else {
        auto osmParser = osm::OsmParser::createForPath(inputPath);
        if (!osmParser) {
            // [改动] 修改：提示文案支持 .pbf 二进制格式
            QTextStream(stderr) << "不支持的文件格式: " << inputPath << "（支持 .osm、.pbf 与 .osmx）\n";
            return 1;
        }
        if (!osmParser->parse(in, data, &error)) {
            QTextStream(stderr) << "解析失败: " << error << '\n';
            return 1;
        }
        // 解析器只拿到 QIODevice，不知道文件从哪来，源路径得由调用方回填；
        // 不回填的话导出的 .osmx / JSON 里 source_file 恒为空串。
        // （GUI 导出侧同样在 ExportWorker 里回填，两边保持一致）
        data.sourceFile = inputPath;
    }
    const qint64 elapsed = timer.elapsed();

    if (parser.isSet(outputOpt)) {
        QSaveFile outFile(parser.value(outputOpt));
        if (!outFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入输出文件: " << parser.value(outputOpt) << '\n';
            return 1;
        }
        osm::io::OsmBinaryWriter writer;
        if (!writer.write(outFile, data, &error)) {
            QTextStream(stderr) << "写入失败: " << error << '\n';
            return 1;
        }
        outFile.commit();
    }

    if (parser.isSet(jsonOpt)) {
        QSaveFile jsonFile(parser.value(jsonOpt));
        if (!jsonFile.open(QIODevice::WriteOnly)) {
            QTextStream(stderr) << "无法写入 JSON 文件: " << parser.value(jsonOpt) << '\n';
            return 1;
        }
        osm::io::OsmJsonExporter jsonExporter;
        if (!jsonExporter.write(jsonFile, data, &error)) {
            QTextStream(stderr) << "JSON 导出失败: " << error << '\n';
            return 1;
        }
        jsonFile.commit();
    }

    if (parser.isSet(statsOpt)) {
        QTextStream out(stdout);
        printStats(out, osm::computeStats(data), elapsed);
    }
    return 0;
}
