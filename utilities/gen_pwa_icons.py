#!/usr/bin/env python3
"""Icons of the WiFi Share web app (the portal can be added to a phone's home screen).

Draws the portal logo, centred, on the portal's dark background:
  apple-touch-icon.png (180)  icon-192.png  icon-512.png  icon-maskable-512.png
(the maskable one keeps the logo inside the central 80 % so a phone can crop it to a circle or a squircle).

Usage: python3 utilities/gen_pwa_icons.py        (needs Pillow; writes into mkapp/app/portal/www/)
"""
import os
from PIL import Image

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "mkapp", "app", "portal", "www")
BG = (0x0E, 0x0F, 0x12, 255)  # --bg of the portal pages


def icon(size, logo_share):
    """size x size icon, the logo taking logo_share of its width."""
    logo = Image.open(os.path.join(ROOT, "logo.png")).convert("RGBA")
    w = int(size * logo_share)
    h = int(logo.height * w / logo.width)
    logo = logo.resize((w, h), Image.LANCZOS)
    img = Image.new("RGBA", (size, size), BG)
    img.alpha_composite(logo, ((size - w) // 2, (size - h) // 2))
    return img.convert("RGB")  # no transparency: a phone fills it with black otherwise


for name, size, share in (("apple-touch-icon.png", 180, 0.62),
                          ("icon-192.png", 192, 0.62),
                          ("icon-512.png", 512, 0.62),
                          ("icon-maskable-512.png", 512, 0.46)):
    icon(size, share).save(os.path.join(ROOT, name), optimize=True)
    print("wrote", name)
