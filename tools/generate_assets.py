#!/usr/bin/env python3
"""
Generate all PS1 assets and M15 Game Stick thumbnail for Super Strike 27.
Outputs:
  - assets/title.tim       (320x240, 8-bit CLUT, packed for VRAM (320,0) + CLUT (320,240))
  - assets/stadium.tim     (256x256, 8-bit CLUT, packed for VRAM (512,0) + CLUT (512,256))
  - assets/sfx_*.vag       (PS1 SPU ADPCM mono samples)
  - dist/SuperStrike27.png (480x360 crisp thumbnail for M15 Mini menu)
"""
import math
import os
import random
import struct
from pathlib import Path
from PIL import Image, ImageDraw, ImageFont, ImageEnhance, ImageFilter

ROOT = Path(__file__).resolve().parent.parent
ASSETS = ROOT / "assets"
DIST = ROOT / "dist"
COVER_SRC = Path(
    "/home/antigravity/.gemini/jetski/brain/v1/default/jetski_remote_agents_3p_devbox/"
    "91c102ec-bd5e-41e2-994f-2c9123193883/super_strike_cover_1798802888873.jpg"
)


def rgb_to_ps1(r: int, g: int, b: int, stp: int = 0) -> int:
    """Convert 8-bit RGB to PS1 15-bit BGR555 + semi-transparency bit."""
    r5 = min(31, max(0, (r + 4) >> 3))
    g5 = min(31, max(0, (g + 4) >> 3))
    b5 = min(31, max(0, (b + 4) >> 3))
    return (stp << 15) | (b5 << 10) | (g5 << 5) | r5


def write_tim_8bpp(path: Path, img: Image.Image, img_x: int, img_y: int, clut_x: int, clut_y: int,
                   transparent_idx0: bool = False):
    """Quantize PIL RGB image to 256 colors and emit a standard PS1 8bpp .TIM file."""
    q = img.convert("RGB").quantize(colors=255 if transparent_idx0 else 256,
                                    method=Image.Quantize.MEDIANCUT,
                                    dither=Image.Dither.FLOYDSTEINBERG)
    pal_raw = q.getpalette() or []
    pixels = list(q.getdata())
    w, h = img.size
    assert w % 2 == 0, "Width must be even for 8bpp VRAM packing"

    clut = [0] * 256
    offset = 1 if transparent_idx0 else 0
    for i in range(255 if transparent_idx0 else 256):
        r = pal_raw[i * 3 + 0] if i * 3 + 2 < len(pal_raw) else 0
        g = pal_raw[i * 3 + 1] if i * 3 + 2 < len(pal_raw) else 0
        b = pal_raw[i * 3 + 2] if i * 3 + 2 < len(pal_raw) else 0
        val = rgb_to_ps1(r, g, b, 0)
        if val == 0 and not transparent_idx0:
            # Avoid accidental pure-black transparency in non-transparent textures
            val = 0x0421
        clut[i + offset] = val

    if transparent_idx0:
        clut[0] = 0x0000
        pixels = [p + 1 for p in pixels]

    # Header: ID=0x10, Flags=0x09 (8-bit + CLUT present)
    out = bytearray()
    out += struct.pack("<II", 0x10, 0x09)
    # CLUT block
    clut_bytes = struct.pack("<256H", *clut)
    out += struct.pack("<IHHHH", 12 + len(clut_bytes), clut_x, clut_y, 256, 1)
    out += clut_bytes
    # Image block (width in 16-bit VRAM halfwords = w // 2)
    pix_bytes = bytes(pixels)
    out += struct.pack("<IHHHH", 12 + len(pix_bytes), img_x, img_y, w // 2, h)
    out += pix_bytes
    path.write_bytes(out)
    print(f"Wrote {path.name}: {w}x{h} 8bpp TIM, {len(out)} bytes")


def load_font(size: int):
    for p in [
        "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf",
        "/usr/share/fonts/truetype/liberation/LiberationSans-Bold.ttf",
    ]:
        if os.path.exists(p):
            return ImageFont.truetype(p, size)
    return ImageFont.load_default()


def build_title_and_thumbnail():
    base = Image.open(COVER_SRC).convert("RGB")
    base = ImageEnhance.Contrast(base).enhance(1.08)
    base = ImageEnhance.Color(base).enhance(1.12)

    # 1. M15 Game Stick thumbnail (480x360) with bold arcade title overlay
    thumb = base.resize((480, 360), Image.Resampling.LANCZOS)
    draw = ImageDraw.Draw(thumb, "RGBA")
    # Dark top/bottom scrim for readability
    for y in range(0, 92):
        alpha = int(175 * (1.0 - y / 92.0))
        draw.line([(0, y), (480, y)], fill=(6, 12, 32, alpha))
    for y in range(290, 360):
        alpha = int(195 * ((y - 290) / 70.0))
        draw.line([(0, y), (480, y)], fill=(6, 12, 32, alpha))

    f_big = load_font(44)
    f_sub = load_font(15)
    title = "SUPER STRIKE 27"
    bbox = draw.textbbox((0, 0), title, font=f_big)
    tw = bbox[2] - bbox[0]
    tx = (480 - tw) // 2
    draw.text((tx + 3, 22), title, font=f_big, fill=(0, 0, 0, 220))
    draw.text((tx, 19), title, font=f_big, fill=(255, 222, 65, 255))

    sub = "PS1 3D FOOTBALL  •  10 TEAMS  •  1P / 2P CUP"
    sb = draw.textbbox((0, 0), sub, font=f_sub)
    sw = sb[2] - sb[0]
    sx = (480 - sw) // 2
    draw.text((sx + 1, 321), sub, font=f_sub, fill=(0, 0, 0, 220))
    draw.text((sx, 320), sub, font=f_sub, fill=(230, 248, 255, 255))

    # Crisp gold frame border
    draw.rectangle([(2, 2), (477, 357)], outline=(255, 208, 48, 210), width=3)
    thumb_path = DIST / "SuperStrike27.png"
    thumb.save(thumb_path, optimize=True)
    print(f"Wrote {thumb_path.name}: 480x360 PNG, {thumb_path.stat().st_size} bytes")

    # 2. PS1 Title background (320x240, darkened slightly at bottom for menu cards)
    timg = base.resize((320, 240), Image.Resampling.LANCZOS)
    td = ImageDraw.Draw(timg, "RGBA")
    for y in range(118, 240):
        a = int(165 * ((y - 118) / 122.0))
        td.line([(0, y), (320, y)], fill=(4, 10, 28, a))
    for y in range(0, 62):
        a = int(130 * (1.0 - y / 62.0))
        td.line([(0, y), (320, y)], fill=(4, 10, 28, a))
    write_tim_8bpp(ASSETS / "title.tim", timg, img_x=320, img_y=0, clut_x=320, clut_y=240)


def build_stadium_atlas():
    """
    256x256 texture atlas placed at VRAM (512, 0), CLUT (512, 256).
    Layout:
      (0,0)-(63,63)     : Light emerald grass tile with crisp micro-blade grain
      (64,0)-(127,63)   : Dark emerald grass tile (mowed stripe contrast!)
      (128,0)-(255,63)  : Animated cheering crowd stand tile
      (0,64)-(127,95)   : Adboard strip A: "SUPER STRIKE 27  ★  PS1"
      (128,64)-(255,95) : Adboard strip B: "SAIGON ARENA  •  M15 CUP"
      (0,96)-(63,159)   : Goal net mesh tile (high contrast white/grey weave)
      (64,96)-(127,159) : Concrete / track border apron tile
      (128,96)-(191,159): Stadium roof / fascia metal panel
      (192,96)-(255,159): Crowd stand upper tier (darker blue seats + fans)
    """
    rng = random.Random(2027)
    atlas = Image.new("RGB", (256, 256), (18, 28, 52))
    dr = ImageDraw.Draw(atlas)

    # Light grass stripe (0,0)-(63,63)
    for y in range(64):
        for x in range(64):
            n = rng.randint(-10, 10)
            streak = 4 if ((x + y) % 9 == 0) else 0
            r = max(0, min(255, 42 + n + streak))
            g = max(0, min(255, 148 + n + streak))
            b = max(0, min(255, 48 + n // 2))
            atlas.putpixel((x, y), (r, g, b))

    # Dark grass stripe (64,0)-(127,63)
    for y in range(64):
        for x in range(64, 128):
            n = rng.randint(-9, 9)
            streak = 3 if ((x - y) % 11 == 0) else 0
            r = max(0, min(255, 28 + n + streak))
            g = max(0, min(255, 118 + n + streak))
            b = max(0, min(255, 36 + n // 2))
            atlas.putpixel((x, y), (r, g, b))

    # Crowd tile lower tier (128,0)-(255,63)
    dr.rectangle([(128, 0), (255, 63)], fill=(18, 24, 46))
    crowd_colors = [
        (225, 60, 60), (245, 225, 70), (65, 140, 240), (245, 245, 245),
        (40, 200, 140), (240, 130, 50), (190, 90, 230), (50, 75, 140),
    ]
    for row in range(0, 64, 6):
        # Row divider shadow
        dr.line([(128, row), (255, row)], fill=(10, 14, 28))
        for col in range(128, 256, 5):
            if rng.random() < 0.90:
                c = rng.choice(crowd_colors)
                # Shirt
                dr.rectangle([(col, row + 2), (col + 3, row + 5)], fill=c)
                # Head
                skin = rng.choice([(235, 195, 155), (210, 165, 125), (150, 108, 78)])
                dr.rectangle([(col + 1, row + 1), (col + 2, row + 2)], fill=skin)
            else:
                dr.rectangle([(col, row + 2), (col + 3, row + 5)], fill=(25, 38, 74))

    # Upper darker crowd tier (192,96)-(255,159)
    dr.rectangle([(192, 96), (255, 159)], fill=(12, 18, 36))
    for row in range(96, 160, 6):
        dr.line([(192, row), (255, row)], fill=(8, 12, 24))
        for col in range(192, 256, 5):
            if rng.random() < 0.72:
                c = tuple(int(v * 0.68) for v in rng.choice(crowd_colors))
                dr.rectangle([(col, row + 2), (col + 3, row + 5)], fill=c)

    # Adboard A (0,64)-(127,95)
    f_ad = load_font(12)
    dr.rectangle([(0, 64), (127, 95)], fill=(14, 28, 86))
    dr.rectangle([(0, 64), (127, 67)], fill=(255, 212, 48))
    dr.rectangle([(0, 92), (127, 95)], fill=(0, 210, 255))
    dr.text((6, 72), "SUPER STRIKE 27", font=f_ad, fill=(255, 245, 190))

    # Adboard B (128,64)-(255,95)
    dr.rectangle([(128, 64), (255, 95)], fill=(145, 16, 36))
    dr.rectangle([(128, 64), (255, 67)], fill=(255, 255, 255))
    dr.rectangle([(128, 92), (255, 95)], fill=(255, 212, 48))
    dr.text((135, 72), "SAIGON ARENA", font=f_ad, fill=(255, 255, 255))

    # Goal net weave (0,96)-(63,159)
    dr.rectangle([(0, 96), (63, 159)], fill=(38, 68, 52))
    for i in range(0, 64, 6):
        dr.line([(i, 96), (i, 159)], fill=(225, 238, 245), width=1)
        dr.line([(0, 96 + i), (63, 96 + i)], fill=(215, 230, 238), width=1)

    # Apron/running track border (64,96)-(127,159)
    for y in range(96, 160):
        for x in range(64, 128):
            n = rng.randint(-6, 6)
            atlas.putpixel((x, y), (max(0, 32 + n), max(0, 56 + n), max(0, 108 + n)))
    dr.line([(64, 126), (127, 126)], fill=(65, 105, 175), width=2)

    # Stadium metal roof fascia (128,96)-(191,159)
    for y in range(96, 160):
        t = (y - 96) / 63.0
        c = (int(28 + 38 * t), int(38 + 46 * t), int(68 + 60 * t))
        dr.line([(128, y), (191, y)], fill=c)
    for x in range(128, 192, 16):
        dr.line([(x, 96), (x, 159)], fill=(20, 26, 48), width=2)

    # Bottom banner stripe preview/extra pattern (0,160)-(255,191): Vietnam/World flag banner
    flags = [
        (218, 37, 29), (255, 215, 0), (30, 90, 210), (255, 255, 255),
        (24, 150, 75), (90, 195, 245), (20, 30, 90), (235, 60, 60),
    ]
    for i, fc in enumerate(flags):
        dr.rectangle([(i * 32, 160), (i * 32 + 31, 191)], fill=fc)
        dr.rectangle([(i * 32, 160), (i * 32 + 31, 191)], outline=(240, 240, 240), width=1)

    write_tim_8bpp(ASSETS / "stadium.tim", atlas, img_x=512, img_y=0, clut_x=512, clut_y=256)


# ---- PS1 SPU ADPCM (.VAG) encoder ----
ADPCM_FILTERS = [
    (0.0, 0.0),
    (60.0 / 64.0, 0.0),
    (115.0 / 64.0, -52.0 / 64.0),
    (98.0 / 64.0, -55.0 / 64.0),
    (122.0 / 64.0, -60.0 / 64.0),
]


def encode_vag(samples_f, sample_rate: int, name: str, path: Path):
    """Encode float samples (-1..1) into a standard PS1 mono .VAG file."""
    # Pad to multiple of 28 samples
    pcm = [max(-32767, min(32767, int(s * 28000.0))) for s in samples_f]
    while len(pcm) % 28 != 0:
        pcm.append(0)
    # Add one trailing silent block with end flag
    pcm.extend([0] * 28)

    s_1, s_2 = 0.0, 0.0
    blocks = bytearray()
    n_blocks = len(pcm) // 28
    for bi in range(n_blocks):
        chunk = pcm[bi * 28:(bi + 1) * 28]
        best_err = 1e30
        best_f = 0
        best_shift = 0
        best_q = None
        best_s1, best_s2 = s_1, s_2

        for fi, (c0, c1) in enumerate(ADPCM_FILTERS):
            # Predict residual max to choose shift
            t1, t2 = s_1, s_2
            max_res = 0.0
            for x in chunk:
                pred = t1 * c0 + t2 * c1
                res = abs(x - pred)
                if res > max_res:
                    max_res = res
                t2, t1 = t1, float(x)
            shift = 12
            while shift > 0 and max_res < (1 << (15 - shift - 1)):
                # Test quantization safely
                break
            # Try a few shifts around estimate
            est_shift = 0
            for sh in range(12, -1, -1):
                if max_res <= (7.5 * (1 << (12 - sh))):
                    est_shift = sh
                    break
            for sh in {max(0, est_shift - 1), est_shift, min(12, est_shift + 1)}:
                t1, t2 = s_1, s_2
                err = 0.0
                q = []
                scale = float(1 << (12 - sh))
                for x in chunk:
                    pred = t1 * c0 + t2 * c1
                    res = (x - pred) / scale
                    nibble = max(-8, min(7, int(round(res))))
                    rec = pred + nibble * scale
                    rec = max(-32768.0, min(32767.0, rec))
                    diff = x - rec
                    err += diff * diff
                    t2, t1 = t1, rec
                    q.append(nibble & 0x0F)
                if err < best_err:
                    best_err = err
                    best_f = fi
                    best_shift = sh
                    best_q = q
                    best_s1, best_s2 = t1, t2

        s_1, s_2 = best_s1, best_s2
        flags = 0x01 if bi == n_blocks - 1 else (0x00 if bi == 0 else 0x00)
        if bi == n_blocks - 1:
            flags = 0x01  # end loop off
        blocks.append((best_f << 4) | (best_shift & 0x0F))
        blocks.append(flags)
        for i in range(0, 28, 2):
            blocks.append((best_q[i + 1] << 4) | best_q[i])

    # Big-endian size and sample rate in VAGp header
    header = struct.pack(
        ">4sIIII10sH16s",
        b"VAGp",
        0x20,
        0,
        len(blocks),
        sample_rate,
        b"\x00" * 10,
        0,
        name.encode("ascii")[:16].ljust(16, b"\x00"),
    )
    path.write_bytes(header + blocks)
    print(f"Wrote {path.name}: {sample_rate}Hz, {len(blocks)} ADPCM bytes")


def build_sfx():
    sr = 11025
    rng = random.Random(42)

    # 1. Kick (punchy low leather thump)
    n = int(sr * 0.14)
    kick = []
    phase = 0.0
    for i in range(n):
        t = i / sr
        freq = 165.0 * math.exp(-t * 22.0) + 42.0
        phase += 2.0 * math.pi * freq / sr
        env = math.exp(-t * 24.0)
        click = (rng.uniform(-1, 1) * 0.35) * math.exp(-t * 95.0)
        kick.append(math.sin(phase) * env * 0.9 + click)
    encode_vag(kick, sr, "kick", ASSETS / "sfx_kick.vag")

    # 2. Hard shoot (booming cannon kick)
    n = int(sr * 0.20)
    shoot = []
    phase = 0.0
    for i in range(n):
        t = i / sr
        freq = 220.0 * math.exp(-t * 16.0) + 48.0
        phase += 2.0 * math.pi * freq / sr
        env = math.exp(-t * 15.0)
        noise = rng.uniform(-1, 1) * 0.45 * math.exp(-t * 50.0)
        shoot.append(max(-1.0, min(1.0, (math.sin(phase) * env + noise) * 1.15)))
    encode_vag(shoot, sr, "shoot", ASSETS / "sfx_shoot.vag")

    # 3. Referee whistle trill
    n = int(sr * 0.42)
    whistle = []
    phase = 0.0
    for i in range(n):
        t = i / sr
        freq = 2850.0 + 180.0 * math.sin(2.0 * math.pi * 34.0 * t)
        phase += 2.0 * math.pi * freq / sr
        env = min(1.0, t / 0.025) * min(1.0, (0.42 - t) / 0.06)
        pea = 0.65 + 0.35 * math.sin(2.0 * math.pi * 42.0 * t)
        whistle.append(math.sin(phase) * env * pea * 0.58)
    encode_vag(whistle, sr, "whistle", ASSETS / "sfx_whistle.vag")

    # 4. Goalpost metallic clang
    n = int(sr * 0.36)
    post = []
    for i in range(n):
        t = i / sr
        env = math.exp(-t * 11.0)
        s = (0.50 * math.sin(2 * math.pi * 440 * t)
             + 0.35 * math.sin(2 * math.pi * 695 * t)
             + 0.25 * math.sin(2 * math.pi * 1130 * t))
        post.append(s * env * 0.78)
    encode_vag(post, sr, "post", ASSETS / "sfx_post.vag")

    # 5. Crowd cheer / goal roar (band-shaped filtered noise + rising swell)
    n = int(sr * 1.15)
    cheer = []
    lp = 0.0
    lp2 = 0.0
    for i in range(n):
        t = i / sr
        raw = rng.uniform(-1.0, 1.0)
        lp = lp * 0.80 + raw * 0.20
        lp2 = lp2 * 0.94 + lp * 0.06
        band = lp - lp2 * 0.65
        env = min(1.0, t / 0.14) * math.exp(-max(0.0, t - 0.35) * 2.2)
        mod = 0.85 + 0.15 * math.sin(2 * math.pi * 6.5 * t)
        cheer.append(max(-1.0, min(1.0, band * env * mod * 2.2)))
    encode_vag(cheer, sr, "cheer", ASSETS / "sfx_cheer.vag")

    # 6. Crisp menu click/confirm chime
    n = int(sr * 0.12)
    click = []
    for i in range(n):
        t = i / sr
        f = 880.0 if t < 0.055 else 1175.0
        env = math.exp(-t * 28.0)
        click.append(math.sin(2 * math.pi * f * t) * env * 0.52)
    encode_vag(click, sr, "click", ASSETS / "sfx_click.vag")


def main():
    ASSETS.mkdir(parents=True, exist_ok=True)
    DIST.mkdir(parents=True, exist_ok=True)
    build_title_and_thumbnail()
    build_stadium_atlas()
    build_sfx()
    print("All assets generated successfully!")


if __name__ == "__main__":
    main()
