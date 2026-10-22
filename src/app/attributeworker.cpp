#include "attributeworker.h"
#include "io/datacache.h"
#include "io/format/osmbinaryreader.h"
#include "io/parser/osmparser.h"
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <exception>

AttributeWorker::AttributeWorker(QObject *parent) : QObject(parent)
{
    qRegisterMetaType<std::shared_ptr<osm::qa::AttributeReport>>();
}
void AttributeWorker::updateProgress(int percent)
{
    if (percent > m_lastProgress) { m_lastProgress = percent; emit progressChanged(percent); }
}
void AttributeWorker::run()
{
    const auto fail = [this](QString error) {
        emit failed(m_cancel.load() ? tr("属性分析已取消") : error);
    };
    if (m_cancel.load()) { fail({}); return; }
    try {
        QElapsedTimer timer; timer.start();
        QString error;
        auto data = m_data ? m_data : osm::io::loadAnalysisData(m_path, &error, [this](double p) { updateProgress(int(p * 60)); },
            &m_cancel, [this](const QString &phase) { emit phaseChanged(phase); });
        if (!data) { fail(error); return; }
        emit phaseChanged(tr("检查名称、道路等级与单行标识"));
        auto report = std::make_shared<osm::qa::AttributeReport>(osm::qa::checkAttributes(*data, {},
            [this](double p) { updateProgress(60 + int(p * 39)); }, &m_cancel));
        data.reset(); // Only bounded result details remain resident.
        if (!report->ok()) { fail(report->error); return; }
        if (m_cancel.load()) { fail({}); return; }
        updateProgress(100);
        emit finished(std::move(report), timer.elapsed());
    } catch (const std::exception &e) {
        fail(tr("属性分析失败：%1").arg(QString::fromUtf8(e.what())));
    }
}
