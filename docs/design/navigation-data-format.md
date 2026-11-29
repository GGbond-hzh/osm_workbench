# 标准化导航数据格式 `.osmnav` v1

- 日期：2026-11-24
- 状态：v1 格式、读写器、OSM 抽取器与往返测试已实现
- 代码入口：`src/core/io/format/navformat.h`、`navdata.h`、`navwriter.h`、`navreader.h`
- 测试入口：`tests/tst_navformat.cpp`
- CLI 试用：`osm_cli <input.osm|pbf|osmx> --nav out.osmnav`

## 1. 目标与边界

`.osmnav` 是面向导航应用消费的派生数据格式，把同一份 OSM 输入中的路网、POI
和查询索引统一到一个文件里：

- 路网记录保留导航需要的源 way ID、等级、名称、编号、单双向、km/h 限速、
  桥隧/环岛标志、首尾拓扑节点和完整折线；
- POI 记录保留源 node ID、主分类、名称、地址和坐标；
- 索引段提供“源 OSM ID → 记录偏移”的随机访问能力和规范化名称的倒排索引；
- 文件头固定记录坐标系、轴序、投影、生成时间、数据来源、版本和全部段偏移。

`.osmnav` 不是 OSM 全量归档。它故意不保存完整原始标签、relation、建筑轮廓和
OSM 编辑元数据；需要这些内容时应回到 `.osm` / `.pbf` / `.osmx`。这样可以保证
导航字段只有一个标准化解释，不会在导出后形成第二套与 OSM 源数据互相漂移的
属性真源。

v1 不处理：

- 非 WGS84 坐标或投影坐标；
- 转向限制、车道级拓扑、红绿灯相位、实时路况；
- 面状 POI、建筑、行政边界；
- 名称全文检索、拼音/分词索引。

## 2. 文件级约定

| 项目 | 约定 |
|------|------|
| 扩展名 | `.osmnav` |
| magic | 8 字节：`OSMNAV\r\n` |
| 当前版本 | `1` |
| 字节序 | 所有定长数值均为 LittleEndian |
| 字符串 | `u32 UTF-8 字节长度` + UTF-8 字节，无 NUL 结尾 |
| 坐标 | 经度在前、纬度在后；`EPSG:4326`；单位度 |
| 时间 | UTC Unix epoch 毫秒，`qint64` |
| 文件头 | 固定 256 字节 |
| 记录边界 | 每条记录前有 `u32 payloadLength`，payload 内含独立 magic/version |
| ID 索引 | 每条固定 32 字节，可按固定跨度扫描 |
| 名称索引 | 可变长条目，按规范化名称升序写入 |
| 确定性 | 相同输入和相同 `createdAtMs` 写出的文件逐字节一致 |

整体布局：

```text
[256B 定长头]
[元数据段]
[路网记录段]
[POI 记录段]
[ID 偏移索引段]
[名称倒排索引段]
```

段与段之间不要求 8 字节对齐；所有定位都使用文件头中的绝对偏移。

## 3. 定长头（256 字节）

| 偏移 | 大小 | 类型 | 字段 | 说明 |
|-----:|-----:|------|------|------|
| 0 | 8 | bytes | magic | `OSMNAV\r\n` |
| 8 | 2 | u16 | version | 当前为 1 |
| 10 | 2 | u16 | headerSize | 当前为 256 |
| 12 | 4 | u32 | flags | bit0 范围有效，bit1 记录按 ID 规范排序 |
| 16 | 8 | u64 | fileSize | 文件总字节数 |
| 24 | 8 | i64 | createdAtMs | 生成时间，UTC 毫秒 |
| 32 | 8 | f64 | minLon | 范围西边界 |
| 40 | 8 | f64 | minLat | 范围南边界 |
| 48 | 8 | f64 | maxLon | 范围东边界 |
| 56 | 8 | f64 | maxLat | 范围北边界 |
| 64 | 8 | u64 | metadataOffset | 元数据段绝对偏移 |
| 72 | 8 | u64 | metadataLength | 元数据段字节数 |
| 80 | 8 | u64 | roadSectionOffset | 路网段绝对偏移 |
| 88 | 8 | u64 | roadSectionLength | 路网段字节数 |
| 96 | 8 | u64 | roadCount | 路网记录数 |
| 104 | 8 | u64 | poiSectionOffset | POI 段绝对偏移 |
| 112 | 8 | u64 | poiSectionLength | POI 段字节数 |
| 120 | 8 | u64 | poiCount | POI 记录数 |
| 128 | 8 | u64 | idIndexOffset | ID 索引绝对偏移 |
| 136 | 8 | u64 | idIndexLength | ID 索引字节数，必须等于 count × 32 |
| 144 | 8 | u64 | idIndexCount | ID 索引条目数，必须等于 roadCount + poiCount |
| 152 | 8 | u64 | nameIndexOffset | 名称索引绝对偏移 |
| 160 | 8 | u64 | nameIndexLength | 名称索引字节数 |
| 168 | 8 | u64 | nameIndexCount | 不同规范化名称数量 |
| 176 | 4 | u32 | crsEpsg | v1 固定 4326 |
| 180 | 1 | u8 | axisOrder | v1 固定 0，表示 lon,lat |
| 181 | 1 | u8 | projection | v1 固定 0，表示无投影 |
| 182 | 2 | u16 | reserved | 必须写 0，读取时忽略 |
| 184 | 4 | u32 | reserved | 必须写 0，读取时忽略 |
| 188 | 4 | u32 | reserved | 必须写 0，读取时忽略 |
| 192 | 32 | 4×f64 | projectionParams | v1 写 0；预留给后续 EPSG 投影参数 |
| 224 | 32 | bytes | reserved | 必须写 0，读取时忽略 |

`flags`：

| 位 | 名称 | 含义 |
|---:|------|------|
| 0 | boundsValid | 头中四个范围值有效 |
| 1 | canonicalOrder | 路网/POI/ID 索引已按源 ID 升序写入 |

未知 flag 位必须保留并按“忽略”处理；当前写入器只产生 bit0/bit1。

## 4. 元数据段

```text
u32 entryCount
重复 entryCount 次：
    string key
    string value
```

条目按 key 升序写入，不允许重复 key。保留 key：

| key | value |
|-----|-------|
| `format` | 固定 `osmnav/1` |
| `source_file` | 输入源路径或逗号/换行拼接的源列表 |
| `generator` | 生成器名称与版本 |
| `crs` | `EPSG:4326` |
| `axis_order` | `lon,lat` |
| `projection` | `none` |

其他 key 作为扩展元数据保存到 `NavFileInfo::metadata`。读取器会校验
`format`、坐标系、轴序与投影；缺失 `format` 视为损坏文件。

## 5. 通用记录外壳

每条路网/POI 记录：

```text
u32 payloadLength
u8  payload[payloadLength]
```

- `payloadLength` 不包含自身 4 字节；
- 记录偏移指向这 4 字节的起点；
- 索引中的 `recordLength` 等于 `payloadLength`；
- payload 自身以 4 字节记录 magic 和 `u16` 记录版本开头。

这样可以跳过未知扩展记录，也能在索引偏移错误时通过 magic 立刻发现。

## 6. 路网记录

路网 magic：`RDN1`，小端 `u32 0x52444E31`。记录版本为 1。

payload 字段（从 payload 起点计算）：

| 相对偏移 | 大小 | 类型 | 字段 | 说明 |
|---------:|-----:|------|------|------|
| 0 | 4 | u32 | magic | `RDN1` |
| 4 | 2 | u16 | version | 1 |
| 6 | 2 | u16 | reserved | 0 |
| 8 | 8 | i64 | sourceWayId | 源 OSM way ID |
| 16 | 8 | i64 | timestampMs | OSM 时间戳，未知时使用 `INT64_MIN` |
| 24 | 1 | u8 | roadClass | 见 6.1 |
| 25 | 1 | u8 | direction | 0 双向 / 1 正向 / 2 反向 |
| 26 | 2 | u16 | flags | bit0 bridge / bit1 tunnel / bit2 roundabout |
| 28 | 2 | u16 | speedLimitKph | 统一 km/h；0 表示未给出可用限速 |
| 30 | 2 | u16 | reserved | 0 |
| 32 | 4 | u32 | pointCount | 至少 2 |
| 36 | 变长 | string | name | 主名称，可为空 |
| … | 变长 | string | ref | 道路编号，可为空 |
| … | 变长 | string | highway | 原始 highway 值 |
| … | 24×N | point[] | points | 依次为 i64 nodeId、f64 lon、f64 lat |

方向解释：

- `Forward`：沿 way 的 `nd` 顺序可通行；
- `Backward`：沿 `nd` 逆序可通行；
- `TwoWay`：两个方向都可通行。

首点和末点分别是拓扑使用的起点与终点；中间节点只用于折线形状。闭合道路的
首尾 node ID 可以相同。

### 6.1 roadClass

| 值 | 枚举 | 来源 highway |
|---:|------|--------------|
| 0 | Unknown | 无 |
| 1 | Motorway | motorway, motorway_link |
| 2 | Trunk | trunk, trunk_link |
| 3 | Primary | primary, primary_link |
| 4 | Secondary | secondary, secondary_link |
| 5 | Tertiary | tertiary, tertiary_link |
| 6 | Residential | residential, unclassified |
| 7 | Service | service |
| 8 | LivingStreet | living_street |
| 9 | Cycleway | cycleway |
| 10 | Footway | footway, steps |
| 11 | Pedestrian | pedestrian |
| 12 | Path | path, bridleway |
| 13 | Track | track |
| 255 | Other | 其他非空 highway |

`highway` 原文仍保留，导航端可以按自己的规则扩展，无需修改 v1 枚举。

## 7. POI 记录

POI magic：`POI1`，小端 `u32 0x504F4931`。记录版本为 1。

payload 字段：

| 相对偏移 | 大小 | 类型 | 字段 | 说明 |
|---------:|-----:|------|------|------|
| 0 | 4 | u32 | magic | `POI1` |
| 4 | 2 | u16 | version | 1 |
| 6 | 2 | u16 | reserved | 0 |
| 8 | 8 | i64 | sourceNodeId | 源 OSM node ID |
| 16 | 8 | i64 | timestampMs | OSM 时间戳，未知时使用 `INT64_MIN` |
| 24 | 1 | u8 | category | 见 7.1 |
| 25 | 1 | u8 | reserved | 0 |
| 26 | 2 | u16 | reserved | 0 |
| 28 | 8 | f64 | lon | 经度 |
| 36 | 8 | f64 | lat | 纬度 |
| 44 | 变长 | string | name | 主名称，可为空 |
| … | 变长 | string | categoryValue | 分类键的原始 OSM 值 |
| … | 变长 | string | address | 归一化地址显示串，可为空 |

### 7.1 poiCategory

| 值 | 枚举 | 来源分类键 |
|---:|------|------------|
| 0 | Unknown | 无 |
| 1 | Amenity | amenity |
| 2 | Shop | shop |
| 3 | Tourism | tourism |
| 4 | Leisure | leisure |
| 5 | Office | office |
| 6 | Healthcare | healthcare |
| 7 | Historic | historic |
| 8 | PublicTransport | public_transport, railway, highway=bus_stop |
| 255 | Other | 其他导航 POI |

分类判定按上表顺序取第一个非空且不等于 `no` 的标签。`highway=rest_area` 和
`highway=services` 归为 `Other`。

## 8. ID 偏移索引

段内条目数由文件头 `idIndexCount` 给出，每条固定 32 字节：

| 相对偏移 | 大小 | 类型 | 字段 | 说明 |
|---------:|-----:|------|------|------|
| 0 | 1 | u8 | kind | 1 路网 / 2 POI |
| 1 | 3 | bytes | reserved | 0 |
| 4 | 8 | i64 | sourceId | 源 OSM way/node ID |
| 12 | 8 | u64 | recordOffset | 指向记录的 u32 长度字段 |
| 20 | 4 | u32 | recordLength | payload 长度 |
| 24 | 4 | u32 | recordOrdinal | 同类型记录在段中的序号 |
| 28 | 4 | u32 | reserved | 0 |

同一个数值 ID 可以同时作为 way 和 node 出现在两类记录中；随机查找时必须同时
比较 `kind + sourceId`。读取器分别建立 `roadsById` 和 `poisById` 哈希表，
`readRoadById` / `readPoiById` 均为 O(1) 索引定位后按记录偏移读取。

## 9. 名称倒排索引

文件头 `nameIndexCount` 表示不同规范化名称的数量。每个条目：

```text
string normalizedName
u32 refCount
重复 refCount 次：
    u8  kind
    u8  reserved[3]
    i64 sourceId
    u32 recordOrdinal
    u32 reserved
```

名称引用固定 20 字节。引用校验同时要求：

1. `kind + sourceId` 能在 ID 索引中找到；
2. 引用条目中的 `recordOrdinal` 与 ID 索引一致。

规范化规则：

```text
去除首尾空白 →
把连续空白折叠为一个空格 →
Unicode case folding
```

对应代码为 `normalizeNavName()`。写入器会把道路的 `name` 和 `ref`（两者规范化
后不同时）以及 POI 的 `name` 加入索引；空名称不进入索引。名称条目按规范化
名称升序写入，同一名称下的引用按记录写入顺序排列。

## 10. 从 OSM 抽取的确定性规则

### 10.1 路网

1. 只处理带非空 `highway` 标签的 way；
2. 排除 `area=yes`；
3. 连续重复的 node 引用先折叠；
4. 折叠后少于两个节点的 way 跳过；
5. 任一节点引用缺失或坐标无效时整条 way 跳过，不把断裂几何拼接成假道路；
6. 结果按源 way ID 升序；
7. `name` 依次取 `name`、`name:zh`、`name:en`、`int_name`、`ref`；
8. 单双向读取 `oneway=yes/true/1`、`-1/reverse`、`no/false/0`；未显式声明时，
   `junction=roundabout` 视为正向单行；
9. `maxspeed` 取第一个数值；带 `mph` 时乘 1.609344，带 `kn/knot` 时乘 1.852，
   四舍五入为 km/h；无数值时写 0；
10. `bridge`、`tunnel` 存在且不是 `no` 时置标志，`junction=roundabout` 置环岛标志。

v1 不对 `motorway` 自动补 `oneway=yes`，避免把显式双向的例外道路误判为单行。

### 10.2 POI

1. 只处理带分类标签的 node；
2. 分类顺序与 7.1 表一致；
3. `public_transport`、`railway` 和 `highway=bus_stop` 进入交通类 POI；
4. 坐标必须是有限值且位于 `[-180,180] × [-90,90]`；
5. 结果按源 node ID 升序；
6. 名称取 `name`、`name:zh`、`name:en`、`int_name`；
7. 地址优先 `addr:full`；否则依次拼接 `addr:province`、`addr:city`、
   `addr:district`、`addr:street`、`addr:housenumber`，用 `, ` 分隔并去重。

### 10.3 范围

若源 OSM 声明了 bounds，文件头沿用声明范围；否则由成功输出的路网点串和 POI
坐标求最小外接范围。没有任何坐标时 `boundsValid` 为 0。

## 11. 读取与校验契约

`NavReader` 的校验顺序：

1. magic、版本、定长头大小；
2. 文件头 `fileSize` 与设备实际大小；
3. v1 坐标系、轴序、投影；
4. 元数据段范围与必需 `format` 标识；
5. 各段绝对偏移和长度必须位于文件内；
6. ID 索引长度必须严格等于 `idIndexCount × 32`；
7. ID 索引必须完整覆盖文件头声明的 roadCount/poiCount，不允许重复 ID；
8. 名称索引必须是规范化名称，引用必须指向真实记录且序号一致；
9. 每条记录的长度、magic、版本、ID、枚举、坐标和内容末尾；
10. 读取完成后再次核对实际 roadCount/poiCount。

任一校验失败返回 `false` 并写入 `error`，不会把损坏文件当作空数据成功返回。

## 12. 读取方式

### 12.1 全量读取

```cpp
osm::nav::NavDataset dataset;
osm::nav::NavIndex index;
osm::nav::NavReader reader;
reader.read(device, dataset, &index, &error);
```

### 12.2 仅读头

```cpp
osm::nav::NavFileInfo info;
reader.readFileInfo(device, info, &error);
```

### 12.3 按 OSM ID 随机读取

```cpp
osm::nav::NavFileInfo info;
osm::nav::NavIndex index;
reader.readFileInfo(device, info, &error);
reader.readIndex(device, info, index, &error);

osm::nav::NavRoad road;
reader.readRoadById(device, info, index, 2001, road, &error);
```

路网段和 POI 段本身按记录连续存放，因此也可以从段起点顺序遍历；ID 索引只是
在顺序布局之上增加了按源 ID 的随机定位能力。

## 13. 写入方式

```cpp
osm::nav::NavDataset dataset;
osm::nav::NavBuildReport report;
osm::nav::buildNavDataset(osmData, dataset, &report, &error);

QSaveFile out("city.osmnav");
out.open(QIODevice::WriteOnly);
osm::nav::NavWriter writer;
writer.write(out, dataset, &error);
out.commit();
```

`NavWriter` 要求空的可写、可 seek 设备；推荐 `QSaveFile`，失败时不会覆盖旧文件。
写入过程支持进度回调和原子取消标志。

CLI：

```bash
osm_cli data/sample/sample.osm --nav out.osmnav
```

样例输出：

```text
导航数据已写入: out.osmnav（路网 1、POI 1）
```

## 14. 版本与兼容策略

- 只有文件 magic、定长头大小、字段含义或坐标约定发生不兼容时才提升主版本；
- v1 读取器遇到未知版本拒绝读取，并明确报版本号；
- 记录外层长度使未来版本可以增加新记录类型而不破坏旧记录边界；
- 已知记录的新字段必须通过提升记录版本表达，不能静默改变 v1 字段顺序；
- `flags` 和保留字段为未来扩展预留，读取器必须忽略未知 flag 位；
- 增加投影支持时必须同时填写 `projection` / `projectionParams` 并提升版本，
  不能让旧读取器把投影坐标误当经纬度。

## 15. 测试覆盖

`tests/tst_navformat.cpp` 覆盖：

- OSM way/node → 路网/POI 的字段规范化；
- `oneway`、环岛、`mph` 限速、桥标志、名称与地址；
- 缺失节点、面状道路、非道路 way 的跳过计数；
- 相同输入逐字节确定性；
- 文件头、元数据、路网、POI、ID 索引、名称索引往返；
- 按源 way/node ID 随机读取；
- 名称规范化查询与 `ref` 索引；
- 空数据集往返；
- 坏 magic、坏版本、截断文件；
- 进度必达 100% 和取消契约。

## 16. SQLite 与 PostgreSQL 关系表

数据库输出复用同一份 NavDataset，不写面状要素。表结构如下：

| 表 | 主键 | 内容 |
|----|------|------|
| `nav_roads` | `road_id` | 等级、方向、限速、标志、首尾节点、点数 |
| `nav_road_points` | `road_id, seq` | 节点 ID、经纬度和道路内序号 |
| `nav_road_adjacency` | `road_id, seq, from_node_id, to_node_id` | 按单双向展开的有向邻接边 |
| `nav_nodes` | `node_id` | 去重后的道路节点坐标 |
| `nav_pois` | `poi_id` | 分类、名称、地址、经纬度 |
| `nav_name_index` | `name_norm, element_kind, source_id` | 名称倒排引用 |
| `nav_metadata` | `key` | 格式版本、CRS、来源和生成时间 |

SQLite 导出在临时数据库中建表和写入，关闭连接后通过 QSaveFile 原子替换目标文件。
PostgreSQL 导入默认使用 `osmnav` schema；先删除同名导航表，再在同一事务中重建和写入，
失败时回滚。两者都不要求 PostGIS；需要空间列时可由 `nav_road_points` 和 `nav_pois`
动态生成 Point/LineString。面状几何不在本格式范围内。
