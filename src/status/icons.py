#!/usr/bin/env python3
"""icons.py MARK.svg OUT: the tray's SVG and 36x36 (@2x Retina) PNG pictures, one a state, drawn over the Drive's mark."""
import math
import re
import struct
import sys
import zlib
from pathlib import Path


def _hex_rgba(code, alpha=255):
    code = code.lstrip("#")
    return (int(code[0:2], 16), int(code[2:4], 16), int(code[4:6], 16), alpha)


def _point_in_poly(x, y, poly):
    inside = False
    n = len(poly)
    j = n - 1
    for i in range(n):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if ((yi > y) != (yj > y)) and (x < (xj - xi) * (y - yi) / (yj - yi) + xi):
            inside = not inside
        j = i
    return inside


def _in_rounded_rect(x, y, rx, ry, rw, rh, rad):
    if x < rx or x > rx + rw or y < ry or y > ry + rh:
        return False
    cx = min(max(x, rx + rad), rx + rw - rad)
    cy = min(max(y, ry + rad), ry + rh - rad)
    return (x - cx) ** 2 + (y - cy) ** 2 <= rad ** 2


def _blend(dst, src):
    sr, sg, sb, sa = src
    if sa <= 0.0:
        return dst
    dr, dg, db, da = dst
    sa_n = sa / 255.0
    da_n = da / 255.0
    out_a = sa_n + da_n * (1.0 - sa_n)
    if out_a <= 1e-6:
        return (0.0, 0.0, 0.0, 0.0)
    out_r = (sr * sa_n + dr * da_n * (1.0 - sa_n)) / out_a
    out_g = (sg * sa_n + dg * da_n * (1.0 - sa_n)) / out_a
    out_b = (sb * sa_n + db * da_n * (1.0 - sa_n)) / out_a
    return (out_r, out_g, out_b, out_a * 255.0)


def _write_png(path, width, height, rgba_bytes):
    def chunk(tag, data):
        crc = zlib.crc32(tag + data) & 0xFFFFFFFF
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", crc)

    raw = bytearray()
    stride = width * 4
    for row in range(height):
        raw.append(0)
        raw.extend(rgba_bytes[row * stride : (row + 1) * stride])
    ihdr = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")
    path.write_bytes(png)


class Icons:
    SIZE = 64
    PNG_SIZE = 36  # @2x Retina for macOS 18x18 pt status bar item
    BADGE = (46.0, 46.0, 17.0)  # centre and radius of the corner disc

    # Classic three-ribbon Drive mark in the 64x64 viewBox for crisp Retina PNG rendering.
    RIBBONS = (
        ([(21.5, 10.0), (32.0, 10.0), (16.5, 38.0), (11.2, 47.5), (6.0, 38.0)], _hex_rgba("#0f9d58")),
        ([(32.0, 10.0), (42.5, 10.0), (58.0, 38.0), (47.5, 38.0)], _hex_rgba("#f4b400")),
        ([(16.5, 38.0), (58.0, 38.0), (52.8, 47.5), (11.2, 47.5)], _hex_rgba("#4285f4")),
    )

    @classmethod
    def mark(cls, source, opacity=1.0):
        body = re.sub(r"^.*?<svg[^>]*>|</svg>\s*$", "", Path(source).read_text(), flags=re.S)
        return f'<g opacity="{opacity}">{body}</g>'

    @classmethod
    def disc(cls, fill):
        x, y, r = cls.BADGE
        return f'<circle cx="{x}" cy="{y}" r="{r}" fill="#ffffff"/><circle cx="{x}" cy="{y}" r="{r - 2.5}" fill="{fill}"/>'

    @classmethod
    def pie(cls, percent):
        x, y, r = cls.BADGE
        r -= 2.5
        if percent >= 100:
            return f'<circle cx="{x}" cy="{y}" r="{r}" fill="#1a73e8"/>'
        if percent <= 0:
            return ""
        angle = 2 * math.pi * percent / 100
        end = (x + r * math.sin(angle), y - r * math.cos(angle))
        return f'<path d="M {x} {y} L {x} {y - r} A {r} {r} 0 {1 if percent > 50 else 0} 1 {end[0]:.3f} {end[1]:.3f} Z" fill="#1a73e8"/>'

    @classmethod
    def arrows(cls):  # two arcs chasing each other: at work, how far along unknown
        x, y, r = cls.BADGE
        r -= 7.5
        arcs = []
        for turn in (0, 180):
            arcs.append(
                f'<g transform="rotate({turn} {x} {y})"><path d="M {x - r} {y} A {r} {r} 0 0 1 {x + r * 0.6:.3f} {y - r * 0.8:.3f}" fill="none" stroke="#ffffff" stroke-width="3.2" stroke-linecap="round"/>'
                f'<path d="M {x + r * 0.6 - 4.5:.3f} {y - r * 0.8 - 5:.3f} L {x + r * 0.6 + 3.5:.3f} {y - r * 0.8 - 0.5:.3f} L {x + r * 0.6 - 3:.3f} {y - r * 0.8 + 4.5:.3f} Z" fill="#ffffff"/></g>'
            )
        return "".join(arcs)

    @classmethod
    def bars(cls):
        x, y, _ = cls.BADGE
        return "".join(f'<rect x="{x + shift}" y="{y - 7}" width="4.5" height="14" rx="1" fill="#ffffff"/>' for shift in (-6.5, 2))

    @classmethod
    def exclamation(cls):
        x, y, _ = cls.BADGE
        return f'<rect x="{x - 2.4}" y="{y - 9}" width="4.8" height="11" rx="1.5" fill="#ffffff"/><circle cx="{x}" cy="{y + 6.5}" r="2.7" fill="#ffffff"/>'

    @classmethod
    def _sample(cls, x, y, mark_opacity, badge_kind, badge_fill, percent):
        color = (0.0, 0.0, 0.0, 0.0)
        mark_alpha = int(round(255 * mark_opacity))
        for poly, rgb in cls.RIBBONS:
            if _point_in_poly(x, y, poly):
                color = _blend(color, (rgb[0], rgb[1], rgb[2], mark_alpha))
        if badge_kind is None:
            return color
        bx, by, br = cls.BADGE
        dx = x - bx
        dy = y - by
        dist2 = dx * dx + dy * dy
        if dist2 <= br * br:
            color = _blend(color, (255, 255, 255, 255))
        inner_r = br - 2.5
        if dist2 <= inner_r * inner_r:
            color = _blend(color, badge_fill)
            if badge_kind == "pie" and percent > 0:
                if percent >= 100:
                    color = _blend(color, _hex_rgba("#1a73e8"))
                else:
                    angle = math.atan2(dx, -dy)
                    if angle < 0.0:
                        angle += 2.0 * math.pi
                    if angle <= 2.0 * math.pi * (percent / 100.0):
                        color = _blend(color, _hex_rgba("#1a73e8"))
            elif badge_kind == "bars":
                if _in_rounded_rect(x, y, bx - 6.5, by - 7.0, 4.5, 14.0, 1.0) or _in_rounded_rect(x, y, bx + 2.0, by - 7.0, 4.5, 14.0, 1.0):
                    color = _blend(color, (255, 255, 255, 255))
            elif badge_kind == "exclamation":
                if _in_rounded_rect(x, y, bx - 2.4, by - 9.0, 4.8, 11.0, 1.5) or ((x - bx) ** 2 + (y - (by + 6.5)) ** 2 <= 2.7 ** 2):
                    color = _blend(color, (255, 255, 255, 255))
            elif badge_kind == "arrows":
                dist = math.sqrt(dist2)
                ring_r = br - 7.5
                ang = math.atan2(dy, dx)
                in_arc = abs(dist - ring_r) <= 1.7 and ((-math.pi <= ang <= -0.92) or (0.0 <= ang <= math.pi - 0.92))
                tip1 = [(bx + ring_r * 0.6 - 4.5, by - ring_r * 0.8 - 5.0), (bx + ring_r * 0.6 + 3.5, by - ring_r * 0.8 - 0.5), (bx + ring_r * 0.6 - 3.0, by - ring_r * 0.8 + 4.5)]
                tip2 = [(2 * bx - px, 2 * by - py) for (px, py) in tip1]
                if in_arc or _point_in_poly(x, y, tip1) or _point_in_poly(x, y, tip2):
                    color = _blend(color, (255, 255, 255, 255))
        return color

    @classmethod
    def write_png(cls, out, name, mark_opacity=1.0, badge_kind=None, badge_fill=None, percent=0):
        size = cls.PNG_SIZE
        scale = cls.SIZE / float(size)
        sub = 4
        inv_samples = 1.0 / float(sub * sub)
        buf = bytearray(size * size * 4)
        idx = 0
        for py in range(size):
            for px in range(size):
                ar = ag = ab = aa = 0.0
                for sy in range(sub):
                    vy = (py + (sy + 0.5) / sub) * scale
                    for sx in range(sub):
                        vx = (px + (sx + 0.5) / sub) * scale
                        r, g, b, a = cls._sample(vx, vy, mark_opacity, badge_kind, badge_fill, percent)
                        if a > 0.0:
                            w = a / 255.0
                            ar += r * w
                            ag += g * w
                            ab += b * w
                            aa += a
                aa *= inv_samples
                if aa > 0.5:
                    wsum = aa * (sub * sub) / 255.0
                    buf[idx] = max(0, min(255, int(round(ar / wsum))))
                    buf[idx + 1] = max(0, min(255, int(round(ag / wsum))))
                    buf[idx + 2] = max(0, min(255, int(round(ab / wsum))))
                    buf[idx + 3] = max(0, min(255, int(round(aa))))
                idx += 4
        _write_png(out / f"{name}.png", size, size, buf)

    @classmethod
    def write(cls, out, name, *parts):
        (out / f"{name}.svg").write_text(f'<svg xmlns="http://www.w3.org/2000/svg" width="{cls.SIZE}" height="{cls.SIZE}" viewBox="0 0 {cls.SIZE} {cls.SIZE}">{"".join(parts)}</svg>\n')

    @classmethod
    def main(cls, source, out):
        out = Path(out)
        out.mkdir(parents=True, exist_ok=True)
        cls.write(out, "synced", cls.mark(source))
        cls.write_png(out, "synced")

        cls.write(out, "syncing", cls.mark(source), cls.disc("#1a73e8"), cls.arrows())
        cls.write_png(out, "syncing", badge_kind="arrows", badge_fill=_hex_rgba("#1a73e8"))

        for percent in range(0, 101, 5):
            cls.write(out, f"syncing-{percent:03d}", cls.mark(source), cls.disc("#c6dafc"), cls.pie(percent))
            cls.write_png(out, f"syncing-{percent:03d}", badge_kind="pie", badge_fill=_hex_rgba("#c6dafc"), percent=percent)

        cls.write(out, "paused", cls.mark(source), cls.disc("#5f6368"), cls.bars())
        cls.write_png(out, "paused", badge_kind="bars", badge_fill=_hex_rgba("#5f6368"))

        cls.write(out, "offline", cls.mark(source, 0.35))
        cls.write_png(out, "offline", mark_opacity=0.35)

        cls.write(out, "attention", cls.mark(source), cls.disc("#e37400"), cls.exclamation())
        cls.write_png(out, "attention", badge_kind="exclamation", badge_fill=_hex_rgba("#e37400"))


if __name__ == "__main__":
    Icons.main(*sys.argv[1:3])
