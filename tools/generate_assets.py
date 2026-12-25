#!/usr/bin/env python3
"""Generate 1bpp proportional bitmap fonts and 64x64 weather icons for Zectrix Note4."""

from __future__ import annotations

import math
import os
from pathlib import Path
from typing import Dict, Iterable, List, Tuple

from PIL import Image, ImageDraw, ImageFont

REPO_ROOT = Path(__file__).resolve().parent.parent
OUT_DIR = REPO_ROOT / "components" / "zectrix_ui" / "generated"

AVENIR_NEXT = "/System/Library/Fonts/Avenir Next.ttc"
HELVETICA_NEUE = "/System/Library/Fonts/HelveticaNeue.ttc"


def pick_font(path: str, index: int, size: int) -> ImageFont.FreeTypeFont:
    if Path(path).exists():
        return ImageFont.truetype(path, size, index=index)
    return ImageFont.truetype(HELVETICA_NEUE, size, index=0)


def pack_1bpp_from_alpha(img: Image.Image, threshold: int) -> Tuple[int, int, bytes]:
    w, h = img.size
    stride = (w + 7) // 8
    out = bytearray(stride * h)
    px = img.load()
    for y in range(h):
        for x in range(w):
            if px[x, y] >= threshold:
                out[y * stride + (x >> 3)] |= 1 << (7 - (x & 7))
    return w, h, bytes(out)


def render_font_header(
    filename: str,
    symbol_prefix: str,
    font_path: str,
    font_index: int,
    pixel_size: int,
    chars: Dict[int, str],
    threshold: int = 128,
    tabular_digits: bool = False,
    center_punct_to_digits: bool = False,
) -> None:
    font = pick_font(font_path, font_index, pixel_size)
    ascent, descent = font.getmetrics()

    rendered: Dict[int, Tuple[int, int, int, int, int, bytes]] = {}
    max_digit_adv = 0

    for code, ch in sorted(chars.items()):
        # Use mask directly for accurate glyph bbox & advance
        adv = max(1, int(round(font.getlength(ch))))
        bbox = font.getbbox(ch, anchor="ls")
        if ch == " " or bbox is None or bbox[2] <= bbox[0] or bbox[3] <= bbox[1]:
            rendered[code] = (0, 0, 0, 0, adv, b"")
            continue

        x0, y0, x1, y1 = bbox
        pad = 2
        cw = (x1 - x0) + pad * 2
        ch_h = (y1 - y0) + pad * 2
        canvas = Image.new("L", (cw, ch_h), 0)
        draw = ImageDraw.Draw(canvas)
        # Draw with baseline at y = -y0 + pad, x = -x0 + pad
        draw.text((-x0 + pad, -y0 + pad), ch, font=font, fill=255, anchor="ls")

        # Trim empty border rows/cols after thresholding
        px = canvas.load()
        min_x, min_y = cw, ch_h
        max_x, max_y = -1, -1
        for yy in range(ch_h):
            for xx in range(cw):
                if px[xx, yy] >= threshold:
                    min_x = min(min_x, xx)
                    min_y = min(min_y, yy)
                    max_x = max(max_x, xx)
                    max_y = max(max_y, yy)

        if max_x < min_x or max_y < min_y:
            rendered[code] = (0, 0, 0, 0, adv, b"")
            continue

        cropped = canvas.crop((min_x, min_y, max_x + 1, max_y + 1))
        gw, gh, bitmap = pack_1bpp_from_alpha(cropped, threshold)
        # x_offset relative to cursor, y_offset relative to baseline (negative = above baseline)
        x_off = x0 - pad + min_x
        y_off = y0 - pad + min_y
        rendered[code] = (gw, gh, x_off, y_off, adv, bitmap)
        if ord("0") <= code <= ord("9"):
            max_digit_adv = max(max_digit_adv, adv)

    if tabular_digits and max_digit_adv > 0:
        for code in range(ord("0"), ord("9") + 1):
            if code in rendered:
                gw, gh, x_off, y_off, adv, bitmap = rendered[code]
                if gw > 0:
                    # Center glyph horizontally within tabular cell
                    x_off = (max_digit_adv - gw) // 2
                rendered[code] = (gw, gh, x_off, y_off, max_digit_adv, bitmap)

    if center_punct_to_digits and ord("0") in rendered:
        d_top = rendered[ord("0")][3]
        d_bot = d_top + rendered[ord("0")][1]
        d_mid = (d_top + d_bot) / 2.0
        for code in (ord(":"), ord("-")):
            if code in rendered:
                gw, gh, x_off, y_off, adv, bitmap = rendered[code]
                if gh > 0:
                    y_off = int(round(d_mid - gh / 2.0))
                    rendered[code] = (gw, gh, x_off, y_off, adv, bitmap)

    first_code = min(chars.keys())
    last_code = max(chars.keys())

    # Baseline and line height
    min_y_off = min((v[3] for v in rendered.values() if v[1] > 0), default=-ascent)
    max_bottom = max((v[3] + v[1] for v in rendered.values() if v[1] > 0), default=descent)
    baseline = -min_y_off
    line_height = max(1, max_bottom - min_y_off)

    bitmaps_blob = bytearray()
    glyph_entries: List[str] = []

    for code in range(first_code, last_code + 1):
        if code not in rendered:
            glyph_entries.append("    {0, 0, 0, 0, 0, 0},")
            continue
        gw, gh, x_off, y_off, adv, bmp = rendered[code]
        offset = len(bitmaps_blob)
        bitmaps_blob.extend(bmp)
        label = repr(chars[code]) if 32 <= code <= 126 else f"0x{code:02X}"
        glyph_entries.append(
            f"    {{{gw}, {gh}, {x_off}, {y_off}, {adv}, {offset}}},  // {label}"
        )

    lines: List[str] = [
        "#pragma once",
        "",
        '#include "zectrix_bitmap_font.h"',
        "",
        "namespace zectrix::ui::assets {",
        "",
        f"inline constexpr uint8_t k{symbol_prefix}Bitmaps[] = {{",
    ]

    for i in range(0, len(bitmaps_blob), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in bitmaps_blob[i : i + 16])
        lines.append(f"    {chunk},")
    if not bitmaps_blob:
        lines.append("    0x00,")
    lines.append("};")
    lines.append("")
    lines.append(f"inline constexpr Glyph k{symbol_prefix}Glyphs[] = {{")
    lines.extend(glyph_entries)
    lines.append("};")
    lines.append("")
    lines.extend(
        [
            f"inline constexpr BitmapFont k{symbol_prefix} = {{",
            f"    {first_code},",
            f"    {last_code},",
            f"    {line_height},",
            f"    {baseline},",
            f"    k{symbol_prefix}Glyphs,",
            f"    k{symbol_prefix}Bitmaps,",
            "};",
            "",
            "}  // namespace zectrix::ui::assets",
            "",
        ]
    )

    out_path = OUT_DIR / filename
    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(
        f"Generated {out_path.name}: {len(chars)} glyphs, line_height={line_height}, "
        f"baseline={baseline}, bitmap_bytes={len(bitmaps_blob)}"
    )


# ---------------------------------------------------------------------------
# 64x64 Weather Icons (4x supersampled 256x256 -> crisp 64x64 1bpp)
# ---------------------------------------------------------------------------

S = 4  # Supersampling scale -> 256x256 canvas


def new_icon_canvas() -> Tuple[Image.Image, ImageDraw.ImageDraw]:
    img = Image.new("L", (64 * S, 64 * S), 0)  # 0 = background, 255 = ink
    return img, ImageDraw.Draw(img)


def draw_sun(draw: ImageDraw.ImageDraw, cx: int, cy: int, r: int, ray_len: int, w: int) -> None:
    cx, cy, r, ray_len, w = cx * S, cy * S, r * S, ray_len * S, w * S
    draw.ellipse((cx - r, cy - r, cx + r, cy + r), outline=255, width=w)
    # Fill inner core slightly smaller or leave bold ring? Solid sun looks super crisp on e-ink:
    ir = r - w // 2
    draw.ellipse((cx - ir, cy - ir, cx + ir, cy + ir), fill=255)
    for i in range(8):
        ang = i * math.pi / 4.0
        r0 = r + 5 * S
        r1 = r0 + ray_len
        x0 = cx + math.cos(ang) * r0
        y0 = cy + math.sin(ang) * r0
        x1 = cx + math.cos(ang) * r1
        y1 = cy + math.sin(ang) * r1
        draw.line((x0, y0, x1, y1), fill=255, width=w)


def draw_moon(draw: ImageDraw.ImageDraw, cx: int, cy: int, r: int) -> None:
    cx, cy, r = cx * S, cy * S, r * S
    draw.ellipse((cx - r, cy - r, cx + r, cy + r), fill=255)
    # Cut out offset circle
    ox, oy = int(r * 0.48), int(-r * 0.25)
    cr = int(r * 0.85)
    draw.ellipse((cx + ox - cr, cy + oy - cr, cx + ox + cr, cy + oy + cr), fill=0)


def draw_star(draw: ImageDraw.ImageDraw, cx: int, cy: int, r: int) -> None:
    cx, cy, r = cx * S, cy * S, r * S
    w = max(2, r // 3)
    draw.line((cx - r, cy, cx + r, cy), fill=255, width=w)
    draw.line((cx, cy - r, cx, cy + r), fill=255, width=w)


def draw_cloud(
    draw: ImageDraw.ImageDraw,
    cx: int,
    cy: int,
    scale: float = 1.0,
    filled: bool = False,
) -> None:
    def p(dx: float, dy: float) -> Tuple[int, int]:
        return int((cx + dx * scale) * S), int((cy + dy * scale) * S)

    def rad(v: float) -> int:
        return int(v * scale * S)

    stroke = max(2 * S, int(3.2 * scale * S))
    # Outer silhouette puffs
    c1x, c1y = p(-11, 2)
    r1 = rad(10)
    c2x, c2y = p(-1, -5)
    r2 = rad(13)
    c3x, c3y = p(12, 1)
    r3 = rad(10)
    bx0, by0 = p(-12, 0)
    bx1, by1 = p(13, 12)

    # Paint solid outer silhouette first
    draw.ellipse((c1x - r1, c1y - r1, c1x + r1, c1y + r1), fill=255)
    draw.ellipse((c2x - r2, c2y - r2, c2x + r2, c2y + r2), fill=255)
    draw.ellipse((c3x - r3, c3y - r3, c3x + r3, c3y + r3), fill=255)
    draw.rectangle((bx0, by0, bx1, by1), fill=255)

    if not filled:
        # Carve inner hollow so cloud has crisp outline on e-ink
        ir1 = r1 - stroke
        ir2 = r2 - stroke
        ir3 = r3 - stroke
        draw.ellipse((c1x - ir1, c1y - ir1, c1x + ir1, c1y + ir1), fill=0)
        draw.ellipse((c2x - ir2, c2y - ir2, c2x + ir2, c2y + ir2), fill=0)
        draw.ellipse((c3x - ir3, c3y - ir3, c3x + ir3, c3y + ir3), fill=0)
        draw.rectangle((bx0, by0 + stroke // 2, bx1, by1 - stroke), fill=0)


def draw_raindrop(draw: ImageDraw.ImageDraw, x: int, y: int, length: int, w: int = 3) -> None:
    x0, y0 = x * S, y * S
    x1, y1 = (x - 3) * S, (y + length) * S
    draw.line((x0, y0, x1, y1), fill=255, width=w * S)
    r = (w * S) // 2
    draw.ellipse((x0 - r, y0 - r, x0 + r, y0 + r), fill=255)
    draw.ellipse((x1 - r, y1 - r, x1 + r, y1 + r), fill=255)


def draw_snowflake(draw: ImageDraw.ImageDraw, cx: int, cy: int, r: int) -> None:
    cx, cy, r = cx * S, cy * S, r * S
    w = 2 * S
    for k in range(3):
        ang = k * math.pi / 3.0
        dx = math.cos(ang) * r
        dy = math.sin(ang) * r
        draw.line((cx - dx, cy - dy, cx + dx, cy + dy), fill=255, width=w)


def draw_lightning(draw: ImageDraw.ImageDraw, cx: int, cy: int) -> None:
    pts = [
        ((cx + 2) * S, (cy - 10) * S),
        ((cx - 5) * S, (cy + 1) * S),
        ((cx + 1) * S, (cy + 1) * S),
        ((cx - 3) * S, (cy + 12) * S),
        ((cx + 7) * S, (cy - 2) * S),
        ((cx + 1) * S, (cy - 2) * S),
    ]
    draw.polygon(pts, fill=255)


def build_weather_icons_header() -> None:
    icons: List[Tuple[str, Image.Image]] = []

    # 0: kUnknown (thermometer / question-cloud)
    img, d = new_icon_canvas()
    draw_cloud(d, 32, 30, scale=0.95)
    font_q = pick_font(AVENIR_NEXT, 0, 22 * S)
    d.text((32 * S, 48 * S), "?", font=font_q, fill=255, anchor="mm")
    icons.append(("Unknown", img))

    # 1: kSunny
    img, d = new_icon_canvas()
    draw_sun(d, 32, 32, r=12, ray_len=8, w=3)
    icons.append(("Sunny", img))

    # 2: kClearNight
    img, d = new_icon_canvas()
    draw_moon(d, 30, 34, r=15)
    draw_star(d, 48, 18, r=4)
    draw_star(d, 50, 34, r=3)
    icons.append(("ClearNight", img))

    # 3: kPartlyCloudy
    img, d = new_icon_canvas()
    draw_sun(d, 22, 23, r=8, ray_len=5, w=3)
    # Mask cloud background before drawing cloud outline
    draw_cloud(d, 36, 38, scale=0.95, filled=True)
    # Carve mask slightly? Better: paint black buffer around cloud, then cloud outline
    img_mask, dm = new_icon_canvas()
    draw_cloud(dm, 36, 38, scale=1.08, filled=True)
    img.paste(0, (0, 0), img_mask)
    draw_cloud(d, 36, 38, scale=0.95, filled=False)
    icons.append(("PartlyCloudy", img))

    # 4: kPartlyCloudyNight
    img, d = new_icon_canvas()
    draw_moon(d, 22, 22, r=10)
    draw_star(d, 46, 15, r=3)
    img_mask, dm = new_icon_canvas()
    draw_cloud(dm, 36, 38, scale=1.08, filled=True)
    img.paste(0, (0, 0), img_mask)
    draw_cloud(d, 36, 38, scale=0.95, filled=False)
    icons.append(("PartlyCloudyNight", img))

    # 5: kCloudy
    img, d = new_icon_canvas()
    draw_cloud(d, 26, 28, scale=0.85, filled=False)
    img_mask, dm = new_icon_canvas()
    draw_cloud(dm, 36, 38, scale=1.05, filled=True)
    img.paste(0, (0, 0), img_mask)
    draw_cloud(d, 36, 38, scale=0.95, filled=False)
    icons.append(("Cloudy", img))

    # 6: kFog
    img, d = new_icon_canvas()
    draw_cloud(d, 32, 24, scale=0.88, filled=False)
    for idx, y in enumerate([41, 48, 55]):
        x0 = (13 if idx != 1 else 17) * S
        x1 = (51 if idx != 1 else 47) * S
        d.line((x0, y * S, x1, y * S), fill=255, width=3 * S)
    icons.append(("Fog", img))

    # 7: kRainy
    img, d = new_icon_canvas()
    draw_cloud(d, 32, 25, scale=0.95, filled=False)
    draw_raindrop(d, 22, 43, 10, w=3)
    draw_raindrop(d, 33, 45, 10, w=3)
    draw_raindrop(d, 44, 43, 10, w=3)
    icons.append(("Rainy", img))

    # 8: kPouring
    img, d = new_icon_canvas()
    draw_cloud(d, 32, 23, scale=0.95, filled=False)
    for rx, ry in [(18, 41), (27, 45), (36, 41), (45, 45)]:
        draw_raindrop(d, rx, ry, 12, w=3)
    icons.append(("Pouring", img))

    # 9: kSnowy
    img, d = new_icon_canvas()
    draw_cloud(d, 32, 24, scale=0.95, filled=False)
    draw_snowflake(d, 21, 47, 5)
    draw_snowflake(d, 34, 52, 5)
    draw_snowflake(d, 45, 46, 5)
    icons.append(("Snowy", img))

    # 10: kLightning
    img, d = new_icon_canvas()
    draw_cloud(d, 32, 23, scale=0.95, filled=False)
    draw_lightning(d, 32, 47)
    draw_raindrop(d, 19, 44, 9, w=3)
    draw_raindrop(d, 46, 44, 9, w=3)
    icons.append(("Lightning", img))

    # 11: kWindy
    img, d = new_icon_canvas()
    w = 3 * S
    for y, x1, arc_r, up in [(22, 42, 6, True), (33, 50, 6, False), (44, 38, 5, False)]:
        d.line((12 * S, y * S, x1 * S, y * S), fill=255, width=w)
        ay = (y - arc_r) if up else (y + arc_r)
        ax0, ay0 = (x1 - arc_r) * S, (ay - arc_r) * S
        ax1, ay1 = (x1 + arc_r) * S, (ay + arc_r) * S
        if up:
            d.arc((ax0, ay0, ax1, ay1), start=200, end=90, fill=255, width=w)
        else:
            d.arc((ax0, ay0, ax1, ay1), start=270, end=150, fill=255, width=w)
    icons.append(("Windy", img))

    lines: List[str] = [
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace zectrix::ui::assets {",
        "",
        "inline constexpr int kWeatherIconSize = 64;",
        "inline constexpr int kWeatherIconStride = 8;",
        "inline constexpr int kWeatherIconBytes = 512;",
        "",
        "inline constexpr uint8_t kWeatherIcons[12][512] = {",
    ]

    for name, hi_img in icons:
        lo_img = hi_img.resize((64, 64), resample=Image.Resampling.BOX)
        _, _, packed = pack_1bpp_from_alpha(lo_img, threshold=110)
        lines.append(f"    {{  // {name}")
        for i in range(0, len(packed), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in packed[i : i + 16])
            lines.append(f"        {chunk},")
        lines.append("    },")

    lines.extend(["};", "", "}  // namespace zectrix::ui::assets", ""])
    out_path = OUT_DIR / "weather_icons_64.h"
    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(f"Generated {out_path.name}: {len(icons)} icons (64x64 1bpp)")

    lines32: List[str] = [
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace zectrix::ui::assets {",
        "",
        "inline constexpr int kWeatherIcon32Size = 32;",
        "inline constexpr int kWeatherIcon32Stride = 4;",
        "inline constexpr int kWeatherIcon32Bytes = 128;",
        "",
        "inline constexpr uint8_t kWeatherIcons32[12][128] = {",
    ]

    for name, hi_img in icons:
        lo32 = hi_img.resize((32, 32), resample=Image.Resampling.BOX)
        _, _, packed32 = pack_1bpp_from_alpha(lo32, threshold=92)
        lines32.append(f"    {{  // {name}")
        for i in range(0, len(packed32), 16):
            chunk = ", ".join(f"0x{b:02X}" for b in packed32[i : i + 16])
            lines32.append(f"        {chunk},")
        lines32.append("    },")

    lines32.extend(["};", "", "}  // namespace zectrix::ui::assets", ""])
    out_path32 = OUT_DIR / "weather_icons_32.h"
    out_path32.write_text("\n".join(lines32), encoding="utf-8")
    print(f"Generated {out_path32.name}: {len(icons)} icons (32x32 1bpp)")


def _emit_1bpp_array(lines: List[str], name: str, data: bytes) -> None:
    lines.append(f"inline constexpr uint8_t {name}[] = {{")
    for i in range(0, len(data), 16):
        chunk = ", ".join(f"0x{b:02X}" for b in data[i : i + 16])
        lines.append(f"    {chunk},")
    lines.append("};")
    lines.append("")


def build_scene_art_header() -> None:
    # House artwork: 184 x 116 (stride = 23 bytes, 2668 bytes per layer)
    hw, hh = 184, 116
    cx = 92
    apex_y = 2
    eave_y = 36
    roof_l, roof_r = 2, 181
    wall_l, wall_r = 16, 168
    floor_y = 114

    sil = Image.new("L", (hw * S, hh * S), 0)
    sd = ImageDraw.Draw(sil)
    sd.rectangle((134 * S, 7 * S, 150 * S, 27 * S), fill=255)
    sd.polygon(
        [
            (cx * S, apex_y * S),
            (roof_r * S, eave_y * S),
            (wall_r * S, eave_y * S),
            (wall_r * S, floor_y * S),
            (wall_l * S, floor_y * S),
            (wall_l * S, eave_y * S),
            (roof_l * S, eave_y * S),
        ],
        fill=255,
    )

    stroke = Image.new("L", (hw * S, hh * S), 0)
    d = ImageDraw.Draw(stroke)
    lw_wall = 2 * S
    lw_roof = 3 * S

    # Chimney + cap lip
    d.line((134 * S, 20 * S, 134 * S, 7 * S), fill=255, width=lw_wall)
    d.line((134 * S, 7 * S, 150 * S, 7 * S), fill=255, width=lw_wall)
    d.line((150 * S, 7 * S, 150 * S, 25 * S), fill=255, width=lw_wall)
    d.line((132 * S, 7 * S, 152 * S, 7 * S), fill=255, width=lw_wall)

    # Walls & floor
    d.line((wall_l * S, eave_y * S, wall_l * S, floor_y * S), fill=255, width=lw_wall)
    d.line((wall_r * S, eave_y * S, wall_r * S, floor_y * S), fill=255, width=lw_wall)
    d.line((wall_l * S, floor_y * S, wall_r * S, floor_y * S), fill=255, width=lw_wall)

    # Roof eaves + pitched gable
    d.line((roof_l * S, eave_y * S, wall_l * S, eave_y * S), fill=255, width=lw_wall)
    d.line((wall_r * S, eave_y * S, roof_r * S, eave_y * S), fill=255, width=lw_wall)
    d.line((roof_l * S, eave_y * S, cx * S, apex_y * S), fill=255, width=lw_roof)
    d.line((cx * S, apex_y * S, roof_r * S, eave_y * S), fill=255, width=lw_roof)
    pr = lw_roof // 2
    d.ellipse((cx * S - pr, apex_y * S - pr, cx * S + pr, apex_y * S + pr), fill=255)
    d.ellipse((roof_l * S - pr, eave_y * S - pr, roof_l * S + pr, eave_y * S + pr), fill=255)
    d.ellipse((roof_r * S - pr, eave_y * S - pr, roof_r * S + pr, eave_y * S + pr), fill=255)

    _, _, house_mask = pack_1bpp_from_alpha(
        sil.resize((hw, hh), resample=Image.Resampling.BOX), threshold=110
    )
    _, _, house_stroke = pack_1bpp_from_alpha(
        stroke.resize((hw, hh), resample=Image.Resampling.BOX), threshold=110
    )

    # Tree artwork: 64 x 108 (stride = 8 bytes, 864 bytes per layer)
    tw, th = 64, 108
    tcx = 32
    tfloor = 106
    puffs = [
        (tcx - 14, 52, 15),
        (tcx + 14, 53, 15),
        (tcx - 10, 34, 15),
        (tcx + 10, 35, 14),
        (tcx, 19, 16),
        (tcx, 46, 19),
    ]

    tsil = Image.new("L", (tw * S, th * S), 0)
    tsd = ImageDraw.Draw(tsil)
    for px, py, r in puffs:
        tsd.ellipse(((px - r) * S, (py - r) * S, (px + r) * S, (py + r) * S), fill=255)
    tsd.line((tcx * S, tfloor * S, tcx * S, 60 * S), fill=255, width=int(3.2 * S))

    tstroke = Image.new("L", (tw * S, th * S), 0)
    ttd = ImageDraw.Draw(tstroke)
    for px, py, r in puffs:
        ttd.ellipse(((px - r) * S, (py - r) * S, (px + r) * S, (py + r) * S), fill=255)

    hole = Image.new("L", (tw * S, th * S), 0)
    hd = ImageDraw.Draw(hole)
    lw = int(2.2 * S)
    for px, py, r in puffs:
        ir = r * S - lw
        hd.ellipse((px * S - ir, py * S - ir, px * S + ir, py * S + ir), fill=255)
    tspx = tstroke.load()
    hpx = hole.load()
    for y in range(th * S):
        for x in range(tw * S):
            if hpx[x, y] > 128:
                tspx[x, y] = 0

    ttd.line((tcx * S, tfloor * S, tcx * S, 32 * S), fill=255, width=int(3.2 * S))
    ttd.line((tcx * S, 52 * S, (tcx - 12) * S, 40 * S), fill=255, width=int(2.2 * S))
    ttd.line((tcx * S, 46 * S, (tcx + 11) * S, 35 * S), fill=255, width=int(2.2 * S))
    ttd.line(((tcx - 6) * S, tfloor * S, (tcx + 6) * S, tfloor * S), fill=255, width=2 * S)

    _, _, tree_mask = pack_1bpp_from_alpha(
        tsil.resize((tw, th), resample=Image.Resampling.BOX), threshold=110
    )
    _, _, tree_stroke = pack_1bpp_from_alpha(
        tstroke.resize((tw, th), resample=Image.Resampling.BOX), threshold=105
    )

    # Suitcase artwork for Away Mode: 76 x 64 (stride = 10 bytes, 640 bytes per layer)
    sw, sh = 76, 64
    slw = int(2.6 * S)
    slw_thin = int(2.0 * S)
    body_box = (6 * S, 18 * S, 69 * S, 58 * S)
    body_r = 7 * S
    handle_box = (26 * S, 6 * S, 49 * S, 26 * S)

    ssil = Image.new("L", (sw * S, sh * S), 0)
    ssd = ImageDraw.Draw(ssil)
    ssd.rounded_rectangle(body_box, radius=body_r, fill=255)
    ssd.rounded_rectangle(handle_box, radius=5 * S, outline=255, width=slw)
    # Little feet at bottom
    ssd.rounded_rectangle((14 * S, 56 * S, 22 * S, 61 * S), radius=2 * S, fill=255)
    ssd.rounded_rectangle((53 * S, 56 * S, 61 * S, 61 * S), radius=2 * S, fill=255)

    sstroke = Image.new("L", (sw * S, sh * S), 0)
    std_draw = ImageDraw.Draw(sstroke)
    # Handle (drawn behind top edge of body)
    std_draw.rounded_rectangle(handle_box, radius=5 * S, outline=255, width=slw)
    # Erase interior of body behind handle bottom so handle joins cleanly
    std_draw.rounded_rectangle(
        (body_box[0] + slw // 2, body_box[1] + slw // 2, body_box[2] - slw // 2, body_box[3] - slw // 2),
        radius=max(1, body_r - slw // 2),
        fill=0,
    )
    # Body outline
    std_draw.rounded_rectangle(body_box, radius=body_r, outline=255, width=slw)
    # Two vertical luggage straps
    std_draw.line((23 * S, 19 * S, 23 * S, 57 * S), fill=255, width=slw_thin)
    std_draw.line((52 * S, 19 * S, 52 * S, 57 * S), fill=255, width=slw_thin)
    # Small luggage tag hanging from right side of handle
    std_draw.line((44 * S, 18 * S, 44 * S, 25 * S), fill=255, width=int(1.6 * S))
    std_draw.rounded_rectangle((39 * S, 25 * S, 49 * S, 37 * S), radius=2 * S, outline=255, width=int(1.8 * S))
    std_draw.line((42 * S, 30 * S, 46 * S, 30 * S), fill=255, width=int(1.4 * S))
    std_draw.line((42 * S, 33 * S, 46 * S, 33 * S), fill=255, width=int(1.4 * S))
    # Feet
    std_draw.rounded_rectangle((14 * S, 57 * S, 22 * S, 61 * S), radius=2 * S, fill=255)
    std_draw.rounded_rectangle((53 * S, 57 * S, 61 * S, 61 * S), radius=2 * S, fill=255)

    _, _, suitcase_mask = pack_1bpp_from_alpha(
        ssil.resize((sw, sh), resample=Image.Resampling.BOX), threshold=110
    )
    _, _, suitcase_stroke = pack_1bpp_from_alpha(
        sstroke.resize((sw, sh), resample=Image.Resampling.BOX), threshold=105
    )

    lines: List[str] = [
        "#pragma once",
        "",
        "#include <cstdint>",
        "",
        "namespace zectrix::ui::assets {",
        "",
        f"inline constexpr int kHouseArtWidth = {hw};",
        f"inline constexpr int kHouseArtHeight = {hh};",
        f"inline constexpr int kHouseArtStride = {(hw + 7) // 8};",
        "",
    ]
    _emit_1bpp_array(lines, "kHouseMask", house_mask)
    _emit_1bpp_array(lines, "kHouseStroke", house_stroke)
    lines.extend(
        [
            f"inline constexpr int kTreeArtWidth = {tw};",
            f"inline constexpr int kTreeArtHeight = {th};",
            f"inline constexpr int kTreeArtStride = {(tw + 7) // 8};",
            "",
        ]
    )
    _emit_1bpp_array(lines, "kTreeMask", tree_mask)
    _emit_1bpp_array(lines, "kTreeStroke", tree_stroke)
    lines.extend(
        [
            f"inline constexpr int kSuitcaseArtWidth = {sw};",
            f"inline constexpr int kSuitcaseArtHeight = {sh};",
            f"inline constexpr int kSuitcaseArtStride = {(sw + 7) // 8};",
            "",
        ]
    )
    _emit_1bpp_array(lines, "kSuitcaseMask", suitcase_mask)
    _emit_1bpp_array(lines, "kSuitcaseStroke", suitcase_stroke)
    lines.extend(["}  // namespace zectrix::ui::assets", ""])

    out_path = OUT_DIR / "scene_art.h"
    out_path.write_text("\n".join(lines), encoding="utf-8")
    print(
        f"Generated {out_path.name}: house={hw}x{hh} ({len(house_mask)} B/layer), "
        f"tree={tw}x{th} ({len(tree_mask)} B/layer), "
        f"suitcase={sw}x{sh} ({len(suitcase_mask)} B/layer)"
    )


def main() -> None:
    OUT_DIR.mkdir(parents=True, exist_ok=True)

    clock_chars = {ord(c): c for c in "0123456789:- "}
    render_font_header(
        filename="font_clock_84.h",
        symbol_prefix="FontClock84",
        font_path=AVENIR_NEXT,
        font_index=0,  # Bold
        pixel_size=76,
        chars=clock_chars,
        threshold=124,
        tabular_digits=True,
        center_punct_to_digits=True,
    )

    temp_chars = {ord(c): c for c in "0123456789.-+ "}
    temp_chars[0x7F] = "\u00b0"
    render_font_header(
        filename="font_temp_42.h",
        symbol_prefix="FontTemp42",
        font_path=AVENIR_NEXT,
        font_index=2,  # Demi Bold
        pixel_size=42,
        chars=temp_chars,
        threshold=120,
        tabular_digits=False,
    )

    ascii_chars = {code: chr(code) for code in range(0x20, 0x7F)}
    ascii_chars[0x7F] = "\u00b0"
    render_font_header(
        filename="font_ui_18.h",
        symbol_prefix="FontUi18",
        font_path=AVENIR_NEXT,
        font_index=2,  # Demi Bold
        pixel_size=18,
        chars=ascii_chars,
        threshold=115,
        tabular_digits=False,
    )

    render_font_header(
        filename="font_ui_15.h",
        symbol_prefix="FontUi15",
        font_path=AVENIR_NEXT,
        font_index=2,  # Demi Bold
        pixel_size=15,
        chars=ascii_chars,
        threshold=90,
        tabular_digits=False,
    )

    render_font_header(
        filename="font_ui_13.h",
        symbol_prefix="FontUi13",
        font_path=AVENIR_NEXT,
        font_index=5,  # Medium
        pixel_size=13,
        chars=ascii_chars,
        threshold=105,
        tabular_digits=False,
    )

    build_weather_icons_header()
    build_scene_art_header()


if __name__ == "__main__":
    main()
