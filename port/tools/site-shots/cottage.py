#!/usr/bin/env python3
"""Print the --live-cmds lines that build the website's small-blocks cottage on a flat world.
usage: cottage.py X Y Z   (Y = the first air layer). Detail is laid out in quarter cells; whole voxels go out as `set`."""
import sys
STONE, WOOD, TREE, LEAVES, BRICK, COBBLE, SHINGLE, GLASS, LAMP, DARK, SAND = 2, 7, 6, 5, 13, 14, 56, 58, 72, 10, 4
Q = {}


def box(x0, y0, z0, x1, y1, z1, t, c=0):          # quarter cells, end exclusive; t 0 carves
    for x in range(x0, x1):
        for y in range(y0, y1):
            for z in range(z0, z1):
                if t: Q[x, y, z] = (t, c)
                else: Q.pop((x, y, z), None)


W, D, H = 36, 28, 16                              # 9 x 7 blocks, walls 4 high; the front is z = 0
box(0, 0, 0, W, 2, D, COBBLE)                     # plinth, half a block
for a in ((0, 0, W, 2), (0, D - 2, W, D), (0, 0, 2, D), (W - 2, 0, W, D)):
    box(a[0], 2, a[1], a[2], H, a[3], STONE, 9)   # plaster walls, half a block thick
for x in (0, 11, 23, W - 1):                      # timber posts and rails stand a quarter proud
    box(x, 2, -1, x + 1, H, 0, TREE)
for y in (2, 9, H - 1):
    box(0, y, -1, W, y + 1, 0, TREE)
for i in range(6):                                # braces
    box(1 + i, 3 + i, -1, 2 + i, 4 + i, 0, TREE)
    box(W - 2 - i, 3 + i, -1, W - 1 - i, 4 + i, 0, TREE)
box(14, 2, -1, 21, 13, 2, 0)                      # doorway, frame and a door left ajar
box(14, 2, -1, 15, 13, 2, TREE); box(20, 2, -1, 21, 13, 2, TREE); box(14, 12, -1, 21, 13, 2, TREE)
box(15, 2, 2, 16, 12, 6, WOOD)
for x0 in (4, 27):                                # two windows: glass, cross bars, sill, flower box
    box(x0, 6, -1, x0 + 6, 13, 2, 0)
    box(x0, 6, 0, x0 + 6, 13, 1, GLASS)
    box(x0 + 2, 6, -1, x0 + 3, 13, 0, WOOD); box(x0, 9, -1, x0 + 6, 10, 0, WOOD)
    box(x0 - 1, 5, -3, x0 + 7, 6, 0, WOOD)
    box(x0, 6, -3, x0 + 6, 7, -2, LEAVES)
    for k in range(0, 6, 2): box(x0 + k, 7, -3, x0 + k + 1, 8, -2, LEAVES, 1 + k)
for i in range(9):                                # roof: one quarter up for every half block in
    y = H + i * 2
    for z0, z1 in ((-3 + 2 * i, 0 + 2 * i), (D - 2 * i, D + 3 - 2 * i)):
        box(-3, y, z0, W + 3, y + 2, z1, SHINGLE)
    if i < 8:
        for x0 in (0, W - 2): box(x0, y, 2 * i, x0 + 2, y + 2, D - 2 * i, STONE, 9)
box(27, 16, 16, 33, 40, 22, BRICK); box(26, 38, 15, 34, 40, 23, COBBLE); box(29, 36, 18, 31, 41, 20, 0)
box(14, 0, -4, 21, 1, 0, STONE); box(13, 0, -8, 22, 1, -4, 0)                         # doorstep
for i, x in enumerate((14, 17, 13, 16, 14)):      # stepping stones
    box(x, 0, -10 - 6 * i, x + 5, 1, -6 - 6 * i, COBBLE)
for x0, x1 in ((-12, 12), (23, 48)):              # picket fence with a gap for the path
    for x in range(x0, x1, 3): box(x, 0, -36, x + 1, 5, -35, WOOD)
    box(x0, 3, -35, x1, 4, -34, WOOD)
bx = 28                                           # a bench
box(bx, 2, -16, bx + 10, 3, -12, WOOD); box(bx, 3, -12, bx + 10, 7, -11, WOOD)
for x in (bx, bx + 9): box(x, 0, -16, x + 1, 2, -15, DARK); box(x, 0, -12, x + 1, 3, -11, DARK)
box(4, 0, -20, 5, 11, -19, DARK); box(3, 11, -21, 6, 12, -18, DARK)                   # lantern post
box(4, 12, -20, 5, 14, -19, LAMP); box(3, 14, -21, 6, 15, -18, DARK)
for x, z in ((-20, 14), (56, 24), (-14, 50), (50, 60)):                               # trees
    box(x, 0, z, x + 3, 22, z + 3, TREE)
    for y, r in ((16, 9), (20, 11), (24, 9), (28, 6), (31, 3)):
        for a in range(-r, r + 1):
            for b in range(-r, r + 1):
                if a * a + b * b <= r * r: box(x + 1 + a, y, z + 1 + b, x + 2 + a, y + 4, z + 2 + b, LEAVES)

X, Y, Z = map(int, sys.argv[1:4])
vox = {}
for (x, y, z), v in Q.items():
    vox.setdefault((x // 4, y // 4, z // 4), {})[x % 4, y % 4, z % 4] = v
print("rate 4000")
for (x, y, z), cells in sorted(vox.items()):
    kinds = set(cells.values())
    if len(cells) == 64 and len(kinds) == 1:
        t, c = kinds.pop()
        print(f"set {X + x} {Y + y} {Z + z} {t} {c}")
    else:
        for (a, b, c_), (t, c) in sorted(cells.items()):
            print(f"small {X + x} {Y + y} {Z + z} 4 {a} {b} {c_} {t} {c}")
