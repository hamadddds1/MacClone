# Draws MacClone's own icons (original art): a glass tile with a small dock and three app dots.
import sys
from PIL import Image, ImageDraw, ImageFilter

def tile(size, kind):
    S = size * 4
    im = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    m = int(S * 0.06)
    r = int(S * 0.23)
    # background gradient (deep blue -> violet)
    grad = Image.new("RGBA", (S, S))
    g = ImageDraw.Draw(grad)
    for y in range(S):
        t = y / S
        if kind == "setup":
            c = (int(40 + 30 * t), int(150 - 60 * t), int(120 + 40 * t), 255)
        elif kind == "restore":
            c = (int(230 - 30 * t), int(130 - 40 * t), int(40 + 10 * t), 255)
        else:
            c = (int(52 + 70 * t), int(110 - 50 * t), int(240 - 20 * t), 255)
        g.line([(0, y), (S, y)], fill=c)
    mask = Image.new("L", (S, S), 0)
    ImageDraw.Draw(mask).rounded_rectangle([m, m, S - m, S - m], r, fill=255)
    im.paste(grad, (0, 0), mask)
    d = ImageDraw.Draw(im)
    # top sheen
    sheen = Image.new("RGBA", (S, S), (0, 0, 0, 0))
    sd = ImageDraw.Draw(sheen)
    for y in range(m, int(S * 0.55)):
        a = int(46 * (1 - (y - m) / (S * 0.55 - m)) ** 1.6)
        sd.line([(0, y), (S, y)], fill=(255, 255, 255, a))
    im = Image.alpha_composite(im, Image.composite(sheen, Image.new("RGBA", (S, S)), mask))
    d = ImageDraw.Draw(im)
    if kind == "app":
        # menu bar line
        d.rounded_rectangle([int(S*.22), int(S*.24), int(S*.78), int(S*.30)], int(S*.03), fill=(255, 255, 255, 200))
        # dock
        d.rounded_rectangle([int(S*.18), int(S*.58), int(S*.82), int(S*.78)], int(S*.08), fill=(255, 255, 255, 90),
                            outline=(255, 255, 255, 170), width=max(2, S//90))
        cols = [(255, 214, 102), (120, 230, 170), (255, 140, 150)]
        for i, c in enumerate(cols):
            cx = int(S * (0.32 + 0.18 * i)); cy = int(S * 0.68); rr = int(S * 0.065)
            d.rounded_rectangle([cx-rr, cy-rr, cx+rr, cy+rr], int(rr*0.45), fill=c + (255,))
        d.ellipse([int(S*.49), int(S*.81), int(S*.51), int(S*.83)], fill=(255, 255, 255, 230))
    elif kind == "setup":
        # box with down arrow
        d.rounded_rectangle([int(S*.26), int(S*.52), int(S*.74), int(S*.78)], int(S*.05), fill=(255, 255, 255, 220))
        d.polygon([(int(S*.5), int(S*.50)), (int(S*.36), int(S*.36)), (int(S*.44), int(S*.36)), (int(S*.44), int(S*.20)),
                   (int(S*.56), int(S*.20)), (int(S*.56), int(S*.36)), (int(S*.64), int(S*.36))], fill=(255, 255, 255, 255))
    else:  # restore: a taskbar with a curved arrow
        d.rounded_rectangle([int(S*.20), int(S*.66), int(S*.80), int(S*.76)], int(S*.03), fill=(255, 255, 255, 235))
        w = max(3, S // 22)
        d.arc([int(S*.30), int(S*.22), int(S*.70), int(S*.62)], 200, 520, fill=(255, 255, 255, 255), width=w)
        d.polygon([(int(S*.27), int(S*.30)), (int(S*.40), int(S*.33)), (int(S*.29), int(S*.43))], fill=(255, 255, 255, 255))
    return im.resize((size, size), Image.LANCZOS)

def save_ico(kind, path):
    sizes = [16, 20, 24, 32, 40, 48, 64, 128, 256]
    big = tile(256, kind)
    imgs = [tile(s, kind) for s in sizes]
    big.save(path, format="ICO", sizes=[(s, s) for s in sizes], append_images=imgs)
    return big

out = sys.argv[1]
save_ico("app", out + "/macclone.ico").save(out + "/macclone-256.png")
save_ico("setup", out + "/setup.ico")
save_ico("restore", out + "/restore.ico")
