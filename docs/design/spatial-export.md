# 第三次作业 · 多格式导出

在工作台左侧勾选数据图层，应用属性编辑或清洗后，从“文件”菜单导出导航文件、GeoJSON，或在“导出到数据库”中选择 SQLite 或 PostgreSQL。空间库默认采用 EPSG:4326，也可统一转换至 EPSG:3857。PostgreSQL 需要可连接的 PostGIS 数据库及新建 schema 的权限。每次使用新的 schema 名称。

通过「文件 → 打开导航文件 (.osmnav)…」可读回导航文件。路网与 POI 作为一个只读图层显示。用箭头点选，可查看名称、道路方向、限速、POI 分类和地址等文件内字段。重新打开同一路径可刷新图层，工程文件暂不保存这类只读图层。

## 命令行

```sh
osm_cli sample.osm --nav sample.osmnav
osm_cli sample.osm --geojson sample.geojson
osm_cli sample.osm --sqlite sample.sqlite
osm_cli sample.osm --pg-schema osm_export
```

数据库连接使用 PGHOST、PGPORT、PGDATABASE、PGUSER 及 libpq 凭据。命令行会在写出前拒绝与输入文件重合的路径，以及多个输出共用的文件名。构建完整功能需要 Qt、GEOS、支持 RTree 和扩展加载的 SQLite、可运行的 mod_spatialite 及 PostgreSQL 客户端开发库。Windows 可用 scripts/deploy-spatial-runtime.ps1 从一套兼容的 GIS 运行环境部署原生依赖，再用 Qt 自带的 windeployqt 部署工作台。如在发行目录运行离屏测试，platforms 目录还需包含同一 Qt 版本的 qoffscreen.dll。

## 空间库的读法

用工作台数据库浏览器或 QGIS 打开 points、lines 和 areas 图层。name、highway、building 是展示列，osm_tags 保存完整键值。几何表的 fid 对应 objects.object_key；来源、对象类型和原始 ID 三者共同标识一个对象。同一源对象的全部标签也可通过 object_tags 查询。resolved_way_nodes 和 resolved_members 提供同一来源内解析出的引用键，缺失引用保留原始 ID。

```sql
SELECT osm_type, osm_id, name, osm_tags FROM areas WHERE name IS NOT NULL;
SELECT seq, member_type, member_id, role, member_key
FROM resolved_members WHERE relation_key = :object_key ORDER BY seq;
SELECT seq, node_id, node_key
FROM resolved_way_nodes WHERE way_key = :object_key ORDER BY seq;
SELECT osm_type, osm_id, reason FROM export_issues ORDER BY source_id, osm_type, osm_id;
```

GeoJSON 的 properties 存原始标签。来源元数据放在属性对象外，避免覆盖名为 id 或 geom 的用户字段。无法形成有效几何的对象计入诊断，空间库保留其原始对象、标签和成员。GeoJSON 的诊断还包括没有对应几何类型的普通关系，并在文件末尾保留异常总数及最多 100 条示例。导航格式只承载路网、POI 及导航索引。

SQLite 的 `points` 图层只保存带标签的节点。所有有效节点仍可通过 `node_coordinates` 视图查到原始 OSM ID、来源和 WGS84 经纬度，适用于按 `object_key` 联接 `resolved_way_nodes.node_key` 或节点类型的 `resolved_members.member_key`。绘图坐标系选为 EPSG:3857 时，该视图仍保存 WGS84，经纬度字段名明确标注。线、面以及它们使用的节点顺序不随点图层的显示范围变化。

SQLite 会在数据写入后、提交前批量建立对象唯一索引。标签表、路径节点表和关系成员表按复合主键存储。导出过程中可看到数据写入、对象索引、空间索引、完整性及外键检查等阶段。通过 `osm_cli sample.osm --sqlite sample.sqlite --export-timing` 可记录这些阶段的耗时。

## 湖北数据本机验收

输入 hubei-260926.osm.pbf，SHA-256 为 `9E2652D880D3E3983B4231ACC8CDA7B2DC4A3402A4FAE773E7D2A57DA6608FC5`。Release 构建，基线 069fb12。

| 成果 | 耗时 | 实测读回 |
|---|---:|---|
| .osmnav | 12 秒 | 272,872 条路网记录，22,106 个 POI，ID 和名称索引可查 |
| GeoJSON | 98 秒 | 独立 JSON 解码器遍历全部要素 |
| SpatiaLite | 1,122 秒 | 三个 RTree 的条目数分别与几何表吻合 |
| PostGIS | 410 秒 | 与 SQLite 对账九张表的行数 |

改为紧凑点层之前，三种空间输出均有 9,020,637 个点、331,524 条线、251,579 个面。两库均有 9,614,452 个源对象、1,771,330 个标签、9,987,291 条路径节点记录及 233,738 条关系成员记录。两库可绘制面层的无效面数为零。数据库诊断 144,078 条，GeoJSON 诊断 145,896 条。

小样本 tests/data/spatial-roundtrip.osm 包括中文字段、带孔双部件面、反向边界、断裂路径和循环引用。两库八张属性、拓扑及诊断表逐行一致。工作台点选与 QGIS 回读覆盖点线面和中文字段，另用每库 500,002 个点检验分页尾部拾取。EPSG:3857 控制点、取消回滚和 schema 重名保护均在本机测试。
