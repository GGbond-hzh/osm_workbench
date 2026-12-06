# -*- coding: utf-8 -*-
"""绘制工具库 v2：街区式地图 + 元件。"""
import math
from PIL import Image, ImageDraw

S = 2048
K = S / 1024.0

BLUE = (27, 110, 243)
BLUE_D = (11, 62, 120)
BLUE_M = (18, 86, 190)
GRAY = (226, 233, 242)
GRAY_D = (205, 214, 226)
WHITE = (255, 255, 255)
GREEN = (108, 198, 124)
GREEN_D = (62, 164, 88)
WATER = (92, 178, 242)
RED = (238, 72, 72)
ORANGE = (255, 162, 26)
YELLOW = (255, 197, 61)
INK = (16, 38, 72)


def sc(*v):
    return [x * K for x in v]


def rr(d, box, r, fill=None, outline=None, w=0):
    d.rounded_rectangle(sc(*box), radius=r * K, fill=fill, outline=outline, width=int(w * K))


def circle(d, c, r, fill):
    d.ellipse(sc(c[0] - r, c[1] - r, c[0] + r, c[1] + r), fill=fill)


def ring(d, c, ro, rw, fill, core=WHITE):
    circle(d, c, ro, fill)
    circle(d, c, ro - rw, core)


def poly(d, pts, fill):
    d.polygon([(x * K, y * K) for x, y in pts], fill=fill)


def line(d, pts, w, color, caps=True):
    p = [(x * K, y * K) for x, y in pts]
    d.line(p, fill=color, width=int(w * K), joint="curve")
    if caps:
        r = w * K / 2
        for x, y in p:
            d.ellipse([x - r, y - r, x + r, y + r], fill=color)


def mask_rr(box, r):
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).rounded_rectangle(sc(*box), radius=r * K, fill=255)
    return m


def mask_circle(c, rad):
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).ellipse(sc(c[0] - rad, c[1] - rad, c[0] + rad, c[1] + rad), fill=255)
    return m


def map_sheet(base, box, radius=30, park=(1, 0), water=(3, 2), big=34, pois=True,
              pin_at=None, margin=0):
    """街区式地图：白纸 + 灰街区（缝隙即街道）+ 一条主干道 + 绿地/水面 + POI/定位针。"""
    x0, y0, x1, y1 = box
    w, h = x1 - x0, y1 - y0
    layer = Image.new("RGB", (S, S), WHITE)
    ld = ImageDraw.Draw(layer)

    xs = [0.0, 0.20, 0.46, 0.72, 1.0]
    ys = [0.0, 0.33, 0.63, 1.0]
    gap = 19
    for i in range(len(xs) - 1):
        for j in range(len(ys) - 1):
            bx0 = x0 + w * xs[i] + gap / 2
            bx1 = x0 + w * xs[i + 1] - gap / 2
            by0 = y0 + h * ys[j] + gap / 2
            by1 = y0 + h * ys[j + 1] - gap / 2
            color = GRAY
            if (i, j) == park:
                color = GREEN
            elif (i, j) == water:
                color = WATER
            rr(ld, (bx0, by0, bx1, by1), 12, fill=color)

    # 主干道：白色斜路
    line(ld, [(x0 + w * 0.02, y0 + h * 0.86), (x0 + w * 0.42, y0 + h * 0.52),
              (x0 + w * 0.62, y0 + h * 0.18), (x0 + w * 0.98, y0 + h * 0.06)],
         big, WHITE)

    base.paste(layer, (0, 0), mask_rr(box, radius))

    d = ImageDraw.Draw(base)
    if pois:
        ring(d, (x0 + w * 0.30, y0 + h * 0.22), 21, 8, ORANGE)
        ring(d, (x0 + w * 0.80, y0 + h * 0.44), 21, 8, ORANGE)
    if pin_at:
        pin(d, pin_at, 66)
    return base


def pin(d, c, r, color=RED, hole=0.42):
    cx, cy = c
    circle(d, (cx, cy), r, color)
    poly(d, [(cx - r * 0.70, cy + r * 0.70), (cx + r * 0.70, cy + r * 0.70),
             (cx, cy + r * 1.92)], color)
    circle(d, (cx, cy), r * hole, WHITE)


def magnifier(d, c, r, handle_deg=48, frame=BLUE_D, lens=WHITE):
    cx, cy = c
    a = math.radians(handle_deg)
    ex = cx + math.cos(a) * r * 1.62
    ey = cy + math.sin(a) * r * 1.62
    line(d, [(cx + math.cos(a) * r * 0.86, cy + math.sin(a) * r * 0.86), (ex, ey)], r * 0.34, frame)
    ring(d, (cx, cy), r, r * 0.32, frame, lens)


def cursor(d, tip, size, fill=WHITE, stroke=BLUE_D):
    x, y = tip
    s = size
    pts = [(x, y), (x, y + s), (x + s * 0.27, y + s * 0.73), (x + s * 0.43, y + s * 1.02),
           (x + s * 0.58, y + s * 0.94), (x + s * 0.43, y + s * 0.67), (x + s * 0.74, y + s * 0.65)]
    poly(d, pts, fill)
    d.line([(px * K, py * K) for px, py in pts] + [(x * K, y * K)],
           fill=stroke, width=int(12 * K), joint="curve")


def rotated_rect(cx, cy, w, h, deg):
    a = math.radians(deg)
    ca, sa = math.cos(a), math.sin(a)
    return [(cx + dx * ca - dy * sa, cy + dx * sa + dy * ca)
            for dx, dy in ((-w / 2, -h / 2), (w / 2, -h / 2), (w / 2, h / 2), (-w / 2, h / 2))]


def ruler(d, c, length, width, deg=42, color=YELLOW, ticks=5):
    cx, cy = c
    poly(d, rotated_rect(cx, cy, length, width, deg), color)
    a = math.radians(deg)
    ca, sa = math.cos(a), math.sin(a)
    for i in range(ticks):
        t = -length / 2 + length * (i + 0.5) / ticks
        for sign in (-1, 1):
            x0 = cx + t * ca - sign * width * 0.30 * sa
            y0 = cy + t * sa + sign * width * 0.30 * ca
            x1 = cx + t * ca - sign * width * 0.08 * sa
            y1 = cy + t * sa + sign * width * 0.08 * ca
            line(d, [(x0, y0), (x1, y1)], 12, INK, caps=False)


def bars(d, x, base_y, heights, w, gap, color=GREEN_D):
    for i, hgt in enumerate(heights):
        rr(d, (x + i * (w + gap), base_y - hgt, x + i * (w + gap) + w, base_y),
           min(12, w * 0.34), fill=color)
