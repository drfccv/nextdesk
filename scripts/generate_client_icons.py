#!/usr/bin/env python3
"""Regenerate client icons from assets/branding/nextdesk-icon.svg.

Install Pillow and Playwright with pip, then run `python -m playwright install
chromium` or pass the path to an existing Chromium browser.
"""

import argparse
from io import BytesIO
from pathlib import Path

from PIL import Image
from playwright.sync_api import sync_playwright

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'assets/branding/nextdesk-icon.svg'
DESKTOP = ROOT / 'apps/desktop/resources'
ANDROID = ROOT / 'apps/android/app/src/main/res/drawable-nodpi'
HARMONY = ROOT / 'apps/harmony'
IOS = ROOT / 'apps/ios/CrossDeskMobile/Assets.xcassets'
LINUX_SIZES = (16, 24, 32, 48, 64, 96, 128, 256, 512)
ICO_SIZES = LINUX_SIZES[:-1]
ICNS_SIZES = (32, 64, 128, 256, 512)


def render(page, svg, size, variant='tile'):
    page.set_viewport_size({'width': size, 'height': size})
    page.set_content('<style>body { margin: 0 } svg { display: block }</style>' + svg)
    icon = page.locator('svg')
    icon.evaluate('''(svg, {size, variant}) => {
        svg.setAttribute('width', size);
        svg.setAttribute('height', size);
        const background = svg.querySelector('#tile-background');
        const rim = svg.querySelector('#tile-rim');
        const mark = svg.querySelector('#mark');
        if (variant !== 'tile') {
            background.setAttribute('x', 0);
            background.setAttribute('y', 0);
            background.setAttribute('width', 512);
            background.setAttribute('height', 512);
            background.removeAttribute('rx');
            background.removeAttribute('stroke');
            rim.remove();
        }
        if (variant === 'android-background' || variant === 'harmony-background') mark.remove();
        if (variant === 'harmony-foreground') background.remove();
        if (variant === 'android-foreground') {
            background.remove();
            // Keep the fold inside the central 66 dp of a 108 dp adaptive layer.
            mark.setAttribute('transform', 'translate(256 256) scale(.82) translate(-256 -256)');
        }
    }''', {'size': size, 'variant': variant})
    with Image.open(BytesIO(icon.screenshot(omit_background=True))) as image:
        return image.convert('RGBA')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--chromium-executable', type=Path)
    args = parser.parse_args()

    svg = SOURCE.read_text(encoding='utf-8')
    with sync_playwright() as playwright:
        with playwright.chromium.launch(executable_path=args.chromium_executable) as browser:
            page = browser.new_page()
            tiles = {size: render(page, svg, size) for size in (*LINUX_SIZES, 1024)}
            full_bleed = render(page, svg, 1024, 'full-bleed').convert('RGB')
            mobile_brand = render(page, svg, 256, 'full-bleed').convert('RGB')
            harmony_background = render(page, svg, 1024, 'harmony-background').convert('RGB')
            harmony_foreground = render(page, svg, 1024, 'harmony-foreground')
            android_background = render(page, svg, 432, 'android-background').convert('RGB')
            android_foreground = render(page, svg, 432, 'android-foreground')

    for size in LINUX_SIZES:
        tiles[size].save(DESKTOP / f'linux/crossdesk_{size}x{size}.png', optimize=True)
    tiles[256].save(DESKTOP / 'windows/crossdesk.ico',
                    sizes=[(size, size) for size in ICO_SIZES],
                    append_images=[tiles[size] for size in ICO_SIZES[:-1]])
    tiles[1024].save(DESKTOP / 'macos/crossdesk.icns',
                     append_images=[tiles[size] for size in ICNS_SIZES])
    harmony_media = HARMONY / 'AppScope/resources/base/media'
    full_bleed.save(harmony_media / 'app_icon.png', optimize=True)
    harmony_background.save(harmony_media / 'app_icon_background.png', optimize=True)
    harmony_foreground.save(harmony_media / 'app_icon_foreground.png', optimize=True)
    mobile_brand.save(HARMONY / 'entry/src/main/resources/base/media/mobile_brand.png', optimize=True)
    mobile_brand.save(ANDROID / 'mobile_brand.png', optimize=True)
    android_background.save(ANDROID / 'launcher_background.png', optimize=True)
    android_foreground.save(ANDROID / 'launcher_foreground.png', optimize=True)
    full_bleed.save(IOS / 'AppIcon.appiconset/CrossDeskAppIcon-1024.png', optimize=True)
    mobile_brand.save(IOS / 'MobileBrand.imageset/mobile_brand.png', optimize=True)
    tiles[128].save(ROOT / 'apps/mcp/ui/assets/crossdesk.png', optimize=True)


if __name__ == '__main__':
    main()
