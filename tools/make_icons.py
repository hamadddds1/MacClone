# Draws MacClone's own icons (original art, dark style): a graphite tile lit from below by a
# soft blue-violet glow, with a thin menu bar line on top and a small frosted dock holding three
# colored app tiles. The setup and restore icons share the tile with their own symbol.
import sys
from PIL import Image, ImageDraw, ImageFilter, ImageChops

def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(len(a)))

def vgrad(S, top, bottom, x0=0, y0=0, x1=None, y1=None):
    x1 = S if x1 is None else x1
    y1 = S if y1 is None else y1
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    d = ImageDraw.Draw(im)
    for y in range(y0, y1):
        d.line([(x0, y), (x1, y)], fill=lerp(top, bottom, (y - y0) / max(1, y1 - y0 - 1)))
    return im

def glow(S, cx, cy, r, color, alpha):
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    ImageDraw.Draw(im).ellipse([cx - r, cy - r, cx + r, cy + r], fill=color + (alpha,))
    return im.filter(ImageFilter.GaussianBlur(r * 0.55))

def rr_mask(S, box, radius):
    m = Image.new("L", (S, S), 0)
    ImageDraw.Draw(m).rounded_rectangle(box, radius, fill=255)
    return m

def tile(size, kind):
    S = max(size, 64) * 8
    m = int(S * 0.055)
    plate = [m, m, S - m, S - m]
    pr = int(S * 0.225)
    mask = rr_mask(S, plate, pr)
    out = Image.new("RGBA", (S, S), (0, 0, 0, 0))

    # Base: graphite, a little lighter at the top.
    base = vgrad(S, (40, 42, 52, 255), (12, 13, 18, 255))
    # Light from below: blue on the left, violet on the right (amber for restore).
    if kind == "restore":
        glows = [((255, 150, 40), 0.36, 0.84, 0.46, 190), ((255, 90, 70), 0.72, 0.86, 0.40, 150)]
    elif kind == "setup":
        glows = [((40, 140, 255), 0.30, 0.86, 0.46, 200), ((40, 220, 190), 0.74, 0.84, 0.42, 160)]
    else:
        glows = [((50, 120, 255), 0.28, 0.86, 0.46, 210), ((170, 80, 255), 0.74, 0.86, 0.44, 190)]
    for c, gx, gy, gr, a in glows:
        base = Image.alpha_composite(base, glow(S, int(S * gx), int(S * gy), int(S * gr), c, a))
    out.paste(base, (0, 0), mask)

    # Edge light: a bright hairline at the top fading out, a dark one at the bottom.
    rim = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    w = max(2, S // 160)
    ImageDraw.Draw(rim).rounded_rectangle(plate, pr, outline=(255, 255, 255, 255), width=w)
    fade = vgrad(S, (255, 255, 255, 70), (255, 255, 255, 8))
    rim_a = ImageChops.multiply(rim.split()[3], fade.split()[3])
    rim = Image.new("RGBA", (S, S), (255, 255, 255, 0))
    rim.putalpha(rim_a)
    out = Image.alpha_composite(out, rim)

    d = ImageDraw.Draw(out)
    def rrect(x0, y0, x1, y1, r, **kw):
        d.rounded_rectangle([int(S * x0), int(S * y0), int(S * x1), int(S * y1)], int(S * r), **kw)

    if kind == "app":
        # Menu bar: a thin line with a dot where the menu starts.
        rrect(0.22, 0.215, 0.78, 0.245, 0.015, fill=(255, 255, 255, 170))
        d.ellipse([int(S * .155), int(S * .205), int(S * .195), int(S * .255)], fill=(255, 255, 255, 230))
        # A window above the dock, frosted.
        win = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        ImageDraw.Draw(win).rounded_rectangle([int(S * .24), int(S * .31), int(S * .76), int(S * .55)], int(S * .045),
                                              fill=(255, 255, 255, 26), outline=(255, 255, 255, 60), width=max(2, S // 220))
        out = Image.alpha_composite(out, win)
        d = ImageDraw.Draw(out)
        for i, c in enumerate([(255, 95, 87), (255, 189, 46), (40, 200, 64)]):
            cx = S * (0.295 + 0.045 * i); cy = S * 0.345; rr = S * 0.0145
            d.ellipse([cx - rr, cy - rr, cx + rr, cy + rr], fill=c + (230,))
        # The dock: frosted pill with three app tiles.
        dock = Image.new("RGBA", (S, S), (0, 0, 0, 0))
        ImageDraw.Draw(dock).rounded_rectangle([int(S * .16), int(S * .61), int(S * .84), int(S * .79)], int(S * .07),
                                               fill=(255, 255, 255, 34), outline=(255, 255, 255, 90), width=max(2, S // 200))
        out = Image.alpha_composite(out, dock)
        tiles = [((90, 160, 255), (40, 90, 235)), ((190, 120, 255), (120, 60, 230)), ((70, 230, 200), (20, 160, 160))]
        for i, (a, b) in enumerate(tiles):
            cx = S * (0.30 + 0.20 * i); cy = S * 0.70; rr = S * 0.062
            box = [int(cx - rr), int(cy - rr), int(cx + rr), int(cy + rr)]
            g = vgrad(S, a + (255,), b + (255,), box[0], box[1], box[2], box[3])
            out.paste(g, (0, 0), rr_mask(S, box, int(rr * 0.45)))
        d = ImageDraw.Draw(out)
        d.ellipse([int(S * .489), int(S * .815), int(S * .511), int(S * .837)], fill=(255, 255, 255, 230))
    elif kind == "setup":
        # A tray with an arrow coming down into it.
        w = max(3, int(S * 0.045))
        d.line([(int(S * .28), int(S * .60)), (int(S * .28), int(S * .74)), (int(S * .72), int(S * .74)), (int(S * .72), int(S * .60))],
               fill=(255, 255, 255, 240), width=w, joint="curve")
        d.line([(int(S * .5), int(S * .22)), (int(S * .5), int(S * .58))], fill=(255, 255, 255, 255), width=w)
        d.line([(int(S * .37), int(S * .46)), (int(S * .5), int(S * .59)), (int(S * .63), int(S * .46))], fill=(255, 255, 255, 255),
               width=w, joint="curve")
        for x, y in [(.28, .60), (.28, .74), (.72, .74), (.72, .60), (.5, .22), (.37, .46), (.63, .46), (.5, .59)]:
            r = w / 2
            d.ellipse([S * x - r, S * y - r, S * x + r, S * y + r], fill=(255, 255, 255, 250))
    else:  # restore: a taskbar with a curved arrow
        rrect(0.20, 0.68, 0.80, 0.77, 0.03, fill=(255, 255, 255, 235))
        w = max(3, int(S * 0.045))
        d.arc([int(S * .30), int(S * .22), int(S * .70), int(S * .62)], 200, 520, fill=(255, 255, 255, 255), width=w)
        d.polygon([(int(S * .25), int(S * .29)), (int(S * .41), int(S * .33)), (int(S * .28), int(S * .45))], fill=(255, 255, 255, 255))
    return out.resize((size, size), Image.LANCZOS)

def save_ico(kind, path):
    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    imgs = [tile(s, kind) for s in sizes]
    imgs[-1].save(path, format="ICO", sizes=[(s, s) for s in sizes], append_images=imgs[:-1])
    return imgs[-1]

out = sys.argv[1]
save_ico("app", out + "/macclone.ico").save(out + "/macclone-256.png")
save_ico("setup", out + "/setup.ico").save(out + "/setup-256.png")
save_ico("restore", out + "/restore.ico")
