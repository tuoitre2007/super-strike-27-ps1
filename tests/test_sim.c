#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../src/sim_core.h"

static void test_math(void) {
    assert(sim_sin(0) == 0);
    assert(sim_sin(1024) == 4096);
    assert(sim_sin(2048) == 0);
    assert(sim_sin(3072) == -4096);
    assert(sim_cos(0) == 4096);
    assert(sim_cos(1024) == 0);
    assert(sim_isqrt(0) == 0);
    assert(sim_isqrt(144) == 12);
    assert(sim_isqrt(1000000) == 1000);
    assert(sim_atan2(0, 100) == 0);
    assert(sim_atan2(100, 0) == 1024);
    assert(sim_atan2(0, -100) == 2048);
    assert(sim_atan2(-100, 0) == 3072);
    printf("[PASS] fixed-point math\n");
}

static void test_round_robin(uint8_t size) {
    SimState s;
    sim_init(&s, 1337u + size);
    s.cup_size = size;
    s.user_team_id = 0;
    sim_start_cup(&s);

    int expected = size * (size - 1) / 2;
    assert(s.num_fixtures == expected);

    int met[MAX_CUP_TEAMS][MAX_CUP_TEAMS];
    memset(met, 0, sizeof(met));
    for (int i = 0; i < s.num_fixtures; i++) {
        int a = s.fixtures[i].home_slot;
        int b = s.fixtures[i].away_slot;
        assert(a != b && a >= 0 && a < size && b >= 0 && b < size);
        met[a][b]++;
        met[b][a]++;
    }
    for (int a = 0; a < size; a++) {
        for (int b = a + 1; b < size; b++) {
            assert(met[a][b] == 1);
        }
    }

    /* Play through entire cup with quick auto-finishes */
    int guard = 0;
    while (s.screen != SCREEN_TROPHY && guard++ < 60) {
        assert(s.screen == SCREEN_CUP_HUB);
        sim_step(&s, IN_START, 0); /* enters match */
        assert(s.screen == SCREEN_PLAYING);
        s.score[0] = (uint8_t)((guard % 3) + 1);
        s.score[1] = (uint8_t)(guard % 2);
        s.screen = SCREEN_FULLTIME;
        sim_step(&s, IN_PASS, 0); /* advances fixture & simulates rest of round */
    }
    assert(s.screen == SCREEN_TROPHY);

    int sum_w = 0, sum_l = 0, sum_gf = 0, sum_ga = 0;
    for (int i = 0; i < size; i++) {
        assert(s.standings[i].played == size - 1);
        sum_w += s.standings[i].won;
        sum_l += s.standings[i].lost;
        sum_gf += s.standings[i].gf;
        sum_ga += s.standings[i].ga;
    }
    assert(sum_w == sum_l);
    assert(sum_gf == sum_ga);
    printf("[PASS] round-robin cup size=%u (%d fixtures, user_rank=%u)\n",
           size, expected, s.user_rank);
}

static void test_goal_and_post(void) {
    SimState s;
    sim_init(&s, 99u);
    s.team_id[0] = 0;
    s.team_id[1] = 4;
    s.screen = SCREEN_PLAYING;
    s.phase = PHASE_LIVE;
    s.ball.owner_team = -1;
    s.ball.x = PITCH_HALF_X - 40;
    s.ball.y = 95;
    s.ball.z = 155; /* top corner past GK */
    s.ball.vx = 52;
    s.ball.vy = 0;
    s.ball.vz = 0;
    s.ball.last_touch_team = 0;
    s.ball.last_touch_idx = 5;
    s.ball.pickup_lock = 20;

    int scored = 0;
    for (int i = 0; i < 30; i++) {
        sim_step(&s, 0, 0);
        if (s.phase == PHASE_GOAL) { scored = 1; break; }
    }
    assert(scored == 1);
    assert(s.score[0] == 1);
    assert(s.ball.net_ripple > 0);
    printf("[PASS] goal detection + net ripple\n");
}

static void test_full_match_stress(void) {
    for (int diff = 0; diff < DIFF_COUNT; diff++) {
        SimState s;
        sim_init(&s, 777u + (uint32_t)diff * 17u);
        s.difficulty = (Difficulty)diff;
        s.cup_size = 8;
        sim_start_cup(&s);
        sim_start_next_match(&s);

        int frames = 0;
        int saw_halftime = 0;
        while (s.screen == SCREEN_PLAYING && frames < 20000) {
            /* Simple active human controller input moving toward ball + shooting near goal */
            uint16_t inp = 0;
            const Player *p = &s.players[0][s.controlled[0]];
            int32_t dir = sim_attack_dir(&s, 0);
            if (s.ball.owner_team == 0 && s.ball.owner_idx == s.controlled[0]) {
                inp |= (dir > 0) ? IN_RIGHT : IN_LEFT;
                if ((frames % 95) == 0) inp |= IN_SHOOT;
                else if ((frames % 70) == 0) inp |= IN_PASS;
            } else {
                if (s.ball.x > p->x + 12) inp |= IN_RIGHT;
                if (s.ball.x < p->x - 12) inp |= IN_LEFT;
                if (s.ball.z > p->z + 12) inp |= IN_DOWN;
                if (s.ball.z < p->z - 12) inp |= IN_UP;
                if ((frames % 40) < 20) inp |= IN_SPRINT;
            }
            sim_step(&s, inp, 0);
            if (s.phase == PHASE_HALFTIME) saw_halftime = 1;
            /* Bounds check */
            assert(s.ball.x >= -PITCH_HALF_X - GOAL_DEPTH - 200);
            assert(s.ball.x <=  PITCH_HALF_X + GOAL_DEPTH + 200);
            assert(s.ball.z >= -PITCH_HALF_Z - 200);
            assert(s.ball.z <=  PITCH_HALF_Z + 200);
            assert(s.ball.y >= 0 && s.ball.y < 1200);
            frames++;
        }
        assert(saw_halftime == 1);
        assert(s.screen == SCREEN_FULLTIME);
        printf("[PASS] full match stress diff=%d frames=%d score=%u-%u\n",
               diff, frames, s.score[0], s.score[1]);
    }
}

int main(void) {
    test_math();
    test_round_robin(6);
    test_round_robin(8);
    test_round_robin(10);
    test_goal_and_post();
    test_full_match_stress();
    printf("ALL SIMULATION TESTS PASSED!\n");
    return 0;
}
