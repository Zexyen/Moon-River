#!/usr/bin/env python3
"""Draws the ornate icon, the launcher's optional one. Needs Pillow and rsvg-convert.

    python3 tools/logo/ornate.py

Writes docs/images/moon-river-icon-ornate.svg and launcher/ui/img/icon-ornate*, with the Windows
shortcut's .ico.
"""
import math

from icon import GLOW, RADIUS, crescent, write_ico
from shapes import DOCS, UI, gradient, png, points, render, ribbon, sparkle

BORDER = 16                     # its width
DX, DY, DR = -30, -12, 162      # the dial, off centre, so that a crescent of scrollwork shows beside it
ICE, NIGHT, STAR = "#d6f3ff", "#040d26", "#e2f7ff"


def cos(t):
    return math.cos(math.radians(t))


def sin(t):
    return math.sin(math.radians(t))


def ray(x, y, r, t):
    """From 0,0 at angle t to the circle (x, y, r), which holds 0,0."""
    b = x * cos(t) + y * sin(t)
    return b + math.sqrt(b * b - (x * x + y * y - r * r))


def scrolls(band, w, flip=1):
    """A running scroll: circles that touch, along a band of (x, y, half width), each a spiral turning the other way."""
    row = [band[0]]
    for m in band:
        if math.dist(row[-1][:2], m[:2]) >= row[-1][2] + m[2]:
            row.append(m)
    curls = dots = ""
    for k, (x, y, r) in enumerate(row):
        px, py = row[k - 1][:2] if k else (2 * x - row[1][0], 2 * y - row[1][1])
        start, turn = math.atan2(py - y, px - x), flip * (1 if k % 2 else -1)
        spiral = []
        for i in range(61):
            u = i / 60
            q, a = r * (1 - u) ** .8 * .9 + r * .1, start + turn * 1.55 * 2 * math.pi * u
            spiral.append((x + q * math.cos(a), y + q * math.sin(a), max(w * r * (1 - .62 * u), .7)))
        curls += ribbon(spiral)
        ex, ey, d = *spiral[-1][:2], w * r * .62
        dots += f"M{ex-d:.1f} {ey:.1f}a{d:.1f} {d:.1f} 0 1 1 {2*d:.1f} 0a{d:.1f} {d:.1f} 0 1 1 {-2*d:.1f} 0Z"
        if k + 1 == len(row):
            break
        # a leaf either side of where this circle meets the next
        nx, ny, nr = row[k + 1]
        ahead, share, size = math.atan2(ny - y, nx - x), r / (r + nr), min(r, nr) * .95
        mx, my = x + (nx - x) * share, y + (ny - y) * share
        for q in (1, -1):
            out, leaf = ahead + q * math.pi / 2, []
            for i in range(9):
                u = i / 8
                bend = math.sin(u * math.pi) * size * .1 * turn
                leaf.append((mx + size * math.cos(out) * u + bend * math.cos(ahead),
                             my + size * math.sin(out) * u + bend * math.sin(ahead),
                             max(.5, w * r * 1.15 * math.sin(math.pi * (u * .9 + .1) ** .8))))
            curls += ribbon(leaf)
    return f'<path d="{curls}"/><path d="{dots}"/>'     # apart: where they overlap, their windings would cancel


def border_band():
    """Between the dial and the border."""
    band = []
    for i in range(2400):
        t = -150 + i * .13
        inner, outer = ray(DX, DY, DR + 5, t), RADIUS - BORDER - 5
        h = (outer - inner) / 2
        if h >= 4.6:
            band.append(((inner + h) * cos(t), (inner + h) * sin(t), h))
    return band


def moon_band(x, y, r, bx, by, br):
    """Down the middle of the crescent."""
    band = []
    for i in range(721):
        t = 52 + i * .3
        b = (x - bx) * cos(t) + (y - by) * sin(t)
        d = b * b - ((x - bx) ** 2 + (y - by) ** 2 - br * br)
        inner = max(-b + math.sqrt(d), 0) if d > 0 else 0
        h = (r - inner) / 2 - 4
        if h > 4.2:
            band.append((x + (inner + 4 + h) * cos(t), y + (inner + 4 + h) * sin(t), h))
    return band


# rune staves in a box 1 high, y down, and their widths
RUNES = {
    "M": (.8, [[(0, 1), (0, 0), (.8, .5)], [(.8, 1), (.8, 0), (0, .5)]]),
    "O": (.74, [[(0, 1), (.74, .4), (.37, 0), (0, .4), (.74, 1)]]),
    "N": (.6, [[(.3, 0), (.3, 1)], [(0, .33), (.6, .67)]]),
    "R": (.6, [[(0, 1), (0, 0), (.55, .25), (0, .5), (.6, 1)]]),
    "I": (.1, [[(.05, 0), (.05, 1)]]),
    "V": (.55, [[(0, 1), (0, 0), (.55, .28), (0, .56)]]),
    "E": (.8, [[(0, 1), (0, 0), (.4, .32), (.8, 0), (.8, 1)]]),
    " ": (.35, []),
}


def runes(r, h, word="MOON RIVER"):
    """The name once in each quarter, between the moon phases."""
    unit, d = math.degrees(h / r) * .9, ""
    gap = (71 - sum(RUNES[c][0] for c in word) * unit) / (len(word) - 1)
    for quarter in range(4):
        a = -80.5 + 90 * quarter
        for c in word:
            width, staves = RUNES[c]
            for stave in staves:
                d += "M" + points([(DX + (r - y * h) * cos(a + x * unit), DY + (r - y * h) * sin(a + x * unit))
                                   for x, y in stave])
            a += width * unit + gap
    return d


def ticks(angles, r0, r1):
    return "".join(f"M{DX+r0*cos(t):.1f} {DY+r0*sin(t):.1f}L{DX+r1*cos(t):.1f} {DY+r1*sin(t):.1f}" for t in angles)


def phase(quarter):
    """Full moon at the top, then the half moons and the new moon."""
    x, y, r = round(DX + 147 * cos(90 * quarter - 90), 1), round(DY + 147 * sin(90 * quarter - 90), 1), 8.5
    lit, dark = "#eafaff", "#071a40"
    s = (f'<circle cx="{x}" cy="{y}" r="{r + 3.2}" fill="{dark}"/>'
         f'<circle cx="{x}" cy="{y}" r="{r}" fill="{dark if quarter else lit}" stroke="{lit}" stroke-width="1.8"/>')
    if quarter % 2:
        s += f'<path d="M{x} {y-r}A{r} {r} 0 0 {int(quarter == 1)} {x} {y+r}Z" fill="{lit}"/>'
    return s


DEFS = (gradient("moon", -140, -120, 60, 70, ("0", "#f4fcff"), (".45", "#9fe2ff"), ("1", "#3a8fe4"))
        + gradient("silver", 60, -200, 200, 150, ("0", "#f4fcff"), (".5", "#8fd4f7"), ("1", "#3f86d6"))
        + gradient("border", -150, -150, 150, 150, ("0", "#e2f7ff"), (".55", "#7fdcff"), ("1", "#2a8bea"))
        + '<radialGradient id="orb" cx="42%" cy="42%" r="62%"><stop offset="0" stop-color="#13498f"/>'
          '<stop offset=".6" stop-color="#071d45"/><stop offset="1" stop-color="#030c22"/></radialGradient>')


def svg(box, defs, body):
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{box}" role="img" aria-label="Moon River">'
            f"<title>Moon River</title><defs>{DEFS}{defs}</defs>{body}</svg>\n")


def ornate():
    ring = lambda r, w, c=ICE, o=1: (f'<circle cx="{DX}" cy="{DY}" r="{r}" fill="none" stroke="{c}" '
                                     f'stroke-width="{w}" opacity="{o}"/>')
    shape = DX - 7, DY + 3, 96, DX + 17, DY - 17, 77
    moon, minutes = crescent(*shape), [6 * k for k in range(60)]
    return svg("-256 -256 512 512",
               '<filter id="glow" x="-20%" y="-20%" width="140%" height="140%"><feGaussianBlur stdDeviation="8"/></filter>'
               f'<clipPath id="crescent"><path d="{moon}"/></clipPath>',
               GLOW + f'<circle r="212" fill="{NIGHT}"/><g fill="url(#silver)">{scrolls(border_band(), .2)}</g>'
               f'<circle cx="{DX}" cy="{DY}" r="{DR}" fill="url(#orb)"/>'
               + ring(DR, 4, "url(#silver)") + ring(DR - 5.5, 1.2, o=.8) + ring(134, 2, o=.9) + ring(118, 1.2, o=.55)
               + f'<path d="{runes(154.5, 14.5)}" fill="none" stroke="{ICE}" stroke-width="2.1" '
                 'stroke-linecap="round" stroke-linejoin="round" opacity=".92"/>'
               f'<path d="{ticks([t for t in minutes if t % 30], 131, 126)}" stroke="{ICE}" stroke-width="1.3" opacity=".7"/>'
               f'<path d="{ticks(minutes[::5], 131, 121)}" stroke="{ICE}" stroke-width="2.6"/>'
               + "".join(map(phase, range(4)))
               + f'<path d="{moon}" fill="url(#moon)"/><g fill="#0c3f86" opacity=".62" clip-path="url(#crescent)">'
                 f'{scrolls(moon_band(*shape), .17, -1)}</g>'
                 f'<path d="{moon}" fill="none" stroke="#f4fcff" stroke-width="1.6"/>'
               + "".join(f'<path d="{sparkle(DX + x, DY + y, r)}" fill="{STAR}"/>' for x, y, r in ((74, -64, 19), (97, -14, 9)))
               + f'<circle r="{RADIUS - BORDER / 2}" fill="none" stroke="url(#border)" stroke-width="{BORDER}"/>')


def small():
    """For the launcher's screens, about 30 px: the border, the hours, the moon and one star."""
    hours = "".join(f"M{168*cos(t):.1f} {168*sin(t):.1f}L{146*cos(t):.1f} {146*sin(t):.1f}" for t in range(0, 360, 30))
    return svg("-222 -222 444 444", "",
               f'<circle r="212" fill="url(#orb)"/><path d="{hours}" stroke="{ICE}" stroke-width="11" opacity=".75"/>'
               f'<path d="{crescent(-10, 4, 124, 24, -24, 98)}" fill="url(#moon)"/>'
               f'<path d="{sparkle(50, -44, 44)}" fill="{STAR}"/>'
               f'<circle r="{RADIUS - 13}" fill="none" stroke="url(#border)" stroke-width="26"/>')


def main():
    (DOCS / "moon-river-icon-ornate.svg").write_text(ornate())
    (UI / "icon-ornate.png").write_bytes(png(ornate(), 512))
    (UI / "icon-ornate-small.png").write_bytes(png(small(), 64))
    write_ico(UI / "icon-ornate.ico",
              [render(ornate(), n) for n in (256, 128, 64, 48)] + [render(small(), n) for n in (32, 24, 16)])


if __name__ == "__main__":
    main()
