#include "parseworker.h"
#include "model/osmdata.h"
#include "parser/osmparser.h"

#include <QElapsedTimer>
#include <QFile>

ParseWorker::ParseWorker(QObject *parent)
    : QObject(parent)
{
}

void ParseWorker::setSourceFile(const QString &path)
{
    m_path = path;
}

void ParseWorker::run()
{
    QFile file(m_path);
    if (!file.open(QIODevice::ReadOnly)) {
        emit failed(tr("无法打开文件: %1").arg(file.errorString()));
        return;
    }
    auto parser = osm::OsmParser::createForPath(m_path);
    if (!parser) {
        emit failed(tr("不支持的文件格式（仅支持 .osm XML 文件）"));
        return;
    }
    auto data = std::make_shared<osm::OsmData>();
    QString error;
    QElapsedTimer timer;
    timer.start();
    const bool ok = parser->parse(file, *data, &error,
                                  [this](double p) { emit progressChanged(int(p * 100.0)); },
                                  &m_cancel);
    if (!ok) {
        emit failed(error.isEmpty() ? tr("解析失败") : error);
        return;
    }
    emit finished(std::move(data), timer.elapsed());
}

void ParseWorker::cancel()
{
    m_cancel.store(true, std::memory_order_relaxed);
}
