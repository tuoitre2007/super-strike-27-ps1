/*
 * SUPER STRIKE 27 - PlayStation 1 3D Football Homebrew
 * Built with PSn00bSDK v0.24 (C99 + GTE + SPU ADPCM + Dual PAD)
 * Target: M15 Mini Game Stick (PCSX-ReARMed) & all PS1 emulators/hardware.
 */

#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <psxgpu.h>
#include <psxgte.h>
#include <psxapi.h>
#include <psxpad.h>
#include <psxspu.h>
#include <hwregs_c.h>
#include <inline_c.h>

#include "sim_core.h"
#include "teams.h"
#include "ps1_font.h"

#define SCREEN_XRES 320
#define SCREEN_YRES 240
#define CENTERX     (SCREEN_XRES / 2)
#define CENTERY     (SCREEN_YRES / 2)
#define OT_LEN      2048
#define PACKET_LEN  131072

/* Embedded assets via psn00bsdk_target_incbin */
extern const uint32_t tim_title[];
extern const uint32_t tim_stadium[];
extern const uint8_t  vag_kick[];
extern const uint8_t  vag_shoot[];
extern const uint8_t  vag_whistle[];
extern const uint8_t  vag_post[];
extern const uint8_t  vag_cheer[];
extern const uint8_t  vag_click[];

/* Double-buffered rendering context */
typedef struct {
    DISPENV  disp;
    DRAWENV  draw;
    uint32_t ot[OT_LEN];
    uint8_t  p[PACKET_LEN];
} DB;

static DB       db[2];
static int      db_active = 0;
static uint8_t *next_pri;

/* Texture pages & CLUTs */
static uint16_t tpage_title_l, tpage_title_r, clut_title;
static uint16_t tpage_stad, clut_stad;

/* SPU audio slots */
typedef struct {
    uint32_t magic, version, interleave, size, sample_rate;
    uint16_t _res[5];
    uint16_t channels;
    char     name[16];
} VAG_Header;

#define SWAP32(x) ( \
    (((uint32_t)(x) & 0x000000ffu) << 24) | \
    (((uint32_t)(x) & 0x0000ff00u) <<  8) | \
    (((uint32_t)(x) & 0x00ff0000u) >>  8) | \
    (((uint32_t)(x) & 0xff000000u) >> 24) \
)

static int spu_next_addr = 0x1010;
static int spu_next_ch   = 0;
static int sfx_addr[6], sfx_sr[6];

static uint8_t pad_buff[2][34];
static SimState sim;

/* Broadcast camera state (world coords, Y-up) */
static int32_t g_cam_x = 0, g_cam_y = 880, g_cam_z = 1580;
static int32_t g_cam_shx = 0, g_cam_shy = 0;
static MATRIX  g_cam_mtx;

/* ---- SPU Sound helpers ---- */
static int spu_upload(const uint8_t *vag_data, int *out_sr) {
    const VAG_Header *h = (const VAG_Header *)vag_data;
    int size = (int)SWAP32(h->size);
    *out_sr  = (int)SWAP32(h->sample_rate);
    int addr = spu_next_addr;
    int aligned = (size + 63) & ~63;
    SpuSetTransferMode(SPU_TRANSFER_BY_DMA);
    SpuSetTransferStartAddr((uint32_t)addr);
    SpuWrite((const uint32_t *)(vag_data + sizeof(VAG_Header)), (uint32_t)aligned);
    SpuIsTransferCompleted(SPU_TRANSFER_WAIT);
    spu_next_addr = addr + aligned;
    return addr;
}

static void spu_play(int idx, uint16_t vol) {
    int ch = spu_next_ch;
    SpuSetKey(0, 1u << ch);
    SPU_CH_FREQ(ch)  = getSPUSampleRate(sfx_sr[idx]);
    SPU_CH_ADDR(ch)  = getSPUAddr(sfx_addr[idx]);
    SPU_CH_VOL_L(ch) = vol;
    SPU_CH_VOL_R(ch) = vol;
    SPU_CH_ADSR1(ch) = 0x00ff;
    SPU_CH_ADSR2(ch) = 0x0000;
    SpuSetKey(1, 1u << ch);
    spu_next_ch = (ch + 1) % 24;
}

static void process_sfx(uint32_t ev) {
    if (ev & SFX_KICK)    spu_play(0, 0x3800);
    if (ev & SFX_SHOOT)   spu_play(1, 0x3fff);
    if (ev & SFX_WHISTLE) spu_play(2, 0x3400);
    if (ev & SFX_POST)    spu_play(3, 0x3fff);
    if (ev & SFX_CHEER)   spu_play(4, 0x3600);
    if (ev & SFX_CLICK)   spu_play(5, 0x2c00);
}

/* ---- Primitive allocation helpers ---- */
static inline void *alloc_prim(int ot_z, uint32_t size) {
    if (next_pri + size > db[db_active].p + PACKET_LEN) return 0;
    if (ot_z < 0) ot_z = 0;
    if (ot_z >= OT_LEN) ot_z = OT_LEN - 1;
    void *p = next_pri;
    addPrim(&db[db_active].ot[ot_z], p);
    next_pri += size;
    return p;
}

static void draw_rect(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, int ot_z, int semi) {
    TILE *t = (TILE *)alloc_prim(ot_z, sizeof(TILE));
    if (!t) return;
    setTile(t);
    setSemiTrans(t, semi ? 1 : 0);
    setXY0(t, (int16_t)x, (int16_t)y);
    setWH(t, (int16_t)w, (int16_t)h);
    setRGB0(t, r, g, b);
}

static void draw_rect_outline(int x, int y, int w, int h, uint8_t r, uint8_t g, uint8_t b, int ot_z) {
    draw_rect(x, y, w, 1, r, g, b, ot_z, 0);
    draw_rect(x, y + h - 1, w, 1, r, g, b, ot_z, 0);
    draw_rect(x, y, 1, h, r, g, b, ot_z, 0);
    draw_rect(x + w - 1, y, 1, h, r, g, b, ot_z, 0);
}

static void draw_text_s(int x, int y, const char *str, int scale, uint8_t r, uint8_t g, uint8_t b, int ot_z, int shadow) {
    int cx = x;
    while (*str) {
        const uint8_t *gl = font_glyph(*str++);
        for (int row = 0; row < 7; row++) {
            uint8_t bits = gl[row];
            if (!bits) continue;
            int col = 0;
            while (col < 5) {
                while (col < 5 && !(bits & (0x10 >> col))) col++;
                if (col >= 5) break;
                int start = col;
                while (col < 5 && (bits & (0x10 >> col))) col++;
                int run_w = (col - start) * scale;
                if (shadow) {
                    draw_rect(cx + start * scale + 1, y + row * scale + 1, run_w, scale, 8, 12, 24, ot_z + 1, 0);
                }
                draw_rect(cx + start * scale, y + row * scale, run_w, scale, r, g, b, ot_z, 0);
            }
        }
        cx += 6 * scale;
    }
}

static void draw_text_centered(int y, const char *str, int scale, uint8_t r, uint8_t g, uint8_t b, int ot_z) {
    int len = (int)strlen(str);
    int w = len * 6 * scale - scale;
    draw_text_s((SCREEN_XRES - w) / 2, y, str, scale, r, g, b, ot_z, 1);
}

/* ---- Camera & GTE projection (World Y-up -> Camera right/down/forward) ---- */
static void setup_camera(int32_t look_x, int32_t look_y, int32_t look_z, int32_t dist_y, int32_t dist_z) {
    int32_t sx = 0, sy = 0;
    if (sim.cam_shake > 0) {
        int32_t m = sim.cam_shake / 2 + 1;
        sx = (int32_t)((sim.global_tick * 13) % (uint32_t)(m * 2 + 1)) - m;
        sy = (int32_t)((sim.global_tick * 7)  % (uint32_t)(m * 2 + 1)) - m;
    }
    g_cam_x = look_x;
    g_cam_y = look_y + dist_y;
    g_cam_z = look_z + dist_z;
    g_cam_shx = sx;
    g_cam_shy = sy;

    int32_t len = sim_isqrt((uint32_t)(dist_y * dist_y + dist_z * dist_z));
    if (len < 1) len = 1;
    /* Forward F = (0, -dist_y/len, -dist_z/len) */
    int32_t fy = (-dist_y * 4096) / len;
    int32_t fz = (-dist_z * 4096) / len;
    /* Screen-down D = (0, -dist_z/len, +dist_y/len) */
    int32_t dy = (-dist_z * 4096) / len;
    int32_t dz = ( dist_y * 4096) / len;

    g_cam_mtx.m[0][0] = 4096; g_cam_mtx.m[0][1] = 0;  g_cam_mtx.m[0][2] = 0;
    g_cam_mtx.m[1][0] = 0;    g_cam_mtx.m[1][1] = (short)dy; g_cam_mtx.m[1][2] = (short)dz;
    g_cam_mtx.m[2][0] = 0;    g_cam_mtx.m[2][1] = (short)fy; g_cam_mtx.m[2][2] = (short)fz;
    g_cam_mtx.t[0] = 0;
    g_cam_mtx.t[1] = 0;
    g_cam_mtx.t[2] = 0;

    gte_SetRotMatrix(&g_cam_mtx);
    gte_SetTransMatrix(&g_cam_mtx);
    gte_SetGeomOffset(CENTERX + sx, CENTERY + sy);
    gte_SetGeomScreen(250);
}

/* Transform a single world point (Y-up) into screen XY + Z depth */
static int project_pt(int32_t wx, int32_t wy, int32_t wz, int16_t *ox, int16_t *oy, int32_t *oz) {
    SVECTOR v;
    v.vx = (short)(wx - g_cam_x);
    v.vy = (short)(wy - g_cam_y);
    v.vz = (short)(wz - g_cam_z);
    long p_sz = 0;
    int32_t sxy = 0;
    gte_ldv0(&v);
    gte_rtps();
    gte_stsxy(&sxy);
    gte_stsz(&p_sz);
    *ox = (int16_t)(sxy & 0xffff);
    *oy = (int16_t)(sxy >> 16);
    *oz = (int32_t)p_sz;
    return (p_sz > 20 && p_sz < 8100);
}

static void draw_quad_f(
    int32_t x0, int32_t y0, int32_t z0,
    int32_t x1, int32_t y1, int32_t z1,
    int32_t x2, int32_t y2, int32_t z2,
    int32_t x3, int32_t y3, int32_t z3,
    uint8_t r, uint8_t g, uint8_t b, int ot_bias, int semi
) {
    int16_t sx[4], sy[4];
    int32_t sz[4];
    if (!project_pt(x0, y0, z0, &sx[0], &sy[0], &sz[0])) return;
    if (!project_pt(x1, y1, z1, &sx[1], &sy[1], &sz[1])) return;
    if (!project_pt(x2, y2, z2, &sx[2], &sy[2], &sz[2])) return;
    if (!project_pt(x3, y3, z3, &sx[3], &sy[3], &sz[3])) return;
    if (sx[0] < -160 && sx[1] < -160 && sx[2] < -160 && sx[3] < -160) return;
    if (sx[0] >  480 && sx[1] >  480 && sx[2] >  480 && sx[3] >  480) return;
    int ot_z = ((sz[0] + sz[1] + sz[2] + sz[3]) >> 3) + ot_bias;
    POLY_F4 *q = (POLY_F4 *)alloc_prim(ot_z, sizeof(POLY_F4));
    if (!q) return;
    setPolyF4(q);
    setSemiTrans(q, semi ? 1 : 0);
    setRGB0(q, r, g, b);
    setXY4(q, sx[0], sy[0], sx[1], sy[1], sx[2], sy[2], sx[3], sy[3]);
}

static void draw_quad_ft(
    int32_t x0, int32_t y0, int32_t z0,
    int32_t x1, int32_t y1, int32_t z1,
    int32_t x2, int32_t y2, int32_t z2,
    int32_t x3, int32_t y3, int32_t z3,
    uint8_t u0, uint8_t v0, uint8_t u1, uint8_t v1,
    uint8_t r, uint8_t g, uint8_t b, int ot_bias, int semi
) {
    int16_t sx[4], sy[4];
    int32_t sz[4];
    if (!project_pt(x0, y0, z0, &sx[0], &sy[0], &sz[0])) return;
    if (!project_pt(x1, y1, z1, &sx[1], &sy[1], &sz[1])) return;
    if (!project_pt(x2, y2, z2, &sx[2], &sy[2], &sz[2])) return;
    if (!project_pt(x3, y3, z3, &sx[3], &sy[3], &sz[3])) return;
    if (sx[0] < -180 && sx[1] < -180 && sx[2] < -180 && sx[3] < -180) return;
    if (sx[0] >  500 && sx[1] >  500 && sx[2] >  500 && sx[3] >  500) return;
    int ot_z = ((sz[0] + sz[1] + sz[2] + sz[3]) >> 3) + ot_bias;
    POLY_FT4 *q = (POLY_FT4 *)alloc_prim(ot_z, sizeof(POLY_FT4));
    if (!q) return;
    setPolyFT4(q);
    setSemiTrans(q, semi ? 1 : 0);
    setRGB0(q, r, g, b);
    setXY4(q, sx[0], sy[0], sx[1], sy[1], sx[2], sy[2], sx[3], sy[3]);
    setUV4(q, u0, v0, u1, v0, u0, v1, u1, v1);
    q->tpage = tpage_stad;
    q->clut  = clut_stad;
}

static void draw_quad_f_ot(
    int32_t x0, int32_t y0, int32_t z0,
    int32_t x1, int32_t y1, int32_t z1,
    int32_t x2, int32_t y2, int32_t z2,
    int32_t x3, int32_t y3, int32_t z3,
    uint8_t r, uint8_t g, uint8_t b, int fixed_ot, int semi
) {
    int16_t sx[4], sy[4];
    int32_t sz[4];
    if (!project_pt(x0, y0, z0, &sx[0], &sy[0], &sz[0])) return;
    if (!project_pt(x1, y1, z1, &sx[1], &sy[1], &sz[1])) return;
    if (!project_pt(x2, y2, z2, &sx[2], &sy[2], &sz[2])) return;
    if (!project_pt(x3, y3, z3, &sx[3], &sy[3], &sz[3])) return;
    if (sx[0] < -180 && sx[1] < -180 && sx[2] < -180 && sx[3] < -180) return;
    if (sx[0] >  500 && sx[1] >  500 && sx[2] >  500 && sx[3] >  500) return;
    POLY_F4 *q = (POLY_F4 *)alloc_prim(fixed_ot, sizeof(POLY_F4));
    if (!q) return;
    setPolyF4(q);
    setSemiTrans(q, semi ? 1 : 0);
    setRGB0(q, r, g, b);
    setXY4(q, sx[0], sy[0], sx[1], sy[1], sx[2], sy[2], sx[3], sy[3]);
}

static void draw_quad_ft_ot(
    int32_t x0, int32_t y0, int32_t z0,
    int32_t x1, int32_t y1, int32_t z1,
    int32_t x2, int32_t y2, int32_t z2,
    int32_t x3, int32_t y3, int32_t z3,
    uint8_t u0, uint8_t v0, uint8_t u1, uint8_t v1,
    uint8_t r, uint8_t g, uint8_t b, int fixed_ot, int semi
) {
    int16_t sx[4], sy[4];
    int32_t sz[4];
    if (!project_pt(x0, y0, z0, &sx[0], &sy[0], &sz[0])) return;
    if (!project_pt(x1, y1, z1, &sx[1], &sy[1], &sz[1])) return;
    if (!project_pt(x2, y2, z2, &sx[2], &sy[2], &sz[2])) return;
    if (!project_pt(x3, y3, z3, &sx[3], &sy[3], &sz[3])) return;
    if (sx[0] < -200 && sx[1] < -200 && sx[2] < -200 && sx[3] < -200) return;
    if (sx[0] >  520 && sx[1] >  520 && sx[2] >  520 && sx[3] >  520) return;
    POLY_FT4 *q = (POLY_FT4 *)alloc_prim(fixed_ot, sizeof(POLY_FT4));
    if (!q) return;
    setPolyFT4(q);
    setSemiTrans(q, semi ? 1 : 0);
    setRGB0(q, r, g, b);
    setXY4(q, sx[0], sy[0], sx[1], sy[1], sx[2], sy[2], sx[3], sy[3]);
    setUV4(q, u0, v0, u1, v0, u0, v1, u1, v1);
    q->tpage = tpage_stad;
    q->clut  = clut_stad;
}

static void draw_line_3d_ot(
    int32_t x0, int32_t y0, int32_t z0,
    int32_t x1, int32_t y1, int32_t z1,
    uint8_t r, uint8_t g, uint8_t b, int fixed_ot
) {
    int16_t sx0, sy0, sx1, sy1;
    int32_t sz0, sz1;
    if (!project_pt(x0, y0, z0, &sx0, &sy0, &sz0)) return;
    if (!project_pt(x1, y1, z1, &sx1, &sy1, &sz1)) return;
    LINE_F2 *l = (LINE_F2 *)alloc_prim(fixed_ot, sizeof(LINE_F2));
    if (!l) return;
    setLineF2(l);
    setRGB0(l, r, g, b);
    setXY2(l, sx0, sy0, sx1, sy1);
}

static void draw_box_3d(int32_t cx, int32_t cy, int32_t cz, int32_t hx, int32_t hy, int32_t hz,
                        uint8_t r, uint8_t g, uint8_t b, int ot_bias) {
    /* Top */
    draw_quad_f(cx-hx, cy+hy, cz-hz, cx+hx, cy+hy, cz-hz, cx-hx, cy+hy, cz+hz, cx+hx, cy+hy, cz+hz,
                (uint8_t)(r + (255 - r) / 5), (uint8_t)(g + (255 - g) / 5), (uint8_t)(b + (255 - b) / 5), ot_bias, 0);
    /* Front (+Z face toward broadcast cam) */
    draw_quad_f(cx-hx, cy+hy, cz+hz, cx+hx, cy+hy, cz+hz, cx-hx, cy-hy, cz+hz, cx+hx, cy-hy, cz+hz,
                r, g, b, ot_bias, 0);
    /* Left/Right shaded side depending on camera X */
    uint8_t sr = (uint8_t)((r * 3) / 4), sg = (uint8_t)((g * 3) / 4), sb = (uint8_t)((b * 3) / 4);
    if (cx > g_cam_x) {
        draw_quad_f(cx-hx, cy+hy, cz-hz, cx-hx, cy+hy, cz+hz, cx-hx, cy-hy, cz-hz, cx-hx, cy-hy, cz+hz, sr, sg, sb, ot_bias, 0);
    } else {
        draw_quad_f(cx+hx, cy+hy, cz+hz, cx+hx, cy+hy, cz-hz, cx+hx, cy-hy, cz+hz, cx+hx, cy-hy, cz-hz, sr, sg, sb, ot_bias, 0);
    }
}

/* ---- Stadium (1 lush night arena with glowing floodlights, striped turf, adboards, crowds) ---- */
static void draw_sky_gradient(void) {
    /* Deep twilight navy -> royal indigo horizon band */
    draw_rect(0,  0, 320, 26,  8, 14, 38, OT_LEN - 2, 0);
    draw_rect(0, 26, 320, 26, 16, 24, 58, OT_LEN - 2, 0);
    draw_rect(0, 52, 320, 24, 28, 32, 78, OT_LEN - 2, 0);
    draw_rect(0, 76, 320, 22, 46, 38, 92, OT_LEN - 2, 0);
}

static void draw_stadium(void) {
    /*
     * Explicit PS1 OT background bands (higher OT index = drawn FIRST / farther back):
     *   2046: Sky gradient
     *   2030: Floodlight towers & glow
     *   2020: Roof fascia & upper crowd tiers
     *   2010: Lower crowd stands
     *   2000: Adboards
     *   1990: Outer navy apron
     *   1980: Striped emerald grass pitch (12x4 grid -> zero PS1 affine warp!)
     *   1970: White pitch markings
     *   1960: Player & ball ground shadows + P1/P2 indicator rings
     *   0..1950: Dynamic depth-sorted players, goals, ball, confetti & HUD!
     */
    draw_sky_gradient();

    /* Outer navy track apron (always behind pitch!) */
    draw_quad_ft_ot(-PITCH_HALF_X - 380, -2, -PITCH_HALF_Z - 260,
                     PITCH_HALF_X + 380, -2, -PITCH_HALF_Z - 260,
                    -PITCH_HALF_X - 380, -2,  PITCH_HALF_Z + 260,
                     PITCH_HALF_X + 380, -2,  PITCH_HALF_Z + 260,
                    65, 97, 126, 158, 120, 128, 140, 1990, 0);

    /* Subdivided striped emerald grass pitch */
    const int NX = 12, NZ = 4;
    for (int ix = 0; ix < NX; ix++) {
        int32_t x0 = -PITCH_HALF_X + (PITCH_HALF_X * 2 * ix) / NX;
        int32_t x1 = -PITCH_HALF_X + (PITCH_HALF_X * 2 * (ix + 1)) / NX;
        uint8_t u0 = (ix & 1) ? 65 : 1;
        uint8_t u1 = (ix & 1) ? 126 : 62;
        for (int iz = 0; iz < NZ; iz++) {
            int32_t z0 = -PITCH_HALF_Z + (PITCH_HALF_Z * 2 * iz) / NZ;
            int32_t z1 = -PITCH_HALF_Z + (PITCH_HALF_Z * 2 * (iz + 1)) / NZ;
            draw_quad_ft_ot(x0, 0, z0, x1, 0, z0, x0, 0, z1, x1, 0, z1,
                            u0, 1, u1, 62, 138, 144, 136, 1980, 0);
        }
    }

    /* Crisp white pitch lines */
    int32_t ly = 2;
    draw_line_3d_ot(-PITCH_HALF_X, ly, -PITCH_HALF_Z,  PITCH_HALF_X, ly, -PITCH_HALF_Z, 245, 250, 245, 1970);
    draw_line_3d_ot(-PITCH_HALF_X, ly,  PITCH_HALF_Z,  PITCH_HALF_X, ly,  PITCH_HALF_Z, 245, 250, 245, 1970);
    draw_line_3d_ot(-PITCH_HALF_X, ly, -PITCH_HALF_Z, -PITCH_HALF_X, ly,  PITCH_HALF_Z, 245, 250, 245, 1970);
    draw_line_3d_ot( PITCH_HALF_X, ly, -PITCH_HALF_Z,  PITCH_HALF_X, ly,  PITCH_HALF_Z, 245, 250, 245, 1970);
    draw_line_3d_ot(0, ly, -PITCH_HALF_Z, 0, ly, PITCH_HALF_Z, 245, 250, 245, 1970);

    /* Center circle (12 segments) */
    for (int i = 0; i < 12; i++) {
        int32_t a0 = (i * 4096) / 12;
        int32_t a1 = ((i + 1) * 4096) / 12;
        int32_t r = 280;
        draw_line_3d_ot((sim_cos(a0) * r) >> 12, ly, (sim_sin(a0) * r) >> 12,
                        (sim_cos(a1) * r) >> 12, ly, (sim_sin(a1) * r) >> 12, 245, 250, 245, 1970);
    }
    /* Penalty boxes */
    for (int s = -1; s <= 1; s += 2) {
        int32_t gx = s * PITCH_HALF_X;
        int32_t bx = s * PEN_BOX_X;
        draw_line_3d_ot(gx, ly, -PEN_BOX_Z, bx, ly, -PEN_BOX_Z, 245, 250, 245, 1970);
        draw_line_3d_ot(gx, ly,  PEN_BOX_Z, bx, ly,  PEN_BOX_Z, 245, 250, 245, 1970);
        draw_line_3d_ot(bx, ly, -PEN_BOX_Z, bx, ly,  PEN_BOX_Z, 245, 250, 245, 1970);
    }

    /* North perimeter LED adboards (-Z side, facing camera) */
    for (int i = 0; i < 6; i++) {
        int32_t x0 = -PITCH_HALF_X - 80 + ((PITCH_HALF_X * 2 + 160) * i) / 6;
        int32_t x1 = -PITCH_HALF_X - 80 + ((PITCH_HALF_X * 2 + 160) * (i + 1)) / 6;
        uint8_t u0 = (i & 1) ? 129 : 1;
        uint8_t u1 = (i & 1) ? 254 : 126;
        draw_quad_ft_ot(x0, 95, -PITCH_HALF_Z - 140, x1, 95, -PITCH_HALF_Z - 140,
                        x0,  0, -PITCH_HALF_Z - 140, x1,  0, -PITCH_HALF_Z - 140,
                        u0, 65, u1, 94, 175, 175, 180, 2000, 0);
    }
    /* North lower & upper crowd stands */
    for (int i = 0; i < 4; i++) {
        int32_t x0 = -PITCH_HALF_X - 240 + ((PITCH_HALF_X * 2 + 480) * i) / 4;
        int32_t x1 = -PITCH_HALF_X - 240 + ((PITCH_HALF_X * 2 + 480) * (i + 1)) / 4;
        int32_t pulse = ((sim.global_tick / 16 + i) & 1) ? 2 : 0;
        draw_quad_ft_ot(x0, 420, -PITCH_HALF_Z - 540, x1, 420, -PITCH_HALF_Z - 540,
                        x0,  95, -PITCH_HALF_Z - 165, x1,  95, -PITCH_HALF_Z - 165,
                        129, (uint8_t)(1 + pulse), 254, (uint8_t)(60 + pulse), 135, 138, 150, 2010, 0);
        draw_quad_ft_ot(x0, 620, -PITCH_HALF_Z - 760, x1, 620, -PITCH_HALF_Z - 760,
                        x0, 420, -PITCH_HALF_Z - 540, x1, 420, -PITCH_HALF_Z - 540,
                        193, 97, 254, 158, 108, 114, 132, 2020, 0);
        /* Roof fascia */
        draw_quad_ft_ot(x0, 680, -PITCH_HALF_Z - 420, x1, 680, -PITCH_HALF_Z - 420,
                        x0, 620, -PITCH_HALF_Z - 760, x1, 620, -PITCH_HALF_Z - 760,
                        129, 97, 190, 158, 128, 135, 160, 2018, 0);
    }

    /* East & West stands behind each goal */
    for (int side = -1; side <= 1; side += 2) {
        int32_t ax = side * (PITCH_HALF_X + 240);
        int32_t bx = side * (PITCH_HALF_X + 580);
        for (int i = 0; i < 2; i++) {
            int32_t z0 = -PITCH_HALF_Z - 140 + ((PITCH_HALF_Z * 2 + 280) * i) / 2;
            int32_t z1 = -PITCH_HALF_Z - 140 + ((PITCH_HALF_Z * 2 + 280) * (i + 1)) / 2;
            draw_quad_ft_ot(bx, 380, z0, bx, 380, z1, ax, 80, z0, ax, 80, z1,
                            129, 1, 254, 62, 118, 122, 140, 2012, 0);
        }
        /* Adboards behind goal */
        draw_quad_ft_ot(ax - side * 20, 88, -PITCH_HALF_Z - 60, ax - side * 20, 88, PITCH_HALF_Z + 60,
                        ax - side * 20,  0, -PITCH_HALF_Z - 60, ax - side * 20,  0, PITCH_HALF_Z + 60,
                        1, 65, 126, 94, 145, 150, 165, 2002, 0);
    }

    /* 2 Floodlight pylons behind North corners */
    for (int side = -1; side <= 1; side += 2) {
        int32_t fx = side * (PITCH_HALF_X + 180);
        int32_t fz = -PITCH_HALF_Z - 540;
        draw_quad_f_ot(fx - 18, 860, fz, fx + 18, 860, fz, fx - 24, 380, fz, fx + 24, 380, fz, 70, 82, 110, 2032, 0);
        draw_quad_f_ot(fx - 80, 910, fz + 20, fx + 80, 910, fz + 20, fx - 80, 820, fz + 20, fx + 80, 820, fz + 20,
                       255, 250, 225, 2030, 0);
        draw_quad_f_ot(fx - 140, 950, fz + 30, fx + 140, 950, fz + 30, fx - 140, 770, fz + 30, fx + 140, 770, fz + 30,
                       120, 130, 165, 2028, 1);
    }

    /* Two 3D goals with thick white posts, crossbar, and rippling mesh nets */
    for (int side = -1; side <= 1; side += 2) {
        int32_t gx = side * PITCH_HALF_X;
        int32_t bx = gx + side * GOAL_DEPTH;
        int32_t ripple = (sim.ball.net_ripple > 0 && ((side == 1 && sim.ball.net_side == 1) || (side == -1 && sim.ball.net_side == 0)))
                         ? ((sim_sin(sim.global_tick * 420) * 18) >> 12) * side : 0;

        /* Back net */
        draw_quad_ft(bx + ripple, GOAL_HEIGHT, -GOAL_HALF_W, bx + ripple, GOAL_HEIGHT, GOAL_HALF_W,
                     bx + ripple, 0, -GOAL_HALF_W, bx + ripple, 0, GOAL_HALF_W,
                     1, 97, 62, 158, 175, 185, 195, -4, 1);
        /* Top net */
        draw_quad_ft(gx, GOAL_HEIGHT, -GOAL_HALF_W, bx + ripple, GOAL_HEIGHT, -GOAL_HALF_W,
                     gx, GOAL_HEIGHT,  GOAL_HALF_W, bx + ripple, GOAL_HEIGHT,  GOAL_HALF_W,
                     1, 97, 62, 158, 165, 178, 185, -4, 1);
        /* Side nets */
        draw_quad_ft(gx, GOAL_HEIGHT, -GOAL_HALF_W, bx + ripple, GOAL_HEIGHT, -GOAL_HALF_W,
                     gx, 0, -GOAL_HALF_W, bx + ripple, 0, -GOAL_HALF_W,
                     1, 97, 62, 158, 160, 175, 182, -2, 1);
        draw_quad_ft(gx, GOAL_HEIGHT,  GOAL_HALF_W, bx + ripple, GOAL_HEIGHT,  GOAL_HALF_W,
                     gx, 0,  GOAL_HALF_W, bx + ripple, 0,  GOAL_HALF_W,
                     1, 97, 62, 158, 160, 175, 182, -2, 1);

        /* Posts & crossbar */
        draw_box_3d(gx, GOAL_HEIGHT / 2, -GOAL_HALF_W, 8, GOAL_HEIGHT / 2, 8, 245, 248, 255, -10);
        draw_box_3d(gx, GOAL_HEIGHT / 2,  GOAL_HALF_W, 8, GOAL_HEIGHT / 2, 8, 245, 248, 255, -10);
        draw_box_3d(gx, GOAL_HEIGHT, 0, 8, 8, GOAL_HALF_W + 8, 250, 252, 255, -12);
    }
}

/* ---- Articulated 3D Players ---- */
static const RGB SKIN[4] = {
    { 242, 204, 168 },
    { 222, 178, 134 },
    { 170, 118,  80 },
    { 108,  72,  48 }
};

static void draw_player_3d(const Player *p, int team, int idx) {
    const TeamDef *td = &TEAMS[sim.team_id[team]];
    RGB jersey = (idx == 0) ? td->gk_shirt : td->shirt;
    RGB shorts = td->shorts;
    RGB skin   = SKIN[td->skin_tone & 3];
    int moving = (p->vx * p->vx + p->vz * p->vz) > 16;
    int swing  = moving ? ((sim_sin(p->anim_phase) * 18) >> 12) : 0;

    /* Ground contact shadow oval (explicitly above pitch lines, below player bodies) */
    draw_quad_f_ot(p->x - 24, 2, p->z - 16, p->x + 24, 2, p->z - 16,
                   p->x - 24, 2, p->z + 16, p->x + 24, 2, p->z + 16,
                   16, 42, 20, 1960, 1);

    /* Controlled player glowing ring indicator + floating arrow */
    int is_p1 = (team == 0 && idx == sim.controlled[0]);
    int is_p2 = (team == 1 && sim.p2_active && idx == sim.controlled[1]);
    if (is_p1 || is_p2) {
        uint8_t cr = is_p1 ? 45  : 255;
        uint8_t cg = is_p1 ? 245 : 190;
        uint8_t cb = is_p1 ? 110 : 35;
        draw_line_3d_ot(p->x - 36, 4, p->z, p->x, 4, p->z - 36, cr, cg, cb, 1958);
        draw_line_3d_ot(p->x, 4, p->z - 36, p->x + 36, 4, p->z, cr, cg, cb, 1958);
        draw_line_3d_ot(p->x + 36, 4, p->z, p->x, 4, p->z + 36, cr, cg, cb, 1958);
        draw_line_3d_ot(p->x, 4, p->z + 36, p->x - 36, 4, p->z, cr, cg, cb, 1958);
        int16_t ax, ay; int32_t az;
        if (project_pt(p->x, 165, p->z, &ax, &ay, &az)) {
            int bob = ((sim_sin(sim.global_tick * 160) * 3) >> 12);
            draw_rect(ax - 3, ay - 9 + bob, 6, 3, cr, cg, cb, 6, 0);
            draw_rect(ax - 1, ay - 6 + bob, 2, 3, cr, cg, cb, 6, 0);
            /* Shot power gauge above player while charging! */
            if (sim.charging[team]) {
                int bw = 24;
                int fill = (bw * sim.charge_val[team]) / 100;
                draw_rect(ax - bw / 2 - 1, ay - 16, bw + 2, 5, 10, 14, 24, 5, 0);
                uint8_t pr = (sim.charge_val[team] > 85) ? 255 : (sim.charge_val[team] > 55 ? 255 : 65);
                uint8_t pg = (sim.charge_val[team] > 85) ?  60 : (sim.charge_val[team] > 55 ? 215 : 235);
                draw_rect(ax - bw / 2, ay - 15, fill, 3, pr, pg, 40, 4, 0);
            }
        }
    }

    if (p->action_type == 2 || p->action_type == 3 || p->action_type == 4) {
        /* Slide tackle / GK dive flat pose */
        draw_box_3d(p->x, 22, p->z, 34, 14, 16, jersey.r, jersey.g, jersey.b, 0);
        draw_box_3d(p->x + (p->vx >= 0 ? -24 : 24), 24, p->z, 12, 12, 12, skin.r, skin.g, skin.b, 0);
        return;
    }

    /* Legs & boots */
    draw_box_3d(p->x - 9,  24, p->z + swing, 6, 20, 6, skin.r, skin.g, skin.b, 0);
    draw_box_3d(p->x + 9,  24, p->z - swing, 6, 20, 6, skin.r, skin.g, skin.b, 0);
    draw_box_3d(p->x - 9,   6, p->z + swing, 7,  6, 9, 24, 24, 28, 0);
    draw_box_3d(p->x + 9,   6, p->z - swing, 7,  6, 9, 24, 24, 28, 0);
    /* Shorts */
    draw_box_3d(p->x, 48, p->z, 17, 13, 12, shorts.r, shorts.g, shorts.b, 0);
    /* Jersey torso */
    draw_box_3d(p->x, 78, p->z, 19, 21, 13, jersey.r, jersey.g, jersey.b, 0);
    /* Team stripe/sash accent */
    if (td->stripe_style != 0) {
        draw_box_3d(p->x, 78, p->z + 13, 6, 18, 2, td->shirt2.r, td->shirt2.g, td->shirt2.b, -1);
    }
    /* Swinging arms */
    draw_box_3d(p->x - 24, 76, p->z - swing, 5, 16, 5, skin.r, skin.g, skin.b, 0);
    draw_box_3d(p->x + 24, 76, p->z + swing, 5, 16, 5, skin.r, skin.g, skin.b, 0);
    /* Head + hair cap */
    draw_box_3d(p->x, 114, p->z, 11, 12, 11, skin.r, skin.g, skin.b, 0);
    draw_box_3d(p->x, 124, p->z, 12,  4, 12, 30, 24, 20, -1);
}

static void draw_ball_3d(void) {
    const Ball *b = &sim.ball;
    /* Ground contact shadow shrinks with ball height */
    int32_t sh = 20 - b->y / 24;
    if (sh < 7) sh = 7;
    draw_quad_f_ot(b->x - sh, 3, b->z - sh, b->x + sh, 3, b->z - sh,
                   b->x - sh, 3, b->z + sh, b->x + sh, 3, b->z + sh,
                   10, 32, 14, 1958, 1);

    int16_t bx, by; int32_t bz;
    if (!project_pt(b->x, b->y + 8, b->z, &bx, &by, &bz)) return;
    int rad = (24 * 250) / (bz > 120 ? bz : 120);
    if (rad < 3) rad = 3;
    if (rad > 8) rad = 8;
    int ot_z = (bz >> 1) - 10;
    /* Crisp checkered soccer ball */
    draw_rect(bx - rad, by - rad, rad * 2, rad * 2, 248, 250, 252, ot_z, 0);
    draw_rect_outline(bx - rad, by - rad, rad * 2, rad * 2, 30, 36, 48, ot_z - 1);
    int px = ((b->spin_x >> 8) % (rad > 1 ? rad : 1)) - rad / 2;
    draw_rect(bx + px - 1, by - 1, 2, 2, 22, 24, 30, ot_z - 1, 0);
}

static void draw_confetti_3d(void) {
    static const RGB CC[8] = {
        {255,215,40}, {240,50,55}, {40,210,255}, {65,240,120},
        {255,130,30}, {255,255,255}, {210,80,255}, {255,240,120}
    };
    for (int i = 0; i < MAX_CONFETTI; i++) {
        const Confetti *c = &sim.confetti[i];
        if (!c->life) continue;
        int16_t sx, sy; int32_t sz;
        if (!project_pt(c->x, c->y, c->z, &sx, &sy, &sz)) continue;
        RGB col = CC[c->color_idx & 7];
        draw_rect(sx, sy, 3, 3, col.r, col.g, col.b, (sz >> 1) - 8, 0);
    }
}

/* ---- 3D Golden Cup for Trophy Ceremony ---- */
static void draw_golden_cup(int32_t angle) {
    setup_camera(0, 120, 0, 180, 720);
    draw_sky_gradient();
    /* Spotlight stage floor */
    draw_quad_f(-600, 0, -400, 600, 0, -400, -600, 0, 400, 600, 0, 400, 26, 36, 78, 80, 0);
    draw_quad_f(-180, 6, -180, 180, 6, -180, -180, 6, 180, 180, 6, 180, 60, 82, 165, 60, 0);

    int32_t cs = sim_cos(angle), sn = sim_sin(angle);
    /* Rotating pedestal + cup bowl segments */
    for (int i = 0; i < 8; i++) {
        int32_t a0 = angle + (i * 4096) / 8;
        int32_t a1 = angle + ((i + 1) * 4096) / 8;
        int32_t c0 = sim_cos(a0), s0 = sim_sin(a0);
        int32_t c1 = sim_cos(a1), s1 = sim_sin(a1);
        uint8_t shade = (uint8_t)(165 + ((sim_sin(a0 + 700) + 4096) * 90) / 8192);
        uint8_t g = (uint8_t)((shade * 212) / 255);
        uint8_t b = (uint8_t)((shade * 48) / 255);

        /* Base */
        draw_quad_f((c0*78)>>12, 46, (s0*78)>>12, (c1*78)>>12, 46, (s1*78)>>12,
                    (c0*92)>>12,  8, (s0*92)>>12, (c1*92)>>12,  8, (s1*92)>>12,
                    shade/2, g/2, b/2, 0, 0);
        /* Stem */
        draw_quad_f((c0*26)>>12, 148, (s0*26)>>12, (c1*26)>>12, 148, (s1*26)>>12,
                    (c0*34)>>12,  46, (s0*34)>>12, (c1*34)>>12,  46, (s1*34)>>12,
                    shade, g, b, 0, 0);
        /* Bowl */
        draw_quad_f((c0*118)>>12, 275, (s0*118)>>12, (c1*118)>>12, 275, (s1*118)>>12,
                    (c0*40)>>12,  148, (s0*40)>>12,  (c1*40)>>12,  148, (s1*40)>>12,
                    shade, g, b, 0, 0);
    }
    /* Cup handles */
    for (int side = -1; side <= 1; side += 2) {
        int32_t hx = (cs * side * 128) >> 12;
        int32_t hz = (sn * side * 128) >> 12;
        draw_box_3d(hx, 225, hz, 14, 34, 14, 248, 208, 42, -2);
    }
    draw_confetti_3d();
}

/* ---- HUD & UI Screens ---- */
static void draw_flag_icon(int x, int y, int w, int h, int team_id, int ot_z) {
    const TeamDef *td = &TEAMS[team_id];
    int bh = h / 3;
    draw_rect(x, y, w, bh, td->flag[0].r, td->flag[0].g, td->flag[0].b, ot_z, 0);
    draw_rect(x, y + bh, w, bh, td->flag[1].r, td->flag[1].g, td->flag[1].b, ot_z, 0);
    draw_rect(x, y + bh * 2, w, h - bh * 2, td->flag[2].r, td->flag[2].g, td->flag[2].b, ot_z, 0);
    draw_rect_outline(x, y, w, h, 240, 244, 255, ot_z - 1);
}

static void draw_title_bg(void) {
    /* Draw 320x240 8bpp title screen using three safe slices: 128 + 128 + 64 */
    static const struct { int x, w, u, tp; } SLICES[3] = {
        {   0, 128,   0, 0 },
        { 128, 128, 128, 0 },
        { 256,  64,   0, 1 },
    };
    for (int i = 0; i < 3; i++) {
        SPRT *sp = (SPRT *)alloc_prim(OT_LEN - 2, sizeof(SPRT));
        if (sp) {
            setSprt(sp);
            setXY0(sp, (int16_t)SLICES[i].x, 0);
            setWH(sp, (int16_t)SLICES[i].w, 240);
            setUV0(sp, (uint8_t)SLICES[i].u, 0);
            setRGB0(sp, 128, 128, 128);
            sp->clut = clut_title;
        }
        DR_TPAGE *tp = (DR_TPAGE *)alloc_prim(OT_LEN - 2, sizeof(DR_TPAGE));
        if (tp) setDrawTPage(tp, 0, 0, SLICES[i].tp ? tpage_title_r : tpage_title_l);
    }
}

static void draw_match_hud(void) {
    const TeamDef *t0 = &TEAMS[sim.team_id[0]];
    const TeamDef *t1 = &TEAMS[sim.team_id[1]];
    char buf[40];

    /* Top scoreboard pill */
    draw_rect(64, 7, 192, 18, 10, 16, 36, 12, 1);
    draw_rect_outline(64, 7, 192, 18, 255, 212, 60, 11);
    draw_rect(66, 9, 5, 14, t0->shirt.r, t0->shirt.g, t0->shirt.b, 10, 0);
    draw_rect(249, 9, 5, 14, t1->shirt.r, t1->shirt.g, t1->shirt.b, 10, 0);

    draw_text_s(75, 12, t0->code, 1, 245, 248, 255, 8, 1);
    sprintf(buf, "%u-%u", sim.score[0], sim.score[1]);
    draw_text_s(108, 12, buf, 1, 255, 224, 65, 8, 1);
    draw_text_s(138, 12, t1->code, 1, 245, 248, 255, 8, 1);

    int secs = sim.match_timer / 60;
    sprintf(buf, "%02d:%02d", secs / 60, secs % 60);
    draw_text_s(178, 12, buf, 1, 120, 240, 255, 8, 1);
    draw_text_s(216, 12, sim.p2_active ? "2P" : "AI", 1, 255, 180, 70, 8, 1);

    /* Bottom center pitch radar */
    int rx = 118, ry = 198, rw = 84, rh = 36;
    draw_rect(rx, ry, rw, rh, 12, 42, 22, 12, 1);
    draw_rect_outline(rx, ry, rw, rh, 215, 245, 220, 11);
    draw_rect(rx + rw / 2, ry, 1, rh, 215, 245, 220, 11, 0);
    for (int t = 0; t < 2; t++) {
        RGB col = (t == 0) ? t0->shirt : t1->shirt;
        for (int i = 0; i < PLAYERS_PER_TEAM; i++) {
            int px = rx + 2 + ((sim.players[t][i].x + PITCH_HALF_X) * (rw - 6)) / (PITCH_HALF_X * 2);
            int pz = ry + 2 + ((sim.players[t][i].z + PITCH_HALF_Z) * (rh - 6)) / (PITCH_HALF_Z * 2);
            draw_rect(px, pz, 3, 3, col.r, col.g, col.b, 9, 0);
        }
    }
    int bx = rx + 2 + ((sim.ball.x + PITCH_HALF_X) * (rw - 6)) / (PITCH_HALF_X * 2);
    int bz = ry + 2 + ((sim.ball.z + PITCH_HALF_Z) * (rh - 6)) / (PITCH_HALF_Z * 2);
    draw_rect(bx, bz, 3, 3, 255, 255, 255, 8, 0);

    /* Controlled player name badge */
    draw_text_s(8, 224, t0->players[sim.controlled[0]], 1, 130, 255, 165, 8, 1);
    if (sim.p2_active) {
        draw_text_s(252, 224, t1->players[sim.controlled[1]], 1, 255, 215, 95, 8, 1);
    }

    /* Phase pop banners */
    if (sim.phase == PHASE_GOAL) {
        draw_rect(48, 84, 224, 52, 12, 18, 48, 6, 1);
        draw_rect_outline(48, 84, 224, 52, 255, 220, 48, 5);
        draw_text_centered(94, "GOAL!", 3, 255, 225, 45, 3);
        const TeamDef *sc = &TEAMS[sim.team_id[sim.scorer_team]];
        sprintf(buf, "%s - %s", sc->code, sc->players[sim.scorer_idx]);
        draw_text_centered(120, buf, 1, 240, 250, 255, 3);
    } else if (sim.phase == PHASE_HALFTIME) {
        draw_rect(76, 98, 168, 28, 10, 16, 40, 6, 1);
        draw_rect_outline(76, 98, 168, 28, 120, 220, 255, 5);
        draw_text_centered(108, "HALF TIME", 2, 255, 245, 200, 3);
    } else if (sim.phase == PHASE_OUT) {
        draw_rect(96, 102, 128, 22, 10, 16, 40, 6, 1);
        draw_text_centered(110, "BALL OUT", 1, 255, 235, 130, 3);
    }
}

static void draw_screen_title(void) {
    draw_title_bg();
    draw_text_centered(24, "SUPER STRIKE 27", 3, 255, 224, 55, 3);
    draw_text_centered(52, "ROUND-ROBIN CUP  1P / 2P", 1, 220, 242, 255, 3);
    if ((sim.global_tick % 48) < 32) {
        draw_rect(72, 182, 176, 22, 12, 22, 56, 6, 1);
        draw_rect_outline(72, 182, 176, 22, 255, 212, 55, 5);
        draw_text_centered(190, "PRESS START OR X", 1, 255, 245, 195, 3);
    }
    draw_text_centered(222, "X:PASS  O:LOB/TACKLE  []:SHOOT  ^:THRU", 1, 185, 210, 235, 3);
}

static void draw_screen_setup(void) {
    static const char *DIFF_NAMES[DIFF_COUNT] = { "ROOKIE", "AMATEUR", "PRO", "LEGEND" };
    char buf[40];

    setup_camera(0, 0, 0, 880, 1580);
    draw_stadium();

    draw_rect(34, 24, 252, 192, 10, 16, 38, 12, 1);
    draw_rect_outline(34, 24, 252, 192, 255, 212, 60, 11);
    draw_text_centered(34, "CUP SETUP", 2, 255, 224, 58, 3);

    /* Row 0: Team */
    const TeamDef *td = &TEAMS[sim.user_team_id];
    int y0 = 68;
    if (sim.setup_row == 0) draw_rect(44, y0 - 4, 232, 34, 40, 72, 140, 9, 1);
    draw_flag_icon(54, y0 + 2, 26, 18, sim.user_team_id, 6);
    sprintf(buf, "< %s >", td->name);
    draw_text_s(90, y0 + 2, buf, 1, 255, 255, 255, 5, 1);
    sprintf(buf, "ATK:%u MID:%u DEF:%u SPD:%u", td->atk, td->mid, td->def, td->spd);
    draw_text_s(90, y0 + 16, buf, 1, 160, 230, 255, 5, 1);

    /* Row 1: Difficulty */
    int y1 = 108;
    if (sim.setup_row == 1) draw_rect(44, y1 - 4, 232, 22, 40, 72, 140, 9, 1);
    draw_text_s(54, y1 + 2, "DIFF:", 1, 200, 220, 245, 5, 1);
    sprintf(buf, "< %s >", DIFF_NAMES[sim.difficulty]);
    draw_text_s(110, y1 + 2, buf, 1, 255, 224, 65, 5, 1);

    /* Row 2: Cup size */
    int y2 = 138;
    if (sim.setup_row == 2) draw_rect(44, y2 - 4, 232, 22, 40, 72, 140, 9, 1);
    draw_text_s(54, y2 + 2, "SIZE:", 1, 200, 220, 245, 5, 1);
    sprintf(buf, "< %u TEAMS >", sim.cup_size);
    draw_text_s(110, y2 + 2, buf, 1, 120, 245, 175, 5, 1);

    /* Row 3: Start */
    int y3 = 172;
    draw_rect(86, y3, 148, 24, sim.setup_row == 3 ? 215 : 42, sim.setup_row == 3 ? 165 : 68, 28, 8, 0);
    draw_rect_outline(86, y3, 148, 24, 255, 235, 120, 7);
    draw_text_centered(y3 + 8, "START CUP", 1, sim.setup_row == 3 ? 18 : 240, sim.setup_row == 3 ? 22 : 245, 36, 4);
}

static void draw_screen_cup_hub(void) {
    char buf[48];
    uint8_t order[MAX_CUP_TEAMS];
    sim_get_sorted_standings(&sim, order);

    setup_camera(0, 0, 0, 880, 1580);
    draw_stadium();

    draw_rect(22, 14, 276, 212, 10, 16, 38, 12, 1);
    draw_rect_outline(22, 14, 276, 212, 255, 212, 60, 11);
    draw_text_centered(22, "CUP STANDINGS", 2, 255, 224, 58, 3);

    draw_text_s(32, 42, "RK TEAM  P  W  D  L  GD PTS", 1, 150, 225, 255, 5, 0);
    for (int i = 0; i < sim.cup_size; i++) {
        const Standing *st = &sim.standings[order[i]];
        const TeamDef *td = &TEAMS[st->team_id];
        int ry = 53 + i * 10;
        int is_user = (order[i] == 0);
        if (is_user) draw_rect(30, ry - 1, 260, 9, 42, 88, 145, 9, 1);
        int gd = (int)st->gf - (int)st->ga;
        sprintf(buf, "%2d %-3s  %2u %2u %2u %2u %+3d %3u",
                i + 1, td->code, st->played, st->won, st->drawn, st->lost, gd, st->pts);
        draw_text_s(32, ry, buf, 1, is_user ? 255 : 230, is_user ? 235 : 235, is_user ? 95 : 245, 5, 0);
    }

    /* Next fixture banner */
    if (sim.current_fixture < sim.num_fixtures) {
        const Fixture *f = &sim.fixtures[sim.current_fixture];
        uint8_t ht = (f->home_slot == 0) ? sim.cup_teams[f->home_slot] : sim.cup_teams[f->away_slot];
        uint8_t at = (f->home_slot == 0) ? sim.cup_teams[f->away_slot] : sim.cup_teams[f->home_slot];
        draw_rect(32, 168, 256, 26, 22, 34, 76, 9, 0);
        draw_rect_outline(32, 168, 256, 26, 120, 220, 255, 8);
        draw_flag_icon(40, 174, 20, 14, ht, 6);
        sprintf(buf, "NEXT: %s VS %s  [R%u]", TEAMS[ht].code, TEAMS[at].code, f->round + 1);
        draw_text_s(66, 177, buf, 1, 255, 255, 255, 5, 1);
    }

    sprintf(buf, "MODE: %s  (SELECT=TOGGLE)", sim.p2_active ? "P1 VS P2" : "P1 VS AI");
    draw_text_centered(200, buf, 1, 130, 245, 175, 4);
    draw_text_centered(212, "PRESS X / START TO KICK OFF", 1, 255, 224, 65, 4);
}

static void draw_screen_playing(void) {
    setup_camera(sim.cam_x, 0, sim.cam_z, 1040, 1520);
    draw_stadium();
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < PLAYERS_PER_TEAM; i++) {
            draw_player_3d(&sim.players[t][i], t, i);
        }
    }
    draw_ball_3d();
    draw_confetti_3d();
    draw_match_hud();
}

static void draw_screen_paused(void) {
    draw_screen_playing();
    draw_rect(76, 74, 168, 92, 10, 16, 38, 4, 1);
    draw_rect_outline(76, 74, 168, 92, 255, 212, 60, 3);
    draw_text_centered(84, "PAUSED", 2, 255, 224, 58, 2);
    draw_text_centered(116, sim.pause_sel == 0 ? "> RESUME <" : "  RESUME  ", 1, 255, 255, 255, 2);
    draw_text_centered(132, sim.pause_sel == 1 ? "> TO HUB <" : "  TO HUB  ", 1, 255, 185, 120, 2);
    draw_text_centered(150, "R1:SPRINT L1:SWITCH", 1, 160, 220, 245, 2);
}

static void draw_screen_fulltime(void) {
    char buf[40];
    draw_screen_playing();
    draw_rect(56, 70, 208, 96, 10, 16, 38, 4, 1);
    draw_rect_outline(56, 70, 208, 96, 255, 212, 60, 3);
    draw_text_centered(82, "FULL TIME", 2, 255, 224, 58, 2);
    sprintf(buf, "%s  %u - %u  %s",
            TEAMS[sim.team_id[0]].code, sim.score[0], sim.score[1], TEAMS[sim.team_id[1]].code);
    draw_text_centered(114, buf, 2, 255, 255, 255, 2);
    draw_text_centered(146, "PRESS X / START", 1, 140, 245, 180, 2);
}

static void draw_screen_trophy(void) {
    char buf[40];
    draw_golden_cup((int32_t)(sim.global_tick * 24));
    if (sim.user_rank == 1) {
        draw_text_centered(18, "CHAMPION!", 3, 255, 228, 55, 3);
    } else {
        sprintf(buf, "RANK #%u", sim.user_rank);
        draw_text_centered(18, buf, 3, 220, 242, 255, 3);
    }
    sprintf(buf, "%s - %u TEAMS CUP", TEAMS[sim.user_team_id].name, sim.cup_size);
    draw_text_centered(48, buf, 1, 255, 255, 255, 3);
    draw_text_centered(212, "PRESS START FOR NEW CUP", 1, 140, 245, 185, 3);
}

/* ---- Input mapping ---- */
static uint16_t read_pad(int port) {
    PADTYPE *pad = (PADTYPE *)pad_buff[port];
    if (pad->stat != 0) return 0;
    if (pad->type != PAD_ID_DIGITAL && pad->type != PAD_ID_ANALOG_STICK && pad->type != PAD_ID_ANALOG)
        return 0;
    uint16_t b = (uint16_t)(~pad->btn); /* active-low -> active-high */
    uint16_t out = 0;
    if (b & PAD_UP)       out |= IN_UP;
    if (b & PAD_DOWN)     out |= IN_DOWN;
    if (b & PAD_LEFT)     out |= IN_LEFT;
    if (b & PAD_RIGHT)    out |= IN_RIGHT;
    if (b & PAD_CROSS)    out |= IN_PASS;
    if (b & PAD_CIRCLE)   out |= IN_LOB;
    if (b & PAD_SQUARE)   out |= IN_SHOOT;
    if (b & PAD_TRIANGLE) out |= IN_THROUGH;
    if (b & PAD_R1)       out |= IN_SPRINT;
    if (b & PAD_L1)       out |= IN_SWITCH;
    if (b & PAD_START)    out |= IN_START;
    if (b & PAD_SELECT)   out |= IN_SELECT;
    return out;
}

/* ---- PS1 Init & Display ---- */
static void load_tim(const uint32_t *data, TIM_IMAGE *tim) {
    GetTimInfo(data, tim);
    if (tim->mode & 0x8) LoadImage(tim->crect, tim->caddr);
    LoadImage(tim->prect, tim->paddr);
    DrawSync(0);
}

static void init_hw(void) {
    TIM_IMAGE tim;
    ResetGraph(0);
    SetDefDispEnv(&db[0].disp, 0, 0, SCREEN_XRES, SCREEN_YRES);
    SetDefDrawEnv(&db[0].draw, 0, SCREEN_YRES, SCREEN_XRES, SCREEN_YRES);
    setRGB0(&db[0].draw, 8, 14, 38);
    db[0].draw.isbg = 1;
    db[0].draw.dtd  = 1;

    SetDefDispEnv(&db[1].disp, 0, SCREEN_YRES, SCREEN_XRES, SCREEN_YRES);
    SetDefDrawEnv(&db[1].draw, 0, 0, SCREEN_XRES, SCREEN_YRES);
    setRGB0(&db[1].draw, 8, 14, 38);
    db[1].draw.isbg = 1;
    db[1].draw.dtd  = 1;

    db_active = 0;
    next_pri = db[0].p;
    ClearOTagR(db[0].ot, OT_LEN);
    ClearOTagR(db[1].ot, OT_LEN);
    PutDrawEnv(&db[0].draw);
    SetDispMask(1);

    InitGeom();
    gte_SetGeomOffset(CENTERX, CENTERY);
    gte_SetGeomScreen(250);

    load_tim(tim_title, &tim);
    tpage_title_l = getTPage(tim.mode & 3, 0, 320, 0);
    tpage_title_r = getTPage(tim.mode & 3, 0, 448, 0);
    clut_title    = getClut(tim.crect->x, tim.crect->y);

    load_tim(tim_stadium, &tim);
    tpage_stad = getTPage(tim.mode & 3, 0, tim.prect->x, tim.prect->y);
    clut_stad  = getClut(tim.crect->x, tim.crect->y);

    SpuInit();
    SPU_MASTER_VOL_L = 0x3fff;
    SPU_MASTER_VOL_R = 0x3fff;
    sfx_addr[0] = spu_upload(vag_kick,    &sfx_sr[0]);
    sfx_addr[1] = spu_upload(vag_shoot,   &sfx_sr[1]);
    sfx_addr[2] = spu_upload(vag_whistle, &sfx_sr[2]);
    sfx_addr[3] = spu_upload(vag_post,    &sfx_sr[3]);
    sfx_addr[4] = spu_upload(vag_cheer,   &sfx_sr[4]);
    sfx_addr[5] = spu_upload(vag_click,   &sfx_sr[5]);

    InitPAD(pad_buff[0], 34, pad_buff[1], 34);
    StartPAD();
    ChangeClearPAD(0);
}

static void flip_display(void) {
    DrawSync(0);
    VSync(0);
    PutDispEnv(&db[db_active ^ 1].disp);
    PutDrawEnv(&db[db_active].draw);
    DrawOTag(db[db_active].ot + (OT_LEN - 1));
    db_active ^= 1;
    next_pri = db[db_active].p;
    ClearOTagR(db[db_active].ot, OT_LEN);
}

int main(void) {
    init_hw();
    sim_init(&sim, 20270101u);

    for (;;) {
        uint16_t in0 = read_pad(0);
        uint16_t in1 = read_pad(1);
        sim_step(&sim, in0, in1);
        process_sfx(sim.sfx_events);

        switch (sim.screen) {
            case SCREEN_TITLE:    draw_screen_title();    break;
            case SCREEN_SETUP:    draw_screen_setup();    break;
            case SCREEN_CUP_HUB:  draw_screen_cup_hub();  break;
            case SCREEN_PLAYING:  draw_screen_playing();  break;
            case SCREEN_PAUSED:   draw_screen_paused();   break;
            case SCREEN_FULLTIME: draw_screen_fulltime(); break;
            case SCREEN_TROPHY:   draw_screen_trophy();   break;
        }
        flip_display();
    }
    return 0;
}
