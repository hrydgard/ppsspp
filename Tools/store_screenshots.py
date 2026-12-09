#!/usr/bin/env python3
"""Takes the app store screenshots of PPSSPP's UI, using the Windows build.

Each screenshot is a separate run of the app, in a window whose contents have the pixel size and
density of the device, showing the phone and tablet UI (the TV UI on the TV):

    python Tools/store_screenshots.py --memstick D:/DemoMemstick --version v1.21 --edition both --start-screen main,gamesettings --out screenshots

The screenshots go in OUT/EDITION/STORE/DEVICE-ORIENTATION-SCREEN.png.

With --game, it takes screenshots of a game instead (add --start-screen to take UI screens too):
the game is booted, its newest savestate loaded, and the screenshot taken with the touch controls
showing (not on the TV and Chromebook) ('ingame'), and over the pause screen ('pause'):

    python Tools/store_screenshots.py --memstick D:/DemoMemstick --game D:/DemoMemstick/PSP/GAME/Demo.iso --out screenshots

Those go in OUT/EDITION/STORE/DEVICE-ORIENTATION-GAME-ingame.png and -pause.png, where GAME is the
game file's name without its extension.

The memstick directory is the one holding PSP/GAME and PSP/SYSTEM, so its ppsspp.ini decides the
settings and the recent games shown. Window size and scale from this script are not saved to it.

Use --list to see the devices, and --device / --orientation to take only some of them.
"""

import argparse
import os
import platform
import struct
import subprocess
import sys

REPO_ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))

# Sizes are portrait, in pixels. density is in Android terms (160 = 1 dp per pixel), and PPSSPP
# lays its UI out at 240 / density dp per pixel on both Android and iOS. For iOS that makes density
# 150 times the screen's scale on a phone and 200 times it on an iPad (see ios/ViewController.mm).
#
# App Store sizes are fixed per display, from Apple's "Screenshot specifications" page.
# Google Play takes anything from 1080 to 7680 pixels at 16:9 or 9:16 for tablets, and up to 2:1
# for phones, so the Android sizes here are typical devices rather than requirements. The open
# foldable goes in the phone or tablet slot.
#
# The insets are the safe insets the app ends up with, as (left, top, right, bottom) in pixels,
# for portrait and for landscape. On iOS that is what updateSafeInsets in ios/ViewController.mm
# makes of the system's: only the larger of the side pair and the top/bottom pair is kept, and
# screens bigger than an iPhone's get 38 points on each side in landscape for the rounded corners.
#   6.3" and 6.9" iPhones: 62 points of Dynamic Island and 34 of home indicator, at 3 pixels per point.
#   iPhone Duo folded: the sensor bar is an 84 point inset down the right edge in portrait, which
#     is larger than the 34 points of home indicator, so that is the only one kept.
#   iPhone Duo open: 82 points at the top and 34 at the bottom in portrait.
#   iPad: 20 points of home indicator, at 2 pixels per point.
# The iPhone Duo's are what developers have reported from devices, not from Apple, and its
# landscape ones beyond the corners are not known. The Android ones are estimates of a camera
# cutout.
NO_INSETS = (0, 0, 0, 0)
DEVICES = [
	# name, store, width, height, density, portrait insets, landscape insets
	('phone', 'android', 1080, 1920, 420, (0, 110, 0, 0), NO_INSETS),
	('fold-open', 'android', 2076, 2152, 390, (0, 100, 0, 0), NO_INSETS),
	('tablet-7', 'android', 1080, 1920, 320, NO_INSETS, NO_INSETS),
	('tablet-10', 'android', 1440, 2560, 320, NO_INSETS, NO_INSETS),
	# "iPhone with Dynamic Island (medium display)", the iPhone size App Store Connect requires.
	('iphone-6.3', 'ios', 1206, 2622, 450, (0, 186, 0, 102), (186, 0, 186, 0)),
	# "iPhone with Dynamic Island (large display)", optional (in the Media Manager).
	('iphone-6.9', 'ios', 1320, 2868, 450, (0, 186, 0, 102), (186, 0, 186, 0)),
	('iphone-duo-folded', 'ios', 1398, 2034, 450, (0, 0, 252, 0), NO_INSETS),
	('iphone-duo-open', 'ios', 2007, 2853, 450, (0, 246, 0, 102), (114, 0, 114, 0)),
	('ipad-13', 'ios', 2064, 2752, 400, (0, 0, 0, 40), (76, 0, 76, 40)),
	# Android TV runs 1080p at xhdpi. ChromeOS gives Android apps a density from its display zoom;
	# 240 is a 1080p laptop at 150%, an estimate.
	('tv', 'android', 1080, 1920, 320, NO_INSETS, NO_INSETS),
	('chromebook', 'android', 1080, 1920, 240, NO_INSETS, NO_INSETS),
]

# The UI the app shows (--mobile-ui or --tv-ui). Android apps on a Chromebook get the mobile one.
TV_DEVICES = {'tv'}
# Played with a controller or keyboard, so the game screenshots have no touch controls.
NO_TOUCH_DEVICES = {'tv', 'chromebook'}

ORIENTATIONS = ('portrait', 'landscape')

# Not taken: the open Android foldable is nearly square, so its two orientations look alike, and
# TVs and Chromebooks are landscape only.
SKIPPED = {('fold-open', 'portrait'), ('tv', 'portrait'), ('chromebook', 'portrait')}

# Without --start-screen, only the main screen is taken. 'main' also names it in --start-screen.
MAIN_SCREEN = 'main'

EDITIONS = ('normal', 'gold')

# Screenshots of a game: in the game, and over its pause screen.
GAME_SCREENS = ('ingame', 'pause')


def default_exe():
	arch = 'ARM64' if platform.machine().upper() in ('ARM64', 'AARCH64') else '64'
	return os.path.join(REPO_ROOT, 'PPSSPPWindows%s.exe' % arch)


def png_size(path):
	with open(path, 'rb') as f:
		header = f.read(24)
	if len(header) < 24 or header[:8] != b'\x89PNG\r\n\x1a\n':
		return None
	return struct.unpack('>II', header[16:24])


def take(args, edition, store, device, orientation, width, height, density, insets, screen, game=None):
	out_dir = os.path.join(os.path.abspath(args.out), edition, store)
	os.makedirs(out_dir, exist_ok=True)
	if game:
		game_name = os.path.splitext(os.path.basename(game))[0]
		out_path = os.path.join(out_dir, '%s-%s-%s-%s.png' % (device, orientation, game_name, screen))
	else:
		out_path = os.path.join(out_dir, '%s-%s-%s.png' % (device, orientation, screen))
	if os.path.exists(out_path):
		os.remove(out_path)
	delay = args.delay

	cmd = [
		args.exe,
		'--windowed',
		'--tv-ui' if device in TV_DEVICES else '--mobile-ui',
		'--skip-logo',
		'--xres=%d' % width,
		'--yres=%d' % height,
		'--dpi=%s' % (density / 240.0),
		'--screenshot-save=%s' % out_path,
		# Leave the memstick's config as it was, whatever the run changes.
		'--no-save-config',
	]
	if game:
		# The delays count from when the savestate has loaded.
		# The default layout is fitted to the screen, so a layout saved by an earlier run doesn't carry over.
		cmd += ['--load-newest-state', '--no-recent', '--default-touch-layout', '--disable-config-bool=ShowDeveloperMenu']
		if device in NO_TOUCH_DEVICES:
			cmd.append('--disable-config-bool=ShowTouchControls')
		else:
			cmd.append('--enable-config-bool=ShowTouchControls')
		if screen == 'pause':
			cmd.append('--pause-screen-after=%s' % args.game_delay)
			delay += args.game_delay
		else:
			cmd.append('--screenshot-delay=%s' % args.game_delay)
			delay = args.game_delay
	if not game or screen == 'pause':
		cmd.append('--screenshot-delay=%s' % args.delay)
	if insets != NO_INSETS and not args.no_insets:
		cmd.append('--safe-insets=%d,%d,%d,%d' % insets)
	if store == 'ios':
		# The App Store build has no Exit button.
		cmd.append('--no-exit-button')
	if args.memstick:
		cmd.append('--memstick=%s' % os.path.abspath(args.memstick))
	if args.version:
		cmd.append('--version-override=%s' % args.version)
	if game:
		cmd.append(os.path.abspath(game))
	elif screen != MAIN_SCREEN:
		cmd.append('--start-screen=%s' % screen)

	try:
		env = dict(os.environ)
		env.pop('PPSSPP_BUILD', None)
		if edition == 'gold':
			env['PPSSPP_BUILD'] = 'GOLD'
		subprocess.run(cmd, env=env, timeout=delay + args.timeout)
	except subprocess.TimeoutExpired:
		# subprocess.run has killed it.
		return 'timed out'

	if not os.path.exists(out_path):
		return 'no screenshot was written'
	size = png_size(out_path)
	if size != (width, height):
		return 'the screenshot is %s, not %dx%d' % ('%dx%d' % size if size else 'not a PNG', width, height)
	print('%s  %dx%d' % (out_path, width, height))
	return None


def main():
	parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
	parser.add_argument('--exe', default=default_exe(), help='the PPSSPP Windows executable (default: %(default)s)')
	parser.add_argument('--memstick', help='memory stick directory to run with (default: the app\'s own)')
	parser.add_argument('--version', help='version to show on the main screen instead of the build\'s own, like v1.21')
	parser.add_argument('--out', default='store_screenshots', help='output directory (default: %(default)s)')
	parser.add_argument('--device', action='append', help='only this device (may be repeated)')
	parser.add_argument('--store', choices=('android', 'ios'), help='only this store\'s devices')
	parser.add_argument('--orientation', choices=ORIENTATIONS, help='only this orientation')
	parser.add_argument('--edition', choices=EDITIONS + ('both',), default='normal',
		help='take the screenshots of PPSSPP, of PPSSPP Gold (with PPSSPP_BUILD=GOLD), or of both, each in its own folder (default: %(default)s)')
	parser.add_argument('--start-screen', action='append',
		help='screens to take, named as the app\'s --start-screen takes them (like gamesettings), and main for the main screen; '
		'repeat it or separate them with commas (default: main)')
	parser.add_argument('--game', action='append',
		help='take screenshots of this game (ISO, PBP or anything else PPSSPP boots), from its newest savestate; may be repeated')
	parser.add_argument('--game-screen', choices=GAME_SCREENS, action='append',
		help='only this game screenshot: ingame, or pause for the pause screen (default: both)')
	parser.add_argument('--game-delay', type=float, default=1.0,
		help='seconds to run the game after its savestate has loaded, before the screenshot or the pause screen (default: %(default)s)')
	parser.add_argument('--density', type=float, help='use this density (Android terms, higher makes the UI larger) instead of each device\'s own, to try one out')
	parser.add_argument('--no-insets', action='store_true', help='don\'t apply the devices\' safe insets')
	parser.add_argument('--delay', type=float, default=0.5, help='seconds to let the UI load before the screenshot, or the pause screen open (default: %(default)s)')
	parser.add_argument('--timeout', type=float, default=60.0, help='seconds to wait for the app beyond the delay (default: %(default)s)')
	parser.add_argument('--list', action='store_true', help='list the devices and exit')
	args = parser.parse_args()

	if args.list:
		for name, store, width, height, density, portrait_insets, landscape_insets in DEVICES:
			scale = 240.0 / (args.density or density)
			print('%-8s %-18s %dx%d px, density %d, %dx%d dp, insets in px (left, top, right, bottom): portrait %s, landscape %s' % (
				store, name, width, height, args.density or density, round(width * scale), round(height * scale), portrait_insets, landscape_insets))
		return 0

	names = [device[0] for device in DEVICES]
	for name in args.device or []:
		if name not in names:
			parser.error('unknown device %s (--list shows them)' % name)
	args.exe = os.path.abspath(args.exe)
	if not os.path.isfile(args.exe):
		parser.error('%s does not exist, build it or pass --exe' % args.exe)
	if args.memstick and not os.path.isdir(args.memstick):
		parser.error('%s is not a directory' % args.memstick)
	for game in args.game or []:
		if not os.path.exists(game):
			parser.error('%s does not exist' % game)

	editions = EDITIONS if args.edition == 'both' else (args.edition,)
	# (screen, game) pairs, game None for the UI screens.
	screens = []
	ui_screens = args.start_screen or ([] if args.game else [MAIN_SCREEN])
	for value in ui_screens:
		for screen in value.split(','):
			screen = screen.strip()
			if screen and (screen, None) not in screens:
				screens.append((screen, None))
	for game in args.game or []:
		for screen in args.game_screen or GAME_SCREENS:
			if (screen, game) not in screens:
				screens.append((screen, game))

	failures = []
	# One at a time: each run is a full instance of the app on the same memory stick.
	for edition in editions:
		for name, store, width, height, density, portrait_insets, landscape_insets in DEVICES:
			if args.device and name not in args.device:
				continue
			if args.store and store != args.store:
				continue
			for orientation in ORIENTATIONS:
				if args.orientation and orientation != args.orientation:
					continue
				if (name, orientation) in SKIPPED:
					continue
				w, h = (width, height) if orientation == 'portrait' else (height, width)
				insets = portrait_insets if orientation == 'portrait' else landscape_insets
				for screen, game in screens:
					error = take(args, edition, store, name, orientation, w, h, args.density or density, insets, screen, game)
					if error:
						what = '%s %s' % (os.path.basename(game), screen) if game else screen
						failures.append('%s %s %s %s: %s' % (edition, name, orientation, what, error))
						print('FAILED %s' % failures[-1], file=sys.stderr)

	if failures:
		print('%d screenshots failed' % len(failures), file=sys.stderr)
		return 1
	return 0


if __name__ == '__main__':
	sys.exit(main())
