#!/usr/bin/env python3
"""Make splash-label.h: the letters toon-splash.c needs for the small version
label under the bar (see /etc/retoon-splash-label). Run by hand when the look
changes (needs Pillow):
    python3 mklabel.py ../fonts/Inter-Regular.ttf > splash-label.h
Only the characters a version name may hold: letters, digits and . _ -
"""
import sys
from PIL import Image, ImageDraw, ImageFont

SIZE = 22
CHARS = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._-"
font = ImageFont.truetype(sys.argv[1], SIZE)
asc, _ = font.getmetrics()
nibbles, glyphs = [], []
for ch in CHARS:
    x0, y0, x1, y1 = font.getbbox(ch, anchor="ls")	# from the baseline, left edge
    w, h = x1 - x0, y1 - y0
    im = Image.new("L", (w, h), 0)
    ImageDraw.Draw(im).text((-x0, -y0), ch, font=font, fill=255, anchor="ls")
    glyphs.append((ch, round(font.getlength(ch)), w, h, x0, y0, len(nibbles)))
    nibbles += [(v + 8) // 17 for v in im.tobytes()]	# coverage 0..15
if len(nibbles) % 2:
    nibbles.append(0)
data = [nibbles[i] << 4 | nibbles[i + 1] for i in range(0, len(nibbles), 2)]
print("/* made by mklabel.py: Inter Regular %d px, 4-bit coverage, two pixels per byte */" % SIZE)
print("#define LABEL_ASC %d\t/* baseline, from the top of the line */" % asc)
print("#define LABEL_SPACE %d\t/* the width of a space */" % round(font.getlength(" ")))
print("static const struct label_glyph {")
print("\tunsigned char c, adv, w, h;\t/* the character, its advance, the picture's size */")
print("\tsigned char x, y;\t\t/* its top left from the pen on the baseline */")
print("\tunsigned short off;\t\t/* first pixel, counted in pixels from label_data */")
print("} label_glyphs[] = {")
for ch, adv, w, h, x0, y0, off in glyphs:
    print("\t{ '%s', %d, %d, %d, %d, %d, %d }," % ("\\\\" if ch == "\\" else ch, adv, w, h, x0, y0, off))
print("};")
print("static const unsigned char label_data[] = {")
for k in range(0, len(data), 24):
    print("\t" + ",".join(map(str, data[k:k + 24])) + ",")
print("};")
