# -*- coding: utf-8 -*-
"""把矢量主稿光栅化成整套应用图标：PNG 多档 + Windows .ico + macOS .icns。

输入
  icon-master.svg  唯一矢量主稿（折叠地图 + 定位针 + 磁镜/光标/比例尺/柱状图 + 工具箱齿轮）

所有档位都从同一份主稿渲染，不另做简化稿——程序标题栏（16/24）、任务栏（32）
和关于框（256）必须是同一图形，换一套简化画法会让人以为图标不一致。

关于补白底：主稿是从位图描摹来的，纸张与街区缝隙原本靠一整块白色底板衬着，
描摹稿里把它们做成了透明孔（内部 22 万像素是透明的）。直接输出透明 PNG，
这些缝隙在深色背景/深色任务栏上会露出底色，图标就碎了。所以每档先按图形轮廓
做一次形态学闭运算、把轮廓内部的空腔灌成白色，再把图形叠上去——外轮廓外仍然
是透明，和位图原稿逐像素一致（已用「叠白底 vs 白底原稿」对比验证为 0 差异）。

渲染走 svg2png.exe（Qt QSvgRenderer）。按 4 倍目标像素渲染后再降采样，
降采样用预乘 alpha，小尺寸边缘更干净。

输出  brand/icon/{png,ico,icns,vector} + preview.png
"""
import os
import struct
import subprocess
import sys
from io import BytesIO

from PIL import Image, ImageDraw, ImageFilter

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.abspath(os.path.join(HERE, "..", ".."))
SVG_MASTER = os.path.join(HERE, "icon-master.svg")
RENDER = os.path.join(HERE, "svg2png.exe")
OUT = os.path.join(ROOT, "brand", "icon")

PNG_SIZES = [1024, 512, 256, 128, 96, 64, 48, 40, 32, 24, 20, 16]
ICO_SIZES = [256, 128, 64, 48, 40, 32, 24, 20, 16]
ICNS_MAP = [
    ("icp4", 16), ("icp5", 32), ("icp6", 64),
    ("ic07", 128), ("ic08", 256), ("ic09", 512), ("ic10", 1024),
    ("ic11", 32), ("ic12", 64), ("ic13", 256), ("ic14", 512),
]
SUPERSAMPLE = 4


def raster(svg, px, path):
    subprocess.run([RENDER, svg, path, str(px)], check=True, stdout=subprocess.DEVNULL)
    im = Image.open(path).convert("RGBA")
    im.load()
    if im.size != (px, px):
        raise SystemExit(f"渲染尺寸不符: {path} {im.size}")
    return im


def white_backing(im, kernel):
    """按图形轮廓补一层白底：轮廓内部（含街道缝隙）填白，轮廓外保持透明。"""
    px = im.size[0]
    alpha = im.split()[3]
    ink = alpha.point(lambda v: 255 if v > 8 else 0)
    kernel = kernel | 1                                  # 形态学核必须是奇数

    grown = ink.filter(ImageFilter.MaxFilter(kernel))    # 闭运算前半：膨胀
    outside = grown.point(lambda v: 255 - v)             # 255 = 还没被灌到
    for seed in ((0, 0), (px - 1, 0), (0, px - 1), (px - 1, px - 1),
                 (px // 2, 0), (px // 2, px - 1), (0, px // 2), (px - 1, px // 2)):
        if outside.getpixel(seed) == 255:
            ImageDraw.floodfill(outside, seed, 128, thresh=0)   # 从画布外灌水
    solid = outside.point(lambda v: 0 if v == 128 else 255)
    solid = solid.filter(ImageFilter.MinFilter(kernel))  # 闭运算后半：收回外扩的光晕

    white = Image.new("RGBA", im.size, (255, 255, 255, 255))
    white.putalpha(solid)
    return Image.alpha_composite(white, im)


def render(size, path):
    big = min(2048, max(640, size * SUPERSAMPLE))
    tmp = os.path.join(HERE, "_tmp_render.png")
    im = white_backing(raster(SVG_MASTER, big, tmp), max(9, round(big * 15 / 1024)))
    os.remove(tmp)
    if big != size:
        # RGBa 是预乘 alpha 模式：降采样时不会在透明边缘渗出一圈灰/白边
        im = im.convert("RGBa").resize((size, size), Image.LANCZOS).convert("RGBA")
    im.save(path)
    return im


def ico_bytes(sizes, images, bitmap_format):
    """让 Pillow 写一个只用给定尺寸的 .ico，返回原始字节。"""
    base = images[max(sizes)]
    buf = BytesIO()
    base.save(buf, format="ICO", sizes=[(s, s) for s in sizes],
              append_images=[images[s] for s in sizes if images[s] is not base],
              bitmap_format=bitmap_format)
    return buf.getvalue()


def merge_ico(parts):
    """把若干 .ico 的图块拼成一个：表头重排、数据区重排、offset 重算。"""
    entries = []
    for blob in parts:
        count = struct.unpack_from("<H", blob, 4)[0]
        for i in range(count):
            w, h, _, _, planes, bits, size, off = struct.unpack_from(
                "<BBBBHHII", blob, 6 + i * 16)
            entries.append((w or 256, h or 256, planes, bits, blob[off: off + size]))
    entries.sort(key=lambda t: t[0], reverse=True)
    index, body, offsets = b"", b"", []
    cursor = 6 + 16 * len(entries)
    for *_, data in entries:
        offsets.append(cursor)
        cursor += len(data)
        body += data
    for (w, h, planes, bits, data), off in zip(entries, offsets):
        index += struct.pack("<BBBBHHII", 0 if w >= 256 else w, 0 if h >= 256 else h,
                             0, 0, planes, bits, len(data), off)
    return struct.pack("<HHH", 0, 1, len(entries)) + index + body


def build_icns(path):
    chunks = []
    for code, size in ICNS_MAP:
        with open(os.path.join(OUT, "png", f"osm_workbench-{size}.png"), "rb") as f:
            data = f.read()
        chunks.append(code.encode("ascii") + struct.pack(">I", len(data) + 8) + data)
    body = b"".join(chunks)
    with open(path, "wb") as f:
        f.write(b"icns" + struct.pack(">I", len(body) + 8) + body)


def contact_sheet(images, path):
    tiles = [256, 128, 64, 48, 32, 24, 16]
    cell, pad = 264, 16
    w = pad + (cell + pad) * len(tiles)
    h = pad * 2 + cell * 2 + 26
    card = Image.new("RGB", (w, h), (255, 255, 255))
    d = ImageDraw.Draw(card)
    for i, size in enumerate(tiles):
        x = pad + i * (cell + pad)
        for row, bg in enumerate(((240, 243, 247), (28, 31, 38))):
            y = pad + row * (cell + 8)
            d.rectangle([x, y, x + cell, y + cell], fill=bg)
            t = images[size]
            card.paste(t, (x + (cell - size) // 2, y + (cell - size) // 2), t)
        d.text((x + 4, pad + cell + 8), f"{size}px", fill=(90, 96, 108))
    card.save(path)


def main():
    for sub in ("png", "ico", "icns", "vector"):
        os.makedirs(os.path.join(OUT, sub), exist_ok=True)

    images = {}
    for size in PNG_SIZES:
        images[size] = render(size, os.path.join(OUT, "png", f"osm_workbench-{size}.png"))

    # 256 用 PNG 压缩（现代惯例），其余用 BMP（兼容老外壳与第三方工具）
    parts = [ico_bytes([256], images, "png"),
             ico_bytes([s for s in ICO_SIZES if s != 256], images, "bmp")]
    with open(os.path.join(OUT, "ico", "osm_workbench.ico"), "wb") as f:
        f.write(merge_ico(parts))

    build_icns(os.path.join(OUT, "icns", "osm_workbench.icns"))
    contact_sheet(images, os.path.join(OUT, "preview.png"))

    with open(SVG_MASTER, "rb") as f, \
            open(os.path.join(OUT, "vector", "osm_workbench.svg"), "wb") as g:
        g.write(f.read())

    for s in PNG_SIZES:
        print("png %-5d ok" % s)
    print("ico / icns / preview 完成 ->", OUT)


if __name__ == "__main__":
    sys.exit(main())
