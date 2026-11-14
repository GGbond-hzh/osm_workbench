# -*- coding: utf-8 -*-
# 生成一份合成城区数据，用于目视检查标注密度、碰撞与沿线排字。
import math
import os
import sys

out_path = sys.argv[1] if len(sys.argv) > 1 else os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))), "build", "demo_city.osm")

MINLON, MINLAT = 116.390, 39.900
MAXLON, MAXLAT = 116.420, 39.928

EW = ["北京中路", "江苏路", "林廓东路", "宇拓路", "德吉路", "罗布林卡路",
      "民族路", "团结路", "金珠中路", "娘热路", "色拉路", "当热路"]
NS = ["八廓街", "冲赛康路", "吉日巷", "鲁固路", "丹杰林路", "雪新村路",
      "扎基路", "慈松塘路", "纳金路", "夺底路", "曲米路", "藏热路",
      "嘎玛贡桑路", "热木其路", "拉鲁路"]

out = []
out.append('<?xml version="1.0" encoding="UTF-8"?>')
out.append('<osm version="0.6" generator="label-demo">')
out.append(f'  <bounds minlat="{MINLAT}" minlon="{MINLON}" maxlat="{MAXLAT}" maxlon="{MAXLON}"/>')

nid = 1000
def node(lat, lon, tags=None):
    global nid
    nid += 1
    t = "".join(f'\n    <tag k="{k}" v="{v}"/>' for k, v in (tags or []))
    out.append(f'  <node id="{nid}" lat="{lat:.6f}" lon="{lon:.6f}">{t}\n  </node>' if t
               else f'  <node id="{nid}" lat="{lat:.6f}" lon="{lon:.6f}"/>')
    return nid

wid = 2000
def way(ids, tags, area=False):
    global wid
    wid += 1
    nds = "".join(f'\n    <nd ref="{i}"/>' for i in ids + ([ids[0]] if area else []))
    t = "".join(f'\n    <tag k="{k}" v="{v}"/>' for k, v in tags)
    out.append(f'  <way id="{wid}">{nds}{t}\n  </way>')
    return wid

# 横向道路（东西向），带轻微弯曲
rows = 12
cols = 15
span_x = MAXLON - MINLON
span_y = MAXLAT - MINLAT
for r in range(rows):
    lat = MINLAT + span_y * (r + 0.5) / rows
    pts = []
    steps = 40
    for s in range(steps + 1):
        lon = MINLON + span_x * s / steps
        wobble = 0.00012 * math.sin(s * 0.7 + r)
        pts.append(node(lat + wobble, lon))
    name = EW[r % len(EW)]
    hw = "primary" if r in (1, 5, 9) else ("secondary" if r % 3 == 0 else "residential")
    way(pts, [("highway", hw), ("name", name)])

# 纵向道路（南北向）
for c in range(cols):
    lon = MINLON + span_x * (c + 0.5) / cols
    pts = []
    steps = 30
    for s in range(steps + 1):
        lat = MINLAT + span_y * s / steps
        wobble = 0.00010 * math.cos(s * 0.6 + c)
        pts.append(node(lat, lon + wobble))
    name = NS[c % len(NS)]
    hw = "primary" if c in (3, 8) else ("secondary" if c % 4 == 0 else "residential")
    way(pts, [("highway", hw), ("name", name)])

# 街区建筑（部分带名称）
bid = 0
for r in range(rows):
    for c in range(cols):
        if (r + c) % 3 != 0:
            continue
        lat0 = MINLAT + span_y * (r + 0.5) / rows + span_y * 0.06 / rows
        lon0 = MINLON + span_x * (c + 0.5) / cols + span_x * 0.05 / cols
        dlat = span_y / rows * 0.22
        dlon = span_x / cols * 0.22
        ids = [node(lat0, lon0), node(lat0, lon0 + dlon),
               node(lat0 + dlat, lon0 + dlon), node(lat0 + dlat, lon0)]
        bid += 1
        tags = [("building", "yes")]
        if bid % 4 == 0:
            tags.append(("name", ["电信大厦", "新华书店", "人民医院", "第一中学",
                                  "邮政大楼", "百货商场", "工人文化宫", "图书馆"][bid % 8]))
        way(ids, tags, area=True)

# 公园（面）
ids = [node(MINLAT + span_y * 0.30, MINLON + span_x * 0.55),
       node(MINLAT + span_y * 0.30, MINLON + span_x * 0.62),
       node(MINLAT + span_y * 0.36, MINLON + span_x * 0.62),
       node(MINLAT + span_y * 0.36, MINLON + span_x * 0.55)]
way(ids, [("leisure", "park"), ("name", "人民公园")], area=True)

# 水体
ids = [node(MINLAT + span_y * 0.72, MINLON + span_x * 0.20),
       node(MINLAT + span_y * 0.72, MINLON + span_x * 0.30),
       node(MINLAT + span_y * 0.78, MINLON + span_x * 0.30),
       node(MINLAT + span_y * 0.78, MINLON + span_x * 0.20)]
way(ids, [("natural", "water"), ("name", "龙王潭")], area=True)

# POI 节点
pois = ["城关区政府", "八廓街派出所", "光明港琼甜茶馆", "雪域餐厅", "人民医院门诊部",
        "拉萨市第一小学", "宗角禄康公园", "达孜县委", "冲赛康市场", "团结新村社区",
        "嘎玛贡桑街道办", "热木其社区", "扎基寺", "色拉寺", "西藏大学", "布达拉宫"]
for i, name in enumerate(pois):
    lat = MINLAT + span_y * (0.08 + 0.86 * ((i * 37) % 97) / 97.0)
    lon = MINLON + span_x * (0.05 + 0.90 * ((i * 61) % 89) / 89.0)
    node(lat, lon, [("amenity", ["school", "police", "cafe", "restaurant", "hospital"][i % 5]),
                    ("name", name)])

out.append('</osm>')
open(out_path, "w", encoding="utf-8").write("\n".join(out))
print("written", len(out), "lines")
