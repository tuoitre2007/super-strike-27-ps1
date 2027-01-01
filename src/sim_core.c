#include "sim_core.h"
#include <string.h>

/* ---- Fast fixed-point math (zero FPU, safe for PS1 MIPS R3000A) ---- */

/* Quarter-wave sine table: 65 entries representing sin(0..pi/2) * 4096 */
static const int16_t SIN_Q[65] = {
       0,  100,  201,  301,  401,  501,  601,  700,
     799,  897,  995, 1092, 1189, 1285, 1380, 1474,
    1567, 1659, 1751, 1841, 1930, 2018, 2105, 2191,
    2275, 2358, 2440, 2520, 2598, 2675, 2751, 2824,
    2896, 2967, 3035, 3102, 3166, 3229, 3290, 3349,
    3406, 3461, 3513, 3564, 3612, 3659, 3703, 3745,
    3784, 3822, 3857, 3889, 3920, 3948, 3973, 3996,
    4017, 4036, 4052, 4065, 4076, 4085, 4091, 4094,
    4096
};

int32_t sim_sin(int32_t ang) {
    int32_t a = ang & 4095;
    int32_t q = a >> 10;       /* 0..3 */
    int32_t i = a & 1023;      /* 0..1023 */
    int32_t idx = i >> 4;      /* 0..63 */
    int32_t frac = i & 15;
    int32_t v0, v1, v;

    if (q == 0 || q == 2) {
        v0 = SIN_Q[idx];
        v1 = SIN_Q[idx + 1];
    } else {
        v0 = SIN_Q[64 - idx];
        v1 = SIN_Q[63 - idx];
    }
    v = v0 + (((v1 - v0) * frac) >> 4);
    return (q >= 2) ? -v : v;
}

int32_t sim_cos(int32_t ang) {
    return sim_sin(ang + 1024);
}

int32_t sim_isqrt(uint32_t v) {
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > v) bit >>= 2;
    while (bit != 0) {
        if (v >= res + bit) {
            v -= res + bit;
            res = (res >> 1) + bit;
        } else {
            res >>= 1;
        }
        bit >>= 2;
    }
    return (int32_t)res;
}

/* Fast integer atan2 returning 0..4095 (0=+X, 1024=+Z, 2048=-X, 3072=-Z) */
int32_t sim_atan2(int32_t z, int32_t x) {
    if (x == 0 && z == 0) return 0;
    int32_t az = z < 0 ? -z : z;
    int32_t ax = x < 0 ? -x : x;
    int32_t r, angle;
    if (ax >= az) {
        r = (az * 512) / (ax ? ax : 1);
        angle = r - ((r * (512 - r)) >> 11); /* smooth octant approx */
        if (angle < 0) angle = 0;
        if (angle > 512) angle = 512;
        if (x >= 0 && z >= 0) return angle;
        if (x <  0 && z >= 0) return 2048 - angle;
        if (x <  0 && z <  0) return 2048 + angle;
        return (4096 - angle) & 4095;
    } else {
        r = (ax * 512) / (az ? az : 1);
        angle = r - ((r * (512 - r)) >> 11);
        if (angle < 0) angle = 0;
        if (angle > 512) angle = 512;
        if (x >= 0 && z >= 0) return 1024 - angle;
        if (x <  0 && z >= 0) return 1024 + angle;
        if (x <  0 && z <  0) return 3072 - angle;
        return (3072 + angle) & 4095;
    }
}

static int32_t iabs(int32_t v) { return v < 0 ? -v : v; }
static int32_t iclamp(int32_t v, int32_t lo, int32_t hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

static int32_t angle_diff(int32_t target, int32_t cur) {
    int32_t d = (target - cur) & 4095;
    if (d > 2048) d -= 4096;
    return d;
}

static uint32_t rng_next(SimState *s) {
    uint32_t x = s->rng_state;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng_state = x ? x : 0x1234567u;
    return s->rng_state;
}

static int32_t rng_range(SimState *s, int32_t lo, int32_t hi) {
    if (hi <= lo) return lo;
    return lo + (int32_t)(rng_next(s) % (uint32_t)(hi - lo + 1));
}

int32_t sim_attack_dir(const SimState *s, int team) {
    int32_t base = (team == 0) ? 1 : -1;
    return s->side_sign ? -base : base;
}

/* ---- Difficulty tuning parameters ---- */
typedef struct {
    int32_t ai_spd_pct;     /* AI movement speed % */
    int32_t ai_react;       /* frames of GK/defender hesitation */
    int32_t pass_err;       /* angle error in PS1 units */
    int32_t shot_err;       /* aim offset error at goal */
    int32_t gk_speed;       /* GK lateral speed */
    int32_t gk_dive_range;  /* GK dive reach */
    int32_t press_dist;     /* aggressive chase radius */
} DiffCfg;

static const DiffCfg DIFF_CFG[DIFF_COUNT] = {
    /* ROOKIE  */ {  82, 11, 200, 120, 15, 130, 500 },
    /* AMATEUR */ {  92,  7, 115,  72, 19, 155, 650 },
    /* PRO     */ { 101,  4,  58,  38, 22, 178, 800 },
    /* LEGEND  */ { 109,  2,  24,  18, 26, 198, 960 },
};

/* ---- 7v7 base formation offsets relative to attacking +X ---- */
static const struct {
    int16_t bx, bz; /* base anchor (home attacking +X) */
    uint8_t role;
} FORM7[PLAYERS_PER_TEAM] = {
    { -1550,    0, 0 }, /* 0: GK */
    {  -980, -390, 1 }, /* 1: LCB */
    {  -980,  390, 1 }, /* 2: RCB */
    {  -380, -520, 2 }, /* 3: LM */
    {  -380,  520, 2 }, /* 4: RM */
    {  -140, -180, 3 }, /* 5: ST1 */
    {  -140,  180, 3 }, /* 6: ST2 */
};

static void spawn_confetti(SimState *s, int32_t x, int32_t y, int32_t z, int count) {
    int spawned = 0;
    for (int i = 0; i < MAX_CONFETTI && spawned < count; i++) {
        Confetti *c = &s->confetti[i];
        if (c->life == 0) {
            c->x = x + rng_range(s, -220, 220);
            c->y = y + rng_range(s, 0, 180);
            c->z = z + rng_range(s, -220, 220);
            c->vx = rng_range(s, -16, 16);
            c->vy = rng_range(s, 14, 34);
            c->vz = rng_range(s, -16, 16);
            c->color_idx = (uint8_t)(rng_next(s) & 7);
            c->life = (uint8_t)rng_range(s, 65, 130);
            spawned++;
        }
    }
}

static void update_confetti(SimState *s) {
    for (int i = 0; i < MAX_CONFETTI; i++) {
        Confetti *c = &s->confetti[i];
        if (!c->life) continue;
        c->x += c->vx;
        c->y += c->vy;
        c->z += c->vz;
        c->vy -= 1;
        if (c->y < 0) { c->y = 0; c->vx = 0; c->vz = 0; c->vy = 0; }
        c->life--;
    }
}

static void reset_positions(SimState *s, int kickoff_team) {
    s->ball.x = 0;
    s->ball.y = BALL_RADIUS;
    s->ball.z = 0;
    s->ball.vx = s->ball.vy = s->ball.vz = 0;
    s->ball.spin_x = s->ball.spin_y = s->ball.spin_z = 0;
    s->ball.owner_team = -1;
    s->ball.owner_idx = -1;
    s->ball.pickup_lock = 10;
    s->charging[0] = s->charging[1] = 0;
    s->charge_val[0] = s->charge_val[1] = 0;

    for (int t = 0; t < 2; t++) {
        int32_t dir = sim_attack_dir(s, t);
        const TeamDef *td = &TEAMS[s->team_id[t]];
        for (int i = 0; i < PLAYERS_PER_TEAM; i++) {
            Player *p = &s->players[t][i];
            int32_t hx = FORM7[i].bx * dir;
            int32_t hz = FORM7[i].bz * dir;
            if (t == kickoff_team && i == 5) {
                hx = -48 * dir;
                hz = 0;
            } else if (t == kickoff_team && i == 6) {
                hx = -90 * dir;
                hz = 190 * dir;
            } else if (t != kickoff_team && (i == 5 || i == 6)) {
                hx = -360 * dir;
                hz = (i == 5 ? -200 : 200) * dir;
            }
            p->x = hx;
            p->z = hz;
            p->home_x = FORM7[i].bx * dir;
            p->home_z = FORM7[i].bz * dir;
            p->vx = p->vz = 0;
            p->yaw = (dir > 0) ? 0 : 2048;
            p->role = FORM7[i].role;
            p->stamina = 1024;
            p->action_timer = 0;
            p->action_type = 0;
            int var = (i * 3) % 7 - 3;
            p->spd_stat = (uint8_t)iclamp((int32_t)td->spd + var, 62, 98);
            p->sht_stat = (uint8_t)iclamp((int32_t)(i >= 5 ? td->atk : td->mid) + var, 60, 98);
            p->def_stat = (uint8_t)iclamp((int32_t)(i == 0 ? td->gk : td->def) + var, 60, 98);
        }
        s->controlled[t] = 5;
    }
    s->kickoff_team = (uint8_t)kickoff_team;
    s->cam_x = 0;
    s->cam_z = 0;
}

static void generate_round_robin(SimState *s) {
    /* Circle Method for even cup_size (6, 8, or 10) */
    uint8_t n = s->cup_size;
    uint8_t slots[MAX_CUP_TEAMS];
    for (uint8_t i = 0; i < n; i++) slots[i] = i;

    uint8_t fi = 0;
    for (uint8_t round = 0; round < n - 1; round++) {
        for (uint8_t m = 0; m < n / 2; m++) {
            uint8_t a = slots[m];
            uint8_t b = slots[n - 1 - m];
            Fixture *f = &s->fixtures[fi++];
            if ((round + m) & 1) {
                f->home_slot = b;
                f->away_slot = a;
            } else {
                f->home_slot = a;
                f->away_slot = b;
            }
            f->home_goals = 0;
            f->away_goals = 0;
            f->played = 0;
            f->round = round;
        }
        /* Rotate slots[1..n-1] clockwise */
        uint8_t last = slots[n - 1];
        for (uint8_t i = n - 1; i > 1; i--) slots[i] = slots[i - 1];
        slots[1] = last;
    }
    s->num_fixtures = fi;
    s->current_fixture = 0;
}

static void record_result(SimState *s, Fixture *f, uint8_t hg, uint8_t ag) {
    f->home_goals = hg;
    f->away_goals = ag;
    f->played = 1;
    Standing *sh = &s->standings[f->home_slot];
    Standing *sa = &s->standings[f->away_slot];
    sh->played++;
    sa->played++;
    sh->gf += hg; sh->ga += ag;
    sa->gf += ag; sa->ga += hg;
    if (hg > ag) {
        sh->won++; sh->pts += 3;
        sa->lost++;
    } else if (ag > hg) {
        sa->won++; sa->pts += 3;
        sh->lost++;
    } else {
        sh->drawn++; sh->pts += 1;
        sa->drawn++; sa->pts += 1;
    }
}

void sim_simulate_cpu_match(SimState *s, Fixture *f) {
    if (f->played) return;
    const TeamDef *th = &TEAMS[s->cup_teams[f->home_slot]];
    const TeamDef *ta = &TEAMS[s->cup_teams[f->away_slot]];
    int32_t rh = (th->atk * 2 + th->mid + th->def + th->gk) / 5;
    int32_t ra = (ta->atk * 2 + ta->mid + ta->def + ta->gk) / 5;
    int32_t diff = rh - ra;
    int32_t hg = rng_range(s, 0, 2) + (diff > 4 ? 1 : 0) + (rng_range(s, 0, 99) < (38 + diff * 2) ? 1 : 0);
    int32_t ag = rng_range(s, 0, 2) + (diff < -4 ? 1 : 0) + (rng_range(s, 0, 99) < (34 - diff * 2) ? 1 : 0);
    hg = iclamp(hg, 0, 5);
    ag = iclamp(ag, 0, 5);
    record_result(s, f, (uint8_t)hg, (uint8_t)ag);
}

static void advance_to_next_user_fixture(SimState *s) {
    while (s->current_fixture < s->num_fixtures) {
        Fixture *f = &s->fixtures[s->current_fixture];
        if (!f->played) {
            if (f->home_slot == 0 || f->away_slot == 0) return;
            sim_simulate_cpu_match(s, f);
        }
        s->current_fixture++;
    }
    /* Cup finished! Determine user rank */
    uint8_t order[MAX_CUP_TEAMS];
    sim_get_sorted_standings(s, order);
    s->user_rank = 1;
    for (uint8_t i = 0; i < s->cup_size; i++) {
        if (order[i] == 0) { s->user_rank = i + 1; break; }
    }
    s->screen = SCREEN_TROPHY;
    s->sfx_events |= SFX_CHEER | SFX_WHISTLE;
    spawn_confetti(s, 0, 220, 0, 48);
}

void sim_get_sorted_standings(const SimState *s, uint8_t order[MAX_CUP_TEAMS]) {
    for (uint8_t i = 0; i < s->cup_size; i++) order[i] = i;
    for (uint8_t i = 0; i < s->cup_size; i++) {
        for (uint8_t j = i + 1; j < s->cup_size; j++) {
            const Standing *a = &s->standings[order[i]];
            const Standing *b = &s->standings[order[j]];
            int32_t gda = (int32_t)a->gf - (int32_t)a->ga;
            int32_t gdb = (int32_t)b->gf - (int32_t)b->ga;
            int swap = 0;
            if (b->pts != a->pts) swap = (b->pts > a->pts);
            else if (gdb != gda) swap = (gdb > gda);
            else if (b->gf != a->gf) swap = (b->gf > a->gf);
            else swap = (order[j] < order[i]);
            if (swap) {
                uint8_t tmp = order[i];
                order[i] = order[j];
                order[j] = tmp;
            }
        }
    }
}

void sim_init(SimState *s, uint32_t seed) {
    memset(s, 0, sizeof(*s));
    s->rng_state = seed ? seed : 0xC0FFEE27u;
    s->screen = SCREEN_TITLE;
    s->difficulty = DIFF_AMATEUR;
    s->user_team_id = 0; /* Vietnam default! */
    s->cup_size = 8;
    s->p2_active = 0;
    s->setup_row = 0;
    s->team_id[0] = 0; /* VIE */
    s->team_id[1] = 4; /* BRA demo background match */
    reset_positions(s, 0);
}

void sim_start_cup(SimState *s) {
    if (s->cup_size != 6 && s->cup_size != 8 && s->cup_size != 10) s->cup_size = 8;
    /* Slot 0 is always the user's team */
    s->cup_teams[0] = s->user_team_id;
    uint8_t pool[NUM_TEAMS];
    uint8_t pn = 0;
    for (uint8_t i = 0; i < NUM_TEAMS; i++) {
        if (i != s->user_team_id) pool[pn++] = i;
    }
    /* Deterministic shuffle of opponents */
    for (int i = pn - 1; i > 0; i--) {
        int j = rng_range(s, 0, i);
        uint8_t tmp = pool[i]; pool[i] = pool[j]; pool[j] = tmp;
    }
    for (uint8_t i = 1; i < s->cup_size; i++) {
        s->cup_teams[i] = pool[i - 1];
    }
    memset(s->standings, 0, sizeof(s->standings));
    for (uint8_t i = 0; i < s->cup_size; i++) {
        s->standings[i].team_id = s->cup_teams[i];
    }
    generate_round_robin(s);
    advance_to_next_user_fixture(s);
    s->screen = SCREEN_CUP_HUB;
    s->sfx_events |= SFX_CLICK;
}

void sim_start_next_match(SimState *s) {
    if (s->current_fixture >= s->num_fixtures) return;
    Fixture *f = &s->fixtures[s->current_fixture];
    /* Always put user (slot 0) on team 0 (P1) for intuitive controls! */
    if (f->home_slot == 0) {
        s->team_id[0] = s->cup_teams[f->home_slot];
        s->team_id[1] = s->cup_teams[f->away_slot];
    } else {
        s->team_id[0] = s->cup_teams[f->away_slot];
        s->team_id[1] = s->cup_teams[f->home_slot];
    }
    s->score[0] = s->score[1] = 0;
    s->side_sign = 0;
    s->match_timer = 0;
    s->phase = PHASE_KICKOFF;
    s->phase_timer = 45;
    s->ball.net_ripple = 0;
    reset_positions(s, 0);
    s->screen = SCREEN_PLAYING;
    s->sfx_events |= SFX_WHISTLE;
}

/* ---- Gameplay actions ---- */
static void kick_ball(SimState *s, int team, int idx, int32_t vx, int32_t vy, int32_t vz, int is_shot) {
    s->ball.owner_team = -1;
    s->ball.owner_idx = -1;
    s->ball.last_touch_team = (int8_t)team;
    s->ball.last_touch_idx = (int8_t)idx;
    s->ball.vx = vx;
    s->ball.vy = vy;
    s->ball.vz = vz;
    s->ball.pickup_lock = is_shot ? 16 : 12;
    s->players[team][idx].action_type = 1;
    s->players[team][idx].action_timer = 12;
    s->players[team][idx].yaw = (int16_t)sim_atan2(vz, vx);
    s->sfx_events |= is_shot ? SFX_SHOOT : SFX_KICK;
}

static int find_best_pass_target(const SimState *s, int team, int passer, int32_t aim_x, int32_t aim_z, int through) {
    const Player *p = &s->players[team][passer];
    int32_t dir = sim_attack_dir(s, team);
    int best = -1;
    int32_t best_score = -1000000;
    for (int i = 1; i < PLAYERS_PER_TEAM; i++) {
        if (i == passer) continue;
        const Player *tm = &s->players[team][i];
        int32_t dx = tm->x - p->x;
        int32_t dz = tm->z - p->z;
        int32_t dist = sim_isqrt((uint32_t)(dx * dx + dz * dz));
        if (dist < 110 || dist > 1950) continue;
        int32_t dot = (dx * aim_x + dz * aim_z) / (dist ? dist : 1); /* -4096..+4096 */
        int32_t score = dot - (dist / 3);
        if (through && (dx * dir > 80)) score += 900;
        if (dot < -500) score -= 1800;
        if (score > best_score) {
            best_score = score;
            best = i;
        }
    }
    if (best < 0) {
        /* Fallback to closest outfield teammate */
        int32_t min_d = 999999;
        for (int i = 1; i < PLAYERS_PER_TEAM; i++) {
            if (i == passer) continue;
            int32_t dx = s->players[team][i].x - p->x;
            int32_t dz = s->players[team][i].z - p->z;
            int32_t d = sim_isqrt((uint32_t)(dx * dx + dz * dz));
            if (d < min_d) { min_d = d; best = i; }
        }
    }
    return best;
}

static void perform_pass(SimState *s, int team, int passer, int32_t aim_x, int32_t aim_z, int through, int lob, int err_ang) {
    int tm_idx = find_best_pass_target(s, team, passer, aim_x, aim_z, through);
    int32_t dir = sim_attack_dir(s, team);
    const Player *p = &s->players[team][passer];
    int32_t tx, tz;
    if (tm_idx >= 0) {
        tx = s->players[team][tm_idx].x + (through ? dir * 210 : 0);
        tz = s->players[team][tm_idx].z;
    } else {
        tx = p->x + (aim_x * 400) / 4096;
        tz = p->z + (aim_z * 400) / 4096;
    }
    int32_t dx = tx - s->ball.x;
    int32_t dz = tz - s->ball.z;
    int32_t dist = sim_isqrt((uint32_t)(dx * dx + dz * dz));
    if (dist < 1) dist = 1;
    int32_t ang = sim_atan2(dz, dx);
    if (err_ang > 0) ang += rng_range(s, -err_ang, err_ang);

    int32_t spd = lob ? iclamp(18 + dist / 48, 22, 42)
                : through ? iclamp(22 + dist / 40, 26, 48)
                : iclamp(20 + dist / 44, 24, 44);
    int32_t vy = lob ? iclamp(12 + dist / 150, 12, 20) : 2;
    kick_ball(s, team, passer, (sim_cos(ang) * spd) >> 12, vy, (sim_sin(ang) * spd) >> 12, 0);
    if (tm_idx >= 1 && (team == 0 || s->p2_active)) {
        s->controlled[team] = (uint8_t)tm_idx;
    }
}

static void perform_shot(SimState *s, int team, int shooter, int32_t power, int32_t aim_z_dir, int err_z) {
    int32_t dir = sim_attack_dir(s, team);
    const Player *p = &s->players[team][shooter];
    int32_t gx = PITCH_HALF_X * dir;
    /* Aim toward corner based on input Z direction */
    int32_t gz = aim_z_dir * (GOAL_HALF_W - 44);
    if (err_z > 0) gz += rng_range(s, -err_z, err_z);
    /* Stat bonus reduces scatter */
    int32_t dx = gx - s->ball.x;
    int32_t dz = gz - s->ball.z;
    int32_t dist = sim_isqrt((uint32_t)(dx * dx + dz * dz));
    if (dist < 1) dist = 1;
    int32_t ang = sim_atan2(dz, dx);

    int32_t stat_boost = ((int32_t)p->sht_stat - 72) / 6;
    int32_t spd = iclamp(26 + (power * 24) / 100 + stat_boost, 24, 52);
    /* Satisfying arc: sweet spot stays under crossbar; >94 can fly high */
    int32_t vy = 3 + (power * 12) / 100;
    if (power > 94) vy += 6;
    if (dist > 950) vy += 2;

    kick_ball(s, team, shooter, (sim_cos(ang) * spd) >> 12, vy, (sim_sin(ang) * spd) >> 12, 1);
    s->ball.spin_y = (int32_t)(-aim_z_dir * (power / 22)); /* gentle curl! */
    s->charging[team] = 0;
    s->charge_val[team] = 0;
}

static int find_closest_outfield(const SimState *s, int team, int exclude_idx) {
    int best = 1;
    int32_t min_d = 9999999;
    for (int i = 1; i < PLAYERS_PER_TEAM; i++) {
        if (i == exclude_idx) continue;
        int32_t dx = s->players[team][i].x - s->ball.x;
        int32_t dz = s->players[team][i].z - s->ball.z;
        int32_t d = dx * dx + dz * dz;
        if (d < min_d) { min_d = d; best = i; }
    }
    return best;
}

static void move_player_toward(Player *p, int32_t tx, int32_t tz, int32_t max_spd) {
    int32_t dx = tx - p->x;
    int32_t dz = tz - p->z;
    int32_t dist = sim_isqrt((uint32_t)(dx * dx + dz * dz));
    if (dist < 14) {
        p->vx = (p->vx * 3) >> 2;
        p->vz = (p->vz * 3) >> 2;
        return;
    }
    int32_t tvx = (dx * max_spd) / dist;
    int32_t tvz = (dz * max_spd) / dist;
    p->vx += (tvx - p->vx) / 2;
    p->vz += (tvz - p->vz) / 2;
    p->x += p->vx;
    p->z += p->vz;
    int32_t target_yaw = sim_atan2(dz, dx);
    int32_t dy = angle_diff(target_yaw, p->yaw);
    p->yaw = (int16_t)((p->yaw + iclamp(dy, -260, 260)) & 4095);
    p->anim_phase = (uint16_t)((p->anim_phase + max_spd * 12) & 4095);
}

static void apply_human_control(SimState *s, int team, uint16_t inp, uint16_t prev) {
    uint16_t pressed = inp & (uint16_t)(~prev);
    uint16_t released = prev & (uint16_t)(~inp);
    int idx = s->controlled[team];
    Player *p = &s->players[team][idx];
    int32_t dir = sim_attack_dir(s, team);

    if (pressed & IN_SWITCH) {
        int next = find_closest_outfield(s, team, (s->ball.owner_team == team) ? -1 : idx);
        s->controlled[team] = (uint8_t)next;
        idx = next;
        p = &s->players[team][idx];
    }

    int32_t ix = 0, iz = 0;
    if (inp & IN_LEFT)  ix -= 1;
    if (inp & IN_RIGHT) ix += 1;
    if (inp & IN_UP)    iz -= 1;
    if (inp & IN_DOWN)  iz += 1;

    int has_ball = (s->ball.owner_team == team && s->ball.owner_idx == idx);

    if (p->action_timer > 0 && p->action_type == 2) {
        /* Sliding tackle lunge */
        p->x += p->vx;
        p->z += p->vz;
        p->vx = (p->vx * 7) / 8;
        p->vz = (p->vz * 7) / 8;
        return;
    }
    if (p->action_timer > 0 && p->action_type == 5) {
        /* Stunned briefly */
        p->vx = (p->vx * 3) / 4;
        p->vz = (p->vz * 3) / 4;
        return;
    }

    /* Movement speed with sprint & dribble slight slowdown */
    int32_t base_spd = 13 + (p->spd_stat - 65) / 10; /* ~13..16 */
    if (has_ball) base_spd -= 1;
    if ((inp & IN_SPRINT) && p->stamina > 80 && (ix || iz)) {
        base_spd += 3;
        p->stamina = (p->stamina > 7) ? p->stamina - 7 : 0;
    } else if (p->stamina < 1024) {
        p->stamina += 4;
    }

    if (ix || iz) {
        int32_t norm = (ix && iz) ? 2896 : 4096;
        int32_t tvx = (ix * base_spd * norm) >> 12;
        int32_t tvz = (iz * base_spd * norm) >> 12;
        p->vx += (tvx - p->vx) / 2;
        p->vz += (tvz - p->vz) / 2;
        p->x += p->vx;
        p->z += p->vz;
        int32_t tyaw = sim_atan2(iz, ix);
        int32_t dy = angle_diff(tyaw, p->yaw);
        p->yaw = (int16_t)((p->yaw + iclamp(dy, -320, 320)) & 4095);
        p->anim_phase = (uint16_t)((p->anim_phase + base_spd * 12) & 4095);
    } else {
        p->vx = (p->vx * 2) / 3;
        p->vz = (p->vz * 2) / 3;
        p->x += p->vx;
        p->z += p->vz;
    }

    if (has_ball) {
        int32_t aim_x = ix ? ix * 4096 : sim_cos(p->yaw);
        int32_t aim_z = iz ? iz * 4096 : sim_sin(p->yaw);
        if (pressed & IN_PASS) {
            perform_pass(s, team, idx, aim_x, aim_z, 0, 0, 0);
        } else if (pressed & IN_THROUGH) {
            perform_pass(s, team, idx, aim_x, aim_z, 1, 0, 0);
        } else if (pressed & IN_LOB) {
            perform_pass(s, team, idx, aim_x, aim_z, 0, 1, 0);
        } else if (pressed & IN_SHOOT) {
            s->charging[team] = 1;
            s->charge_val[team] = 18;
        } else if (s->charging[team]) {
            if (inp & IN_SHOOT) {
                if (s->charge_val[team] < 100) s->charge_val[team] += 3;
            }
            if ((released & IN_SHOOT) || s->charge_val[team] >= 100) {
                int32_t aim_zd = (inp & IN_UP) ? -1 : ((inp & IN_DOWN) ? 1 : 0);
                perform_shot(s, team, idx, s->charge_val[team], aim_zd, 36);
            }
        }
    } else {
        s->charging[team] = 0;
        s->charge_val[team] = 0;
        if (pressed & IN_PASS) {
            s->controlled[team] = (uint8_t)find_closest_outfield(s, team, idx);
        } else if (pressed & IN_LOB) {
            /* Slide tackle! */
            int32_t dx = s->ball.x - p->x;
            int32_t dz = s->ball.z - p->z;
            int32_t tang = (ix || iz) ? sim_atan2(iz, ix) : sim_atan2(dz, dx);
            p->yaw = (int16_t)tang;
            p->vx = (sim_cos(tang) * 28) >> 12;
            p->vz = (sim_sin(tang) * 28) >> 12;
            p->action_type = 2;
            p->action_timer = 15;
            s->sfx_events |= SFX_KICK;
        } else if (inp & IN_SHOOT) {
            /* Smart Press / Chase ball */
            move_player_toward(p, s->ball.x, s->ball.z, base_spd + 2);
        }
    }
    (void)dir;
}

static void update_goalkeeper(SimState *s, int team) {
    Player *gk = &s->players[team][0];
    const DiffCfg *dc = &DIFF_CFG[s->difficulty];
    int32_t dir = sim_attack_dir(s, team);
    int32_t goal_x = -PITCH_HALF_X * dir + 62 * dir;

    if (gk->action_timer > 0) {
        gk->x += gk->vx;
        gk->z += gk->vz;
        gk->vx = (gk->vx * 7) / 8;
        gk->vz = (gk->vz * 7) / 8;
        gk->z = iclamp(gk->z, -GOAL_HALF_W + 8, GOAL_HALF_W - 8);
        gk->x = iclamp(gk->x, -PITCH_HALF_X + 20, PITCH_HALF_X - 20);
        return;
    }

    if (s->ball.owner_team == team && s->ball.owner_idx == 0) {
        /* GK holds briefly then distributes forward to teammate */
        if ((s->global_tick % 32) == 0) {
            int32_t aim_x = dir * 4096;
            int32_t aim_z = rng_range(s, -1800, 1800);
            perform_pass(s, team, 0, aim_x, aim_z, 0, 1, 80);
        }
        return;
    }

    /* Predict ball Z intercept when shot is heading toward this goal */
    int32_t target_z = iclamp(s->ball.z, -GOAL_HALF_W + 24, GOAL_HALF_W - 24);
    int incoming = (s->ball.owner_team < 0) && ((s->ball.vx * dir) < -12);
    if (incoming) {
        int32_t dist_x = iabs(goal_x - s->ball.x);
        int32_t abs_vx = iabs(s->ball.vx);
        int32_t t_frames = (abs_vx > 0) ? (dist_x / abs_vx) : 0;
        if (t_frames > 0 && t_frames < 52) {
            int32_t pred_z = s->ball.z + s->ball.vz * t_frames;
            target_z = iclamp(pred_z, -GOAL_HALF_W + 18, GOAL_HALF_W - 18);
            /* Dive if ball is fast and away from center */
            if (dist_x < 720 && iabs(target_z - gk->z) > 36 && iabs(target_z - gk->z) < dc->gk_dive_range) {
                int32_t dive_dir = (target_z > gk->z) ? 1 : -1;
                gk->vz = dive_dir * (dc->gk_speed + 6);
                gk->vx = 0;
                gk->action_type = (dive_dir > 0) ? 4 : 3;
                gk->action_timer = 16;
                return;
            }
        }
    }

    int32_t gk_spd = (team == 0) ? 20 : dc->gk_speed;
    if (iabs(gk->x - goal_x) > 28 || iabs(gk->z - target_z) > 12) {
        move_player_toward(gk, goal_x, target_z, gk_spd);
    }
    gk->yaw = (dir > 0) ? 0 : 2048;
}

static void update_ai_player(SimState *s, int team, int idx, int chaser_idx) {
    Player *p = &s->players[team][idx];
    const DiffCfg *dc = &DIFF_CFG[s->difficulty];
    int32_t dir = sim_attack_dir(s, team);
    int32_t is_human_side = (team == 0) || (team == 1 && s->p2_active);
    int32_t spd_pct = is_human_side ? 95 : dc->ai_spd_pct;
    int32_t max_spd = ((13 + (p->spd_stat - 65) / 10) * spd_pct) / 100;
    if (max_spd < 10) max_spd = 10;

    if (p->action_timer > 0 && (p->action_type == 2 || p->action_type == 5)) {
        p->x += p->vx; p->z += p->vz;
        p->vx = (p->vx * 3) / 4; p->vz = (p->vz * 3) / 4;
        return;
    }

    int has_ball = (s->ball.owner_team == team && s->ball.owner_idx == idx);
    if (has_ball) {
        int32_t gx = PITCH_HALF_X * dir;
        int32_t dist_goal = sim_isqrt((uint32_t)((gx - p->x) * (gx - p->x) + p->z * p->z));
        /* Check nearest opponent pressure */
        int32_t opp_dist = 9999;
        for (int j = 0; j < PLAYERS_PER_TEAM; j++) {
            int32_t odx = s->players[1 - team][j].x - p->x;
            int32_t odz = s->players[1 - team][j].z - p->z;
            int32_t d = sim_isqrt((uint32_t)(odx * odx + odz * odz));
            if (d < opp_dist) opp_dist = d;
        }
        /* Shoot when in good range, aiming opposite corner from GK! */
        if (dist_goal < 880 && ((s->global_tick + idx * 7) % (uint32_t)(dc->ai_react + 5)) == 0) {
            int32_t opp_gk_z = s->players[1 - team][0].z;
            int32_t aim_c = (opp_gk_z > 0) ? -1 : 1;
            int32_t pwr = iclamp(64 + (dist_goal / 42), 58, 86);
            perform_shot(s, team, idx, pwr, aim_c, dc->shot_err);
            return;
        }
        /* Pass if pressured or winger crossing */
        if ((opp_dist < 180 || (dist_goal < 960 && iabs(p->z) > 540))
            && ((s->global_tick + idx * 5) % (uint32_t)(dc->ai_react + 6)) == 0) {
            int lob = (dist_goal < 960 && iabs(p->z) > 520);
            perform_pass(s, team, idx, dir * 4096, 0, rng_range(s, 0, 2) == 0, lob, dc->pass_err);
            return;
        }
        /* Dribble toward opponent goal with slight weave */
        int32_t tx = gx - dir * 180;
        int32_t tz = iclamp(p->z / 2, -450, 450);
        move_player_toward(p, tx, tz, max_spd);
        return;
    }

    /* Team has ball: support runs! Otherwise: press / tactical shape */
    if (s->ball.owner_team != team && idx == chaser_idx) {
        move_player_toward(p, s->ball.x, s->ball.z, max_spd + 2);
        /* Aggressive slide tackle for PRO/LEGEND AI if close behind/side */
        if (!is_human_side && s->difficulty >= DIFF_PRO && s->ball.owner_team >= 0) {
            int32_t dx = s->ball.x - p->x;
            int32_t dz = s->ball.z - p->z;
            if (dx * dx + dz * dz < 120 * 120 && (rng_next(s) & 31) == 0) {
                int32_t ang = sim_atan2(dz, dx);
                p->vx = (sim_cos(ang) * 26) >> 12;
                p->vz = (sim_sin(ang) * 26) >> 12;
                p->action_type = 2;
                p->action_timer = 14;
            }
        }
        return;
    }

    /* Shift tactical anchor toward ball position */
    int32_t shift_x = (s->ball.x * 5) / 8;
    int32_t shift_z = (s->ball.z * 3) / 5;
    if (s->ball.owner_team == team) {
        shift_x += dir * (p->role == 3 ? 420 : (p->role == 2 ? 220 : 60));
    } else if (s->ball.owner_team == 1 - team) {
        shift_x -= dir * 200;
    }
    int32_t tx = iclamp(p->home_x + shift_x, -PITCH_HALF_X + 180, PITCH_HALF_X - 160);
    int32_t tz = iclamp(p->home_z + shift_z, -PITCH_HALF_Z + 110, PITCH_HALF_Z - 110);
    move_player_toward(p, tx, tz, max_spd);
}

static void handle_ball_control_and_tackles(SimState *s) {
    /* Player-player soft separation */
    for (int t1 = 0; t1 < 2; t1++) {
        for (int i = 0; i < PLAYERS_PER_TEAM; i++) {
            Player *a = &s->players[t1][i];
            for (int t2 = t1; t2 < 2; t2++) {
                int j0 = (t1 == t2) ? (i + 1) : 0;
                for (int j = j0; j < PLAYERS_PER_TEAM; j++) {
                    Player *b = &s->players[t2][j];
                    int32_t dx = b->x - a->x;
                    int32_t dz = b->z - a->z;
                    int32_t d2 = dx * dx + dz * dz;
                    if (d2 > 0 && d2 < (PLAYER_RADIUS * 2) * (PLAYER_RADIUS * 2)) {
                        int32_t d = sim_isqrt((uint32_t)d2);
                        int32_t push = (PLAYER_RADIUS * 2 - d) / 2 + 1;
                        int32_t px = (dx * push) / d;
                        int32_t pz = (dz * push) / d;
                        a->x -= px; a->z -= pz;
                        b->x += px; b->z += pz;
                    }
                }
            }
            /* Clamp players inside pitch apron and prevent walking inside goal nets */
            a->x = iclamp(a->x, -PITCH_HALF_X + 16, PITCH_HALF_X - 16);
            a->z = iclamp(a->z, -PITCH_HALF_Z + 12, PITCH_HALF_Z - 12);
            if (a->action_timer > 0) {
                a->action_timer--;
                if (a->action_timer == 0) a->action_type = 0;
            }
        }
    }

    if (s->ball.pickup_lock > 0) {
        s->ball.pickup_lock--;
        /* Allow goalkeeper to still save fast shots during pickup_lock! */
        if (s->ball.owner_team != -1) return;
    }

    /* Check interceptions / steals / pickups */
    for (int t = 0; t < 2; t++) {
        for (int i = 0; i < PLAYERS_PER_TEAM; i++) {
            Player *p = &s->players[t][i];
            if (p->action_type == 5) continue; /* stunned */
            if (s->ball.pickup_lock > 0 && (i != 0 || t == s->ball.last_touch_team)) continue;
            int32_t reach = (i == 0) ? 74 : (p->action_type == 2 ? 66 : 44);
            int32_t height_lim = (i == 0) ? 168 : 74;
            if (s->ball.y > height_lim) continue;

            int32_t dx = s->ball.x - p->x;
            int32_t dz = s->ball.z - p->z;
            if (dx * dx + dz * dz <= reach * reach) {
                if (s->ball.owner_team == -1) {
                    /* GK parries very fast corner shots occasionally instead of always sticking */
                    int32_t bspd2 = s->ball.vx * s->ball.vx + s->ball.vz * s->ball.vz;
                    if (i == 0 && bspd2 > 44 * 44 && rng_range(s, 0, 99) < 30) {
                        int32_t dir = sim_attack_dir(s, t);
                        s->ball.vx = dir * 18;
                        s->ball.vz += rng_range(s, -14, 14);
                        s->ball.vy = 8;
                        s->ball.pickup_lock = 10;
                        s->sfx_events |= SFX_KICK;
                        return;
                    }
                    s->ball.owner_team = (int8_t)t;
                    s->ball.owner_idx = (int8_t)i;
                    s->ball.last_touch_team = (int8_t)t;
                    s->ball.last_touch_idx = (int8_t)i;
                    s->ball.vx = s->ball.vy = s->ball.vz = 0;
                    s->ball.y = BALL_RADIUS;
                    if (i >= 1 && (t == 0 || s->p2_active)) s->controlled[t] = (uint8_t)i;
                    if (p->action_type == 1) p->action_type = 0;
                    if (s->phase == PHASE_KICKOFF) s->phase = PHASE_LIVE;
                    return;
                } else if (s->ball.owner_team != t) {
                    /* Steal! Stronger on slide tackle */
                    Player *old = &s->players[s->ball.owner_team][s->ball.owner_idx];
                    int steal_chance = (p->action_type == 2) ? 80 : 14;
                    if (i == 0) steal_chance = 92;
                    if (rng_range(s, 0, 99) < steal_chance) {
                        old->action_type = 5;
                        old->action_timer = (p->action_type == 2) ? 26 : 14;
                        s->charging[s->ball.owner_team] = 0;
                        s->ball.owner_team = (int8_t)t;
                        s->ball.owner_idx = (int8_t)i;
                        s->ball.pickup_lock = 16;
                        s->ball.last_touch_team = (int8_t)t;
                        s->ball.last_touch_idx = (int8_t)i;
                        if (i >= 1 && (t == 0 || s->p2_active)) s->controlled[t] = (uint8_t)i;
                        s->sfx_events |= SFX_KICK;
                        return;
                    }
                }
            }
        }
    }
}

static void trigger_goal(SimState *s, int goal_side /* 0=left -X net, 1=right +X net */) {
    int scoring_team = -1;
    int32_t d0 = sim_attack_dir(s, 0);
    if (goal_side == 1) scoring_team = (d0 > 0) ? 0 : 1;
    else                scoring_team = (d0 < 0) ? 0 : 1;

    s->score[scoring_team]++;
    s->scorer_team = (uint8_t)scoring_team;
    s->scorer_idx = (s->ball.last_touch_team == scoring_team && s->ball.last_touch_idx >= 0)
                    ? (uint8_t)s->ball.last_touch_idx : 5;
    s->phase = PHASE_GOAL;
    s->phase_timer = 135; /* ~2.25s celebration */
    s->ball.net_ripple = 70;
    s->ball.net_side = (int8_t)goal_side;
    s->ball.owner_team = -1;
    s->kickoff_team = (uint8_t)(1 - scoring_team);
    s->cam_shake = 18;
    s->sfx_events |= SFX_WHISTLE | SFX_CHEER;
    spawn_confetti(s, s->ball.x, 120, s->ball.z, 36);
}

static void update_ball_physics(SimState *s) {
    Ball *b = &s->ball;
    if (b->net_ripple > 0) b->net_ripple--;

    if (b->owner_team >= 0 && b->owner_idx >= 0) {
        const Player *p = &s->players[b->owner_team][b->owner_idx];
        int32_t lead = (b->owner_idx == 0) ? 24 : (30 + (sim_sin(p->anim_phase) >> 10));
        b->x = p->x + ((sim_cos(p->yaw) * lead) >> 12);
        b->z = p->z + ((sim_sin(p->yaw) * lead) >> 12);
        b->y = (b->owner_idx == 0) ? 46 : BALL_RADIUS;
        b->vx = p->vx;
        b->vz = p->vz;
        b->vy = 0;
        b->spin_x += sim_isqrt((uint32_t)(p->vx * p->vx + p->vz * p->vz)) * 18;
        return;
    }

    /* Free ball flight */
    b->x += b->vx;
    b->y += b->vy;
    b->z += b->vz;

    /* Mild Magnus curl */
    if (b->spin_y != 0) {
        b->vz += b->spin_y / 3;
        if (b->spin_y > 0) b->spin_y--; else b->spin_y++;
    }

    /* Gravity */
    b->vy -= 1;

    /* Ground bounce & grass friction */
    if (b->y <= BALL_RADIUS) {
        b->y = BALL_RADIUS;
        if (b->vy < -4) {
            b->vy = (-b->vy * 55) / 100;
        } else {
            b->vy = 0;
        }
        b->vx = (b->vx * 96) / 100;
        b->vz = (b->vz * 96) / 100;
    } else {
        /* Air drag */
        b->vx = (b->vx * 99) / 100;
        b->vz = (b->vz * 99) / 100;
    }
    b->spin_x += sim_isqrt((uint32_t)(b->vx * b->vx + b->vz * b->vz)) * 14;

    /* Check Goalpost & Crossbar collisions on both sides */
    if (s->phase == PHASE_LIVE) {
        for (int side = -1; side <= 1; side += 2) {
            int32_t gx = side * PITCH_HALF_X;
            if (iabs(b->x - gx) < BALL_RADIUS + 14) {
                /* Two vertical posts */
                for (int ps = -1; ps <= 1; ps += 2) {
                    int32_t pz = ps * GOAL_HALF_W;
                    if (b->y < GOAL_HEIGHT + BALL_RADIUS && iabs(b->z - pz) < BALL_RADIUS + 12) {
                        b->vx = -b->vx * 7 / 10;
                        b->vz += (b->z > pz ? 10 : -10);
                        b->x = gx - side * (BALL_RADIUS + 16);
                        s->sfx_events |= SFX_POST;
                        s->cam_shake = 8;
                    }
                }
                /* Crossbar */
                if (iabs(b->z) < GOAL_HALF_W && iabs(b->y - GOAL_HEIGHT) < BALL_RADIUS + 12) {
                    b->vx = -b->vx * 6 / 10;
                    b->vy = -b->vy * 6 / 10;
                    b->x = gx - side * (BALL_RADIUS + 16);
                    s->sfx_events |= SFX_POST;
                    s->cam_shake = 8;
                }
            }
        }

        /* Goal detection */
        if (iabs(b->z) < GOAL_HALF_W - 8 && b->y < GOAL_HEIGHT - 6) {
            if (b->x > PITCH_HALF_X + BALL_RADIUS) {
                trigger_goal(s, 1);
                return;
            }
            if (b->x < -PITCH_HALF_X - BALL_RADIUS) {
                trigger_goal(s, 0);
                return;
            }
        }

        /* Out of bounds: quick arcade restart (sideline/endline) */
        if (iabs(b->z) > PITCH_HALF_Z + 18) {
            s->phase = PHASE_OUT;
            s->phase_timer = 40;
            s->restart_x = iclamp(b->x, -PITCH_HALF_X + 160, PITCH_HALF_X - 160);
            s->restart_z = (b->z > 0) ? (PITCH_HALF_Z - 40) : (-PITCH_HALF_Z + 40);
            s->kickoff_team = (uint8_t)(b->last_touch_team == 0 ? 1 : 0);
            s->sfx_events |= SFX_WHISTLE;
            b->vx = (b->vx * 3) / 4;
            b->vz = (b->vz * 3) / 4;
        } else if (iabs(b->x) > PITCH_HALF_X + 20) {
            s->phase = PHASE_OUT;
            s->phase_timer = 45;
            int32_t side = (b->x > 0) ? 1 : -1;
            int32_t atk_dir0 = sim_attack_dir(s, 0);
            int defending_team = (side == atk_dir0) ? 1 : 0;
            /* Goal kick or corner */
            if (b->last_touch_team == defending_team) {
                /* Corner */
                s->restart_x = side * (PITCH_HALF_X - 45);
                s->restart_z = (b->z > 0 ? 1 : -1) * (PITCH_HALF_Z - 45);
                s->kickoff_team = (uint8_t)(1 - defending_team);
            } else {
                /* Goal kick */
                s->restart_x = side * (PITCH_HALF_X - 240);
                s->restart_z = 0;
                s->kickoff_team = (uint8_t)defending_team;
            }
            s->sfx_events |= SFX_WHISTLE;
        }
    } else if (s->phase == PHASE_GOAL) {
        /* Keep ball bouncing inside net! */
        int32_t side = (b->net_side == 1) ? 1 : -1;
        int32_t max_x = PITCH_HALF_X + GOAL_DEPTH - 20;
        if (side > 0) b->x = iclamp(b->x, PITCH_HALF_X + 4, max_x);
        else          b->x = iclamp(b->x, -max_x, -PITCH_HALF_X - 4);
        b->z = iclamp(b->z, -GOAL_HALF_W + 20, GOAL_HALF_W - 20);
        if (b->y > GOAL_HEIGHT - 16) { b->y = GOAL_HEIGHT - 16; b->vy = -b->vy / 2; }
        b->vx = (b->vx * 85) / 100;
        b->vz = (b->vz * 85) / 100;
    }
}

/* ---- Main per-frame step ---- */
void sim_step(SimState *s, uint16_t in0, uint16_t in1) {
    s->sfx_events = 0;
    s->global_tick++;
    uint16_t p0 = in0 & (uint16_t)(~s->prev_in[0]);
    uint16_t p1 = in1 & (uint16_t)(~s->prev_in[1]);
    update_confetti(s);

    switch (s->screen) {
    case SCREEN_TITLE:
        if ((p0 & IN_START) || (p0 & IN_PASS)) {
            s->screen = SCREEN_SETUP;
            s->sfx_events |= SFX_CLICK;
        }
        break;

    case SCREEN_SETUP:
        if (p0 & IN_UP) {
            s->setup_row = (s->setup_row + 3) % 4;
            s->sfx_events |= SFX_CLICK;
        } else if (p0 & IN_DOWN) {
            s->setup_row = (s->setup_row + 1) % 4;
            s->sfx_events |= SFX_CLICK;
        } else if (p0 & (IN_LEFT | IN_RIGHT)) {
            int d = (p0 & IN_RIGHT) ? 1 : -1;
            if (s->setup_row == 0) {
                s->user_team_id = (uint8_t)((s->user_team_id + NUM_TEAMS + d) % NUM_TEAMS);
            } else if (s->setup_row == 1) {
                s->difficulty = (Difficulty)((s->difficulty + DIFF_COUNT + d) % DIFF_COUNT);
            } else if (s->setup_row == 2) {
                int sz = (int)s->cup_size + d * 2;
                if (sz < 6) sz = 10;
                if (sz > 10) sz = 6;
                s->cup_size = (uint8_t)sz;
            }
            s->sfx_events |= SFX_CLICK;
        } else if ((p0 & IN_PASS) || (p0 & IN_START)) {
            if (s->setup_row == 3 || (p0 & IN_START)) {
                sim_start_cup(s);
            } else {
                s->setup_row++;
                s->sfx_events |= SFX_CLICK;
            }
        }
        break;

    case SCREEN_CUP_HUB:
        if ((p0 & IN_SELECT) || (p1 & IN_START) || (p1 & IN_PASS)) {
            s->p2_active ^= 1;
            s->sfx_events |= SFX_CLICK;
        }
        if ((p0 & IN_PASS) || (p0 & IN_START)) {
            sim_start_next_match(s);
        }
        break;

    case SCREEN_PAUSED:
        if (p0 & (IN_UP | IN_DOWN)) {
            s->pause_sel ^= 1;
            s->sfx_events |= SFX_CLICK;
        } else if ((p0 & IN_START) || ((p0 & IN_PASS) && s->pause_sel == 0)) {
            s->screen = SCREEN_PLAYING;
            s->sfx_events |= SFX_CLICK;
        } else if ((p0 & IN_PASS) && s->pause_sel == 1) {
            s->screen = SCREEN_CUP_HUB;
            s->sfx_events |= SFX_CLICK;
        }
        break;

    case SCREEN_FULLTIME:
        if ((p0 & IN_PASS) || (p0 & IN_START)) {
            if (s->current_fixture < s->num_fixtures) {
                Fixture *f = &s->fixtures[s->current_fixture];
                uint8_t hg = (f->home_slot == 0) ? s->score[0] : s->score[1];
                uint8_t ag = (f->home_slot == 0) ? s->score[1] : s->score[0];
                record_result(s, f, hg, ag);
                s->current_fixture++;
                /* Simulate all remaining CPU matches in this round! */
                uint8_t finished_round = f->round;
                for (uint8_t i = 0; i < s->num_fixtures; i++) {
                    if (s->fixtures[i].round == finished_round && !s->fixtures[i].played) {
                        sim_simulate_cpu_match(s, &s->fixtures[i]);
                    }
                }
            }
            s->screen = SCREEN_CUP_HUB;
            advance_to_next_user_fixture(s);
            s->sfx_events |= SFX_CLICK;
        }
        break;

    case SCREEN_TROPHY:
        if ((s->global_tick % 45) == 0) {
            spawn_confetti(s, rng_range(s, -220, 220), 200, 0, 14);
        }
        if ((p0 & IN_PASS) || (p0 & IN_START)) {
            s->screen = SCREEN_SETUP;
            s->sfx_events |= SFX_CLICK;
        }
        break;

    case SCREEN_PLAYING: {
        if (p0 & IN_START) {
            s->screen = SCREEN_PAUSED;
            s->pause_sel = 0;
            s->sfx_events |= SFX_CLICK;
            break;
        }

        if (s->cam_shake > 0) s->cam_shake--;

        if (s->phase == PHASE_KICKOFF) {
            if (s->phase_timer > 0) s->phase_timer--;
            if (s->phase_timer == 0) s->phase = PHASE_LIVE;
            /* Allow immediate movement/pass at kickoff end */
        } else if (s->phase == PHASE_GOAL) {
            update_ball_physics(s);
            if (s->phase_timer > 0) s->phase_timer--;
            if (s->phase_timer == 0) {
                reset_positions(s, s->kickoff_team);
                s->phase = PHASE_KICKOFF;
                s->phase_timer = 40;
                s->sfx_events |= SFX_WHISTLE;
            }
            break;
        } else if (s->phase == PHASE_OUT) {
            update_ball_physics(s);
            if (s->phase_timer > 0) s->phase_timer--;
            if (s->phase_timer == 0) {
                s->ball.x = s->restart_x;
                s->ball.z = s->restart_z;
                s->ball.y = BALL_RADIUS;
                s->ball.vx = s->ball.vy = s->ball.vz = 0;
                s->ball.owner_team = s->kickoff_team;
                s->ball.owner_idx = 5;
                s->players[s->kickoff_team][5].x = s->restart_x;
                s->players[s->kickoff_team][5].z = s->restart_z;
                s->ball.pickup_lock = 8;
                s->phase = PHASE_LIVE;
            }
            break;
        } else if (s->phase == PHASE_HALFTIME) {
            if (s->phase_timer > 0) s->phase_timer--;
            if (s->phase_timer == 0) {
                s->side_sign = 1;
                reset_positions(s, 1);
                s->phase = PHASE_KICKOFF;
                s->phase_timer = 45;
                s->sfx_events |= SFX_WHISTLE;
            }
            break;
        }

        /* Live clock */
        if (s->phase == PHASE_LIVE) {
            s->match_timer++;
            if (s->match_timer == HALF_TIME_FRAMES) {
                s->phase = PHASE_HALFTIME;
                s->phase_timer = 85;
                s->sfx_events |= SFX_WHISTLE;
                break;
            }
            if (s->match_timer >= MATCH_DURATION_FRAMES) {
                s->phase = PHASE_FULLTIME;
                s->screen = SCREEN_FULLTIME;
                s->sfx_events |= SFX_WHISTLE | SFX_CHEER;
                spawn_confetti(s, s->ball.x, 150, s->ball.z, 24);
                break;
            }
        }

        /* Human / AI per team */
        int chaser0 = find_closest_outfield(s, 0, s->controlled[0]);
        int chaser1 = find_closest_outfield(s, 1, s->p2_active ? s->controlled[1] : -1);

        update_goalkeeper(s, 0);
        update_goalkeeper(s, 1);

        apply_human_control(s, 0, in0, s->prev_in[0]);
        for (int i = 1; i < PLAYERS_PER_TEAM; i++) {
            if (i != s->controlled[0]) update_ai_player(s, 0, i, chaser0);
        }

        if (s->p2_active) {
            apply_human_control(s, 1, in1, s->prev_in[1]);
            for (int i = 1; i < PLAYERS_PER_TEAM; i++) {
                if (i != s->controlled[1]) update_ai_player(s, 1, i, chaser1);
            }
        } else {
            for (int i = 1; i < PLAYERS_PER_TEAM; i++) {
                update_ai_player(s, 1, i, chaser1);
            }
        }

        handle_ball_control_and_tackles(s);
        update_ball_physics(s);

        /* Smooth broadcast camera tracking ball */
        int32_t tx = iclamp(s->ball.x, -1180, 1180);
        int32_t tz = iclamp(s->ball.z / 2, -460, 460);
        s->cam_x += (tx - s->cam_x) / 8;
        s->cam_z += (tz - s->cam_z) / 8;
        break;
    }
    default:
        break;
    }

    s->prev_in[0] = in0;
    s->prev_in[1] = in1;
}
