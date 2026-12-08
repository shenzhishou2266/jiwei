"""从 200x200 主图生成多尺寸 Windows 图标（app/resources/icon/jiwei.ico）。

这个 .ico 是 exe 图标（桌面快捷方式 / 资源管理器 / 任务栏）、托盘图标，也是 Qt 侧所有
窗口标题栏/任务栏图标的来源。它原先只有一张 200x200 的 DIB：Windows 找不到合适档位就
自己缩，16（标题栏）、20/24（小图标视图）、32（任务栏）、48/96（桌面）、256（超大图标）
各档都得现场缩，小档位缩出来糊成一团。

现在按 Windows 常见档位各出一帧：

    16 20 24 32 40 48 64 96 128 256

**不是把主图缩下去，而是量出几何后按各档位直接画**。主图是"一个内切圆 + 抠空的 L 形
指针和三个圆点"，几何很简单；缩下去时 18px 宽的指针在 32 档只剩 2.9px，重采样会把它
摊成一条渐变，而直接画是一条边缘干净的实心线。小档位（<=48）再补一步**笔画吸附**：
把指针粗细取整（边长偶数时取偶数）、中心线取整，边就落在整数像素上——16 档的指针本来
只有 1.44px 宽，不吸附就是一条半透明的虚影。

几何按连续坐标从主图量（沿扫描线找 alpha 过 0.5 的亚像素位置），`--check` 会报告量到的
数值与 200 档的回画误差，换主图时先看这两个数。

用法：
    python scripts/make-icon.py            # 由 app/resources/icon/jiwei.png 重建 .ico
    python scripts/make-icon.py --check    # 只核对现有 .ico 的档位，不写文件
"""

from __future__ import annotations

import argparse
import io
import struct
import sys
from pathlib import Path

import numpy as np
from PIL import Image, ImageDraw

# Windows 各档图标尺寸（逻辑像素）。16/32 是标题栏与任务栏，48/96 是桌面，
# 256 是资源管理器"超大图标"视图。
SIZES = (16, 20, 24, 32, 40, 48, 64, 96, 128, 256)

# 256 存 PNG（ICO 惯例），其余档存 32bpp DIB
PNG_FROM = 256

# 笔画吸附只在小档位做：更大的档位本来够粗，照几何值画即可，不必为了对齐改比例
SNAP_UP_TO = 48

# 绘制用的超采样倍数（画完用 BOX 缩回目标档位）
SUPERSAMPLE = 8

# 主图的参考尺寸（几何量出来是 0..200 的连续坐标）
TILE = 200.0

ROOT = Path(__file__).resolve().parent.parent
MASTER = ROOT / "app" / "resources" / "icon" / "jiwei.png"
TARGET = ROOT / "app" / "resources" / "icon" / "jiwei.ico"


def load_master(path: Path) -> Image.Image:
    image = Image.open(path)
    if image.mode != "RGBA":
        image = image.convert("RGBA")
    if image.width != image.height:
        raise SystemExit(f"主图必须是正方形：{path} 为 {image.size}")
    return image


def crossings(profile: np.ndarray) -> list[tuple[float, bool]]:
    """一维 alpha 剖面上所有 0.5 交点，按位置排列。"""
    values = np.asarray(profile, dtype=float) / 255.0
    found = []
    for i in range(len(values) - 1):
        a, b = values[i], values[i + 1]
        if a < 0.5 <= b:
            found.append((i + (0.5 - a) / (b - a), True))
        elif a >= 0.5 > b:
            found.append((i + (a - 0.5) / (a - b), False))
    return found


def measure(master: Image.Image) -> dict[str, float]:
    """从主图量出时钟几何（连续坐标，主图单位 0..200）。

    四条扫描线就够：过圆心那一行（左点 / 水平指针 / 右点）、y=50 行（竖直指针，两端是
    圆的外沿）、过圆心那一列（竖直指针 + 底部圆点）、x=140 列（水平指针上下沿）。
    """
    alpha = np.asarray(master.convert("RGBA")).astype(int)[:, :, 3]
    mid = master.width // 2
    geo: dict[str, float] = {"cx": 100.0, "cy": 100.0, "r": 100.0}

    row = [pos for pos, _ in crossings(alpha[mid])]
    if len(row) != 6:
        raise SystemExit(f"过圆心那一行的交点应为 6 个（左点/指针/右点），实际 {len(row)}：{row}")
    geo["dot_left_cx"] = (row[0] + row[1]) / 2
    geo["hand_right"] = row[3]
    geo["dot_right_cx"] = (row[4] + row[5]) / 2

    row50 = [pos for pos, _ in crossings(alpha[mid // 2])]
    if len(row50) != 4:
        raise SystemExit(f"y=50 行的交点应为 4 个（圆外沿/竖直指针/圆外沿），实际 {len(row50)}：{row50}")
    geo["hand_left"], geo["hand_right_edge"] = row50[1], row50[2]

    col = [pos for pos, _ in crossings(alpha[:, mid])]
    if len(col) != 4:
        raise SystemExit(f"过圆心那一列的交点应为 4 个（指针/底部圆点），实际 {len(col)}：{col}")
    geo["hand_top"] = col[0]
    geo["dot_bottom_cy"] = (col[2] + col[3]) / 2

    col140 = [pos for pos, _ in crossings(alpha[:, 140])]
    if len(col140) != 4:
        raise SystemExit(f"x=140 列的交点应为 4 个（圆上沿/指针上下沿/圆下沿），实际 {len(col140)}：{col140}")
    geo["hand_top_edge"], geo["hand_bottom_edge"] = col140[1], col140[2]

    geo["thickness"] = geo["hand_right_edge"] - geo["hand_left"]
    return geo


def fill_color(master: Image.Image) -> tuple[int, int, int]:
    """主体色 = 主图里不透明像素中出现最多的那个颜色。"""
    pixels = np.asarray(master).astype(int)
    opaque = pixels[pixels[:, :, 3] > 250]
    colors, counts = np.unique(opaque.reshape(-1, 4), axis=0, return_counts=True)
    best = colors[int(np.argmax(counts))]
    return int(best[0]), int(best[1]), int(best[2])


def stroke_thickness(geo: dict[str, float], size: int) -> float:
    """指针/圆点的粗细（目标档位像素）。小档位取整并对齐到整数像素。"""
    exact = geo["thickness"] * size / TILE
    if size > SNAP_UP_TO:
        return exact
    px = max(2, int(round(exact)))
    if size % 2 == 0 and px % 2 == 1:
        px += 1  # 中心落在整数像素上时，偶数粗细的两条边也落在整数上
    return float(px)


def render(geo: dict[str, float], size: int, fill: tuple[int, int, int]) -> Image.Image:
    """按几何画出该档位（超采样后缩回）。"""
    k = size / TILE
    n = size * SUPERSAMPLE
    center = size / 2.0
    small = size <= SNAP_UP_TO
    snap = (lambda value: float(round(value))) if small else (lambda value: value)

    thick = stroke_thickness(geo, size)
    half = thick / 2.0
    hand_cx = snap((geo["hand_left"] + geo["hand_right_edge"]) / 2 * k)
    dot_len = max(thick, float(round(27 * k)))
    dot_left = snap(geo["dot_left_cx"] * k)
    dot_right = snap(geo["dot_right_cx"] * k)
    dot_bottom = snap(geo["dot_bottom_cy"] * k)
    holes = (
        # 竖直指针：以量到的中心线为准，从顶端画到中心的下沿
        (hand_cx - half, snap(geo["hand_top"] * k), hand_cx + half, center + half),
        # 水平指针
        (hand_cx - half, center - half, snap(geo["hand_right"] * k), center + half),
        # 左 / 右 / 下三个圆点（圆角矩形的短边就是粗细）
        (dot_left - dot_len / 2, center - half, dot_left + dot_len / 2, center + half),
        (dot_right - dot_len / 2, center - half, dot_right + dot_len / 2, center + half),
        (center - half, dot_bottom - dot_len / 2, center + half, dot_bottom + dot_len / 2),
    )

    mask = Image.new("L", (n, n), 0)
    painter = ImageDraw.Draw(mask)
    radius = geo["r"] * n / TILE
    middle = n / 2.0
    painter.ellipse([middle - radius, middle - radius, middle + radius, middle + radius], fill=255)
    for box in holes:
        painter.rounded_rectangle([box[0] * SUPERSAMPLE, box[1] * SUPERSAMPLE,
                                   box[2] * SUPERSAMPLE, box[3] * SUPERSAMPLE],
                                  radius=half * SUPERSAMPLE, fill=0)
    mask = mask.resize((size, size), Image.BOX)

    frame = Image.new("RGBA", (size, size), fill + (0,))
    frame.putalpha(mask)
    return frame


def mask_bytes(frame: Image.Image) -> bytes:
    """AND 掩码位图（1bpp，1=透明，自下而上，行 4 字节对齐）。

    取该档位 alpha 过 50% 的位置，也就是这一档实际画出来的实心轮廓。掩码只在"没有
    alpha 通道"或小图标的传统绘制路径上被系统读取；有 alpha 时 Windows 走 alpha 合成
    （实测桌面 96 档的圆形外缘是平滑抗锯齿，用的就是 alpha）。
    """
    size = frame.width
    alpha = np.asarray(frame)[:, :, 3]
    bits = (alpha < 128).astype(np.uint8)
    stride = ((size + 31) // 32) * 4
    padded = np.zeros((size, stride), dtype=np.uint8)
    padded[:, : (size + 7) // 8] = np.packbits(bits, axis=1)
    return padded[::-1].tobytes()  # BMP 自下而上


def dib_bytes(frame: Image.Image) -> bytes:
    """32bpp DIB（BITMAPINFOHEADER + 自下而上的 BGRA + AND 掩码）。"""
    size = frame.width
    pixels = np.asarray(frame).astype(np.uint8)
    bgra = pixels[:, :, [2, 1, 0, 3]][::-1]  # BMP 自下而上
    header = struct.pack(
        "<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, size * size * 4, 0, 0, 0, 0
    )
    return header + bgra.tobytes() + mask_bytes(frame)


def png_bytes(frame: Image.Image) -> bytes:
    buffer = io.BytesIO()
    frame.save(buffer, format="PNG", optimize=True)
    return buffer.getvalue()


def build_ico(geo: dict[str, float], fill: tuple[int, int, int]) -> bytes:
    frames = []
    for size in SIZES:
        frame = render(geo, size, fill)
        data = png_bytes(frame) if size >= PNG_FROM else dib_bytes(frame)
        frames.append((size, data))

    out = bytearray(struct.pack("<HHH", 0, 1, len(frames)))
    offset = 6 + 16 * len(frames)
    for size, data in frames:
        dim = 0 if size >= 256 else size  # 目录项里 256 及以上写 0（字段只有 1 字节）
        out += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(data), offset)
        offset += len(data)
    for _, data in frames:
        out += data
    return bytes(out)


def read_sizes(path: Path) -> list[int]:
    raw = path.read_bytes()
    _, kind, count = struct.unpack("<HHH", raw[:6])
    if kind != 1:
        raise SystemExit(f"{path} 不是 ICO（type={kind}）")
    sizes = []
    for i in range(count):
        width = raw[6 + 16 * i]
        sizes.append(256 if width == 0 else width)
    return sizes


def main() -> int:
    parser = argparse.ArgumentParser(description="重建 app/resources/icon/jiwei.ico")
    parser.add_argument("--check", action="store_true", help="只报告现有 .ico 的档位")
    args = parser.parse_args()

    if args.check:
        if not TARGET.exists():
            print(f"缺少 {TARGET}", file=sys.stderr)
            return 1
        sizes = read_sizes(TARGET)
        print(f"{TARGET.relative_to(ROOT)}: {len(sizes)} 帧 {sizes}")
        missing = [s for s in SIZES if s not in sizes]
        print("缺少档位：" + (", ".join(map(str, missing)) if missing else "无"))
        return 1 if missing else 0

    master = load_master(MASTER)
    geo = measure(master)
    fill = fill_color(master)
    print(f"主图 {MASTER.relative_to(ROOT)}: {master.width}x{master.height}  主体色 "
          f"#{fill[0]:02X}{fill[1]:02X}{fill[2]:02X}")
    for key in ("cx", "cy", "r", "thickness", "hand_top", "hand_right",
                "dot_left_cx", "dot_right_cx", "dot_bottom_cy"):
        print(f"    {key:14} {geo[key]:7.2f}")
    # 回画 200 档与主图比一下：几何量歪了（交点数量对不上会直接报错，但位置可能偏）时看这个数
    back = np.asarray(render(geo, 200, fill)).astype(float)
    reference = np.asarray(master).astype(float)
    print(f"    回画 200 档 alpha 平均差 {np.abs(back[:, :, 3] - reference[:, :, 3]).mean():.2f}")

    TARGET.write_bytes(build_ico(geo, fill))
    print(f"已写出 {TARGET.relative_to(ROOT)}: {TARGET.stat().st_size} 字节，"
          f"{len(SIZES)} 帧 {list(SIZES)}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
