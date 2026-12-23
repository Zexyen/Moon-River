#!/usr/bin/env python3
"""Draws the Moon River logo and every file made from it. Needs Pillow, numpy, scipy and rsvg-convert.

    python3 tools/logo/logo.py

Writes docs/images/moon-river-logo* and launcher/ui/img/logo.png with its logo-intro.png. With nothing
edited, git should show no change afterwards (other library versions may round pixels differently).
"""
import math
import re

import numpy as np
from PIL import Image
from scipy.interpolate import CubicSpline

from shapes import DOCS, UI, gradient, points, render, ribbon, sparkle

# ---- the alphabet: capitals 200 high, y from 0 to 200. A glyph is (path, width); "|" separates its shapes
THICK, THIN = 31, 12


def pt(x, y):
    return f"{x:.1f} {y:.1f}"


def bracket(tip, e0, e1, k=44):
    """Control points of the curve from a serif's tip onto the stroke edge e0-e1, k down that edge."""
    n, s = abs(e1[1] - e0[1]), 1 if e1[1] > e0[1] else -1
    at = lambda q: (e0[0] + (e1[0] - e0[0]) * q / n, e0[1] + (e1[1] - e0[1]) * q / n)
    return (e0[0] + (tip[0] - e0[0]) * .35, e0[1] + s * 7), at(k * .32), at(k)


def into(*q):
    a, b, c = bracket(*q)
    return f"C{pt(*a)} {pt(*b)} {pt(*c)}"


def outof(tip, e0, e1):
    a, b, c = bracket(tip, e0, e1)
    return f"L{pt(*c)}C{pt(*b)} {pt(*a)} {pt(*tip)}"


def stem(xt, xb, w, tl=20, tr=20, bl=20, br=20, cup=4):
    """A stroke from the cap line to the baseline. tl..br: serif lengths, 0 for a square corner."""
    a, b, c, d = (xt - w/2, 0), (xt + w/2, 0), (xb + w/2, 200), (xb - w/2, 200)
    ta, tb, bc, bd = (a[0] - tl, 0), (b[0] + tr, 0), (c[0] + br, 200), (d[0] - bl, 200)
    s = f"M{pt(*ta)}Q{pt((ta[0] + tb[0]) / 2, cup)} {pt(*tb)}"
    s += into(tb, b, c) if tr else ""
    s += outof(bc, c, b) if br else f"L{pt(*c)}"
    s += f"Q{pt((bc[0] + bd[0]) / 2, 200 - cup)} {pt(*bd)}"
    s += into(bd, d, a) if bl else ""
    s += outof(ta, a, d) if tl else ""
    return s + "Z"


def vee(xl, wl, xr, wr, vx, vy, sl=None, sr=None, cup=4):
    """A thick arm down to a point and a thin arm back up. sl, sr: (left, right) serif lengths of each arm."""
    a, b, c, d, v = (xl, 0), (xl + wl, 0), (xr - wr, 0), (xr, 0), (vx, vy)
    m1, m2 = (vx - xl) / vy, (vx - xr) / vy
    y = (c[0] - b[0]) / (m1 - m2)
    i = (b[0] + m1 * y, y)
    if not sl:
        return "M" + "L".join(pt(*q) for q in (a, b, i, c, d, v)) + "Z"
    p, q, r, t = (a[0] - sl[0], 0), (b[0] + sl[1], 0), (c[0] - sr[0], 0), (d[0] + sr[1], 0)
    return (f"M{pt(*p)}Q{pt((p[0] + q[0]) / 2, cup)} {pt(*q)}" + into(q, b, i) + f"L{pt(*i)}" + outof(r, c, i)
            + f"Q{pt((r[0] + t[0]) / 2, cup)} {pt(*t)}" + into(t, d, v) + f"L{pt(*v)}" + outof(p, a, v) + "Z")


def ring(cx, cy, r, ri, dx, dy):
    c = lambda x, y, r, s: (f"M{x-r:.1f} {y:.1f}A{r} {r} 0 1 {s} {x+r:.1f} {y:.1f}"
                            f"A{r} {r} 0 1 {s} {x-r:.1f} {y:.1f}Z")
    return c(cx, cy, r, 1) + c(cx + dx, cy + dy, ri, 0)


M = "|".join([stem(36, 20, THIN, 20, 0, 18, 18, 0), vee(30, 37, 190, 14, 110, 216),
              stem(190.5, 204, THICK, 0, 20, 20, 20, 0)]), 240
O = ring(100, 100, 104, 82, -10, -9), 204
N = "|".join([stem(36, 36, THIN, 20, 0, 18, 18, 0), f"M30 0L68 0L160 {216 * 92 / 142:.1f}L172 216Z",
              "M160 40L172 40L172 216L160 198Z", stem(166, 166, THIN, 20, 20, 0, 0)]), 192
SPACE = "", 42
R = "|".join([stem(36, 36, THICK, 20, 0, 20, 18, 0),
              "M40 0L84 0C124 0 146 20 146 54C146 90 122 111 82 111L40 111Z"
              "M51.5 10L51.5 101L78 101C103 101 114 84 114 55C114 27 103 10 78 10Z",
              "M76 106L110 102C126 134 148 176 194 197C196 198 196 200 193 200.5"
              "C164 205 143 198 129 178C113 154 98 130 76 106Z"]), 182
I = stem(36, 36, THICK), 72
V = vee(20, 35, 186, 14, 108, 216, (20, 16), (18, 20)), 206
E = "|".join([stem(36, 36, THICK, 20, 0, 20, 0, 0), "M40 0L122 0L130 40C122 20 108 10 86 10L40 10Z",
              "M40 200L132 200L143 156C132 180 116 190 90 190L40 190Z",
              "M40 95.5L100 95.5L100 104.5L40 104.5Z", sparkle(106, 100, 19, .17)]), 150

WORD = [M, O, O, N, SPACE, R, I, V, E, R]
GAP, KERN = 22, {1: 14, 2: 8, 3: -6, 5: -14, 6: 12, 7: -4, 8: -6}
BEHIND, FRONT = (3, 6, 8), (0, 5, 7, 9)     # letters under and over the river; 1 is the river, 2 the gold O


def shift(d, dx):
    if "|" in d:
        return "|".join(shift(p, dx) for p in d.split("|"))
    out = []
    for c, a in re.findall(r"([MLCQAZ])([^MLCQAZ]*)", d):
        n = [float(v) for v in a.split()]
        if c == "A":
            n = [v for i in range(0, len(n), 7)
                 for v in (*n[i:i+3], int(n[i+3]), int(n[i+4]), n[i+5] + dx, n[i+6])]
        else:
            n = [v if i % 2 else v + dx for i, v in enumerate(n)]
        out.append(c + " ".join(f"{v:.1f}" if isinstance(v, float) else str(v) for v in n))
    return "".join(out)


X, x = [], 0
for i, (_, width) in enumerate(WORD):
    x += KERN.get(i, 0)
    X.append(x)
    x += width + GAP
W = x - GAP                                 # the word's width
CX, CY = X[1] + 102, 100                    # centre of the river's O
GX = X[2] + 102                             # centre of the gold O
GOLD_O = shift(O[0], X[2])
BOX = f"-50 -60 {W + 210:.0f} {(W + 210) * 286 / 1440:.1f}"     # the launcher's logo is 1440x286


# ---- the river: once around as the first O, then in waves under the word
def smooth(p, step=5):
    p = np.array(p, float)
    u = np.r_[0, np.cumsum(np.hypot(*np.diff(p[:, :2], axis=0).T) ** .5)]
    q = CubicSpline(u, p, bc_type="natural")(np.linspace(0, u[-1], 4000))
    a = np.r_[0, np.cumsum(np.hypot(*np.diff(q[:, :2], axis=0).T))]
    k = [np.interp(np.linspace(0, a[-1], int(a[-1] / step)), a, q[:, i]) for i in range(3)]
    return [(x, y, max(w, .5)) for x, y, w in zip(*k)]


def river():
    """One curve in two pieces, so the reveal never shows a neighbouring bend early."""
    polar = lambda t, r, w: (CX + r * math.cos(math.radians(t)), CY + r * math.sin(math.radians(t)), w)
    head = [polar(t, outer - w / 2, w) for t, w, outer in
            [(150, .5, 90), (128, 8, 97), (106, 18, 102), (84, 25, 104), (58, 29, 105), (30, 29, 105), (0, 25, 105),
             (-30, 20, 105), (-60, 16, 105), (-90, 14, 105), (-120, 13.5, 105), (-150, 14.5, 106)]]
    period = (W - 70 - (CX + 50)) / 2.5
    wave = lambda x: 199 + 36 * math.cos(2 * math.pi * (x - CX - 50) / period)
    rest = [polar(-178, 101, 17), polar(-204, 112, 20.5), polar(-228, 131, 24.5), (CX - 36, 240, 28)]
    for k in range(21):
        x = CX + 50 + period * k / 8
        rest.append((x, wave(x) + (9 if k < 1 else 4 if k < 2 else 0), 30.5 + min(k, 6) * .4 - max(0, k - 13) * .9))
    line = smooth(head + rest + [(W + 30, 194, 14), (W + 125, 232, .5)])
    split = next(i for i, (x, y, _) in enumerate(line)
                 if math.degrees(math.atan2(y - CY, x - CX)) < -140 and x < CX)
    return line[:split + 3], line[split:]


LOOP = 9        # seconds of the animated SVG
DRAW = .4, 4.6  # when the river starts and ends


def percent(t):
    return f"{t / LOOP * 100:.2f}%"


def water(pieces):
    """-> css, masks, outlines, fills. Each piece has its own mask, which the css draws."""
    length = lambda c: sum(math.dist(a[:2], b[:2]) for a, b in zip(c, c[1:]))
    total, end, css, masks, backs, fills = sum(map(length, pieces)), DRAW[0], "", "", [], []
    for i, c in enumerate(pieces):
        start, end = end, end + (DRAW[1] - DRAW[0]) * length(c) / total
        css += (f".w{i}{{stroke-dasharray:1 3;animation:w{i} {LOOP}s infinite linear}}@keyframes w{i}"
                f"{{0%,{percent(start)}{{stroke-dashoffset:1.1}}{percent(end)},100%{{stroke-dashoffset:0}}}}")
        masks += (f'<mask id="m{i}" maskUnits="userSpaceOnUse" x="-200" y="-200" width="2400" height="700">'
                  f'<path class="w{i}" d="M{points([q[:2] for q in c])}" pathLength="1" fill="none" stroke="#fff" '
                  f'stroke-width="{max(w for *_, w in c) + 22:.0f}" stroke-linecap="round" stroke-linejoin="round"/></mask>')
        d, fill = ribbon(c), ("url(#rr)", "url(#rt)")[i]
        backs.append(f'<path d="{d}" fill="#1fb4ff" stroke="#1fb4ff" stroke-width="13" filter="url(#blur)" opacity=".7"/>'
                     f'<path d="{d}" fill="#04122f" stroke="#04122f" stroke-width="13" stroke-linejoin="round"/>')
        fills.append(f'<path d="{d}" fill="{fill}" stroke="{fill}" stroke-width="1"/>')
    css += (f".all{{animation:all {LOOP}s infinite}}@keyframes all{{0%,95%{{opacity:1}}99%,100%{{opacity:0}}}}"
            "@media(prefers-reduced-motion:reduce){*{animation:none!important;stroke-dashoffset:0!important}}")
    return css, masks, backs, fills


# ---- colours and light
FACE = ("0", "#f4fcff"), (".45", "#a6e6ff"), ("1", "#3a8fe4")
FACE_LIGHT = ("0", "#2f7fd0"), (".45", "#1a58a8"), ("1", "#0a2a66")     # for white pages
DEFS = (gradient("face", 0, -10, 0, 225, *FACE)
        + '<filter id="blur" x="-20%" y="-40%" width="140%" height="180%"><feGaussianBlur stdDeviation="9"/></filter>'
        + gradient("rr", CX - 90, CY - 60, CX + 80, CY + 100, "#e2f7ff", "#7fdcff", "#2a8bea")
        + gradient("rt", CX - 110, 0, W, 0, "#e2f7ff", "#4fb4f4", "#2a7fe0", "#2a8bea", "#7fdcff"))
GOLD_DEFS = (gradient("ga", GX - 104, 40, GX + 104, 150, "#6b3400", "#8a4a04", "#d98a10", "#ffe21a")
             + f'<radialGradient id="gh" gradientUnits="userSpaceOnUse" cx="{GX + 92}" cy="122" r="95">'
               '<stop offset="0" stop-color="#fffbd0"/><stop offset=".25" stop-color="#ffe21a" stop-opacity=".95"/>'
               '<stop offset="1" stop-color="#ff9a1a" stop-opacity="0"/></radialGradient>'
               '<radialGradient id="gs"><stop offset="0" stop-color="#fffbd0"/>'
               '<stop offset=".2" stop-color="#ffd93a" stop-opacity=".8"/>'
               '<stop offset="1" stop-color="#ff9a1a" stop-opacity="0"/></radialGradient>')
GOLD = (f'<path d="{GOLD_O}" fill="none" stroke="#ff9a1a" stroke-width="20" filter="url(#blur)" opacity="1"/>'
        f'<path d="{GOLD_O}" fill="#1d0e02" stroke="#1d0e02" stroke-width="13"/>'
        f'<path d="{GOLD_O}" fill="url(#ga)" stroke="#ffcf5a" stroke-width="4"/>'
        f'<clipPath id="gc"><path d="{GOLD_O}" clip-rule="nonzero"/></clipPath>'
        f'<circle cx="{GX + 92}" cy="122" r="95" fill="url(#gh)" clip-path="url(#gc)"/>'
        f'<path d="{GOLD_O}" fill="none" stroke="#fff0b0" stroke-width="1.5"/>'
        f'<ellipse cx="{GX + 92}" cy="122" rx="48" ry="40" fill="url(#gs)" opacity=".55"/>')
STREAK = f'<ellipse cx="{GX + 92}" cy="122" rx="250" ry="3.5" fill="url(#gs)"/>'


def ink(d):
    """Letters with a dark outline and a blue glow."""
    paths = lambda at: "".join(f'<path d="{q}" {at}/>' for q in d.split("|"))
    line = 'stroke-width="13" stroke-linejoin="round"'
    return (f'<g filter="url(#blur)" opacity="0.75">' + paths(f'fill="#1fb4ff" stroke="#1fb4ff" {line}') + "</g>"
            + paths(f'fill="#04122f" stroke="#04122f" {line}') + paths('fill="url(#face)"'))


def letters(which):
    return ink("|".join(shift(WORD[i][0], X[i]) for i in which))


def svg(body, style=""):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{BOX}" role="img" aria-label="Moon River">'
            f"<title>Moon River</title>{style}<defs>{DEFS}{GOLD_DEFS}</defs>{body}</svg>\n")


def light_version(river_paths):
    """For white pages: dark blue letters, white gaps where the outlines were, no glow."""
    gold = (f'<path d="{GOLD_O}" fill="#ffffff" stroke="#ffffff" stroke-width="13"/>'
            f'<path d="{GOLD_O}" fill="url(#gl)" stroke="#8a4a04" stroke-width="3"/>'
            + gradient("gl", GX - 104, 20, GX + 104, 190, "#a85a00", "#d98a10", "#ffc21a"))
    s = svg(letters(BEHIND) + river_paths + letters(FRONT) + gold).replace(GOLD_DEFS, "")
    s = s.replace(gradient("face", 0, -10, 0, 225, *FACE), gradient("face", 0, -10, 0, 225, *FACE_LIGHT))
    s = s.replace("#04122f", "#ffffff").replace("#e2f7ff", "#8fdcff")
    s = re.sub(r'<g filter="url\(#blur\)"[^>]*>.*?</g>', "", s, flags=re.S)
    return re.sub(r'<path [^>]*filter="url\(#blur\)"[^>]*/>', "", s)


# ---- the launcher's animation
def arrival(pieces, u0, u1, golden, size):
    """0..1 for each pixel: when the river's front reaches it, or for the gold, when the O lights up there."""
    lengths = [np.r_[0, np.cumsum([math.dist(a[:2], b[:2]) for a, b in zip(c, c[1:])])] for c in pieces]
    total, start, track = sum(a[-1] for a in lengths), 0, []
    for c, a in zip(pieces, lengths):
        track += [(*q, (start + s) / total) for q, s in zip(c, a)]
        start += a[-1]
    w, h = size
    k = (W + 210) / w
    xs, ys = np.meshgrid((np.arange(w) + .5) * k - 50, (np.arange(h) + .5) * k - 60)
    best, when = np.full((h, w), 1e9), np.zeros((h, w))
    for p, q in zip(track, track[1:]):
        if q[3] <= p[3]:
            continue
        for z in (0, .5):
            x, y, wd, u = (a * (1 - z) + b * z for a, b in zip(p, q))
            e = np.hypot(xs - x, ys - y) - wd / 2
            near = e < best
            best[near], when[near] = e[near], u
    # gold: from the lower left, where the water arrives, around both sides, then outwards
    angle = np.abs((np.degrees(np.arctan2(ys - 100, xs - GX)) - 135 + 180) % 360 - 180) / 180
    far = np.clip((np.abs(np.hypot(xs - GX, ys - 100) - 93) - 18) / 170, 0, 1)
    inside, changed = golden
    return np.where(inside | (changed & (best > 7)), u0 + (u1 - u0 + .05) * angle + .12 * far, when)


def write_webp(path, whole, base, when):
    """Same blend and timing as intro_frame() in launcher/src/ui_render.cpp, then hold, fade the river, loop."""
    a, b = np.array(whole).astype(float), np.array(base).astype(float)

    def mix(k):
        a0, a1 = b[..., 3] * (1 - k), a[..., 3] * k
        c = (b[..., :3] * a0[..., None] + a[..., :3] * a1[..., None]) / np.maximum(a0 + a1, 1e-6)[..., None]
        return Image.fromarray(np.round(np.dstack([c, a0 + a1])).clip(0, 255).astype("uint8"))

    def at(s):
        flow = np.clip((s - .5) / 2.8, 0, 1)
        return mix(np.clip(((.5 - .5 * np.cos(flow * np.pi)) * 1.03 - when) / .02, 0, 1))

    frames = [at(0)] + [at(.5 + i / 30) for i in range(1, 85)] + [whole]
    frames += [mix(np.full(when.shape, 1 - i / 12)) for i in range(1, 12)]
    times = [500] + [33] * 84 + [4000] + [33] * 11
    frames[0].save(path, save_all=True, append_images=frames[1:], duration=times, loop=0,
                   quality=88, alpha_quality=100, method=6, minimize_size=True)


def main():
    pieces = river()
    css, masks, backs, fills = water(pieces)
    still = "".join(backs + fills)
    behind, front, blue = letters(BEHIND), letters(FRONT), ink(GOLD_O)

    # when the front passes the gold O's left and right edges, as a share of the river
    lengths = [sum(math.dist(a[:2], b[:2]) for a, b in zip(c, c[1:])) for c in pieces]
    run, under = lengths[0], []
    for a, b in zip(pieces[1], pieces[1][1:]):
        run += math.dist(a[:2], b[:2])
        if b[1] > 140:
            under.append((b[0], run / sum(lengths)))
    u0, u1 = (min(under, key=lambda q: abs(q[0] - x))[1] for x in (GX - 80, GX + 100))
    t0, t1 = (DRAW[0] + (DRAW[1] - DRAW[0]) * u for u in (u0, u1))

    # animated: gold fades in over the blue O while the water runs behind it, the streak opens last
    css += (f".au{{animation:au {LOOP}s infinite}}@keyframes au{{0%,{percent(t0)}{{opacity:0}}"
            f"{percent(t1 + .25)},95%{{opacity:1}}99%,100%{{opacity:0}}}}"
            f".sk{{transform-origin:{GX + 92}px 122px;animation:sk {LOOP}s infinite}}@keyframes sk"
            f"{{0%,{percent(t1)}{{transform:scaleX(0)}}{percent(t1 + .35)}{{transform:scaleX(1.35)}}"
            f"{percent(t1 + .8)},100%{{transform:scaleX(1)}}}}")
    flowing = "".join(f'<g mask="url(#m{i % 2})">{p}</g>' for i, p in enumerate(backs + fills))
    (DOCS / "moon-river-logo-animated.svg").write_text(
        svg(masks + behind + f'<g class="all">{flowing}</g>' + front + blue
            + f'<g class="au">{GOLD}<g class="sk">{STREAK}</g></g>', f"<style>{css}</style>"))
    final = svg(behind + still + front + GOLD + STREAK)
    (DOCS / "moon-river-logo.svg").write_text(final)
    (DOCS / "moon-river-logo-light.svg").write_text(light_version(still))

    whole, base = render(final, 1440), render(svg(behind + front + blue), 1440)
    without_gold = render(svg(behind + still + front + blue), 1440)
    inside = np.array(render(svg(f'<path d="{GOLD_O}" fill="#fff" stroke="#fff" stroke-width="13"/>'), 1440))[..., 3] > 0
    changed = np.abs(np.array(whole).astype(int) - np.array(without_gold)).max(-1) > 1
    when = np.round(np.clip(arrival(pieces, u0, u1, (inside, changed), whole.size), 0, 1) * 250).astype("uint8")

    # left half: the logo before the river. right half: when each pixel changes, 0 to 250
    w, h = whole.size
    grey = Image.fromarray(when)
    intro = Image.new("RGBA", (w * 2, h))
    intro.paste(base, (0, 0))
    intro.paste(Image.merge("RGBA", (grey, grey, grey, Image.new("L", (w, h), 255))), (w, 0))
    whole.save(UI / "logo.png", optimize=True)
    intro.save(UI / "logo-intro.png", optimize=True)
    write_webp(DOCS / "moon-river-logo-animated.webp", whole, base, when / 250)


if __name__ == "__main__":
    main()
