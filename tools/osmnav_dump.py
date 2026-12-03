#!/usr/bin/env python3
"""osmnav_dump.py —— .osmnav v1 文件查看与查询工具（纯标准库，无依赖）

作用：把 NavWriter 产出的 .osmnav 直接读出来看，不需要编译 C++、也不依赖 Qt。
      支持打印文件头、路网、POI、ID 索引与名称索引，并可按源 OSM ID 或名称查询。

用法：
    python tools/osmnav_dump.py city.osmnav                  # 头 + 路网 + POI + 索引摘要
    python tools/osmnav_dump.py city.osmnav --header         # 只看文件头
    python tools/osmnav_dump.py city.osmnav --roads --limit 0
    python tools/osmnav_dump.py city.osmnav --id 2001        # 按源 way/node ID 查
    python tools/osmnav_dump.py city.osmnav --name 中山路
    python tools/osmnav_dump.py city.osmnav --json           # 导出 JSON（可管道给 jq）

字节布局与 docs/design/navigation-data-format.md 一一对应；本脚本只读格式，
不做任何推断，任何越界或 magic 不符都会直接报错而不是静默跳过。
"""

from __future__ import annotations

import argparse
import json
import struct
import sys
from pathlib import Path

MAGIC = b"OSMNAV\r\n"
ROAD_MAGIC = 0x52444E31  # "RDN1"
POI_MAGIC = 0x504F4931   # "POI1"

ROAD_CLASS = {
    0: "Unknown", 1: "Motorway", 2: "Trunk", 3: "Primary", 4: "Secondary",
    5: "Tertiary", 6: "Residential", 7: "Service", 8: "LivingStreet",
    9: "Cycleway", 10: "Footway", 11: "Pedestrian", 12: "Path",
    13: "Track", 255: "Other",
}
DIRECTION = {0: "双向", 1: "正向", 2: "反向"}
POI_CATEGORY = {
    0: "Unknown", 1: "Amenity", 2: "Shop", 3: "Tourism", 4: "Leisure",
    5: "Office", 6: "Healthcare", 7: "Historic", 8: "PublicTransport",
    255: "Other",
}
ROAD_FLAG_BRIDGE = 0x0001
ROAD_FLAG_TUNNEL = 0x0002
ROAD_FLAG_ROUNDABOUT = 0x0004
UNKNOWN_TIMESTAMP = -(2 ** 63)


class NavFormatError(Exception):
    pass


class Cursor:
    """payload 内的顺序读取器，越界立刻报错。"""

    def __init__(self, data: bytes):
        self.data = data
        self.pos = 0

    def take(self, size: int) -> bytes:
        if size < 0 or self.pos + size > len(self.data):
            raise NavFormatError(f"记录被截断：需要 {size} 字节，剩余 {len(self.data) - self.pos}")
        chunk = self.data[self.pos:self.pos + size]
        self.pos += size
        return chunk

    def u8(self) -> int:
        return self.take(1)[0]

    def u16(self) -> int:
        return struct.unpack("<H", self.take(2))[0]

    def u32(self) -> int:
        return struct.unpack("<I", self.take(4))[0]

    def u64(self) -> int:
        return struct.unpack("<Q", self.take(8))[0]

    def i64(self) -> int:
        return struct.unpack("<q", self.take(8))[0]

    def f64(self) -> float:
        return struct.unpack("<d", self.take(8))[0]

    def string(self) -> str:
        length = self.u32()
        return self.take(length).decode("utf-8", errors="replace")

    def done(self) -> bool:
        return self.pos >= len(self.data)


def read_header(blob: bytes) -> dict:
    if len(blob) < 256:
        raise NavFormatError("文件短于 256 字节定长头")
    if blob[:8] != MAGIC:
        raise NavFormatError("magic 校验失败，不是 .osmnav 文件")

    c = Cursor(blob[:256])
    c.pos = 8
    h = {}
    h["version"] = c.u16()
    h["headerSize"] = c.u16()
    h["flags"] = c.u32()
    h["fileSize"] = c.u64()
    h["createdAtMs"] = c.i64()
    h["minLon"] = c.f64()
    h["minLat"] = c.f64()
    h["maxLon"] = c.f64()
    h["maxLat"] = c.f64()
    h["metadataOffset"] = c.u64()
    h["metadataLength"] = c.u64()
    h["roadOffset"] = c.u64()
    h["roadLength"] = c.u64()
    h["roadCount"] = c.u64()
    h["poiOffset"] = c.u64()
    h["poiLength"] = c.u64()
    h["poiCount"] = c.u64()
    h["idIndexOffset"] = c.u64()
    h["idIndexLength"] = c.u64()
    h["idIndexCount"] = c.u64()
    h["nameIndexOffset"] = c.u64()
    h["nameIndexLength"] = c.u64()
    h["nameIndexCount"] = c.u64()
    h["crsEpsg"] = c.u32()
    h["axisOrder"] = c.u8()
    h["projection"] = c.u8()
    c.take(2 + 4 + 4)
    h["projectionParams"] = [c.f64() for _ in range(4)]
    c.take(32)

    if h["version"] != 1:
        raise NavFormatError(f"不支持的格式版本 {h['version']}（本工具只读 v1）")
    if h["headerSize"] != 256:
        raise NavFormatError(f"headerSize 异常：{h['headerSize']}，应为 256")
    if h["fileSize"] != len(blob):
        raise NavFormatError(
            f"文件头声明 {h['fileSize']} 字节，实际 {len(blob)} 字节（文件被截断或未完整写入）")
    if h["crsEpsg"] != 4326 or h["axisOrder"] != 0 or h["projection"] != 0:
        raise NavFormatError(
            f"v1 只支持 EPSG:4326 + lon,lat + 无投影，实际 crs={h['crsEpsg']} "
            f"axis={h['axisOrder']} projection={h['projection']}")
    if h["idIndexLength"] != h["idIndexCount"] * 32:
        raise NavFormatError(
            f"idIndexLength={h['idIndexLength']} 与 idIndexCount×32={h['idIndexCount'] * 32} 不一致")
    for name, offset, length in (
        ("metadata", h["metadataOffset"], h["metadataLength"]),
        ("road", h["roadOffset"], h["roadLength"]),
        ("poi", h["poiOffset"], h["poiLength"]),
        ("idIndex", h["idIndexOffset"], h["idIndexLength"]),
        ("nameIndex", h["nameIndexOffset"], h["nameIndexLength"]),
    ):
        if offset + length > len(blob):
            raise NavFormatError(f"{name} 段 [{offset}, +{length}) 超出文件范围")
    return h


def read_metadata(blob: bytes, h: dict) -> dict:
    c = Cursor(blob[h["metadataOffset"]:h["metadataOffset"] + h["metadataLength"]])
    count = c.u32()
    meta = {}
    for _ in range(count):
        key = c.string()
        meta[key] = c.string()
    if not c.done() and c.pos != len(c.data):
        raise NavFormatError("元数据段存在多余尾字节")
    if meta.get("format") != "osmnav/1":
        raise NavFormatError(f"元数据 format 标识缺失或异常：{meta.get('format')!r}")
    return meta


def read_id_index(blob: bytes, h: dict) -> list:
    start = h["idIndexOffset"]
    entries = []
    for i in range(h["idIndexCount"]):
        raw = blob[start + i * 32:start + (i + 1) * 32]
        kind = raw[0]
        source_id = struct.unpack("<q", raw[4:12])[0]
        offset, length, ordinal = struct.unpack("<QII", raw[12:28])
        entries.append({
            "kind": kind, "sourceId": source_id, "recordOffset": offset,
            "recordLength": length, "recordOrdinal": ordinal,
        })
    return entries


def read_name_index(blob: bytes, h: dict) -> list:
    c = Cursor(blob[h["nameIndexOffset"]:h["nameIndexOffset"] + h["nameIndexLength"]])
    entries = []
    for _ in range(h["nameIndexCount"]):
        name = c.string()
        ref_count = c.u32()
        refs = []
        for _ in range(ref_count):
            kind = c.u8()
            c.take(3)
            source_id = c.i64()
            ordinal = c.u32()
            c.take(4)
            refs.append({"kind": kind, "sourceId": source_id, "recordOrdinal": ordinal})
        entries.append({"name": name, "refs": refs})
    return entries


def read_road(blob: bytes, offset: int) -> dict:
    payload_len = struct.unpack("<I", blob[offset:offset + 4])[0]
    c = Cursor(blob[offset + 4:offset + 4 + payload_len])
    if c.u32() != ROAD_MAGIC:
        raise NavFormatError(f"偏移 {offset} 处不是路网记录（RDN1 magic 不符）")
    version = c.u16()
    c.take(2)
    road = {
        "sourceWayId": c.i64(),
        "timestampMs": c.i64(),
        "roadClass": c.u8(),
        "direction": c.u8(),
        "flags": c.u16(),
        "speedLimitKph": c.u16(),
    }
    c.take(2)
    point_count = c.u32()
    road["name"] = c.string()
    road["ref"] = c.string()
    road["highway"] = c.string()
    points = []
    for _ in range(point_count):
        points.append({"nodeId": c.i64(), "lon": c.f64(), "lat": c.f64()})
    road["points"] = points
    road["_version"] = version
    road["_trailingBytes"] = len(c.data) - c.pos
    if road["_trailingBytes"]:
        raise NavFormatError(f"路网 {road['sourceWayId']} 记录尾部有 {road['_trailingBytes']} 字节未解析")
    return road


def read_poi(blob: bytes, offset: int) -> dict:
    payload_len = struct.unpack("<I", blob[offset:offset + 4])[0]
    c = Cursor(blob[offset + 4:offset + 4 + payload_len])
    if c.u32() != POI_MAGIC:
        raise NavFormatError(f"偏移 {offset} 处不是 POI 记录（POI1 magic 不符）")
    version = c.u16()
    c.take(2)
    poi = {
        "sourceNodeId": c.i64(),
        "timestampMs": c.i64(),
        "category": c.u8(),
    }
    c.take(3)
    poi["lon"] = c.f64()
    poi["lat"] = c.f64()
    poi["name"] = c.string()
    poi["categoryValue"] = c.string()
    poi["address"] = c.string()
    poi["_version"] = version
    if len(c.data) - c.pos:
        raise NavFormatError(f"POI {poi['sourceNodeId']} 记录尾部有 {len(c.data) - c.pos} 字节未解析")
    return poi


def load(path: Path) -> dict:
    blob = path.read_bytes()
    h = read_header(blob)
    meta = read_metadata(blob, h)
    ids = read_id_index(blob, h)
    names = read_name_index(blob, h)

    roads = [read_road(blob, e["recordOffset"]) for e in ids if e["kind"] == 1]
    pois = [read_poi(blob, e["recordOffset"]) for e in ids if e["kind"] == 2]
    if len(roads) != h["roadCount"] or len(pois) != h["poiCount"]:
        raise NavFormatError(
            f"索引覆盖不完整：索引给出 {len(roads)} 条路网 / {len(pois)} 个 POI，"
            f"文件头声明 {h['roadCount']} / {h['poiCount']}")
    return {"header": h, "metadata": meta, "ids": ids, "names": names,
            "roads": roads, "pois": pois}


def fmt_ts(ms: int) -> str:
    if ms == UNKNOWN_TIMESTAMP:
        return "未知"
    import datetime
    return datetime.datetime.fromtimestamp(ms / 1000, datetime.timezone.utc).strftime("%Y-%m-%d %H:%M:%S UTC")


def flag_text(flags: int) -> str:
    parts = []
    if flags & ROAD_FLAG_BRIDGE:
        parts.append("桥")
    if flags & ROAD_FLAG_TUNNEL:
        parts.append("隧道")
    if flags & ROAD_FLAG_ROUNDABOUT:
        parts.append("环岛")
    return "+".join(parts) if parts else "-"


def print_header(data: dict, path: Path) -> None:
    h = data["header"]
    meta = data["metadata"]
    print(f"文件        {path}")
    print(f"格式        {meta.get('format', '?')}（头版本 {h['version']}，头 {h['headerSize']}B）")
    print(f"大小        {h['fileSize']} 字节")
    print(f"生成时间    {fmt_ts(h['createdAtMs'])}")
    print(f"生成器      {meta.get('generator', '-')}")
    print(f"源文件      {meta.get('source_file', '-')}")
    if h["flags"] & 1:
        print(f"范围        ({h['minLon']:.6f}, {h['minLat']:.6f}) → ({h['maxLon']:.6f}, {h['maxLat']:.6f})")
    else:
        print("范围        无（boundsValid=0）")
    print(f"坐标系      EPSG:{h['crsEpsg']}，{'lon,lat' if h['axisOrder'] == 0 else 'lat,lon'}，无投影")
    print(f"记录        路网 {h['roadCount']} 条 / POI {h['poiCount']} 个")
    print(f"索引        ID {h['idIndexCount']} 条（{h['idIndexLength']}B）/ "
          f"名称 {h['nameIndexCount']} 条（{h['nameIndexLength']}B）")
    extra = {k: v for k, v in meta.items()
             if k not in ("format", "generator", "source_file", "crs", "axis_order", "projection")}
    if extra:
        print(f"扩展元数据  {extra}")


def print_road(road: dict) -> None:
    direction = DIRECTION.get(road["direction"], str(road["direction"]))
    speed = f"{road['speedLimitKph']} km/h" if road["speedLimitKph"] else "未标注"
    title = road["name"] or "(无名)"
    ref = f" [{road['ref']}]" if road["ref"] else ""
    print(f"  way {road['sourceWayId']:<12} {title}{ref}")
    print(f"    {ROAD_CLASS.get(road['roadClass'], road['roadClass']):<12} "
          f"{direction:<4} {speed:<10} {flag_text(road['flags'])}  "
          f"highway={road['highway'] or '-'}  点数 {len(road['points'])}")
    pts = road["points"]
    if pts:
        print(f"    node {pts[0]['nodeId']} → {pts[-1]['nodeId']}  "
              f"起点 ({pts[0]['lon']:.6f}, {pts[0]['lat']:.6f})")


def print_poi(poi: dict) -> None:
    print(f"  node {poi['sourceNodeId']:<11} {poi['name'] or '(无名)'}")
    print(f"    {POI_CATEGORY.get(poi['category'], poi['category']):<14} "
          f"{poi['categoryValue'] or '-':<12} ({poi['lon']:.6f}, {poi['lat']:.6f})")
    if poi["address"]:
        print(f"    地址 {poi['address']}")


def main() -> int:
    ap = argparse.ArgumentParser(description="查看与查询 .osmnav v1 文件")
    ap.add_argument("file", type=Path, help=".osmnav 文件路径")
    ap.add_argument("--header", action="store_true", help="只打印文件头与元数据")
    ap.add_argument("--roads", action="store_true", help="打印路网列表")
    ap.add_argument("--pois", action="store_true", help="打印 POI 列表")
    ap.add_argument("--names", action="store_true", help="打印名称倒排索引")
    ap.add_argument("--id", type=int, help="按源 OSM way/node ID 查询")
    ap.add_argument("--name", help="按名称查询（自动做空白折叠与忽略大小写匹配）")
    ap.add_argument("--limit", type=int, default=20, help="列表最多打印条数，0 表示全部（默认 20）")
    ap.add_argument("--json", action="store_true", help="输出 JSON")
    args = ap.parse_args()

    if not args.file.exists():
        print(f"文件不存在: {args.file}", file=sys.stderr)
        return 2
    try:
        data = load(args.file)
    except NavFormatError as exc:
        print(f"不是可用的 .osmnav 文件：{exc}", file=sys.stderr)
        return 2

    h, roads, pois = data["header"], data["roads"], data["pois"]
    show_all = not (args.header or args.roads or args.pois or args.names or args.id or args.name)

    if args.json:
        ids_by_key = {(e["kind"], e["sourceId"]): e["recordOrdinal"] for e in data["ids"]}
        out = {
            "header": h,
            "metadata": data["metadata"],
            "roads": roads,
            "pois": pois,
            "names": data["names"],
            "idIndex": data["ids"],
            "ordinals": {f"{k[0]}:{k[1]}": v for k, v in ids_by_key.items()},
        }
        print(json.dumps(out, ensure_ascii=False, indent=2))
        return 0

    print_header(data, args.file)

    if args.header and not args.roads and not args.pois and not args.names:
        return 0

    if args.id is not None:
        hit = False
        for road in roads:
            if road["sourceWayId"] == args.id:
                print("\n路网记录")
                print_road(road)
                hit = True
        for poi in pois:
            if poi["sourceNodeId"] == args.id:
                print("\nPOI 记录")
                print_poi(poi)
                hit = True
        if not hit:
            print(f"\n没有 sourceId = {args.id} 的路网或 POI。", file=sys.stderr)
            return 1
        return 0

    if args.name is not None:
        from_index = [e for e in data["names"] if e["name"] == args.name
                      or e["name"].casefold() == args.name.strip().casefold()]
        if not from_index:
            print(f"\n名称索引里没有 {args.name!r}。", file=sys.stderr)
            return 1
        print("\n名称索引命中")
        by_id = {(e["kind"], e["sourceId"]): e for e in data["ids"]}
        road_map = {r["sourceWayId"]: r for r in roads}
        poi_map = {p["sourceNodeId"]: p for p in pois}
        for entry in from_index:
            print(f"  {entry['name']}  ({len(entry['refs'])} 条引用)")
            for ref in entry["refs"]:
                indexed = by_id.get((ref["kind"], ref["sourceId"]))
                if indexed is None:
                    print(f"    ! 悬空引用 kind={ref['kind']} id={ref['sourceId']}")
                    continue
                if indexed["recordOrdinal"] != ref["recordOrdinal"]:
                    print(f"    ! 序号不一致 id={ref['sourceId']} "
                          f"索引={indexed['recordOrdinal']} 名称表={ref['recordOrdinal']}")
                    continue
                if ref["kind"] == 1:
                    road = road_map[ref["sourceId"]]
                    print_road(road)
                else:
                    print_poi(poi_map[ref["sourceId"]])
        return 0

    if show_all or args.roads:
        print(f"\n路网（共 {len(roads)} 条）")
        limit = len(roads) if args.limit == 0 else min(args.limit, len(roads))
        for road in roads[:limit]:
            print_road(road)
        if limit < len(roads):
            print(f"  … 还有 {len(roads) - limit} 条，用 --limit 0 全部显示")

    if show_all or args.pois:
        print(f"\nPOI（共 {len(pois)} 个）")
        limit = len(pois) if args.limit == 0 else min(args.limit, len(pois))
        for poi in pois[:limit]:
            print_poi(poi)
        if limit < len(pois):
            print(f"  … 还有 {len(pois) - limit} 个，用 --limit 0 全部显示")

    if show_all or args.names:
        print(f"\n名称索引（共 {len(data['names'])} 个规范化名称）")
        for entry in data["names"]:
            kinds = "".join("R" if r["kind"] == 1 else "P" for r in entry["refs"])
            print(f"  {entry['name']:<24} {len(entry['refs'])} 条 [{kinds}]")
    return 0


if __name__ == "__main__":
    sys.exit(main())
