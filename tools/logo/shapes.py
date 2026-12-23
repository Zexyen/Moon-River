"""Drawing helpers shared by icon.py and logo.py. y runs down; a river point is (x, y, width)."""
import math
import subprocess
from io import BytesIO
from pathlib import Path

from PIL import Image

REPO = Path(__file__).resolve().parents[2]
DOCS = REPO / "docs/images"
UI = REPO / "launcher/ui/img"


def points(p):
    return " ".join(f"{x:.1f} {y:.1f}" for x, y in p)


def side(line, k):
    """The points k half-widths beside a centre line."""
    out = []
    for i, (x, y, w) in enumerate(line):
        a, b = line[max(i - 1, 0)], line[min(i + 1, len(line) - 1)]
        dx, dy = b[0] - a[0], b[1] - a[1]
        n = math.hypot(dx, dy) or 1
        out.append((x - dy / n * w * k / 2, y + dx / n * w * k / 2))
    return out


def ribbon(line):
    return "M" + points(side(line, 1)) + " " + points(side(line, -1)[::-1]) + "Z"


def sparkle(x, y, r, thin=.16):
    q = r * thin
    return (f"M{x} {y-r}Q{x+q} {y-q} {x+r} {y}Q{x+q} {y+q} {x} {y+r}"
            f"Q{x-q} {y+q} {x-r} {y}Q{x-q} {y-q} {x} {y-r}Z")


def gradient(name, x1, y1, x2, y2, *stops):
    """stops: (offset, colour) pairs, or plain colours spread evenly."""
    if isinstance(stops[0], str):
        stops = [(f"{i / (len(stops) - 1):.2f}", c) for i, c in enumerate(stops)]
    return (f'<linearGradient id="{name}" gradientUnits="userSpaceOnUse" x1="{x1}" y1="{y1}" x2="{x2}" y2="{y2}">'
            + "".join(f'<stop offset="{o}" stop-color="{c}"/>' for o, c in stops) + "</linearGradient>")


def png(svg, width):
    """SVG text -> PNG file contents, with librsvg."""
    return subprocess.run(["rsvg-convert", "-w", str(width)], input=svg.encode(), stdout=subprocess.PIPE, check=True).stdout


def render(svg, width):
    return Image.open(BytesIO(png(svg, width))).convert("RGBA")
