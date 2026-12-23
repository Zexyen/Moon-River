#!/usr/bin/env python3
"""Draws the Moon River icon and every file made from it. Needs Pillow and rsvg-convert.

    python3 tools/logo/icon.py

Writes docs/images/moon-river-icon*, launcher/ui/img/icon*.png, launcher/win32/launcher.ico and
runtime/art/icon.bmp. With nothing edited, git should show no change afterwards (other Pillow or
librsvg versions may round pixels differently).
"""
import math
import struct

from shapes import DOCS, REPO, UI, gradient, png, points, render, ribbon, sparkle

RADIUS = 217


def catmull_rom(p, n=24):
    q, out = [p[0]] + p + [p[-1]], []
    for i in range(1, len(q) - 2):
        a, b, c, d = q[i - 1:i + 3]
        for k in range(n):
            t = k / n
            out.append(tuple(.5 * (2*b[j] + (c[j]-a[j])*t + (2*a[j]-5*b[j]+4*c[j]-d[j])*t*t
                                   + (3*b[j]-a[j]-3*c[j]+d[j])*t**3) for j in range(3)))
    return out + [p[-1]]


def crescent(x, y, r, x1, y1, r1):
    """The disc (x, y, r) with the disc (x1, y1, r1) bitten out of it."""
    d, t = math.hypot(x1 - x, y1 - y), math.atan2(y1 - y, x1 - x)
    a, b = math.acos((d*d + r*r - r1*r1) / (2*d*r)), math.acos((r*r - r1*r1 - d*d) / (2*d*r1))
    p = lambda s: f"{x + r*math.cos(t + s*a):.1f} {y + r*math.sin(t + s*a):.1f}"
    return f"M{p(1)}A{r} {r} 0 {int(a < math.pi/2)} 1 {p(-1)}A{r1} {r1} 0 {int(b < math.pi/2)} 0 {p(1)}Z"


def river(small):
    """The ring: a hairline at the lower left, clockwise, swelling, then off the frame and up to the moon."""
    thin, thick = (22, 54) if small else (11, 47)
    ring = []
    for t in range(136, 447, 5):
        swell = min(max((t - 325) / 115, 0), 1)
        swell = swell * swell * (3 - 2 * swell)
        start = min((t - 136) / 44, 1)
        start = start * (2 - start)
        w = thin * (.12 + .88 * start) if t < 325 else thin + (thick - thin) * swell
        r = RADIUS - w / 2
        ring.append((r * math.cos(math.radians(t)), r * math.sin(math.radians(t)), w))
    if small:
        ring += [(-12, 189, thick), (-34, 184, thick), (-70, 170, thick - 4), (-88, 144, thick * .72),
                 (-52, 122, thick * .56), (14, 111, thick * .42), (50, 95, thick * .32), (44, 75, 12), (16, 62, 6)]
    else:
        ring += [(-14, 192.5, 47), (-38, 188, 46), (-76, 172, 42), (-92, 146, 34), (-56, 124, 27),
                 (16, 113, 21), (50, 97, 15), (46, 77, 8), (18, 64, 2)]
    return catmull_rom(ring)


GLOW = f'<circle r="{RADIUS}" fill="#29b6ff" opacity=".75" filter="url(#glow)"/>'


def icon(small=False):
    """small: heavier river, one star, no glow, for 32 px and under."""
    defs = (gradient("moon", -140, -150, 110, 110, ("0", "#f4fcff"), (".45", "#9fe2ff"), ("1", "#3a8fe4"))
            + '<radialGradient id="orb" cx="50%" cy="40%" r="62%"><stop offset="0" stop-color="#13498f"/>'
              '<stop offset=".65" stop-color="#071d45"/><stop offset="1" stop-color="#030c22"/></radialGradient>'
            + ("" if small else '<filter id="glow" x="-20%" y="-20%" width="140%" height="140%">'
                                '<feGaussianBlur stdDeviation="8"/></filter>')
            + gradient("ringflow", -60, 60, 120, 200, ("0", "#cfefff"), (".5", "#7fdcff"), ("1", "#2a8bea"))
            + f'<clipPath id="disc"><circle r="{RADIUS}"/></clipPath>')
    moon = crescent(-20, -66, 112, 36, -96, 94) if small else crescent(-22, -58, 106, 28, -86, 91)
    stars = [(108, -84, 42)] if small else [(102, -92, 30), (138, -22, 14)]
    body = (("" if small else GLOW) + f'<circle r="212" fill="url(#orb)"/><path d="{moon}" fill="url(#moon)"/>'
            + "".join(f'<path d="{sparkle(*s)}" fill="#e2f7ff"/>' for s in stars)
            + f'<g clip-path="url(#disc)"><path d="{ribbon(river(small))}" fill="url(#ringflow)" '
              'stroke="url(#ringflow)" stroke-width="2" stroke-linejoin="round"/></g>')
    box = "-222 -222 444 444" if small else "-256 -256 512 512"
    return (f'<svg xmlns="http://www.w3.org/2000/svg" viewBox="{box}" role="img" aria-label="Moon River">'
            f"<title>Moon River</title><defs>{defs}</defs>{body}</svg>\n")


# 6 s loop: 0.3 s moon alone, 3.2 s river and ring, hold, fade
CSS = '''<style>.flow{stroke-dasharray:1 2;animation:flow 6s infinite}.glow{animation:glow 6s infinite}.river{animation:fade 6s infinite}
@keyframes flow{0%,5%{stroke-dashoffset:1.06;animation-timing-function:cubic-bezier(.37,0,.63,1)}58%,100%{stroke-dashoffset:0}}
@keyframes glow{0%,50%{opacity:0}64%,92%{opacity:1}99%,100%{opacity:0}}
@keyframes fade{0%,92%{opacity:1}99%,100%{opacity:0}}
@media(prefers-reduced-motion:reduce){.flow,.glow,.river{animation:none}}</style>'''


def animated(line, css="", glow=1, fade=1):
    """The icon with its river shown only along line."""
    mask = ('<mask id="flow" maskUnits="userSpaceOnUse" x="-256" y="-256" width="512" height="512">'
            f'<path class="flow" d="M{line}" pathLength="1" fill="none" stroke="#fff" stroke-width="54" '
            'stroke-linecap="round" stroke-linejoin="round" /></mask>')
    opacity = f' opacity="{fade}"' if fade < 1 else ""
    return (icon().replace("</defs>", mask + "</defs>" + css, 1)
            .replace(GLOW, f'<g class="glow" opacity="{glow}">{GLOW}</g>')
            .replace('<g clip-path="url(#disc)">', f'<g class="river"{opacity} clip-path="url(#disc)" mask="url(#flow)">'))


def write_webp(path, flow):
    """The same loop as CSS, as frames: librsvg has no pathLength, so the line is cut by hand."""
    flow = [tuple(round(v, 1) for v in q) for q in flow]
    run = [0]
    for a, b in zip(flow, flow[1:]):
        run.append(run[-1] + math.dist(a, b))
    clamp = lambda v: min(max(v, 0), 1)
    frames, times, last = [], [], None
    for i in range(150):
        t = i / 150
        drawn = (1 - math.cos(math.pi * clamp((t - .05) / .53))) / 2
        fade = clamp((.99 - t) / .07)
        glow = clamp((t - .5) / .14) * fade
        key = (round(drawn, 4), round(glow, 3), round(fade, 3))
        if key == last:
            times[-1] += 40
            continue
        last = key
        cut = [q for q, d in zip(flow, run) if d <= drawn * run[-1]]
        line = points(cut) if len(cut) > 1 else "-400 -400 -401 -400"
        frames.append(render(animated(line, glow=glow, fade=fade), 512))
        times.append(40)
    frames[0].save(path, save_all=True, append_images=frames[1:], duration=times, loop=0, quality=88, method=4)


def bgra(im, premultiply):
    out = bytearray()
    for y in range(im.height - 1, -1, -1):
        for x in range(im.width):
            r, g, b, a = im.getpixel((x, y))
            if premultiply:
                r, g, b = ((c * a + 127) // 255 for c in (r, g, b))
            out += bytes((b, g, r, a))
    return bytes(out)


def write_ico(path, images):
    """Uncompressed 32-bit entries."""
    entries, data, start = b"", b"", 6 + 16 * len(images)
    for im in images:
        n = im.width
        mask, pixels = bytes((n + 31) // 32 * 4 * n), bgra(im, False)
        e = struct.pack("<IiiHHIIiiII", 40, n, 2 * n, 1, 32, 0, len(pixels) + len(mask), 0, 0, 0, 0) + pixels + mask
        entries += struct.pack("<BBBBHHII", n % 256, n % 256, 0, 0, 1, 32, len(e), start + len(data))
        data += e
    path.write_bytes(struct.pack("<HHH", 0, 1, len(images)) + entries + data)


def write_bmp(path, im):
    """32-bit, bottom-up, premultiplied: what art32_bmp in runtime/pcmenu.c reads."""
    pixels = bgra(im, True)
    path.write_bytes(struct.pack("<2sIHHI", b"BM", 54 + len(pixels), 0, 0, 54)
                     + struct.pack("<IiiHHIIiiII", 40, im.width, im.height, 1, 32, 0, len(pixels), 2835, 2835, 0, 0) + pixels)


def main():
    big, small = icon(), icon(small=True)
    flow = [(x, y) for x, y, _ in river(False)][::-1]
    (DOCS / "moon-river-icon.svg").write_text(big)
    (DOCS / "moon-river-icon-small.svg").write_text(small)
    (DOCS / "moon-river-icon-animated.svg").write_text(animated(points(flow), CSS))
    write_webp(DOCS / "moon-river-icon-animated.webp", flow)
    (DOCS / "moon-river-icon.png").write_bytes(png(big, 1024))
    (UI / "icon.png").write_bytes(png(big, 512))
    (UI / "icon-small.png").write_bytes(png(small, 64))
    write_ico(REPO / "launcher/win32/launcher.ico",
              [render(big, n) for n in (256, 128, 64, 48)] + [render(small, n) for n in (32, 24, 16)])
    write_bmp(REPO / "runtime/art/icon.bmp", render(big, 128))


if __name__ == "__main__":
    main()
