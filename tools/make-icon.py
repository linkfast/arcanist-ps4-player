# Writes sce_sys/icon0.png: the PS4 home-screen icon (512x512 RGB), a placeholder until there is real artwork: the
# Vita player's glowing ring on night blue. Needs Pillow (in the arcanist-ps4-dev image).
#   python3 tools/make-icon.py
import math
import os

from PIL import Image

SIZE = 512
OUT = os.path.join(os.path.dirname(__file__), "..", "sce_sys", "icon0.png")


def color(x, y):
    cx = cy = (SIZE - 1) / 2
    r = math.hypot(x - cx, y - cy) / (SIZE / 2)
    ring = math.exp(-((r - 0.62) / 0.09) ** 2)
    core = math.exp(-(r / 0.22) ** 2) * 0.6
    base = (12, 14, 34)
    glow = (120, 90, 255)
    hot = (90, 220, 255)
    return tuple(max(0, min(255, int(base[i] + glow[i] * ring + hot[i] * core))) for i in range(3))


img = Image.new("RGB", (SIZE, SIZE))
img.putdata([color(x, y) for y in range(SIZE) for x in range(SIZE)])
img.save(OUT)
print("wrote", OUT)
