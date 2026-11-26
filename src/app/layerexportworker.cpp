// ============================================================================
// layerexportworker.cpp —— 内存图层导出实现
//
// 支持 .csv（节点点表）、.osmx（项目中间格式）与 .json（调试导出）。
// CSV 的列跟着目标坐标系走：经纬度坐标系写「节点ID,经度,纬度」，EPSG:3857
// 写「节点ID,E,N」——数值就是图层里的目标坐标，不再附带源坐标与偏移
// （那是「转换报告」，图层导出只负责把图层本身存下来）。
// ============================================================================

#include "layerexportworker.h"

#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"

#include <QElapsedTimer>
#include <QFileInfo>
#include <QSaveFile>
#include <QVector>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <limits>

#ifdef Q_OS_WIN
#include <windows.h> // 必须先于 psapi.h（后者依赖 WINAPI/BOOL 定义）
#include <psapi.h>
#endif

namespace {

qint64 peakWorkingSetBytes()
{
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc)))
        return static_cast<qint64>(pmc.PeakWorkingSetSize);
#endif
    return -1;
}

} // namespace

LayerExportWorker::LayerExportWorker(QObject *parent)
    : QObject(parent)
{
}

void LayerExportWorker::setData(const std::shared_ptr<const osm::OsmData> &data)
{
    m_data = data;
}

void LayerExportWorker::setCrsText(const QString &crsText)
{
    m_crsText = crsText;
}

void LayerExportWorker::setProjected(bool projected)
{
    m_projected = projected;
}

void LayerExportWorker::setOutputFile(const QString &path)
{
    m_outputPath = path;
}

void LayerExportWorker::setProtectedPath(const QString &path)
{
    m_protectedPath = path;
}

void LayerExportWorker::cancel()
{
    m_cancel.store(true);
}

void LayerExportWorker::run()
{
    QElapsedTimer timer;
    timer.start();
    const auto fail = [this](const QString &message) {
        emit failed(m_cancel.load() ? tr("导出已取消") : message);
    };

    if (!m_data) {
        fail(tr("该图层没有可导出的数据；请先重新执行一次重投影。"));
        return;
    }
    if (m_outputPath.isEmpty()) {
        fail(tr("未指定输出文件。"));
        return;
    }
    const QFileInfo output(m_outputPath);
    if (!m_protectedPath.isEmpty() && output.exists()
        && QFileInfo(m_protectedPath).canonicalFilePath() == output.canonicalFilePath()) {
        fail(tr("不能覆盖源文件，请选择其他输出文件名。"));
        return;
    }
    const QString suffix = output.suffix().toLower();
    if (suffix != QLatin1String("csv") && suffix != QLatin1String("osmx")
        && suffix != QLatin1String("json")) {
        fail(tr("不支持的导出格式（支持 .csv、.osmx 与 .json）"));
        return;
    }

    QString error;
    qint64 written = 0;
    if (suffix == QLatin1String("csv")) {
        // 千万级节点必须流式写：QString::arg 拼行会把几十秒拖成几分钟
        QSaveFile file(m_outputPath);
        if (!file.open(QIODevice::WriteOnly)) {
            fail(tr("无法写入输出文件：%1（若该文件正被其他程序打开，请关闭后重试）")
                     .arg(m_outputPath));
            return;
        }
        const bool mercator = m_projected;
        QString code = m_crsText;
        code.remove(QLatin1Char(':'));
        if (code.isEmpty())
            code = QStringLiteral("PROJECTED");
        QByteArray header("\xEF\xBB\xBF", 3);   // UTF-8 BOM，Excel 打开中文不乱码
        header += (mercator ? QStringLiteral("节点ID,%1_E,%1_N").arg(code)
                            : QStringLiteral("节点ID,经度,纬度"))
                      .toUtf8();
        header += '\n';
        if (file.write(header) != header.size()) {
            fail(tr("写出 CSV 失败：%1").arg(m_outputPath));
            return;
        }

        QVector<qint64> ids;
        ids.reserve(m_data->nodes.size());
        for (auto it = m_data->nodes.cbegin(); it != m_data->nodes.cend(); ++it)
            ids.append(it.key());
        std::sort(ids.begin(), ids.end());

        char line[128];
        const qint64 total = ids.size();
        int lastPercent = 0;
        for (qint64 id : ids) {
            if (m_cancel.load()) { fail({}); return; }
            const auto found = m_data->nodes.constFind(id);
            if (found == m_data->nodes.cend())
                continue;
            const osm::Node &node = found.value();
            const int size = mercator
                                 ? std::snprintf(line, sizeof(line), "%lld,%.4f,%.4f\n",
                                                 static_cast<long long>(id), node.lon, node.lat)
                                 : std::snprintf(line, sizeof(line), "%lld,%.8f,%.8f\n",
                                                 static_cast<long long>(id), node.lon, node.lat);
            if (size <= 0 || file.write(line, size) != size) {
                fail(tr("写出 CSV 失败：%1").arg(m_outputPath));
                return;
            }
            ++written;
            // 保存进度按 1% 节流；文件已写入但未 commit，取消时目标文件保持原样
            const int percent = total > 0 ? int(99.0 * double(written) / double(total)) : 99;
            if (percent != lastPercent && (written % 50000 == 0 || percent > lastPercent)) {
                lastPercent = percent;
                emit progressChanged(percent);
            }
        }
        if (!file.commit()) {
            fail(tr("保存失败：%1（目标文件可能正被其他程序占用）").arg(m_outputPath));
            return;
        }
    } else {
        QSaveFile file(m_outputPath);
        if (!file.open(QIODevice::WriteOnly)) {
            fail(tr("无法写入输出文件：%1（若该文件正被其他程序打开，请关闭后重试）")
                     .arg(m_outputPath));
            return;
        }
        bool ok = false;
        if (suffix == QLatin1String("osmx")) {
            osm::io::OsmBinaryWriter writer;
            ok = writer.write(file, *m_data, &error);
            written = qint64(m_data->nodes.size());
        } else {
            osm::io::OsmJsonExporter writer;
            ok = writer.write(file, *m_data, &error, [this](double p) {
                emit progressChanged(int(99.0 * std::clamp(p, 0.0, 1.0)));
            }, &m_cancel);
            written = qint64(m_data->nodes.size());
        }
        if (!ok || m_cancel.load()) {
            fail(tr("写入失败：%1").arg(error));
            return;
        }
        if (!file.commit()) {
            fail(tr("保存失败：%1（目标文件可能正被其他程序占用）").arg(m_outputPath));
            return;
        }
    }

    emit progressChanged(100);
    emit finished(m_outputPath, written, qint64(m_data->ways.size()),
                  qint64(m_data->relations.size()), double(timer.elapsed()),
                  peakWorkingSetBytes());
}
