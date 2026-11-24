// ============================================================================
// io/format/navwire.h —— .osmnav 定长头、元数据与 UTF-8 字符串的底层读写
// 所属：src/core/io/format（osm_core 静态库，内部头文件）
//
// 作用：让 NavWriter / NavReader 共用同一份字节布局。定长头字段顺序、元数据
//       key/value 表和 UTF-8 长度前缀都在这里定义，避免两端手写顺序漂移。
// 调用：仅 navwriter.cpp / navreader.cpp 使用，不进入 GUI。
// ============================================================================

#pragma once

#include "io/format/navdata.h"

#include <QByteArray>
#include <QString>

class QDataStream;
class QIODevice;

namespace osm::nav::wire {

void configureStream(QDataStream &stream);

bool writeString(QDataStream &stream, const QString &value, QString *error = nullptr);
bool readString(QDataStream &stream, QString &value, QString *error = nullptr,
                quint32 maxBytes = 16u * 1024u * 1024u);

QByteArray encodeMetadata(const NavFileInfo &info, QString *error = nullptr);
bool readMetadata(QIODevice &device, NavFileInfo &info, QString *error = nullptr);

bool writeHeader(QIODevice &device, const NavFileInfo &info, QString *error = nullptr);
bool readHeader(QIODevice &device, NavFileInfo &info, QString *error = nullptr);

} // namespace osm::nav::wire
