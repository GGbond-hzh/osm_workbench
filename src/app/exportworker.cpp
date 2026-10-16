// ============================================================================
// exportworker.cpp —— ExportWorker 实现：全量解析 + 原子写出
// 所属：src/app（osm_workbench 可执行目标）
//
// 作用：run() 先判断导出源——.osmx 走 OsmBinaryReader（不重解析），其他格式
//       经工厂全量解析；再按输出后缀选择 OsmBinaryWriter / OsmJsonExporter，
//       经 QSaveFile 原子写并 commit()；取消统一归一化为"导出已取消"。
// 思路：解析与写出都透传进度/取消；sourceFile 在解析之后回填（解析入口会
//       clear()）；QSaveFile 保证失败/取消绝不留下半截目标文件。
// 调用：由 QThread::started 触发 run()；结果经信号回 AppController。
// ============================================================================

#include "exportworker.h"

#include "io/format/osmbinaryreader.h"
#include "io/format/osmbinarywriter.h"
#include "io/format/osmjsonexporter.h"
#include "data/osm/osmdata.h"
#include "io/parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

using QL1S = QLatin1String;

ExportWorker::ExportWorker(QObject *parent)
    : QObject(parent)
{
}

void ExportWorker::setSourceFile(const QString &path)
{
    m_sourcePath = path;
}

void ExportWorker::setOutputFile(const QString &path)
{
    m_outputPath = path;
}

void ExportWorker::run()
{
    // 取消标志已在启动前置位：直接以统一文案失败
    if (m_cancel.load(std::memory_order_relaxed)) {
        emit exportFailed(tr("导出已取消"));
        return;
    }

    // 1. 读取源数据：.osmx 走二进制读取器，其余走解析器工厂（.osm/.pbf）
    auto data = std::make_shared<osm::OsmData>();
    QString error;

    QFile file(m_sourcePath);
    if (!file.open(QIODevice::ReadOnly)) {
        emit exportFailed(tr("无法打开源文件: %1").arg(file.errorString()));
        return;
    }

    const QString srcSuffix = QFileInfo(m_sourcePath).suffix().toLower();
    QElapsedTimer timer;
    timer.start();

    if (srcSuffix == QL1S("osmx")) {
        // .osmx 无需重新解析，直接读取（进度/取消语义与解析阶段一致）
        osm::io::OsmBinaryReader reader;
        if (!reader.read(file, *data, &error,
                         [this](double p) { emit progressChanged(int(p * 100.0)); },
                         &m_cancel)) {
            // 读取阶段的取消同样归一化为导出文案
            if (m_cancel.load(std::memory_order_relaxed)) {
                emit exportFailed(tr("导出已取消"));
                return;
            }
            emit exportFailed(tr("读取中间格式失败: %1").arg(error));
            return;
        }
    } else {
        auto parser = osm::OsmParser::createForPath(m_sourcePath);
        if (!parser) {
            emit exportFailed(tr("不支持的源文件格式（支持 .osm、.pbf 与 .osmx）"));
            return;
        }
        // 全量解析（summaryOnly 默认 false），进度与取消语义同 OsmParser 契约
        const bool ok = parser->parse(file, *data, &error,
                                      [this](double p) { emit progressChanged(int(p * 100.0)); },
                                      &m_cancel);
        if (!ok) {
            // 解析器取消时错误为"解析已取消"，统一归一化为导出文案
            if (m_cancel.load(std::memory_order_relaxed)) {
                emit exportFailed(tr("导出已取消"));
                return;
            }
            emit exportFailed(error.isEmpty() ? tr("导出失败") : error);
            return;
        }
    }
    // parse/read 内部会先 clear()，因此来源信息在读取成功后设置
    data->sourceFile = m_sourcePath;

    // 2. 按输出扩展名选择写入器，QSaveFile 原子写（失败不留半截文件）
    QSaveFile outFile(m_outputPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        emit exportFailed(tr("无法写入输出文件: %1").arg(outFile.errorString()));
        return;
    }
    const QString outSuffix = QFileInfo(m_outputPath).suffix().toLower();
    bool written = false;
    if (outSuffix == QL1S("osmx")) {
        osm::io::OsmBinaryWriter writer;
        written = writer.write(outFile, *data, &error);
    } else if (outSuffix == QL1S("json")) {
        osm::io::OsmJsonExporter exporter;
        // 流式写入：progress/cancel 透传（写入阶段进度条继续走动、可取消）
        written = exporter.write(outFile, *data, &error,
                                 [this](double p) { emit progressChanged(int(p * 100.0)); },
                                 &m_cancel);
    } else {
        emit exportFailed(tr("不支持的导出格式: .%1（支持 .osmx 与 .json）").arg(outSuffix));
        return; // outFile 析构自动取消写入
    }
    if (!written) {
        // 写入阶段的取消统一归一化为导出文案
        if (m_cancel.load(std::memory_order_relaxed)) {
            emit exportFailed(tr("导出已取消"));
            return;
        }
        emit exportFailed(tr("写入失败: %1").arg(error));
        return;
    }
    outFile.commit();

    // 3. 完成。data 在 run() 返回时随 shared_ptr 释放（GB 级内存归还系统）
    emit exportFinished(m_outputPath, timer.elapsed());
}

void ExportWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
