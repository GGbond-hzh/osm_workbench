// ============================================================================
// osmparser.h —— 解析器统一抽象接口 OsmParser 与创建工厂
// 所属：src/core/parser（osm_core 静态库）
//
// 作用：定义所有格式解析器的公共契约 parse()（进度回调 + 原子取消标志 +
//       错误字符串输出），以及按文件扩展名创建实现的工厂 createForPath()。
// 思路：一种格式一个子类，调用方只面向接口编程、不感知 .osm/.pbf 差异；
//       进度回调约定"成功结束必报 1.0"；取消标志用 std::atomic_bool，
//       便于工作线程与 GUI 线程无锁通信；工厂是新增格式的唯一扩展点。
// 调用：CLI（src/cli/main.cpp）、ParseWorker、ExportWorker 三处调用方均经
//       createForPath() 获取实例后调用 parse()。
// ============================================================================

#pragma once

#include <QIODevice>
#include <QString>

#include <atomic>
#include <functional>
#include <memory>

namespace osm {

class OsmData;

class OsmParser
{
public:
    virtual ~OsmParser() = default;

    virtual bool parse(QIODevice &in, OsmData &out, QString *error,
                       std::function<void(double)> progress = {},
                       std::atomic_bool *cancel = nullptr) = 0;

    static std::unique_ptr<OsmParser> createForPath(const QString &path);
};

} // namespace osm
