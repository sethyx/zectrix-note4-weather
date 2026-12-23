#!/usr/bin/env python3
"""Convert PBM simulator outputs to PNG and generate partial-refresh overlay preview."""

from pathlib import Path
import sys
from PIL import Image, ImageDraw


def main() -> None:
    out_dir = Path(sys.argv[1]) if len(sys.argv) > 1 else Path("sim/output")
    export_2x_dir = Path(sys.argv[2]) if len(sys.argv) > 2 else None
    if export_2x_dir is not None:
        export_2x_dir.mkdir(parents=True, exist_ok=True)

    for pbm in sorted(out_dir.glob("*.pbm")):
        img = Image.open(pbm).convert("RGB")
        png = pbm.with_suffix(".png")
        img.save(png)
        pbm.unlink()
        print(f"Wrote {png}")
        if export_2x_dir is not None:
            up = img.resize((img.width * 2, img.height * 2), resample=Image.Resampling.NEAREST)
            up.save(export_2x_dir / f"{pbm.stem}_2x.png")

    sunny_png = out_dir / "01_sunny_day.png"
    if sunny_png.exists():
        overlay = Image.open(sunny_png).convert("RGB")
        draw = ImageDraw.Draw(overlay)
        # kClockPartialRect = {16, 40, 232, 120}
        x0, y0, w, h = 16, 40, 232, 120
        x1, y1 = x0 + w - 1, y0 + h - 1
        for x in range(x0, x1 + 1, 6):
            draw.line((x, y0, min(x + 3, x1), y0), fill=(220, 40, 40), width=1)
            draw.line((x, y1, min(x + 3, x1), y1), fill=(220, 40, 40), width=1)
        for y in range(y0, y1 + 1, 6):
            draw.line((x0, y, x0, min(y + 3, y1)), fill=(220, 40, 40), width=1)
            draw.line((x1, y, x1, min(y + 3, y1)), fill=(220, 40, 40), width=1)
        overlay_path = out_dir / "05_partial_overlay.png"
        overlay.save(overlay_path)
        print(f"Wrote {overlay_path}")


if __name__ == "__main__":
    main()
