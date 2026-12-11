# Puts the per-window PNGs from "MacClone.exe --snapshot <dir>" on a neutral original wallpaper,
# one full-screen picture per stage.
import sys, os
from PIL import Image, ImageDraw, ImageFilter

src, out = sys.argv[1], sys.argv[2]
os.makedirs(out, exist_ok=True)
W, H = 1920, 1080

def wallpaper(light=False):
    im = Image.new("RGB", (W, H))
    d = ImageDraw.Draw(im)
    for y in range(H):
        t = y / H
        c = (int(40 + 60 * t), int(60 + 30 * t), int(110 + 40 * t)) if not light else (int(170 + 40 * t), int(190 + 30 * t), int(225 + 10 * t))
        d.line([(0, y), (W, y)], fill=c)
    blobs = Image.new("RGB", (W, H), (0, 0, 0))
    b = ImageDraw.Draw(blobs)
    b.ellipse([200, 150, 900, 750], fill=(200, 90, 160) if not light else (255, 200, 170))
    b.ellipse([1100, 300, 1800, 1000], fill=(60, 160, 200) if not light else (150, 210, 240))
    blobs = blobs.filter(ImageFilter.GaussianBlur(160))
    return Image.blend(im, Image.composite(blobs, im, Image.new("L", (W, H), 255)), 0.45)

stages = {}
for line in open(os.path.join(src, "snapshots.txt"), encoding="utf-8", errors="replace"):
    p = line.split()
    if len(p) < 7: continue
    stages.setdefault(p[0], []).append((p[1], int(p[2]), int(p[3]), p[6]))

order = ["menubar", "dock", "perf", "macchat", "other", "calendar", "controlcenter", "banner", "launcher", "settings", "alert", "menu", "intro"]
walls = {False: wallpaper(False), True: wallpaper(True)}
if len(sys.argv) > 3:  # also write the wallpaper the test set as the Windows desktop picture
    walls[False].save(sys.argv[3])
for st, items in stages.items():
    base = walls[st.startswith("light")].convert("RGBA")
    items.sort(key=lambda it: order.index(it[0]) if it[0] in order else 99)
    for mod, x, y, f in items:
        im = Image.open(os.path.join(src, f)).convert("RGBA")
        layer = Image.new("RGBA", (W, H), (0, 0, 0, 0))
        layer.paste(im, (x, y))
        base = Image.alpha_composite(base, layer)
    base.convert("RGB").save(os.path.join(out, st + ".png"))
    print(st, len(items))
