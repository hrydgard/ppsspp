# Builds the macOS .icns files from the iOS 1024x1024 app icons, laid out on Apple's
# macOS (Big Sur and later) icon grid: an 824x824 rounded square centered on a
# 1024x1024 canvas, with a drop shadow.
#
# Usage (from the repo root, on a Mac): python3 icons/generate_macos_icns.py
# Needs Pillow, and iconutil (part of macOS).

import math
import os
import shutil
import subprocess
import sys
import tempfile

from PIL import Image, ImageDraw, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

ICONS = [
	("ios/assets.xcassets/AppIcon.appiconset/icon_backfill_1024.png", "icons/ppsspp.icns"),
	("ios/assets.xcassets/PPSSPPGold.appiconset/icon_1024x1024@1x_light.png", "icons/ppsspp_gold.icns"),
]

CANVAS = 1024
TILE = 824
# Apple's template uses a corner radius of 185.4 on the 824 tile, with "continuous"
# corners: the curve starts about 1.53 radii from the corner and bends more gradually
# than a circle. Each corner here is a superellipse quadrant over that span, with the
# exponent picked so it crosses the diagonal where the circular corner would.
CORNER_RADIUS = 185.4
CORNER_SPAN = 1.528 * CORNER_RADIUS
SUPERSAMPLE = 4

SHADOW_OFFSET_Y = 10
SHADOW_BLUR = 12
SHADOW_ALPHA = 0.3


def tile_mask(size):
	scale = size * SUPERSAMPLE / TILE
	half = TILE / 2.0
	span = CORNER_SPAN
	diag = half - CORNER_RADIUS * (1.0 - 1.0 / math.sqrt(2.0))
	n = -math.log(2.0) / math.log((diag - (half - span)) / span)
	steps = 512
	points = []
	# Walk the four corners counter-clockwise in a centered coordinate system.
	for sx, sy in ((1, 1), (-1, 1), (-1, -1), (1, -1)):
		for i in range(steps + 1):
			t = 0.5 * math.pi * i / steps
			c = math.cos(t)
			s = math.sin(t)
			x = (half - span) + span * c ** (2.0 / n)
			y = (half - span) + span * s ** (2.0 / n)
			if sx * sy < 0:
				x, y = y, x
			points.append(((half + sx * x) * scale, (half + sy * y) * scale))
	big = size * SUPERSAMPLE
	mask = Image.new("L", (big, big), 0)
	ImageDraw.Draw(mask).polygon(points, fill=255)
	return mask.resize((size, size), Image.LANCZOS)


def make_icon(src_path):
	art = Image.open(src_path).convert("RGBA").resize((TILE, TILE), Image.LANCZOS)
	mask = tile_mask(TILE)
	tile = Image.new("RGBA", (TILE, TILE), (0, 0, 0, 0))
	tile.paste(art, (0, 0), mask)

	offset = (CANVAS - TILE) // 2
	shadow_mask = Image.new("L", (CANVAS, CANVAS), 0)
	shadow_mask.paste(mask.point(lambda a: int(a * SHADOW_ALPHA)), (offset, offset + SHADOW_OFFSET_Y))
	shadow_mask = shadow_mask.filter(ImageFilter.GaussianBlur(SHADOW_BLUR))
	icon = Image.new("RGBA", (CANVAS, CANVAS), (0, 0, 0, 0))
	icon.putalpha(shadow_mask)
	icon.alpha_composite(tile, (offset, offset))
	return icon


def write_icns(icon, out_path):
	tmp = tempfile.mkdtemp()
	try:
		iconset = os.path.join(tmp, "icon.iconset")
		os.makedirs(iconset)
		for size in (16, 32, 128, 256, 512):
			for scale in (1, 2):
				px = size * scale
				name = f"icon_{size}x{size}" + ("@2x" if scale == 2 else "") + ".png"
				icon.resize((px, px), Image.LANCZOS).save(os.path.join(iconset, name))
		subprocess.check_call(["iconutil", "-c", "icns", "-o", out_path, iconset])
	finally:
		shutil.rmtree(tmp)


def main():
	for src, dst in ICONS:
		icon = make_icon(os.path.join(ROOT, src))
		write_icns(icon, os.path.join(ROOT, dst))
		print(f"Wrote {dst}")
	return 0


if __name__ == "__main__":
	sys.exit(main())
