#!/usr/bin/env python3
"""Draws the Frequency Chart shown in Tools (freq_chart.png, HD and FHD), and
its Lowband variant (freq_chart_lowband.png) the right button switches to.

An original drawing: the band frequencies are plain technical data (the
standard analog 5.8 GHz band plans A, B, E, F/I and R, and the digital D, J, O
and Q channel plans of the Walksnail / DJI systems). Dark background,
Montserrat (the UI font, in utilities/font).

    python3 utilities/gen_freq_chart.py OUT_DIR
    # writes OUT_DIR/freq_chart_{hd,fhd}.png and freq_chart_lowband_{hd,fhd}.png

Then shrink them (128 colors keeps the band hues right):
    pngquant --quality=70-100 --colors 128 --speed 1 --strip -o freq_chart.png freq_chart_hd.png
"""
import os
import sys

from PIL import Image, ImageDraw, ImageFont

FONT = os.path.join(os.path.dirname(__file__), "font", "Montserrat-Medium.ttf")

BG = (14, 15, 18)
TEXT = (232, 232, 236)
DIM = (140, 143, 152)
GRID = (34, 36, 42)
GRID_MAJOR = (60, 63, 72)

F_MIN, F_MAX = 5630, 5960
LOWBAND_F_MIN = 5310


def numbered(letter, freqs):
    return [("%s%d" % (letter, i + 1), f) for i, f in enumerate(freqs)]


# Channel width in MHz per band, drawn to scale. Analog video occupies about
# 18 MHz; the digital plans use their nominal bandwidth (DJI O3 "10 or 20 MHz"
# is drawn as 20 MHz with a 10 MHz core).
ANALOG_BW = 18

# HDZero channels, from the goggle firmware (src/core/scan_core.c, osd.c):
# Raceband R1-R8 plus E1, F1, F2 and F4. Outlined in white on the chart.
HDZERO = {("R", i) for i in range(1, 9)} | {("E", 1), ("F", 1), ("F", 2), ("F", 4)}
HDZ_WHITE = (245, 245, 245)

# key, row label, colour, descriptor, width MHz, inner core MHz, [(channel name, MHz), ...]
BANDS = [
    ("A", "A", (64, 224, 208), "Boscam A", ANALOG_BW, 0,
     numbered("A", [5865, 5845, 5825, 5805, 5785, 5765, 5745, 5725])),
    ("B", "B", (181, 230, 29), "Boscam B", ANALOG_BW, 0,
     numbered("B", [5733, 5752, 5771, 5790, 5809, 5828, 5847, 5866])),
    ("E", "E", (255, 160, 64), "Foxtech / DJI", ANALOG_BW, 0,
     numbered("E", [5705, 5685, 5665, 5645, 5885, 5905, 5925, 5945])),
    ("F", "F/I", (160, 112, 255), "FatShark / ImmersionRC", ANALOG_BW, 0,
     numbered("F", [5740, 5760, 5780, 5800, 5820, 5840, 5860, 5880])),
    ("R", "R", (255, 92, 122), "Raceband", ANALOG_BW, 0,
     numbered("R", [5658, 5695, 5732, 5769, 5806, 5843, 5880, 5917])),
    ("D", "D", (84, 128, 240), "Walksnail / DJI V1, 25 MHz", 25, 0,
     numbered("D", [5660, 5695, 5735, 5770, 5805, 5878, 5914, 5839])),
    ("J", "J", (140, 186, 255), "Walksnail / DJI V1, 50 MHz", 50, 0,
     numbered("J", [5695, 5770, 5878])),
    ("O", "O", (52, 178, 102), "DJI O3, 10 or 20 MHz", 20, 10,
     numbered("O", [5669, 5705, 5768, 5804, 5839, 5876, 5912])),
    ("Q", "Q", (118, 204, 150), "DJI O3, 40 MHz", 40, 0,
     numbered("Q", [5677, 5794, 5902])),
]

# Rows added by the Lowband variant, below Raceband: the analog L band and the
# HDZero Lowband (src/core/scan_core.c), which do not share their frequencies.
LOWBAND_BANDS = [
    ("L", "L", (240, 214, 84), "Analog Lowband", ANALOG_BW, 0,
     numbered("L", [5333, 5373, 5413, 5453, 5493, 5533, 5573, 5613])),
    ("HL", "L", (255, 140, 190), "HDZero Lowband", ANALOG_BW, 0,
     numbered("L", [5362, 5399, 5436, 5473, 5510, 5547, 5584, 5621])),
]
HDZERO |= {("HL", i) for i in range(1, 9)}

SS = 2  # supersampling for smooth edges


def mix(c, bg, a):
    return tuple(int(bg[i] + (c[i] - bg[i]) * a) for i in range(3))


def render(w, h, lowband=False):
    f_min = LOWBAND_F_MIN if lowband else F_MIN
    bands = BANDS
    if lowband:
        after_r = [b[0] for b in BANDS].index("R") + 1
        bands = BANDS[:after_r] + LOWBAND_BANDS + BANDS[after_r:]

    s = w / 1920.0
    W, H = w * SS, h * SS

    def px(v):
        return int(round(v * s * SS))

    def font(size):
        return ImageFont.truetype(FONT, max(px(size), 12 * SS))

    img = Image.new("RGB", (W, H), BG)
    d = ImageDraw.Draw(img)

    x0, x1 = px(300), px(1860)
    y_axis = px(132)

    def fx(f):
        return x0 + (f - f_min) * (x1 - x0) // (F_MAX - f_min)

    rows = len(bands)
    y_rows = px(150)
    pitch = px(80 if lowband else 96)  # two more rows to fit with Lowband
    y_end = y_rows + rows * pitch

    d.text((px(60), px(34)), "FPV FREQUENCY REFERENCE", font=font(46), fill=TEXT)
    d.text((px(1860), px(50)), "MHz", font=font(30), fill=DIM, anchor="ra")

    # axis: faint line every 10 MHz, stronger and labelled every 50
    for f in range(f_min, F_MAX + 1, 10):
        major = f % 50 == 0
        d.line([(fx(f), y_axis + (0 if major else px(10))), (fx(f), y_end)],
               fill=GRID_MAJOR if major else GRID, width=max(1, px(1)))
    for f in range((f_min // 50 + 1) * 50, 5951, 50):
        d.text((fx(f), y_axis - px(8)), str(f), font=font(28), fill=TEXT, anchor="ms")

    ppm = (x1 - x0) / float(F_MAX - f_min)  # pixels per MHz

    def channel(cx, y, name, freq, color, bw_mhz, core_mhz, hdzero):
        bw, bh = int(bw_mhz * ppm), px(44)
        box = [cx - bw // 2, y, cx + bw // 2, y + bh]
        d.rounded_rectangle(box, radius=px(9), fill=mix(color, BG, 0.28),
                            outline=HDZ_WHITE if hdzero else color,
                            width=max(2, px(4 if hdzero else 2)))
        if core_mhz:
            cw = int(core_mhz * ppm)
            d.rectangle([cx - cw // 2, y + px(6), cx + cw // 2, y + bh - px(6)],
                        fill=mix(color, BG, 0.55))
        d.text((cx, y + bh // 2), name, font=font(26), fill=TEXT, anchor="mm")
        d.text((cx, y + bh + px(4)), str(freq), font=font(18), fill=DIM, anchor="ma")

    for r, (key, label, color, desc, bw_mhz, core_mhz, channels) in enumerate(bands):
        y = y_rows + r * pitch
        d.text((px(60), y + px(2)), label, font=font(46), fill=color)
        d.text((px(60), y + px(52 if lowband else 58)), desc, font=font(15), fill=DIM)
        for i, (name, f) in enumerate(channels):
            channel(fx(f), y + px(6), name, f, color, bw_mhz, core_mhz, (key, i + 1) in HDZERO)

    # legend
    ly = y_end + px(4 if lowband else 18)
    d.rounded_rectangle([px(60), ly, px(60) + px(44), ly + px(32)], radius=px(8),
                        fill=mix(HDZ_WHITE, BG, 0.28), outline=HDZ_WHITE, width=max(2, px(4)))
    d.text((px(118), ly + px(16)), "HDZero channel", font=font(22), fill=TEXT, anchor="lm")
    d.text((px(380), ly + px(16)),
           "Bar width = channel bandwidth (analog about 18 MHz). Right button: %s Lowband."
           % ("hide" if lowband else "show"),
           font=font(20), fill=DIM, anchor="lm")

    return img.resize((w, h), Image.LANCZOS)


if __name__ == "__main__":
    out = sys.argv[1] if len(sys.argv) > 1 else "."
    os.makedirs(out, exist_ok=True)
    for lowband, name in ((False, "freq_chart"), (True, "freq_chart_lowband")):
        render(1280, 720, lowband).save(os.path.join(out, name + "_hd.png"))
        render(1920, 1080, lowband).save(os.path.join(out, name + "_fhd.png"))
    print("ok")
