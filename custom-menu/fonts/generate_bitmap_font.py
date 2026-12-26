#!/usr/bin/env python3

import argparse
import subprocess
import warnings
from collections import defaultdict
from pathlib import Path

import yaml
from PIL import Image, ImageDraw, ImageFont


# One glyph per Windows-1252 code; codes < 32 are used for symbols
GLYPH_COUNT = 256


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("font", type=Path, help="TTF/OTF font file")
    parser.add_argument("size", type=int, help="Font pixel size")
    parser.add_argument("-o", "--output", type=Path, help="Output header path")
    parser.add_argument(
        "--name", default="MyFont", help="Base C++ identifier for the font"
    )
    parser.add_argument(
        "--replacement-char",
        default="□",
        help="Glyph used for control chars (ASCII < 32 or 127)",
    )
    parser.add_argument("--overrides", type=Path, help="Path to glyph_overrides.yaml")
    parser.add_argument("--preview", type=Path, help="Path to output preview PNG")
    args = parser.parse_args()

    font = ImageFont.truetype(str(args.font), args.size)
    ascent, descent = font.getmetrics()
    line_gap = int(args.size * 0.2)

    overrides_map = {}
    if args.overrides:
        with args.overrides.open("r", encoding="utf-8") as f:
            overrides_data = yaml.safe_load(f)

        source_fonts = {}
        source_defaults = defaultdict(dict)
        for src_name, src_cfg in overrides_data.get("sources", {}).items():
            src_path = args.overrides.parent / src_cfg["ttf"]["file"]
            source_fonts[src_name] = ImageFont.truetype(
                str(src_path), src_cfg["ttf"].get("size", args.size)
            )
            source_defaults[src_name]["verticalOffset"] = src_cfg["ttf"].get("verticalOffset", 0)
            source_defaults[src_name]["horizontalOffset"] = src_cfg["ttf"].get("horizontalOffset", 0)

        for ov in overrides_data.get("overrides", []):
            if chr(ov["target"]).isprintable():
                warnings.warn(
                    f"Overriding printable character {ov['target']} ({chr(ov['target'])})"
                )

            # Determine vertical offset: override > source default > 0
            v_offset = ov.get("verticalOffset", source_defaults[ov["source"]].get("verticalOffset", 0))
            h_offset = ov.get("horizontalOffset", source_defaults[ov["source"]].get("horizontalOffset", 0))

            overrides_map[ov["target"]] = {
                "name": ov["name"],
                "replacement": ov["replacement"],
                "font": source_fonts[ov["source"]],
                "verticalOffset": v_offset,
                "horizontalOffset": h_offset,
            }

    # Pre-render replacement glyph once
    rep_char = args.replacement_char
    rep_mask = font.getmask(rep_char, mode="L")
    rep_bbox = rep_mask.getbbox() or (0, 0, 0, 0)

    glyphs = []
    bitmap_bytes = bytearray()

    # We keep a memo to reuse identical bitmaps (e.g. control codes)
    bitmap_cache = {}

    def render_char(ch: str, font_to_use=font, vertical_offset=0, horizontal_offset=0):
        # First, detect whitespace / empty glyphs using a simple mask
        raw_mask = font_to_use.getmask(ch, mode="L")
        if not raw_mask.getbbox():
            # whitespace or non-drawing glyph
            return {
                "comment": ch.isprintable() and ch or f"#{ord(ch):02X}",
                "width": 0,
                "height": 0,
                "bearingX": 0,
                "bearingY": 0,
                "advance": font_to_use.getlength(ch),
                "bitmap": b"",
            }

        # Baseline-aware metrics: anchor "ls" = left side on baseline
        x0, y0, x1, y1 = font_to_use.getbbox(ch, mode="L", anchor="ls")

        # Bitmap aligned to the same anchor; top-left is (0, 0) in mask space
        mask = font_to_use.getmask(ch, mode="L", anchor="ls")
        gw, gh = mask.size

        # Convert mask to 8-bit alpha row-major
        bmp = bytearray()
        for y in range(gh):
            for x in range(gw):
                v = mask.getpixel((x, y))  # mask-local coords
                bmp.append(v)

        adv = int(round(font_to_use.getlength(ch)))
        return {
            "comment": ch.isprintable() and ch or f"#{ord(ch):02X}",
            "width": gw,
            "height": gh,
            "bearingX": x0 + horizontal_offset,
            # distance from baseline up to the top of the bitmap (positive)
            "bearingY": -y0 - vertical_offset,
            "advance": adv,
            "bitmap": bytes(bmp),
        }

    for code in range(GLYPH_COUNT):
        if code in overrides_map:
            ov = overrides_map[code]
            ch = chr(ov["replacement"])
            g = render_char(
                ch, font_to_use=ov["font"], vertical_offset=ov["verticalOffset"],
                horizontal_offset=ov["horizontalOffset"]
            )
            g["comment"] = ov["name"]
        elif code < 32 or code == 127:
            ch = rep_char
            g = render_char(ch)
        else:
            # Undefined Windows-1252 codes become U+FFFD
            ch = bytes([code]).decode("cp1252", errors="replace")
            g = render_char(rep_char if ch == "\ufffd" else ch)

        key = (
            g["width"],
            g["height"],
            g["bearingX"],
            g["bearingY"],
            g["advance"],
            g["bitmap"],
        )
        if key in bitmap_cache:
            offset = bitmap_cache[key]
        else:
            offset = len(bitmap_bytes)
            bitmap_bytes.extend(g["bitmap"])
            bitmap_cache[key] = offset

        glyphs.append(
            {
                "comment": g["comment"],
                "width": g["width"],
                "height": g["height"],
                "bearingX": g["bearingX"],
                "bearingY": g["bearingY"],
                "advance": g["advance"],
                "offset": offset,
            }
        )

    # Emit header
    var_base = f"{args.name}_{args.size}".replace("-", "_")

    with args.output.open("w", encoding="utf-8") as f:
        f.write("// Generated by generate_bitmap_font.py\n")
        f.write("#pragma once\n\n")
        f.write("#include <cstdint>\n")
        f.write('#include "clay_fb_renderer.hpp" // BitmapFont, Glyph\n\n')
        f.write(f"namespace fonts {{\n\n")

        # Bitmap array
        f.write(
            f"inline constexpr std::uint8_t {var_base}_bitmap[] = {{ // 8bpp alpha\n"
        )
        line = "    "
        for i, b in enumerate(bitmap_bytes):
            token = f"{b}, "
            if len(line) + len(token) > 80:
                f.write(line + "\n")
                line = "    "
            line += token
        if line.strip():
            f.write(line + "\n")
        f.write("};\n\n")

        # Glyphs
        f.write(f"inline constexpr Glyph {var_base}_glyphs[{GLYPH_COUNT}] = {{\n")
        f.write("  // clang-format off\n")
        for g in glyphs:
            f.write("  { ")
            f.write(
                f"{g['width']:>2}, {g['height']:>2}, "
                f"{g['bearingX']:>2}, {g['bearingY']:>2}, "
                f"{int(round(g['advance'], 0)):>2}, {g['offset']:>4}"
            )
            f.write(f" }},  /* {g['comment']} */\n")
        f.write("  // clang-format on\n")
        f.write("};\n\n")

        # Font instance
        f.write(f"inline constexpr BitmapFont {var_base} = {{\n")
        f.write(f'    "{args.name}", // font name\n')
        f.write(f"    {args.size}, // size\n")
        f.write(f"    {ascent}, // ascent\n")
        f.write(f"    -{descent}, // descent (negative)\n")
        f.write(f"    {line_gap}, // lineGap\n")
        f.write(f"    {var_base}_glyphs,\n")
        f.write(f"    {var_base}_bitmap\n")
        f.write("};\n\n")

        f.write("} // namespace fonts\n")

    subprocess.run(["clang-format", "-i", str(args.output)])
    print(f"Wrote {args.output}")

    if args.preview:
        # Create a preview image
        cols = 16
        rows = GLYPH_COUNT // cols
        cell_width = args.size * 2
        cell_height = args.size * 2
        img_width = cols * cell_width
        img_height = rows * cell_height

        img = Image.new("RGBA", (img_width, img_height), (0, 0, 0, 0))
        draw = ImageDraw.Draw(img)

        # Baseline position within the cell
        # We put the baseline somewhat below the center to accommodate descenders
        baseline_y = int(cell_height * 0.7)

        for code in range(GLYPH_COUNT):
            g = glyphs[code]
            row = code // cols
            col = code % cols

            x_base = col * cell_width + cell_width // 4
            y_base = row * cell_height + baseline_y

            # bearingY is distance from baseline UP to top of bitmap.
            # So top of bitmap = y_base - bearingY
            # bearingX is distance from pen position to left of bitmap.
            # So left of bitmap = x_base + bearingX

            # Reconstruct the bitmap image from bytes
            if g["width"] > 0 and g["height"] > 0:
                # Extract bitmap slice
                offset = g["offset"]
                size = g["width"] * g["height"]
                glyph_bytes = bitmap_bytes[offset: offset + size]

                # Create a temporary image for the glyph
                glyph_img = Image.frombytes("L", (g["width"], g["height"]), glyph_bytes)

                # Draw it onto the preview
                dst_x = x_base + g["bearingX"]
                dst_y = y_base - g["bearingY"]

                # We use the glyph image as a mask to fill with white color
                img.paste((255, 255, 255, 255), (dst_x, dst_y), mask=glyph_img)

            # Draw a faint box around the cell
            draw.rectangle(
                [
                    col * cell_width,
                    row * cell_height,
                    (col + 1) * cell_width,
                    (row + 1) * cell_height,
                ],
                outline=(50, 50, 50),
            )
            # Draw baseline
            draw.line(
                [col * cell_width, y_base, (col + 1) * cell_width, y_base],
                fill=(100, 100, 100),
            )

        img.save(args.preview)
        print(f"Wrote {args.preview}")


if __name__ == "__main__":
    main()
