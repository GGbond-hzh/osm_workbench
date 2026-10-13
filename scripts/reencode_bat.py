#!/usr/bin/env python3
"""把仓库里的 .bat 统一成 CRLF 换行 + GBK 编码。

为什么需要这个脚本：cmd.exe 是按当前 OEM 代码页（中文 Windows 是 936）
逐行读批处理文件的，两个坑都会让脚本行为错乱，而且症状都不指向真正的原因：

  · 存成 UTF-8 → 中文变乱码，还会连带吃掉紧随其后的字节（DBK 双字节错位）；
  · 存成 LF 换行 → cmd 读串行，把半行文本当命令执行，报一堆
    "'fI"' 不是内部或外部命令" 之类莫名其妙的错误。

编辑器（VS Code 除外，见 .vscode/settings.json 的 "[bat]" 项）和 sed 之类的
文本工具很容易在保存时把这两样改掉，所以改完 .bat 跑一下本脚本收尾：

    python scripts\\reencode_bat.py            # 处理仓库里全部 .bat
    python scripts\\reencode_bat.py x.bat      # 只处理指定文件

脚本是幂等的，已经正确的文件不会被改动。
"""

from __future__ import annotations

import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

# 按此顺序尝试。纯 ASCII 的文件在哪个编码下都一样；含中文的 GBK 文件几乎
# 不可能同时是合法 UTF-8，所以「UTF-8 能解开」基本就等于「它真的是 UTF-8」，
# 反过来则会把 UTF-8 文件误判成 GBK 乱码。
CANDIDATES = ("utf-8-sig", "utf-8", "gbk")


def decode(data: bytes) -> tuple[str, str]:
    for enc in CANDIDATES:
        try:
            return data.decode(enc), enc
        except UnicodeDecodeError:
            continue
    raise ValueError("既不是 UTF-8 也不是 GBK，无法识别")


def main(argv: list[str]) -> int:
    if argv:
        targets = [Path(a) for a in argv]
    else:
        targets = sorted(ROOT.glob("*.bat")) + sorted((ROOT / "scripts").glob("*.bat"))

    if not targets:
        print("没找到 .bat 文件")
        return 0

    fixed = 0
    for path in targets:
        original = path.read_bytes()
        try:
            text, enc = decode(original)
            # 先把各种换行统一成 \n，再整体转 CRLF，避免出现 \r\r\n
            text = text.replace("\r\n", "\n").replace("\r", "\n")
            normalized = text.replace("\n", "\r\n").encode("gbk")
        except (ValueError, UnicodeEncodeError) as exc:
            print(f"  跳过  {path}  —— {exc}")
            continue

        if normalized == original:
            print(f"  正常  {path}")
        else:
            path.write_bytes(normalized)
            fixed += 1
            print(f"  修正  {path}  —— 原编码 {enc}，已转为 GBK 并把换行统一为 CRLF")

    if fixed:
        print(f"\n共修正 {fixed} 个文件。")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
