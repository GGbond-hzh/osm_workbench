// ============================================================================
// 后台解析任务
// 完整解析后分批构建显示几何和统计；界面接收汇总数据，最近的完整数据按内存预算缓存供检查复用。
// ============================================================================

#pragma once

#include "mapscene.h"

#include <QObject>
#include <QString>

#include <atomic>
#include <memory>

namespace osm {
class OsmData;
}

class ParseWorker : public QObject
{
    Q_OBJECT
public:
    explicit ParseWorker(QObject *parent = nullptr);

    void setSourceFile(const QString &path);

public slots:
    void run();
    void cancel();

signals:
    void progressChanged(int percent);
    void phaseChanged(const QString &phase);
    // [改动] 修改：finished 信号新增参数 peakMemoryBytes（本次解析内存占用，字节；-1 表示不可用）
    void finished(std::shared_ptr<osm::OsmData> data, std::shared_ptr<const app::MapScene> scene,
                  double elapsedMs, qint64 peakMemoryBytes);
    void failed(const QString &message);

private:
    QString m_path;
    std::atomic_bool m_cancel{false};
};
