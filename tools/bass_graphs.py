#!/usr/bin/env python3
"""The README's subwoofer graphs (images/bass-*.svg): ideal analog
Linkwitz-Riley responses, which the firmware's digital filters match in the
audio band. Needs numpy. Usage: python3 tools/bass_graphs.py images"""
import sys
import numpy as np

OUT = sys.argv[1]

BG, PANEL_LINE = "#1b1a19", "rgba(255,255,255,.10)"
TEXT, MUTED, GRID = "#f5f2f0", "#a59d99", "rgba(255,255,255,.08)"
FRONT, SUB, SUM, BAD, OK = "#8fb8ff", "#ffb38f", "#f5f2f0", "#ff8a80", "#7ee2a0"
FONT = "font-family='-apple-system,BlinkMacSystemFont,Segoe UI,Helvetica,Arial,sans-serif'"


def lr4(f, fc):
    s = 1j * f / fc
    b2 = 1 / (s * s + np.sqrt(2) * s + 1)
    return b2 ** 2, (s * s * b2) ** 2  # low-pass, high-pass


def db(h):
    return 20 * np.log10(np.maximum(np.abs(h), 1e-6))


class Plot:
    """A dB / log-frequency chart inside a dark card."""

    def __init__(self, w=760, h=400, fmin=20, fmax=500, dbmin=-24, dbmax=9):
        self.w, self.h = w, h
        self.fmin, self.fmax, self.dbmin, self.dbmax = fmin, fmax, dbmin, dbmax
        self.x0, self.x1, self.y0, self.y1 = 64, w - 24, 104, h - 46
        self.parts = []

    def x(self, f):
        return self.x0 + (np.log10(f) - np.log10(self.fmin)) / (
            np.log10(self.fmax) - np.log10(self.fmin)) * (self.x1 - self.x0)

    def y(self, d):
        d = np.clip(d, self.dbmin - 2, self.dbmax + 2)
        return self.y1 - (d - self.dbmin) / (self.dbmax - self.dbmin) * (self.y1 - self.y0)

    def add(self, s):
        self.parts.append(s)

    def frame(self, title, subtitle):
        self.add(f"<text x='24' y='34' fill='{TEXT}' font-size='19' font-weight='600'>{title}</text>")
        self.add(f"<text x='24' y='56' fill='{MUTED}' font-size='13'>{subtitle}</text>")
        self.add(f"<clipPath id='c'><rect x='{self.x0}' y='{self.y0}' width='{self.x1 - self.x0}' height='{self.y1 - self.y0}'/></clipPath>")
        for d in range(self.dbmin, self.dbmax + 1, 6):
            y = self.y(d)
            col = "rgba(255,255,255,.22)" if d == 0 else GRID
            self.add(f"<line x1='{self.x0}' x2='{self.x1}' y1='{y:.1f}' y2='{y:.1f}' stroke='{col}'/>")
            lab = "0 dB" if d == 0 else (f"+{d} dB" if d > 0 else f"\u2212{-d} dB")
            self.add(f"<text x='{self.x0 - 8}' y='{y + 4:.1f}' fill='{MUTED}' font-size='12' text-anchor='end'>{lab}</text>")
        for f in (20, 30, 50, 80, 100, 200, 300, 500):
            if f < self.fmin or f > self.fmax:
                continue
            x = self.x(f)
            self.add(f"<line x1='{x:.1f}' x2='{x:.1f}' y1='{self.y0}' y2='{self.y1}' stroke='{GRID}'/>")
            self.add(f"<text x='{x:.1f}' y='{self.y1 + 18}' fill='{MUTED}' font-size='12' text-anchor='middle'>{f} Hz</text>")

    def band(self, f0, f1, label, color):
        x0, x1 = self.x(f0), self.x(f1)
        self.add(f"<rect x='{x0:.1f}' y='{self.y0}' width='{x1 - x0:.1f}' height='{self.y1 - self.y0}' fill='{color}' opacity='.10'/>")
        self.add(f"<text x='{(x0 + x1) / 2:.1f}' y='{self.y0 + 16}' fill='{color}' font-size='12' text-anchor='middle'>{label}</text>")

    def curve(self, f, d, color, width=2.5, dash=None):
        pts = " ".join(f"{self.x(a):.1f},{self.y(b):.1f}" for a, b in zip(f, d))
        da = f" stroke-dasharray='{dash}'" if dash else ""
        self.add(f"<polyline clip-path='url(#c)' points='{pts}' fill='none' stroke='{color}' stroke-width='{width}' stroke-linejoin='round' stroke-linecap='round'{da}/>")

    def marker(self, f, d, text, color, dx=10, dy=-10, anchor="start"):
        x, y = self.x(f), self.y(d)
        self.add(f"<circle cx='{x:.1f}' cy='{y:.1f}' r='4.5' fill='{color}'/>")
        self.add(f"<text x='{x + dx:.1f}' y='{y + dy:.1f}' fill='{color}' font-size='13' font-weight='600' text-anchor='{anchor}'>{text}</text>")

    def legend(self, items):
        x = 24
        for label, color, dash in items:
            da = f" stroke-dasharray='{dash}'" if dash else ""
            self.add(f"<line x1='{x:.1f}' x2='{x + 24:.1f}' y1='80.5' y2='80.5' stroke='{color}' stroke-width='3' stroke-linecap='round'{da}/>")
            self.add(f"<text x='{x + 32:.1f}' y='85' fill='{TEXT}' font-size='13'>{label}</text>")
            x += 32 + 7.0 * len(label) + 28

    def note(self, f, d, text, color, tf, td, anchor="start"):
        """Text at (f, d) with a thin line to the point (tf, td)."""
        x, y, tx, ty = self.x(f), self.y(d), self.x(tf), self.y(td)
        self.add(f"<line x1='{tx:.1f}' y1='{ty:.1f}' x2='{x:.1f}' y2='{y - 5:.1f}' stroke='{color}' stroke-width='1' opacity='.7'/>")
        self.add(f"<circle cx='{tx:.1f}' cy='{ty:.1f}' r='4.5' fill='{color}'/>")
        self.add(f"<text x='{x:.1f}' y='{y + 10:.1f}' fill='{color}' font-size='13' font-weight='600' text-anchor='{anchor}'>{text}</text>")

    def save(self, name, alt):
        alt = alt.replace("'", "&#39;")
        svg = (f"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 {self.w} {self.h}' {FONT} role='img' aria-label='{alt}'>"
               f"<rect width='{self.w}' height='{self.h}' rx='18' fill='{BG}' stroke='{PANEL_LINE}'/>"
               + "".join(self.parts) + "</svg>\n")
        open(f"{OUT}/{name}", "w").write(svg)


f = np.logspace(np.log10(20), np.log10(500), 400)
FC = 80
lp, hp = lr4(f, FC)

# 1. High-pass at crossover: the fronts' high-pass and the subwoofer's
#    low-pass add up flat.
p = Plot()
p.frame("Front speakers: High-pass at crossover (80 Hz)",
        "The fronts give the bass below 80 Hz to the subwoofer. Both filters are LR4, so they add up flat.")
p.legend([("Fronts", FRONT, None), ("Subwoofer", SUB, None), ("Together", SUM, "7 5")])
p.curve(f, db(hp), FRONT)
p.curve(f, db(lp), SUB)
p.curve(f, db(hp + lp), SUM, 3, "7 5")
p.note(230, -15, "both −6 dB at 80 Hz", MUTED, FC, -6.02)
p.marker(150, 0, "flat: 0 dB everywhere", OK, dx=0, dy=-14, anchor="middle")
p.save("bass-highpass.svg", "Fronts high-pass and subwoofer low-pass at 80 Hz add up flat")

# 2. Full range: the fronts keep their bass and the subwoofer adds to it.
full = np.ones_like(f)
p = Plot()
p.frame("Front speakers: Full range",
        "The fronts keep all their bass and the subwoofer adds to it: too much bass low, a hole near 80 Hz.")
p.legend([("Fronts", FRONT, None), ("Subwoofer", SUB, None), ("Together", SUM, "7 5")])
p.curve(f, db(full), FRONT)
p.curve(f, db(lp), SUB)
tog = db(full + lp)
p.curve(f, tog, SUM, 3, "7 5")
i_lo = np.argmin(abs(f - 25))
i_dip = np.argmin(tog)
p.marker(f[i_lo], tog[i_lo], f"+{tog[i_lo]:.0f} dB: boomy", BAD, dx=10, dy=-10)
p.marker(f[i_dip], tog[i_dip], f"−{-tog[i_dip]:.0f} dB: thin", BAD, dx=0, dy=24, anchor="middle")
p.save("bass-fullrange.svg", "Full-range fronts plus the subwoofer: a bump below and a dip near the crossover")

# 3. Polarity: the subwoofer 5 ms late (about 1.7 m farther, or its own
#    amplifier's delay).
tau = 0.005
late = lp * np.exp(-2j * np.pi * f * tau)
p = Plot()
p.frame("Subwoofer Polarity",
        "Here the subwoofer is 5 ms late (about 1.7 m farther). At 0° it cancels the fronts near the crossover.")
p.legend([("Together at 0°", BAD, None), ("Together at 180°", OK, None)])
p.curve(f, db(hp + late), BAD, 3)
p.curve(f, db(hp - late), OK, 3)
i = np.argmin(db(hp + late))
p.marker(f[i], db(hp + late)[i], f"−{-db(hp + late)[i]:.0f} dB at {f[i]:.0f} Hz", BAD, dx=12, dy=6)
p.save("bass-polarity.svg", "With the subwoofer 5 ms late, 180 degrees fills the dip that 0 degrees leaves")

# 4. LFE in films: Dolby already limits it to 120 Hz; a crossover on top
#    would cut part of it.
p = Plot(dbmin=-30)
p.frame("5.1 / 7.1: the LFE plays direct",
        "The LFE channel of a film is already limited to 120 Hz. A crossover on it would only cut part of it.")
p.band(20, 120, "the LFE channel of the film (up to 120 Hz)", SUB)
lp80, _ = lr4(f, 80)
p.legend([("Direct: nothing cut", SUB, None), ("Through an 80 Hz crossover", MUTED, "7 5")])
p.curve(f, np.zeros_like(f), SUB, 3)
p.curve(f, db(lp80), MUTED, 2.5, "7 5")
p.marker(100, db(lr4(np.array([100.0]), 80)[0])[0], "−11 dB at 100 Hz: lost", BAD, dx=10, dy=-8)
p.save("bass-lfe.svg", "The LFE channel of a film, up to 120 Hz, plays direct; an 80 Hz crossover would cut its top")


# 5. The routes: who plays what, stereo and 5.1.
W, H = 760, 312


def box(x, y, w, h, title, sub, color):
    return (f"<rect x='{x}' y='{y}' width='{w}' height='{h}' rx='12' fill='rgba(255,255,255,.04)' stroke='{color}' stroke-width='1.5'/>"
            f"<text x='{x + 12}' y='{y + 23}' fill='{TEXT}' font-size='14' font-weight='600'>{title}</text>"
            f"<text x='{x + 12}' y='{y + 43}' fill='{color}' font-size='12'>{sub}</text>")


def src(cx, y, w, label):
    return (f"<rect x='{cx - w / 2}' y='{y}' width='{w}' height='32' rx='16' fill='rgba(255,255,255,.09)'/>"
            f"<text x='{cx}' y='{y + 21}' fill='{TEXT}' font-size='13' text-anchor='middle'>{label}</text>")


def arrow(x1, y1, x2, y2):
    import math
    a = math.atan2(y2 - y1, x2 - x1)
    bx, by = x2 - 9 * math.cos(a), y2 - 9 * math.sin(a)
    lx, ly = bx + 5 * math.sin(a), by - 5 * math.cos(a)
    rx, ry = bx - 5 * math.sin(a), by + 5 * math.cos(a)
    return (f"<line x1='{x1}' y1='{y1}' x2='{bx:.1f}' y2='{by:.1f}' stroke='{MUTED}' stroke-width='1.5'/>"
            f"<path d='M{lx:.1f},{ly:.1f} L{x2},{y2} L{rx:.1f},{ry:.1f} Z' fill='{MUTED}'/>")


parts = []
parts.append(f"<text x='24' y='34' fill='{TEXT}' font-size='19' font-weight='600'>Who plays the bass</text>")
parts.append(f"<text x='24' y='56' fill='{MUTED}' font-size='13'>Crossover 80 Hz, Front speakers on High-pass at crossover (the default).</text>")
parts.append(f"<text x='24' y='98' fill='{MUTED}' font-size='12' letter-spacing='1.2'>STEREO: MUSIC, RADIO, USB</text>")
parts.append(src(82, 114, 90, "L") + src(338, 114, 90, "R"))
parts.append(arrow(82, 146, 82, 206) + arrow(338, 146, 338, 206))
parts.append(arrow(116, 146, 200, 206) + arrow(304, 146, 220, 206))
parts.append(f"<text x='210' y='166' fill='{MUTED}' font-size='12' text-anchor='middle'>(L+R)/2</text>")
parts.append(box(24, 206, 116, 56, "Front Left", "high-pass 80 Hz", FRONT))
parts.append(box(152, 206, 116, 56, "Subwoofer", "low-pass 80 Hz", SUB))
parts.append(box(280, 206, 116, 56, "Front Right", "high-pass 80 Hz", FRONT))
parts.append(f"<line x1='414' x2='414' y1='86' y2='288' stroke='{PANEL_LINE}'/>")
parts.append(f"<text x='432' y='98' fill='{MUTED}' font-size='12' letter-spacing='1.2'>5.1 / 7.1: FILMS, ATMOS MUSIC</text>")
parts.append(src(480, 114, 90, "L, R") + src(586, 114, 90, "C, Ls, Rs") + src(692, 114, 90, "LFE"))
parts.append(arrow(480, 146, 480, 206) + arrow(586, 146, 586, 206) + arrow(692, 146, 692, 206))
parts.append(box(432, 206, 96, 56, "Fronts", "full range", FRONT))
parts.append(box(538, 206, 96, 56, "Others", "full range", FRONT))
parts.append(box(644, 206, 96, 56, "Subwoofer", "LFE direct", SUB))
parts.append(f"<text x='692' y='282' fill='{MUTED}' font-size='11.5' text-anchor='middle'>no crossover</text>")
svg = (f"<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 {W} {H}' {FONT} role='img' aria-label='Who plays the bass with stereo and with 5.1'>"
       f"<rect width='{W}' height='{H}' rx='18' fill='{BG}' stroke='{PANEL_LINE}'/>" + "".join(parts) + "</svg>\n")
open(f"{OUT}/bass-routes.svg", "w").write(svg)
print("ok")
