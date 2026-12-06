#!/usr/bin/env python3
"""Turn a TrueType font into an LVGL 8 font (C file, 1 bit per pixel).

Made for the e-paper display: glyphs are rendered by FreeType (through
Pillow) and thresholded here, so the result is what the panel shows. No
kerning, so a line's width is just the sum of the advances (the Reader
lays out text itself and relies on that).

    python3 tools/make_font.py --font NotoSerif.ttf --size 18 --weight 500 \
        --name book_serif_18 --out src/os/fonts/book_serif_18.c
    python3 tools/make_font.py ... --preview preview.png   # look before building

Needs Pillow. The character set: printable ASCII, Latin-1 and Latin
Extended-A (Dutch, German, French, ...), and typographic punctuation.
"""
import argparse
import sys

from PIL import Image, ImageDraw, ImageFont

RANGES = [
    (0x20, 0x7E),      # ASCII
    (0xA0, 0x17F),     # Latin-1 supplement, Latin Extended-A
    (0x2013, 0x2014),  # en and em dash
    (0x2018, 0x201A),  # single quotes
    (0x201C, 0x201E),  # double quotes
    (0x2022, 0x2022),  # bullet
    (0x2026, 0x2026),  # ellipsis
    (0x2039, 0x203A),  # single guillemets
    (0x20AC, 0x20AC),  # euro
]


def load(path, size, weight):
    font = ImageFont.truetype(path, size)
    if weight:
        try:
            axes = font.get_variation_axes()
            font.set_variation_by_axes([weight if a.get("name", b"") in (b"Weight", "Weight") else a["default"]
                                        for a in axes])
        except OSError:
            print("note: not a variable font, --weight ignored", file=sys.stderr)
    return font


def glyph(font, cp, threshold):
    ch = chr(cp)
    adv = font.getlength(ch)
    x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")  # relative to the baseline origin
    w, h = max(0, x1 - x0), max(0, y1 - y0)
    rows = []
    if w and h:
        img = Image.new("L", (w, h), 0)
        ImageDraw.Draw(img).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
        px = img.load()
        rows = [[1 if px[x, y] >= threshold else 0 for x in range(w)] for y in range(h)]
        # Trim empty rows and columns (thresholding can clear edges).
        while rows and not any(rows[0]):
            rows.pop(0)
            y0 += 1
        while rows and not any(rows[-1]):
            rows.pop()
            y1 -= 1
        if rows:
            while not any(r[0] for r in rows):
                rows = [r[1:] for r in rows]
                x0 += 1
            while not any(r[-1] for r in rows):
                rows = [r[:-1] for r in rows]
        w = len(rows[0]) if rows else 0
        h = len(rows)
    return {
        "adv": int(round(adv * 16)),
        "w": w,
        "h": h,
        "ofs_x": x0 if w else 0,
        "ofs_y": -y1 if h else 0,  # LVGL: bottom of the box above the baseline
        "rows": rows,
    }


def pack(rows):
    bits = [b for r in rows for b in r]
    out = []
    for i in range(0, len(bits), 8):
        chunk = bits[i:i + 8] + [0] * (8 - len(bits[i:i + 8]))
        out.append(sum(b << (7 - j) for j, b in enumerate(chunk)))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--font", required=True)
    ap.add_argument("--size", type=int, required=True)
    ap.add_argument("--weight", type=float, default=0, help="variable fonts: wght axis, e.g. 500")
    ap.add_argument("--threshold", type=int, default=110, help="0-255; lower = bolder")
    ap.add_argument("--name", required=True)
    ap.add_argument("--out")
    ap.add_argument("--preview")
    ap.add_argument("--ranges", help="instead of the Latin set: e.g. 0x1F56E or 0x2190-0x2193,0x1F56E")
    ap.add_argument("--line-height", type=int, help="override (match the fallback font, so mixed text lines up)")
    ap.add_argument("--base-line", type=int, help="override, as --line-height")
    ap.add_argument("--fallback", help="LVGL font used for characters this one lacks, e.g. lv_font_montserrat_28")
    a = ap.parse_args()

    global RANGES
    if a.ranges:
        RANGES = []
        for part in a.ranges.split(","):
            lo, _, hi = part.partition("-")
            RANGES.append((int(lo, 0), int(hi or lo, 0)))
    font = load(a.font, a.size, a.weight)
    ascent, descent = font.getmetrics()
    cps = [cp for lo, hi in RANGES for cp in range(lo, hi + 1)]
    glyphs = {cp: glyph(font, cp, a.threshold) for cp in cps}

    if a.preview:
        sample = ("The quick brown fox jumps over the lazy dog. 0123456789\n"
                  "Ä Ö Ü ä ö ü ß é è ê ë ï ĳ “Quote” ‘single’ – — … €\n"
                  "Het was een koude dag in april; de klokken sloegen dertien.\n"
                  "Größere Überraschungen gab es nicht, sagte Jürgen.")
        lh = ascent + descent + 2
        img = Image.new("1", (40 * a.size, lh * 4 + 8), 1)
        for li, line in enumerate(sample.split("\n")):
            x = 4 * 16
            base = 4 + li * lh + ascent
            for ch in line:
                g = glyphs.get(ord(ch))
                if not g:
                    continue
                for y, r in enumerate(g["rows"]):
                    for xx, b in enumerate(r):
                        px, py = x // 16 + g["ofs_x"] + xx, base - g["ofs_y"] - g["h"] + y
                        if b and 0 <= px < img.width and 0 <= py < img.height:
                            img.putpixel((px, py), 0)
                x += g["adv"]
        img.save(a.preview)

    if not a.out:
        return

    lines = []
    w = lines.append
    w(f"// {a.name}: generated by tools/make_font.py from {a.font.split('/')[-1]}")
    w(f"// size {a.size} px, weight {a.weight or 'default'}, threshold {a.threshold}, 1 bpp. Do not edit.")
    w('#include "lvgl.h"\n')
    if a.fallback:
        w(f"extern const lv_font_t {a.fallback};\n")
    w(f"static LV_ATTRIBUTE_LARGE_CONST const uint8_t glyph_bitmap[] = {{")
    dsc = ["    {.bitmap_index = 0, .adv_w = 0, .box_w = 0, .box_h = 0, .ofs_x = 0, .ofs_y = 0},"]
    idx = 0
    for cp in cps:
        g = glyphs[cp]
        data = pack(g["rows"])
        if data:
            w(f"    /* U+{cp:04X} */ " + ", ".join(f"0x{b:02x}" for b in data) + ",")
        dsc.append(f"    {{.bitmap_index = {idx}, .adv_w = {g['adv']}, .box_w = {g['w']}, .box_h = {g['h']}, "
                   f".ofs_x = {g['ofs_x']}, .ofs_y = {g['ofs_y']}}}, /* U+{cp:04X} */")
        idx += len(data)
    w("    0x00};\n")
    w("static const lv_font_fmt_txt_glyph_dsc_t glyph_dsc[] = {")
    lines.extend(dsc)
    w("};\n")
    w("static const lv_font_fmt_txt_cmap_t cmaps[] = {")
    gid = 1
    for lo, hi in RANGES:
        w(f"    {{.range_start = 0x{lo:04X}, .range_length = {hi - lo + 1}, .glyph_id_start = {gid}, "
          f".unicode_list = NULL, .glyph_id_ofs_list = NULL, .list_length = 0, "
          f".type = LV_FONT_FMT_TXT_CMAP_FORMAT0_TINY}},")
        gid += hi - lo + 1
    w("};\n")
    w("static lv_font_fmt_txt_glyph_cache_t cache;")
    w("static const lv_font_fmt_txt_dsc_t font_dsc = {")
    w("    .glyph_bitmap = glyph_bitmap,")
    w("    .glyph_dsc = glyph_dsc,")
    w("    .cmaps = cmaps,")
    w("    .kern_dsc = NULL,")
    w("    .kern_scale = 0,")
    w(f"    .cmap_num = {len(RANGES)},")
    w("    .bpp = 1,")
    w("    .kern_classes = 0,")
    w("    .bitmap_format = 0,")
    w("    .cache = &cache,")
    w("};\n")
    w(f"const lv_font_t {a.name} = {{")
    w("    .get_glyph_dsc = lv_font_get_glyph_dsc_fmt_txt,")
    w("    .get_glyph_bitmap = lv_font_get_bitmap_fmt_txt,")
    w(f"    .line_height = {a.line_height or ascent + descent},")
    w(f"    .base_line = {descent if a.base_line is None else a.base_line},")
    w("    .subpx = LV_FONT_SUBPX_NONE,")
    w(f"    .underline_position = {-max(1, a.size // 10)},")
    w("    .underline_thickness = 1,")
    w("    .dsc = &font_dsc,")
    if a.fallback:
        w(f"    .fallback = &{a.fallback},")
    w("};")
    with open(a.out, "w") as f:
        f.write("\n".join(lines) + "\n")
    print(f"{a.out}: {len(cps)} glyphs, {idx} bitmap bytes")


if __name__ == "__main__":
    main()
