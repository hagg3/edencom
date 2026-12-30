#!/usr/bin/env python3
"""Every platform's app icon, drawn from the game's own art. Needs Pillow; the output is committed.

    python3 port/tools/app-icons.py

Moof (media/models/Moof.edm and its skin, posed at frame 0) in front of the original icon's sun rays
and voxel clouds. Three drawings, by size:
  - 57 px and up: the whole scene;
  - 33 to 48 px: the same render framed closer, without clouds;
  - 32 px and below: the pixel art in PIXELS.
Coordinates are in "icon units": 0..1 is what a square icon shows. The scene is drawn on -0.25..1.25,
which is an Android adaptive layer (108 dp, of which the middle 72 dp is visible).
"""
import math
import struct
from pathlib import Path

from PIL import Image, ImageChops, ImageDraw, ImageFilter

ROOT = Path(__file__).resolve().parents[2]
RES = ROOT / "native/android/src/main/res"
OUT = ROOT / "native/icons"
MODELS = ROOT / "media/models"

U = 2048                # pixels per icon unit while drawing
N = U * 3 // 2          # the canvas
PAD = U // 4            # canvas pixel of icon coordinate 0

SKY = [(0, "a835c6"), (.4, "e96aa8"), (.75, "ffa062"), (1, "ffc83e")]
CLOUD = ("ffffff", "ecd9ee", "cfb0d6")        # top, left, right
RAYS = 12
HEAD_TOP, MODEL_HEIGHT = .15, 1.45            # icon units
YAW, PITCH = -.26, .18

# iOS: CFBundleIconFiles base name -> (points, scales). ios/Info.plist.in lists the same names.
IOS = {"AppIcon20x20": (20, (2, 3)), "AppIcon29x29": (29, (2, 3)), "AppIcon40x40": (40, (2, 3)),
       "AppIcon60x60": (60, (2, 3)), "AppIcon76x76": (76, (1, 2)), "AppIcon83.5x83.5": (83.5, (2,))}
DENSITIES = {"mdpi": 108, "hdpi": 162, "xhdpi": 216, "xxhdpi": 324, "xxxhdpi": 432}

PIXELS = """
................
...LLLLLLLLLLL..
...BBBBBBBBBDD..
...BBBKKKBBBDD..
.EEBBKYYYKBBDDEE
.EEBKYYKWYKBDDEE
.E.BKYYKYYKBDD.E
...BBKYYYKBBDD..
...BBBKKKBBBDD..
...BBBBBBBBBDD..
...KKKKKKKKKDD..
...BTTBBBTTBDD..
...BBTBBBTBBDD..
...BBBBBBBBBDD..
...BBBBBBBBBDD..
...BBBBBBBBBDD..
""".split()
INK = {"L": "3f9bff", "B": "1f6fd0", "D": "164a8c", "E": "1a5cb0", "K": "0b1020", "Y": "ffc21a", "W": "ffffff",
       "T": "ffe9b8"}


def rgb(h):
    return tuple(int(h[i:i + 2], 16) for i in (0, 2, 4))


def sky_colour(t):
    t = min(1, max(0, t))
    for (p, a), (q, b) in zip(SKY, SKY[1:]):
        if t <= q:
            return tuple(round(x + (y - x) * (t - p) / (q - p)) for x, y in zip(rgb(a), rgb(b)))


# ---- the background ---------------------------------------------------------------------------
def background(clouds):
    strip = Image.new("RGB", (1, 384))
    for y in range(384):
        strip.putpixel((0, y), sky_colour((y + .5) / 256 - .25))
    img = strip.resize((N, N), Image.BICUBIC)

    c = N // 2
    rays = Image.new("L", (N, N), 0)
    d = ImageDraw.Draw(rays)
    for k in range(RAYS):
        a, w = 2 * math.pi * k / RAYS, math.pi / RAYS / 2
        d.polygon([(c, c)] + [(c + 2 * N * math.cos(a + e), c + 2 * N * math.sin(a + e)) for e in (-w, w)], fill=69)
    img.paste(rgb("ffe6b0"), (0, 0), rays)

    r = round(.56 * U)
    glow = ImageChops.invert(Image.radial_gradient("L")).point(lambda v: round(max(0, v - 75) * 1.06))
    img.paste(rgb("fff0c0"), (c - r, c - r), glow.resize((2 * r, 2 * r), Image.BICUBIC))

    if clouds:
        d = ImageDraw.Draw(img)
        for box in ((.210, .093, 3, 2, .8, .049), (.161, .161, 1, 3, .8, .049), (.825, .273, 2, 3, .8, .044),
                    (.879, .342, 2, 1, .8, .044), (.127, .762, 2, 2, .7, .039)):
            cloud(d, *box)
    return img


def cloud(d, x, y, w, h, z, u):
    """An isometric box: (x, y) its far corner, w x h x z blocks of size u."""
    x, y, u = PAD + x * U, PAD + y * U, u * U
    at = lambda i, j, k: (x + (i - j) * u * .866, y + (i + j) * u * .5 + k * u)
    top, left, right = map(rgb, CLOUD)
    d.polygon([at(0, 0, 0), at(w, 0, 0), at(w, h, 0), at(0, h, 0)], fill=top)
    d.polygon([at(0, h, 0), at(w, h, 0), at(w, h, z), at(0, h, z)], fill=left)
    d.polygon([at(w, h, 0), at(w, 0, 0), at(w, 0, z), at(w, h, z)], fill=right)


# ---- the model --------------------------------------------------------------------------------
def mul(a, b):
    return [sum(a[r * 4 + k] * b[k * 4 + c] for k in range(4)) for r in range(4) for c in range(4)]


def local_matrix(p, q, s):
    """scale, rotate, translate for row vectors, as Classes/CreatureModel.cpp."""
    x, y, z, w = q
    rot = [1 - 2*y*y - 2*z*z, 2*x*y - 2*z*w, 2*x*z + 2*y*w, 0,
           2*x*y + 2*z*w, 1 - 2*x*x - 2*z*z, 2*y*z - 2*x*w, 0,
           2*x*z - 2*y*w, 2*y*z + 2*x*w, 1 - 2*x*x - 2*y*y, 0, 0, 0, 0, 1]
    return mul(mul([s[0], 0, 0, 0, 0, s[1], 0, 0, 0, 0, s[2], 0, 0, 0, 0, 1], rot),
               [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, *p, 1])


def load_model(path):
    """The skinned meshes at frame 0, where every bone is at rest: [(positions, uvs, indices)]."""
    data, o = path.read_bytes(), 4

    def rd(f):
        nonlocal o
        v = struct.unpack_from("<" + f, data, o)
        o += struct.calcsize("<" + f)
        return v

    _, _, n_mesh, n_node, n_mesh_node = rd("5I")
    meshes, nodes, out = [], [], []
    for _ in range(n_mesh):
        n_vert, _ = rd("2I")
        attribs = [rd("4I") for _ in range(5)]
        size, = rd("I")
        base = o
        o += size + (-size % 4)
        count, = rd("I")
        faces = rd(f"{count}H")
        o += -(count * 2) % 4
        bone_max, batches = rd("2i")
        rd(f"{bone_max * batches + 2 * batches}i")
        read = lambda a, k: [struct.unpack_from(f"<{k}f", data, base + a[3] + i * a[2]) for i in range(n_vert)]
        meshes.append((read(attribs[0], 3), read(attribs[2], 2), faces, batches))
    for _ in range(n_node):
        mesh, parent, _ = rd("iiI")
        keys = []
        for k in (3, 4, 3):
            n, = rd("I")
            keys.append(rd(f"{n * k}f")[:k])
        world = local_matrix(*keys)
        nodes.append((mesh, mul(world, nodes[parent][1]) if parent >= 0 else world))
    for mesh, w in nodes[:n_mesh_node]:
        verts, uvs, faces, batches = meshes[mesh]
        if batches:       # an unskinned mesh never draws in the game either
            out.append(([tuple(v[0] * w[c] + v[1] * w[4 + c] + v[2] * w[8 + c] + w[12 + c] for c in range(3))
                         for v in verts], uvs, faces))
    return out


def creature():
    """Moof on the transparent canvas, its head centred, the neck running off the bottom."""
    meshes = load_model(MODELS / "Moof.edm")
    skin = Image.open(MODELS / "Moof_Default.png").convert("RGB")
    skin = skin.resize((skin.width * 4, skin.height * 4), Image.BICUBIC)
    tw, th, tex = skin.width, skin.height, skin.load()
    cy, sy, cp, sp = math.cos(YAW), math.sin(YAW), math.cos(PITCH), math.sin(PITCH)

    def view(p):
        x, z = cy * p[0] + sy * p[2], cy * p[2] - sy * p[0]
        return x, cp * p[1] - sp * z, sp * p[1] + cp * z

    seen = [[view(p) for p in m[0]] for m in meshes]
    pts = [p for v in seen for p in v]
    top, low = max(p[1] for p in pts), min(p[1] for p in pts)
    head = [p[0] for p in pts if p[1] > top - .36 * (top - low)]
    scale = MODEL_HEIGHT * U / (top - low)
    ox, oy = N / 2 - scale * (min(head) + max(head)) / 2, PAD + HEAD_TOP * U + scale * top

    light = (-.424, .707, .566)
    img = Image.new("RGBA", (N, N), (0, 0, 0, 0))
    px, depth = img.load(), [-1e9] * (N * N)
    for (_, uvs, faces), v in zip(meshes, seen):
        for f in zip(faces[::3], faces[1::3], faces[2::3]):
            a, b, c = (v[i] for i in f)
            e, g = [b[k] - a[k] for k in range(3)], [c[k] - a[k] for k in range(3)]
            n = (e[1]*g[2] - e[2]*g[1], e[2]*g[0] - e[0]*g[2], e[0]*g[1] - e[1]*g[0])
            if n[2] <= 0:
                continue
            shade = .74 + .5 * max(0, sum(p * q for p, q in zip(n, light)) / math.hypot(*n))
            (ax, ay), (bx, by), (cx, cy_) = ((ox + scale * p[0], oy - scale * p[1]) for p in (a, b, c))
            det = (by - cy_) * (ax - cx) + (cx - bx) * (ay - cy_)
            if abs(det) < 1e-9:
                continue
            (u0, v0), (u1, v1), (u2, v2) = (uvs[i] for i in f)
            for y in range(max(0, int(min(ay, by, cy_))), min(N, int(max(ay, by, cy_)) + 2)):
                # weights are linear in x: start and step
                l0 = ((by - cy_) * (.5 - cx) + (cx - bx) * (y + .5 - cy_)) / det
                l1 = ((cy_ - ay) * (.5 - cx) + (ax - cx) * (y + .5 - cy_)) / det
                d0, d1 = (by - cy_) / det, (cy_ - ay) / det
                lo, hi = max(0, int(min(ax, bx, cx))), min(N, int(max(ax, bx, cx)) + 2)
                for s, t in ((l0, d0), (l1, d1), (1 - l0 - l1, -d0 - d1)):   # the span where all are >= 0
                    if abs(t) < 1e-12:
                        if s < -1e-6:
                            hi = lo
                    elif t > 0:
                        lo = max(lo, math.ceil((-1e-6 - s) / t))
                    else:
                        hi = min(hi, math.floor((-1e-6 - s) / t) + 1)
                for x in range(lo, hi):
                    p, q = l0 + d0 * x, l1 + d1 * x
                    r = 1 - p - q
                    z = p * a[2] + q * b[2] + r * c[2]
                    if z > depth[y * N + x]:
                        depth[y * N + x] = z
                        k = tex[int((p*u0 + q*u1 + r*u2) % 1 * tw), int((p*v0 + q*v1 + r*v2) % 1 * th)]
                        px[x, y] = (min(255, int(k[0]*shade)), min(255, int(k[1]*shade)), min(255, int(k[2]*shade)), 255)

    small = Image.new("L", (N // 8, N // 8), 0)      # a soft shadow on the sky, blurred small
    small.paste(img.getchannel("A").resize(small.size, Image.BOX), (0, 6))
    shadow = Image.new("RGBA", (N, N), rgb("3a1030") + (0,))
    shadow.putalpha(small.filter(ImageFilter.GaussianBlur(6)).resize((N, N), Image.BICUBIC).point(lambda v: v // 2))
    return Image.alpha_composite(shadow, img)


def pixel_icon():
    img = Image.new("RGB", (16, 16))
    for y, row in enumerate(PIXELS):
        for x, ch in enumerate(row):
            img.putpixel((x, y), sky_colour((y + .5) / 16) if ch == "." else rgb(INK[ch]))
    return img


def pixel_size(px):
    """Whole pixels at 16 and 32; between them each drawn pixel keeps as much of its edge as fits."""
    return pixel_icon().resize((px * 4, px * 4), Image.NEAREST).resize((px, px), Image.BOX)


# ---- output -----------------------------------------------------------------------------------
def view(canvas, x=0.0, y=0.0, w=1.0):
    """A square of the canvas, in icon units, at 1024 px."""
    x, y, w = PAD + x * U, PAD + y * U, w * U
    return canvas.convert("RGB").resize((1024, 1024), Image.LANCZOS, (x, y, x + w, y + w))


def size(img, px):
    return img.resize((px, px), Image.LANCZOS)


def rounded(img, radius=.225):
    """Desktop icons are not masked by the OS."""
    n = img.width
    mask = Image.new("L", (n * 4, n * 4), 0)
    ImageDraw.Draw(mask).rounded_rectangle((0, 0, n * 4 - 1, n * 4 - 1), radius=n * 4 * radius, fill=255)
    out = img.convert("RGBA")
    out.putalpha(mask.resize((n, n), Image.LANCZOS))
    return out


def mac(img):
    """Apple's grid: an 824 px body in 1024, with a faint shadow. Edge to edge looks oversized in the Dock."""
    body = rounded(size(img, 824))
    out = Image.new("RGBA", (1024, 1024), (0, 0, 0, 0))
    out.putalpha(Image.new("L", (1024, 1024), 0))
    shade = Image.new("L", (1024, 1024), 0)
    shade.paste(body.getchannel("A").point(lambda v: round(v * .3)), (100, 110))
    out.putalpha(shade.filter(ImageFilter.GaussianBlur(10)))
    out.alpha_composite(body, (100, 100))
    return out


def main():
    moof = creature()
    sky = background(clouds=True)
    full = view(Image.alpha_composite(sky.convert("RGBA"), moof))
    close = view(Image.alpha_composite(background(clouds=False).convert("RGBA"), moof), .1, .1, .8)

    def at(px):
        return pixel_size(px) if px <= 32 else size(full if px > 48 else close, px)

    (OUT / "ios").mkdir(parents=True, exist_ok=True)
    (OUT / "mac").mkdir(exist_ok=True)
    for name, (pt, scales) in IOS.items():
        for s in scales:
            suffix = "" if s == 1 else f"@{s}x"
            at(round(pt * s)).save(OUT / "ios" / f"{name}{suffix}.png", optimize=True)

    # macOS: the .app's .icns, and the Dock icon a bare binary sets for itself.
    desk = mac(full)
    tiny = Image.new("RGBA", (32, 32), (0, 0, 0, 0))     # 16 pt @2x: pixel art, 26 px body
    tiny.paste(rounded(pixel_size(26)), (3, 3))
    desk.save(OUT / "eden-ce.icns", append_images=[tiny, size(mac(close), 64)])
    size(desk, 256).save(OUT / "mac/app_icon.png", optimize=True)

    # Windows and Linux go to the edge.
    sizes = (16, 20, 24, 32, 40, 48, 64, 128, 256)
    ico = [rounded(at(n), .19 if n <= 32 else .225) for n in sizes]
    ico[-1].save(OUT / "eden-ce.ico", sizes=[(n, n) for n in sizes], append_images=ico[:-1])
    ico[-1].save(OUT / "app_icon.png", optimize=True)

    # Android's adaptive layers.
    for density, px in DENSITIES.items():
        d = RES / f"drawable-{density}"
        d.mkdir(exist_ok=True)
        size(moof, px).save(d / "ic_launcher_foreground.png", optimize=True)
        size(sky, px).save(d / "ic_launcher_background.png", optimize=True)


if __name__ == "__main__":
    main()
