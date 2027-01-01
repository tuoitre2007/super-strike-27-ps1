#ifndef SIM_CORE_H
#define SIM_CORE_H

#include <stdint.h>
#include "teams.h"

/*
 * Fixed-point coordinate convention:
 *   1 meter = 64 units (FP_ONE = 64)
 *   Pitch X (length): [-PITCH_HALF_X, +PITCH_HALF_X]  (-26m .. +26m)
 *   Pitch Z (width) : [-PITCH_HALF_Z, +PITCH_HALF_Z]  (-17m .. +17m)
 *   Height Y        : 0 = grass surface, +Y = UP (converted to -Y for PS1 GTE!)
 */
#define FP_ONE        64
#define PITCH_HALF_X  (26 * FP_ONE)  /* 1664 */
#define PITCH_HALF_Z  (17 * FP_ONE)  /* 1088 */
#define GOAL_HALF_W   216            /* ~3.37m half-width -> 6.75m goal */
#define GOAL_HEIGHT   176            /* ~2.75m crossbar */
#define GOAL_DEPTH    156            /* ~2.44m net depth */
#define BALL_RADIUS   18             /* physics radius (~0.28m, generous arcade feel) */
#define PLAYER_RADIUS 30             /* collision / control radius */
#define PEN_BOX_X     (PITCH_HALF_X - 480)
#define PEN_BOX_Z     520

#define MATCH_DURATION_FRAMES (120 * 60) /* 2:00 arcade match @ 60fps */
#define HALF_TIME_FRAMES      (60 * 60)  /* 1:00 per half */
#define MAX_CUP_TEAMS         10
#define MAX_FIXTURES          45         /* 10*9/2 */
#define MAX_CONFETTI          48

/* Sound event bitmask returned in SimState.sfx_events */
#define SFX_KICK          (1u << 0)
#define SFX_SHOOT         (1u << 1)
#define SFX_WHISTLE       (1u << 2)
#define SFX_POST          (1u << 3)
#define SFX_CHEER         (1u << 4)
#define SFX_CLICK         (1u << 5)

/* Abstract input bitmask (matches PS1 pad logically, platform-independent) */
#define IN_UP        (1u << 0)
#define IN_DOWN      (1u << 1)
#define IN_LEFT      (1u << 2)
#define IN_RIGHT     (1u << 3)
#define IN_PASS      (1u << 4)   /* Cross (X): ground pass / switch */
#define IN_LOB       (1u << 5)   /* Circle (O): lob-cross / slide tackle */
#define IN_SHOOT     (1u << 6)   /* Square ([]): hold to shoot / press */
#define IN_THROUGH   (1u << 7)   /* Triangle (^): through ball */
#define IN_SPRINT    (1u << 8)   /* R1: sprint */
#define IN_SWITCH    (1u << 9)   /* L1: switch player */
#define IN_START     (1u << 10)  /* Start */
#define IN_SELECT    (1u << 11)  /* Select */

typedef enum {
    DIFF_ROOKIE = 0,
    DIFF_AMATEUR,
    DIFF_PRO,
    DIFF_LEGEND,
    DIFF_COUNT
} Difficulty;

typedef enum {
    SCREEN_TITLE = 0,
    SCREEN_SETUP,      /* Select your team, difficulty, cup size (6/8/10) */
    SCREEN_CUP_HUB,    /* Standings + Next fixture (toggle P2 drop-in!) */
    SCREEN_PLAYING,
    SCREEN_PAUSED,
    SCREEN_FULLTIME,
    SCREEN_TROPHY      /* Final standings + spinning 3D golden cup! */
} GameScreen;

typedef enum {
    PHASE_KICKOFF = 0,
    PHASE_LIVE,
    PHASE_GOAL,
    PHASE_OUT,
    PHASE_HALFTIME,
    PHASE_FULLTIME
} MatchPhase;

typedef struct {
    int32_t x, y, z;
    int32_t vx, vy, vz;
    int32_t spin_x, spin_y, spin_z; /* visual roll/curve spin */
    int8_t  owner_team;             /* -1=free, 0=home, 1=away */
    int8_t  owner_idx;
    int8_t  last_touch_team;
    int8_t  last_touch_idx;
    uint16_t pickup_lock;           /* cooldown after kick/tackle */
    uint16_t net_ripple;            /* animation timer for net bulge */
    int8_t   net_side;              /* 0=left goal, 1=right goal */
} Ball;

typedef struct {
    int32_t x, z;
    int32_t vx, vz;
    int16_t yaw;                    /* 0..4095 (PS1 angle units: 0=+X, 1024=+Z) */
    int32_t home_x, home_z;         /* tactical anchor */
    uint8_t role;                   /* 0=GK, 1=DF, 2=MF, 3=FW */
    uint16_t stamina;               /* 0..1024 */
    uint16_t anim_phase;            /* walk/run cycle */
    uint16_t action_timer;          /* >0 during tackle/kick/dive */
    uint8_t  action_type;           /* 0=none, 1=kick, 2=tackle, 3=dive_l, 4=dive_r, 5=stun */
    uint8_t  spd_stat;
    uint8_t  sht_stat;
    uint8_t  def_stat;
} Player;

typedef struct {
    int32_t x, y, z;
    int32_t vx, vy, vz;
    uint8_t color_idx;
    uint8_t life;
} Confetti;

typedef struct {
    uint8_t team_id;
    uint8_t played, won, drawn, lost;
    int16_t gf, ga;
    uint8_t pts;
} Standing;

typedef struct {
    uint8_t home_slot;
    uint8_t away_slot;
    uint8_t home_goals;
    uint8_t away_goals;
    uint8_t played;
    uint8_t round;
} Fixture;

typedef struct {
    GameScreen screen;
    Difficulty difficulty;
    uint8_t user_team_id;
    uint8_t cup_size;               /* 6, 8, or 10 */
    uint8_t p2_active;              /* 0=1P vs AI, 1=P1 vs P2 on current match */

    /* Cup tournament state */
    uint8_t  cup_teams[MAX_CUP_TEAMS];
    Standing standings[MAX_CUP_TEAMS];
    Fixture  fixtures[MAX_FIXTURES];
    uint8_t  num_fixtures;
    uint8_t  current_fixture;
    uint8_t  user_rank;

    /* Menu cursor */
    uint8_t setup_row;              /* 0=team, 1=diff, 2=size, 3=start */
    uint8_t pause_sel;              /* 0=resume, 1=quit match */
    uint32_t global_tick;

    /* Current match state */
    uint8_t    team_id[2];          /* home=0, away=1 */
    uint8_t    score[2];
    uint8_t    controlled[2];       /* active human player index per side */
    uint8_t    side_sign;           /* 0: home attacks +X; 1: swapped in 2nd half */
    uint16_t   match_timer;         /* counts up to MATCH_DURATION_FRAMES */
    MatchPhase phase;
    uint16_t   phase_timer;
    uint8_t    scorer_team;
    uint8_t    scorer_idx;
    uint8_t    kickoff_team;
    int32_t    restart_x, restart_z;

    /* Shot power charging */
    uint8_t  charging[2];           /* 0/1 */
    uint8_t  charge_val[2];         /* 0..100 */

    /* Smooth broadcast camera target */
    int32_t cam_x, cam_z;
    int32_t cam_shake;

    /* Input edge detection */
    uint16_t prev_in[2];

    /* Entities */
    Ball     ball;
    Player   players[2][PLAYERS_PER_TEAM];
    Confetti confetti[MAX_CONFETTI];

    /* Deterministic PRNG */
    uint32_t rng_state;

    /* Events cleared each tick */
    uint32_t sfx_events;
} SimState;

/* Fast integer trig (0..4095 -> -4096..+4096) */
int32_t sim_sin(int32_t ang);
int32_t sim_cos(int32_t ang);
int32_t sim_atan2(int32_t z, int32_t x);
int32_t sim_isqrt(uint32_t v);

/* Lifecycle */
void sim_init(SimState *s, uint32_t seed);
void sim_start_cup(SimState *s);
void sim_start_next_match(SimState *s);
void sim_step(SimState *s, uint16_t in0, uint16_t in1);

/* Tournament helpers */
void sim_get_sorted_standings(const SimState *s, uint8_t order[MAX_CUP_TEAMS]);
void sim_simulate_cpu_match(SimState *s, Fixture *f);
int32_t sim_attack_dir(const SimState *s, int team);

#endif
