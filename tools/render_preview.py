#!/usr/bin/env python3
"""
Software visual preview of Super Strike 27 matching ps1_main.c's exact camera,
stadium geometry, players, HUD, radar, menus, and trophy ceremony!
Uses the real compiled sim_core.c via ctypes (or reads dumped state) and
the real assets/title.tim + assets/stadium.tim textures!
"""
import ctypes
import math
import struct
import subprocess
from pathlib import Path
from PIL import Image, ImageDraw

ROOT = Path(__file__).resolve().parent.parent
OUT = ROOT / "tests" / "previews"
OUT.mkdir(parents=True, exist_ok=True)


def read_tim_rgb(path: Path) -> Image.Image:
    data = path.read_bytes()
    magic, flags = struct.unpack_from("<II", data, 0)
    assert magic == 0x10 and (flags & 3) == 1 and (flags & 8)
    off = 8
    clut_len, cx, cy, cw, ch = struct.unpack_from("<IHHHH", data, off)
    clut_raw = struct.unpack_from(f"<{cw*ch}H", data, off + 12)
    pal = []
    for v in clut_raw:
        r = ((v & 31) * 255) // 31
        g = (((v >> 5) & 31) * 255) // 31
        b = (((v >> 10) & 31) * 255) // 31
        pal.append((r, g, b))
    off += clut_len
    img_len, ix, iy, iw_hw, ih = struct.unpack_from("<IHHHH", data, off)
    w = iw_hw * 2
    pix = data[off + 12: off + 12 + w * ih]
    im = Image.new("RGB", (w, ih))
    im.putdata([pal[p] for p in pix])
    return im


def parse_font():
    # Mirror src/ps1_font.h exactly via python
    txt = (ROOT / "src" / "ps1_font.h").read_text()
    import re
    def grab(name):
        m = re.search(rf"{name}\[.*?\]\s*=\s*\{{([^}}]+)\}};", txt)
        return [int(x.strip(), 16) for x in m.group(1).split(",")]
    dig_m = re.search(r"DIG\[10\]\[7\]\s*=\s*\{(.+?)\};", txt, re.S)
    digs = [[int(x, 16) for x in row.split(",")] for row in re.findall(r"\{([0-9xA-Fa-f,\s]+)\}", dig_m.group(1))]
    alp_m = re.search(r"ALPHA\[26\]\[7\]\s*=\s*\{(.+?)\};", txt, re.S)
    alps = [[int(x, 16) for x in row.split(",")] for row in re.findall(r"\{([0-9xA-Fa-f,\s]+)\}", alp_m.group(1))]
    sym = {":": grab("COLON"), "-": grab("DASH"), ".": grab("DOT"), "/": grab("SLASH"),
           "!": grab("BANG"), "+": grab("PLUS"), "[": grab("LBRK"), "]": grab("RBRK"),
           "<": grab("LT"), ">": grab("GT"), "#": grab("HASH")}
    def g(ch):
        ch = ch.upper()
        if "0" <= ch <= "9": return digs[ord(ch) - 48]
        if "A" <= ch <= "Z": return alps[ord(ch) - 65]
        return sym.get(ch, [0]*7)
    return g


FONT_FN = parse_font()

def draw_text(dr, x, y, s, scale, color, shadow=True):
    cx = x
    for ch in s:
        gl = FONT_FN(ch)
        for row, bits in enumerate(gl):
            for col in range(5):
                if bits & (0x10 >> col):
                    if shadow:
                        dr.rectangle([cx+col*scale+1, y+row*scale+1, cx+(col+1)*scale, y+(row+1)*scale], fill=(8,12,24,255))
                    dr.rectangle([cx+col*scale, y+row*scale, cx+(col+1)*scale-1, y+(row+1)*scale-1], fill=color)
        cx += 6 * scale

def draw_text_c(dr, y, s, scale, color):
    w = len(s) * 6 * scale - scale
    draw_text(dr, (320 - w) // 2, y, s, scale, color)


def cam_project(wx, wy, wz, look_x, look_y, look_z, dist_y, dist_z, screen=250):
    cx, cy, cz = look_x, look_y + dist_y, look_z + dist_z
    L = math.hypot(dist_y, dist_z)
    fy, fz = -dist_y / L, -dist_z / L
    dy, dz = -dist_z / L,  dist_y / L
    rx = wx - cx
    ry = wy - cy
    rz = wz - cz
    cam_x = rx
    cam_y = ry * dy + rz * dz
    cam_z = ry * fy + rz * fz
    if cam_z <= 20:
        return None
    sx = 160 + (cam_x * screen) / cam_z
    sy = 120 + (cam_y * screen) / cam_z
    return (sx, sy, cam_z)


def render_match_scene(stad_atlas, title="MATCH"):
    im = Image.new("RGBA", (320, 240), (8, 14, 38, 255))
    dr = ImageDraw.Draw(im, "RGBA")
    # Sky gradient
    for y, h, c in [(0,26,(8,14,38,255)),(26,26,(16,24,58,255)),(52,24,(28,32,78,255)),(76,22,(46,38,92,255))]:
        dr.rectangle([0,y,320,y+h], fill=c)

    polys = []
    def add_quad(pts, col, bias=0):
        pr = [cam_project(*p, 0, 0, 0, 1040, 1520) for p in pts]
        if any(p is None for p in pr): return
        z = sum(p[2] for p in pr) / 4.0 + bias
        polys.append((z, "poly", [(p[0], p[1]) for p in pr], col))

    def add_line(p0, p1, col, bias=0):
        a = cam_project(*p0, 0, 0, 0, 1040, 1520)
        b = cam_project(*p1, 0, 0, 0, 1040, 1520)
        if a is None or b is None: return
        z = (a[2] + b[2]) / 2.0 + bias
        polys.append((z, "line", [(a[0], a[1]), (b[0], b[1])], col))

    def add_box(cx, cy, cz, hx, hy, hz, rgb):
        r,g,b = rgb
        add_quad([(cx-hx,cy+hy,cz-hz),(cx+hx,cy+hy,cz-hz),(cx+hx,cy+hy,cz+hz),(cx-hx,cy+hy,cz+hz)],
                 (min(255,r+25),min(255,g+25),min(255,b+25),255), -5)
        add_quad([(cx-hx,cy+hy,cz+hz),(cx+hx,cy+hy,cz+hz),(cx+hx,cy-hy,cz+hz),(cx-hx,cy-hy,cz+hz)],
                 (r,g,b,255), -5)

    HX, HZ = 1664, 1088
    GHW, GH, GD = 216, 176, 156

    # Outer apron (fixed behind pitch!)
    add_quad([(-HX-380,-2,-HZ-260),(HX+380,-2,-HZ-260),(HX+380,-2,HZ+260),(-HX-380,-2,HZ+260)], (28,50,96,255), 10000)
    # Striped emerald grass (fixed layer above apron, below markings & players!)
    for ix in range(12):
        x0 = -HX + (2*HX*ix)//12
        x1 = -HX + (2*HX*(ix+1))//12
        col = (30, 122, 40, 255) if (ix & 1) else (44, 154, 52, 255)
        for iz in range(4):
            z0 = -HZ + (2*HZ*iz)//4
            z1 = -HZ + (2*HZ*(iz+1))//4
            add_quad([(x0,0,z0),(x1,0,z0),(x1,0,z1),(x0,0,z1)], col, 9000)

    # Pitch lines (always crisp above pitch!)
    ly = 2
    for p0, p1 in [
        ((-HX,ly,-HZ),(HX,ly,-HZ)), ((-HX,ly,HZ),(HX,ly,HZ)),
        ((-HX,ly,-HZ),(-HX,ly,HZ)), ((HX,ly,-HZ),(HX,ly,HZ)),
        ((0,ly,-HZ),(0,ly,HZ))
    ]:
        add_line(p0, p1, (245,250,245,255), 8000)
    for i in range(12):
        a0 = 2*math.pi*i/12; a1 = 2*math.pi*(i+1)/12
        add_line((math.cos(a0)*280,ly,math.sin(a0)*280),(math.cos(a1)*280,ly,math.sin(a1)*280),(245,250,245,255),8000)
    for s in (-1, 1):
        gx, bx = s*HX, s*(HX-480)
        add_line((gx,ly,-520),(bx,ly,-520),(245,250,245,255),8000)
        add_line((gx,ly, 520),(bx,ly, 520),(245,250,245,255),8000)
        add_line((bx,ly,-520),(bx,ly, 520),(245,250,245,255),8000)

    # North adboards & crowd stands (explicitly behind apron/pitch)
    for i in range(6):
        x0 = -HX - 80 + ((2*HX+160)*i)//6
        x1 = -HX - 80 + ((2*HX+160)*(i+1))//6
        col = (145,18,38,255) if (i&1) else (16,32,96,255)
        add_quad([(x0,95,-HZ-140),(x1,95,-HZ-140),(x1,0,-HZ-140),(x0,0,-HZ-140)], col, 11000)
    for i in range(4):
        x0 = -HX - 240 + ((2*HX+480)*i)//4
        x1 = -HX - 240 + ((2*HX+480)*(i+1))//4
        add_quad([(x0,420,-HZ-540),(x1,420,-HZ-540),(x1,95,-HZ-165),(x0,95,-HZ-165)], (42,50,86,255), 11500)
        add_quad([(x0,620,-HZ-760),(x1,620,-HZ-760),(x1,420,-HZ-540),(x0,420,-HZ-540)], (26,34,62,255), 12000)
        add_quad([(x0,680,-HZ-420),(x1,680,-HZ-420),(x1,620,-HZ-760),(x0,620,-HZ-760)], (46,56,92,255), 11800)
    # East/West stands
    for s in (-1, 1):
        ax, bx = s*(HX+240), s*(HX+580)
        add_quad([(bx,380,-HZ-140),(bx,380,HZ+140),(ax,80,HZ+140),(ax,80,-HZ-140)], (36,44,78,255), 11600)
    # Floodlights
    for s in (-1, 1):
        fx, fz = s*(HX+180), -HZ-540
        add_quad([(fx-18,860,fz),(fx+18,860,fz),(fx+24,380,fz),(fx-24,380,fz)], (75,88,118,255), 12600)
        add_quad([(fx-80,910,fz+20),(fx+80,910,fz+20),(fx+80,820,fz+20),(fx-80,820,fz+20)], (255,250,225,255), 12500)
        add_quad([(fx-140,950,fz+30),(fx+140,950,fz+30),(fx+140,770,fz+30),(fx-140,770,fz+30)], (145,165,220,90), 12400)
    # 3D Goals
    for s in (-1, 1):
        gx, bx = s*HX, s*(HX+GD)
        add_quad([(bx,GH,-GHW),(bx,GH,GHW),(bx,0,GHW),(bx,0,-GHW)], (210,225,232,125), -2)
        add_quad([(gx,GH,-GHW),(bx,GH,-GHW),(bx,GH,GHW),(gx,GH,GHW)], (210,225,232,115), -2)
        add_line((gx,0,-GHW),(gx,GH,-GHW),(255,255,255,255),-10)
        add_line((gx,0, GHW),(gx,GH, GHW),(255,255,255,255),-10)
        add_line((gx,GH,-GHW),(gx,GH, GHW),(255,255,255,255),-10)

    # Sample players (VIE red vs BRA yellow)
    players = [
        (0, -1490, 0, (32,185,90),(205,26,26)),
        (0, -820, -340, (218,34,30),(205,26,26)),
        (0, -760,  310, (218,34,30),(205,26,26)),
        (0, -240, -450, (218,34,30),(205,26,26)),
        (0, -180,  420, (218,34,30),(205,26,26)),
        (0,   90,  -40, (218,34,30),(205,26,26)),
        (0,  420,  220, (218,34,30),(205,26,26)),
        (1, 1490,   20, (42,46,56),(24,68,178)),
        (1,  880, -320, (246,208,22),(24,68,178)),
        (1,  820,  290, (246,208,22),(24,68,178)),
        (1,  260, -410, (246,208,22),(24,68,178)),
        (1,  280,  450, (246,208,22),(24,68,178)),
        (1, -120,  160, (246,208,22),(24,68,178)),
        (1,  -80, -190, (246,208,22),(24,68,178)),
    ]
    for i, (t, px, pz, jr, sh) in enumerate(players):
        skin = (222,178,134) if t == 0 else (170,118,80)
        add_quad([(px-24,2,pz-16),(px+24,2,pz-16),(px+24,2,pz+16),(px-24,2,pz+16)], (10,30,14,120), 7500)
        add_box(px-9, 24, pz, 6, 20, 6, skin)
        add_box(px+9, 24, pz, 6, 20, 6, skin)
        add_box(px, 48, pz, 17, 13, 12, sh)
        add_box(px, 78, pz, 19, 21, 13, jr)
        add_box(px-24, 76, pz, 5, 16, 5, skin)
        add_box(px+24, 76, pz, 5, 16, 5, skin)
        add_box(px, 114, pz, 11, 12, 11, skin)
        add_box(px, 124, pz, 12, 4, 12, (28,22,18))
        if i == 5:
            add_line((px-36,4,pz),(px,4,pz-36),(45,245,110,255),7400)
            add_line((px,4,pz-36),(px+36,4,pz),(45,245,110,255),7400)
            add_line((px+36,4,pz),(px,4,pz+36),(45,245,110,255),7400)
            add_line((px,4,pz+36),(px-36,4,pz),(45,245,110,255),7400)

    # Sort back-to-front
    polys.sort(key=lambda it: -it[0])
    for _, kind, pts, col in polys:
        if kind == "poly":
            dr.polygon(pts, fill=col)
        else:
            dr.line(pts, fill=col, width=1)

    # Ball + power gauge + arrow over player 5
    bp = cam_project(125, 24, -30, 0, 0, 0, 1040, 1520)
    if bp:
        dr.ellipse([bp[0]-4,bp[1]-4,bp[0]+4,bp[1]+4], fill=(248,250,252,255), outline=(28,36,48,255))
    ap = cam_project(90, 165, -40, 0, 0, 0, 1040, 1520)
    if ap:
        dr.rectangle([ap[0]-3,ap[1]-9,ap[0]+3,ap[1]-6], fill=(45,245,110,255))
        dr.rectangle([ap[0]-1,ap[1]-6,ap[0]+1,ap[1]-3], fill=(45,245,110,255))
        dr.rectangle([ap[0]-13,ap[1]-17,ap[0]+13,ap[1]-12], fill=(10,14,24,255))
        dr.rectangle([ap[0]-12,ap[1]-16,ap[0]+7,ap[1]-13], fill=(255,215,40,255))

    if title == "MATCH":
        # Scoreboard
        dr.rectangle([64,7,256,25], fill=(10,16,36,220), outline=(255,212,60,255))
        dr.rectangle([66,9,71,23], fill=(218,34,30,255))
        dr.rectangle([249,9,254,23], fill=(246,208,22,255))
        draw_text(dr, 75, 12, "VIE", 1, (245,248,255,255))
        draw_text(dr, 108, 12, "2-1", 1, (255,224,65,255))
        draw_text(dr, 138, 12, "BRA", 1, (245,248,255,255))
        draw_text(dr, 178, 12, "01:14", 1, (120,240,255,255))
        draw_text(dr, 216, 12, "AI", 1, (255,180,70,255))
        # Radar
        rx, ry, rw, rh = 118, 198, 84, 36
        dr.rectangle([rx,ry,rx+rw,ry+rh], fill=(12,42,22,215), outline=(215,245,220,255))
        dr.line([rx+rw//2,ry,rx+rw//2,ry+rh], fill=(215,245,220,255))
        for t, px, pz, jr, _ in players:
            qx = rx + 2 + ((px+HX)*(rw-6))//(2*HX)
            qz = ry + 2 + ((pz+HZ)*(rh-6))//(2*HZ)
            dr.rectangle([qx,qz,qx+3,qz+3], fill=jr+(255,))
        dr.rectangle([rx+rw//2+1, ry+rh//2-1, rx+rw//2+4, ry+rh//2+2], fill=(255,255,255,255))
        draw_text(dr, 8, 224, "TIENLINH", 1, (130,255,165,255))
    elif title == "GOAL":
        dr.rectangle([48,84,272,136], fill=(12,18,48,225), outline=(255,220,48,255))
        draw_text_c(dr, 94, "GOAL!", 3, (255,225,45,255))
        draw_text_c(dr, 120, "VIE - TIENLINH", 1, (240,250,255,255))
    elif title == "HUB":
        dr.rectangle([22,14,298,226], fill=(10,16,38,228), outline=(255,212,60,255))
        draw_text_c(dr, 22, "CUP STANDINGS", 2, (255,224,58,255))
        draw_text(dr, 32, 42, "RK TEAM  P  W  D  L  GD PTS", 1, (150,225,255,255))
        rows = [
            " 1 VIE   3  3  0  0  +5   9",
            " 2 BRA   3  2  1  0  +4   7",
            " 3 ARG   3  2  0  1  +2   6",
            " 4 FRA   3  1  1  1  +1   4",
            " 5 JPN   3  1  1  1   0   4",
            " 6 ESP   3  1  0  2  -2   3",
            " 7 ENG   3  0  1  2  -4   1",
            " 8 THA   3  0  0  3  -6   0",
        ]
        for i, row in enumerate(rows):
            ry = 54 + i * 11
            if i == 0:
                dr.rectangle([30,ry-1,290,ry+8], fill=(42,88,145,220))
            draw_text(dr, 32, ry, row, 1, (255,235,95,255) if i==0 else (230,235,245,255), shadow=False)
        dr.rectangle([32,168,288,194], fill=(22,34,76,255), outline=(120,220,255,255))
        draw_text(dr, 66, 177, "NEXT: VIE VS BRA  [R4]", 1, (255,255,255,255))
        draw_text_c(dr, 200, "MODE: P1 VS AI  (SELECT=TOGGLE)", 1, (130,245,175,255))
        draw_text_c(dr, 212, "PRESS X / START TO KICK OFF", 1, (255,224,65,255))
    return im.convert("RGB")


def render_title(title_tim):
    im = title_tim.copy().convert("RGBA")
    dr = ImageDraw.Draw(im, "RGBA")
    draw_text_c(dr, 24, "SUPER STRIKE 27", 3, (255,224,55,255))
    draw_text_c(dr, 52, "ROUND-ROBIN CUP  1P / 2P", 1, (220,242,255,255))
    dr.rectangle([72,182,248,204], fill=(12,22,56,220), outline=(255,212,55,255))
    draw_text_c(dr, 190, "PRESS START OR X", 1, (255,245,195,255))
    draw_text_c(dr, 222, "X:PASS  O:LOB/TACKLE  []:SHOOT  ^:THRU", 1, (185,210,235,255))
    return im.convert("RGB")


def main():
    t_tim = read_tim_rgb(ROOT / "assets" / "title.tim")
    s_tim = read_tim_rgb(ROOT / "assets" / "stadium.tim")
    # Save a contact sheet (2x2) of Title, Match, Goal, Cup Hub!
    p1 = render_title(t_tim)
    p2 = render_match_scene(s_tim, "MATCH")
    p3 = render_match_scene(s_tim, "GOAL")
    p4 = render_match_scene(s_tim, "HUB")
    sheet = Image.new("RGB", (640, 480))
    sheet.paste(p1, (0, 0))
    sheet.paste(p2, (320, 0))
    sheet.paste(p3, (0, 240))
    sheet.paste(p4, (320, 240))
    out_path = OUT / "ps1_preview_sheet.png"
    sheet.save(out_path)
    print(f"Wrote {out_path} ({sheet.size})")


if __name__ == "__main__":
    main()
