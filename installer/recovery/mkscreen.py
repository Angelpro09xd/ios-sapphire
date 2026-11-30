#!/usr/bin/env python3
"""mkscreen.py LOGO OUTDIR: the recovery screen's background (bg.raw) and font (font.bin) for sapphire-screen.

bg.raw: "SPHS", width, height (u32 LE), then XRGB pixels (1080x2400, the phone's panel): the gradient of the
Windows app, the Android-Apple logo, credits, and "Completa los pasos en el PC". The bottom sixth is left for
the status line the PC sends. font.bin: "SPHF", height, then for code points 32..255: advance, width, x offset
(u8, u8, s8) and width*height alpha bytes.
"""
import struct, sys
from PIL import Image, ImageDraw, ImageFont, ImageFilter

W, H = 1080, 2400
SANS = '/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf'
BOLD = '/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf'


def lerp(a, b, t):
    return tuple(int(a[i] + (b[i] - a[i]) * t) for i in range(3))


def background(logo_path, lang):
    top, bottom = (18, 22, 48), (48, 20, 64)
    im = Image.new('RGB', (W, H))
    px = ImageDraw.Draw(im)
    for y in range(H):
        px.line([(0, y), (W, y)], fill=lerp(top, bottom, y / H))
    # two soft glows, as in the app
    glow = Image.new('RGB', (W, H), (0, 0, 0))
    g = ImageDraw.Draw(glow)
    g.ellipse([-300, -400, 800, 900], fill=(10, 80, 160))
    g.ellipse([500, 1500, 1500, 2700], fill=(30, 120, 70))
    glow = glow.filter(ImageFilter.GaussianBlur(220))
    im = Image.eval(Image.merge('RGB', [Image.eval(c, lambda v: v) for c in im.split()]), lambda v: v)
    im = Image.blend(im, Image.composite(glow, im, glow.convert('L')), 0.55)

    d = ImageDraw.Draw(im)
    # the logo on a rounded glass tile
    logo = Image.open(logo_path).convert('RGB').resize((420, 420), Image.LANCZOS)
    mask = Image.new('L', (420, 420), 0)
    ImageDraw.Draw(mask).rounded_rectangle([0, 0, 419, 419], 96, fill=255)
    lx, ly = (W - 420) // 2, 330
    d.rounded_rectangle([lx - 18, ly - 18, lx + 438, ly + 438], 110, fill=None, outline=(255, 255, 255), width=2)
    im.paste(logo, (lx, ly), mask)

    def center(text, y, font, fill):
        w = d.textlength(text, font=font)
        d.text(((W - w) / 2, y), text, font=font, fill=fill)

    t = TEXT[lang]
    center('Sapphire', 830, ImageFont.truetype(BOLD, 110), (245, 246, 252))
    center(t['sub'], 975, ImageFont.truetype(SANS, 44), (170, 176, 200))

    # the instruction, on a glass card
    d.rounded_rectangle([90, 1130, W - 90, 1420], 48, fill=(60, 64, 98), outline=(110, 116, 150), width=2)
    center(t['steps'], 1192, ImageFont.truetype(BOLD, 52), (255, 255, 255))
    center(t['cable'], 1290, ImageFont.truetype(SANS, 44), (255, 186, 64))

    small = ImageFont.truetype(SANS, 34)
    y = 1530
    center(t['credits'], y, ImageFont.truetype(BOLD, 40), (220, 224, 240))
    y += 70
    for line in t['lines']:
        center(line, y, small, (170, 176, 200))
        y += 56
    return im


TEXT = {
    'es': {'sub': 'iOS y Android en tu Redmi Note 13', 'steps': 'Completa los pasos en el PC',
           'cable': 'No desconectes el cable USB', 'credits': 'Créditos',
           'lines': ('Sapphire: Angelpro09xd y colaboradores', 'Kernel XNU de Apple (código abierto)',
                     'OrangeFox Recovery · Magisk · apfs-fuse', 'hfsprogs · Procursus · ElleKit · Sileo',
                     'Sapphire no está afiliado a Apple ni a Xiaomi')},
    'en': {'sub': 'iOS and Android on your Redmi Note 13', 'steps': 'Complete the steps on the PC',
           'cable': 'Do not unplug the USB cable', 'credits': 'Credits',
           'lines': ('Sapphire: Angelpro09xd and contributors', "Apple's XNU kernel (open source)",
                     'OrangeFox Recovery · Magisk · apfs-fuse', 'hfsprogs · Procursus · ElleKit · Sileo',
                     'Sapphire is not affiliated with Apple or Xiaomi')},
}


def font(path, size):
    f = ImageFont.truetype(path, size)
    asc, desc = f.getmetrics()
    h = asc + desc
    out = bytearray(b'SPHF' + struct.pack('<I', h))
    for c in range(32, 256):
        ch = chr(c) if c >= 0xa0 or c < 0x7f else ' '
        x0, y0, x1, y1 = f.getbbox(ch)
        adv = int(round(f.getlength(ch)))
        w = max(1, min(255, x1 - min(x0, 0)))
        xoff = min(x0, 0)
        img = Image.new('L', (w, h), 0)
        ImageDraw.Draw(img).text((-xoff, 0), ch, font=f, fill=255)
        out += struct.pack('<BBb', min(adv, 255), w, xoff)
        out += img.tobytes()
    return bytes(out)


def main():
    logo, out = sys.argv[1], sys.argv[2]
    for lang in TEXT:
        im = background(logo, lang)
        im.save(out + '/preview-%s.png' % lang)
        raw = bytearray(b'SPHS' + struct.pack('<II', W, H))
        r, g, b = im.split()
        xrgb = Image.merge('RGBA', (b, g, r, Image.new('L', (W, H), 0)))   # little-endian XRGB8888: B G R X
        raw += xrgb.tobytes()
        open(out + '/bg-%s.raw' % lang, 'wb').write(raw)
    open(out + '/font.bin', 'wb').write(font(SANS, 48))
    print('bg-es.raw bg-en.raw font.bin ok')


if __name__ == '__main__':
    main()
