#pragma once

// 解析器抽象接口：XML 与未来的 PBF 解析器实现统一接口，调用方按扩展名获取实现。
//
// 契约（所有实现必须遵守）：
//   - 成功返回 true；失败返回 false 且 *error 非空（尽量带行/列定位）
//   - parse 会先把 OsmData 清空再重新填充
//   - progress 仅当输入大小已知（total > 0）时回调，取值 [0,1] 单调不减，
//     成功结束时必达 1.0（GUI 进度条依赖此保证）
//   - cancel 置位后解析尽快中止，返回 false 且 *error = "解析已取消"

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

    // in:       输入流（文件、缓冲等任意 QIODevice）
    // out:      解析结果
    // error:    失败原因（可为 nullptr，不关心错误时传入）
    // progress: 进度回调，参数为 [0,1]（可为空）
    // cancel:   原子取消标志（可为 nullptr）
    virtual bool parse(QIODevice &in, OsmData &out, QString *error,
                       std::function<void(double)> progress = {},
                       std::atomic_bool *cancel = nullptr) = 0;

    // 按文件扩展名选择解析器实现；不支持的格式返回 nullptr（.pbf 预留）
    static std::unique_ptr<OsmParser> createForPath(const QString &path);
};

} // namespace osm
