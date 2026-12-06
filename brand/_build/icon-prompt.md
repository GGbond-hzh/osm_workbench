# OSM 数据工作台 · 图标生成提示词

## 主提示词（英文，推荐给 Midjourney / Flux / SD / Nano Banana / 即梦）

```
Flat vector app icon for a desktop GIS tool that processes OpenStreetMap road data.
Square canvas, centered composition, generous even margin.
One rounded-square map tile in vivid cobalt blue (#1A5EFF) fills about 80% of the canvas.
Inside the tile, a single white road is carved out as pure negative space:
a thick uniform stroke that enters from the tile's bottom edge, turns 90 degrees
to the right, and stops short — leaving a small solid blue node at the open end,
separated by a clean white gap, so the road reads as a dangling, not-yet-connected end.
Strict geometric construction, uniform stroke width about 9% of the canvas,
crisp edges, optical centering.
Exactly two colors: cobalt blue and white.
No outline, no gradient, no shadow, no texture, no glow, no 3D.
Minimal, calm, technical, premium developer-tool aesthetic.
The silhouette must remain readable when scaled down to 32 pixels.
```

**Negative prompt**

```
orange, warm colors, red, amber, gradient, bevel, emboss, 3D render, drop shadow,
glow, texture, grain, noise, photorealism, photo, mockup, device frame, background
scene, text, letters, numbers, logo wordmark, multiple icons, grid of icons,
cluttered detail, hairlines, dark background, black background, earth globe,
map pin, magnifier, paper fold, sticker, badge, circular ring
```

**参数**

- Midjourney：`--ar 1:1 --style raw --v 6.1`
- Flux / SD：1024×1024，steps 28，CFG 4.5，采样 Euler
- 一次出 8–12 张，只挑"缩小到 32px 还能看出方框 + 一条路"的那几张

## 变体（想要别的母题就替换主提示词里"Inside the tile…"那一段）

**B · 两条路交叉**
```
Inside the tile, two white roads cross at a slight offset angle, dividing the tile
into four blocks of clearly unequal size, one road thinner than the other so the
hierarchy reads as main road and side street.
```

**C · 缺角瓦片**
```
The tile loses one square notch at its bottom-right edge, clean right angles,
so it reads as an incomplete tile — a piece of map data still missing.
```

## 中文版（给中文模型）

```
桌面 GIS 工具的应用图标，处理 OpenStreetMap 路网数据。
正方形画布，构图居中，四周留白均匀。
一枚钴蓝色（#1A5EFF）圆角方块地图瓦片，占画面约 80%。
瓦片内部用纯白色负形刻出一条路：等宽粗线从瓦片底边进入，向右转 90 度后停住，
开口处留出一枚钴蓝色实心节点，与路之间有一道干净的白色间隙，
读作"运条尚未接通的路端"。
严格几何构成，笔画宽度约为画布的 9%，边缘干净，光学居中。
只用两种颜色：钴蓝与白。
不要描边、渐变、投影、纹理、发光、立体。
极简、克制、技术感、专业开发工具的气质。
缩小到 32 像素仍要能辨认出"方框 + 一条路"。
```

## 生成之后

生成的位图只能当**参考稿**：边缘是像素化的、比例不可控、直接转 PNG 会有糊边。
挑中哪一张，我按它的构图用参数化几何重画成干净的两档 PNG（1024 / 512），
四态（彩色 / 单色 / 反白 / 圆角容器）与横版字标一起补齐。
