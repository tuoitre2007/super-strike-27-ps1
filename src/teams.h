#ifndef TEAMS_H
#define TEAMS_H

#include <stdint.h>

#define NUM_TEAMS 10
#define PLAYERS_PER_TEAM 7  /* 1 GK + 2 DF + 2 MF + 2 FW (action-packed 7v7) */

typedef struct {
    uint8_t r, g, b;
} RGB;

typedef struct {
    const char *code;      /* 3-letter HUD code */
    const char *name;      /* Full display name */
    RGB shirt;             /* Primary jersey */
    RGB shirt2;            /* Stripe / trim / sash */
    RGB shorts;
    RGB socks;
    RGB gk_shirt;
    RGB flag[3];           /* 3-band flag colors (horizontal) */
    uint8_t stripe_style;  /* 0=solid, 1=v-stripes, 2=hoops, 3=sash */
    uint8_t skin_tone;     /* 0=light, 1=tan/asian, 2=brown, 3=dark */
    /* Ratings 60..96 */
    uint8_t atk;
    uint8_t mid;
    uint8_t def;
    uint8_t spd;
    uint8_t gk;
    /* Starting 7 player names (compact <= 8 chars for HUD) */
    const char *players[PLAYERS_PER_TEAM];
} TeamDef;

extern const TeamDef TEAMS[NUM_TEAMS];

#endif
