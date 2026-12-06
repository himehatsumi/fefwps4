"""Turns a cover image into the pkg's home-screen art: out/art/icon0.png (512x512 tile) and out/art/pic0.png + pic1.png
(1920x1080 background shown when the app is selected and while it starts). The cover is fitted whole over a blurred, darkened
copy of itself, so a portrait box art is not cropped.

    python host/scripts/make_art.py <cover image> [--wide <16:9 key art>] [--out out/art]

With --wide, pic0/pic1 are that image scaled to fill 1920x1080 (centre-cropped) instead of the cover over a blurred backdrop.

out/art/ is git-ignored and `build_ps4.py pkg` uses it when present (else the placeholder icon in ps4/boot/sce_sys/). The cover
is the user's own copy of the game's art: it never goes into the repo.
"""
import argparse
import os

from PIL import Image, ImageEnhance, ImageFilter

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))


def fill(im, w, h):
    """Scaled to cover w x h, centre-cropped."""
    s = max(w / im.width, h / im.height)
    r = im.resize((max(w, round(im.width * s)), max(h, round(im.height * s))), Image.LANCZOS)
    x, y = (r.width - w) // 2, (r.height - h) // 2
    return r.crop((x, y, x + w, y + h))


def fit(im, w, h):
    s = min(w / im.width, h / im.height)
    r = im.resize((round(im.width * s), round(im.height * s)), Image.LANCZOS)
    return r.filter(ImageFilter.UnsharpMask(radius=2, percent=60, threshold=2)) if s > 1 else r


def compose(cover, w, h, fg_h, x_frac, blur):
    bg = fill(cover, w, h).filter(ImageFilter.GaussianBlur(blur))
    bg = ImageEnhance.Brightness(bg).enhance(0.45)
    fg = fit(cover, w, fg_h)
    x = round((w - fg.width) * x_frac)
    bg.paste(fg, (x, (h - fg.height) // 2))
    return bg


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument('cover')
    ap.add_argument('--wide', help='a 16:9 image for the splash and background')
    ap.add_argument('--out', default=os.path.join(ROOT, 'out', 'art'))
    a = ap.parse_args()
    cover = Image.open(a.cover).convert('RGB')
    os.makedirs(a.out, exist_ok=True)
    compose(cover, 512, 512, 512, 0.5, 18).save(os.path.join(a.out, 'icon0.png'), optimize=True)
    if a.wide:
        wide = filled = fill(Image.open(a.wide).convert('RGB'), 1920, 1080)
        if Image.open(a.wide).width < 1920:
            wide = filled.filter(ImageFilter.UnsharpMask(radius=2, percent=50, threshold=2))
        for n in ('pic0.png', 'pic1.png'):
            wide.save(os.path.join(a.out, n), optimize=True)
    else:
        compose(cover, 1920, 1080, 1080, 0.5, 40).save(os.path.join(a.out, 'pic0.png'), optimize=True)     # launch splash: centred
        compose(cover, 1920, 1080, 1000, 0.82, 40).save(os.path.join(a.out, 'pic1.png'), optimize=True)    # home background: right
    print('wrote icon0.png (512x512), pic0.png and pic1.png (1920x1080) to', a.out)


if __name__ == '__main__':
    main()
