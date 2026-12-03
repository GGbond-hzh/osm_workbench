// ============================================================================
// core/io/provider/DataSourceURI.h —— 数据源的 URL 风格描述
//
// 职责：只做通用解析（scheme / path / 查询参数），不解释 Provider 专属语义。
//       具体参数（layer、schema、key、field…）由各 Provider 读取。
// 形式：
//   memory:?crs=EPSG:4326&geometry=Point&field=name:String
//   sqlite:///D:/data/city.sqlite?layer=roads
//   postgresql://user:pass@localhost:5432/osm_test?layer=roads
// 约定：参数键大小写敏感、统一用小写；providerKey()（scheme）统一小写。
//       toString() 含密码（用于落盘/传参），日志请用 toMaskedString()。
// ============================================================================

#pragma once

#include "osmcore_export.h"

#include <QtCore/qstring.h>
#include <QtCore/qstringlist.h>
#include <QtCore/qurl.h>

namespace core {

class OSM_CORE_EXPORT DataSourceURI
{
public:
    DataSourceURI() = default;
    /** 解析失败（无 scheme、URL 非法）时 isValid() 为 false。 */
    explicit DataSourceURI(const QString &uri);

    bool isValid() const;

    /** scheme，小写（"memory" / "sqlite" / "postgresql"）。 */
    QString providerKey() const;
    /** sqlite 的本地文件路径；无 host 的本地 URL 才返回路径，其他情况为空。 */
    QString path() const;
    /** 原始 QUrl（Provider 读取 host/port/user/password 等）。 */
    QUrl url() const { return mUrl; }

    bool hasParam(const QString &key) const;
    /** 第一个同名参数；不存在返回 @a defaultValue。 */
    QString param(const QString &key, const QString &defaultValue = QString()) const;
    /** 所有同名参数，按出现顺序（重复参数，如 field=）。 */
    QStringList params(const QString &key) const;
    /** 去重后的参数键，按首次出现顺序。 */
    QStringList paramKeys() const;

    void setProviderKey(const QString &key);
    void setPath(const QString &path);
    /** 替换同名参数（只保留一个）。 */
    void setParam(const QString &key, const QString &value);
    /** 追加参数（允许同名重复）。 */
    void addParam(const QString &key, const QString &value);

    /** 完整 URI（含密码）。 */
    QString toString() const;
    /** 密码替换为 ***，用于日志。 */
    QString toMaskedString() const;

private:
    QUrl mUrl;
};

} // namespace core
