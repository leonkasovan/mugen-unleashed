/*
 * Host gate for src/external_ai.c.
 *
 * Feature-on builds include the module and the real PlayerInput_Push, drive
 * the tick hooks with synthetic fighters and a real loopback UDP peer, and use
 * the test clock to pin tick and wall-clock expiry. Feature-off builds check
 * configuration validation and the wire codec only.
 */
#ifdef MUGEN_EXTERNAL_AI
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#endif
#endif

#include "mugen.h"
#include "external_ai.h"

#include <assert.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef MUGEN_EXTERNAL_AI
#ifndef _WIN32
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <errno.h>
#endif
#endif

#define CHECK(cond)                                                                  \
    do {                                                                             \
        if (!(cond)) {                                                               \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);          \
            return 1;                                                                \
        }                                                                            \
    } while (0)

/* -------------------------------------------------------------- engine stubs */

GameVars *g_game;
double g_gameCoord[4];
unsigned char g_inputState[INPUT_CODE_COUNT];

static char t_log[16384];
static int t_log_lines;

void __cdecl Log_Printf(const char *fmt, ...)
{
    va_list ap;
    char line[1024];
    size_t used = strlen(t_log);

    va_start(ap, fmt);
    _vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    line[sizeof(line) - 1] = '\0';
    if (used + strlen(line) + 1 < sizeof(t_log)) {
        strcpy(t_log + used, line);
    }
    t_log_lines++;
}

double __cdecl Player_ToLocalCoord(Player *p, double v)
{
    double scale = g_gameCoord[0] / p->data->localcoord[0];

    return v / scale;
}

static void log_reset(void)
{
    t_log[0] = '\0';
    t_log_lines = 0;
}

#include "../src/playerinput.c"
#include "../src/external_ai.c"

/* ---------------------------------------------------------------- codec tests */

static int codec_tests(void)
{
    static const unsigned char expected_action[26] = {
        0x4d, 0x45, 0x41, 0x49, 0x01, 0x02, 0x00, 0x1a,
        0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 5,
        0x00, 0x18
    };
    unsigned char buf[128];
    ExternalAIAction action;
    ExternalAIAction aout;
    ExternalAIObservation obs;
    ExternalAIObservation out;

    action.epoch = 1;
    action.tick = 5;
    action.mask = EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A;
    CHECK(ExternalAI_EncodeAction(buf, sizeof(buf), &action) == 26);
    CHECK(memcmp(buf, expected_action, 26) == 0);
    memset(&aout, 0, sizeof(aout));
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 1);
    CHECK(aout.epoch == 1 && aout.tick == 5 && aout.mask == action.mask);

    /* Reject wrong size, magic, version, type, total length, and masks. */
    CHECK(ExternalAI_DecodeAction(buf, 25, &aout) == 0);
    CHECK(ExternalAI_DecodeAction(buf, 27, &aout) == 0);
    buf[24] = 0x0c;
    buf[25] = 0x0c;
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 0);
    buf[24] = 0x00;
    buf[25] = 0x18;
    buf[0] = 'X';
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 0);
    buf[0] = 'M';
    buf[4] = 2;
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 0);
    buf[4] = 1;
    buf[5] = 1;
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 0);
    buf[5] = 2;
    buf[7] = 25;
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 0);
    buf[7] = 26;
    buf[24] = 0x04;
    buf[25] = 0x04;
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 0);
    buf[24] = 0x01;
    buf[25] = 0x07;
    CHECK(ExternalAI_DecodeAction(buf, 26, &aout) == 0);
    action.mask = 0xFFFF;
    CHECK(ExternalAI_EncodeAction(buf, sizeof(buf), &action) == 0);
    CHECK(ExternalAI_EncodeAction(buf, 25, &action) == 0);

    memset(&obs, 0, sizeof(obs));
    obs.epoch = 0x1122334455667788ull;
    obs.tick = 9;
    obs.slot = 2;
    obs.facing = -1;
    obs.flags = EXTERNAL_AI_FLAG_SELF_CTRL;
    obs.applied_mask = EXTERNAL_AI_MASK_LEFT | EXTERNAL_AI_MASK_X;
    obs.dx = -321;
    obs.dy = 45;
    obs.self_life = 900;
    obs.self_max_life = 1000;
    obs.opp_life = 700;
    obs.opp_max_life = 1000;
    obs.self_power = 150;
    obs.self_state = 20;
    obs.opp_state = 210;
    CHECK(ExternalAI_EncodeObservation(buf, sizeof(buf), &obs) == 66);
    CHECK(buf[0] == 'M' && buf[1] == 'E' && buf[2] == 'A' && buf[3] == 'I');
    CHECK(buf[4] == 1 && buf[5] == EXTERNAL_AI_TYPE_OBSERVATION && buf[6] == 0 && buf[7] == 66);
    CHECK(buf[24] == 2 && buf[25] == 0xFF);
    memset(&out, 0, sizeof(out));
    CHECK(ExternalAI_DecodeObservation(buf, 66, &out) == 1);
    CHECK(out.epoch == obs.epoch && out.tick == obs.tick && out.slot == 2 && out.facing == -1);
    CHECK(out.flags == obs.flags && out.applied_mask == obs.applied_mask);
    CHECK(out.dx == -321 && out.dy == 45 && out.self_life == 900 && out.opp_life == 700);
    CHECK(out.self_power == 150 && out.self_state == 20 && out.opp_state == 210);
    CHECK(ExternalAI_DecodeObservation(buf, 65, &out) == 0);
    CHECK(ExternalAI_DecodeObservation(buf, 67, &out) == 0);
    {
        unsigned char bad[66];
        memcpy(bad, buf, 66);
        bad[24] = 3;
        CHECK(ExternalAI_DecodeObservation(bad, 66, &out) == 0);
        memcpy(bad, buf, 66);
        bad[25] = 0;
        CHECK(ExternalAI_DecodeObservation(bad, 66, &out) == 0);
        memcpy(bad, buf, 66);
        bad[26] = 0;
        bad[27] = 4;
        CHECK(ExternalAI_DecodeObservation(bad, 66, &out) == 0);
        memcpy(bad, buf, 66);
        bad[28] = 0;
        bad[29] = 0x0C;
        CHECK(ExternalAI_DecodeObservation(bad, 66, &out) == 0);
    }
    obs.slot = 3;
    CHECK(ExternalAI_EncodeObservation(buf, sizeof(buf), &obs) == 0);
    obs.slot = 1;
    obs.flags = 0x80;
    CHECK(ExternalAI_EncodeObservation(buf, sizeof(buf), &obs) == 0);
    obs.flags = 0;
    obs.facing = 0;
    CHECK(ExternalAI_EncodeObservation(buf, sizeof(buf), &obs) == 0);
    return 0;
}

/* --------------------------------------------------------------- config tests */

static int config_tests(void)
{
    log_reset();
    ExternalAI_Configure(NULL, NULL);
    CHECK(ExternalAI_ConfiguredPlayer() == 0);
    CHECK(ExternalAI_ConfiguredPort() == EXTERNAL_AI_DEFAULT_PORT);
    CHECK(t_log_lines == 0);

    ExternalAI_Configure("0", "not-an-endpoint");
    CHECK(ExternalAI_ConfiguredPlayer() == 0);
    CHECK(t_log_lines == 0);

    {
        static const char *const bad_players[] = { "3", "-1", "1x", "01", "", "+1", "1.0" };
        size_t i;
        for (i = 0; i < sizeof(bad_players) / sizeof(bad_players[0]); i++) {
            log_reset();
            ExternalAI_Configure(bad_players[i], NULL);
            CHECK(ExternalAI_ConfiguredPlayer() == 0);
            CHECK(t_log_lines == 1);
            CHECK(strstr(t_log, "Player must be 0, 1 or 2") != NULL);
        }
    }
    {
        static const char *const bad_endpoints[] = {
            "127.0.0.1:0", "127.0.0.1:65536", "127.0.0.1:", "127.0.0.1:80x",
            "127.0.0.1:80:1", "127.0.0.2:80", "localhost:80", "http://127.0.0.1:80",
            "127.0.0.1: 80", "", " 127.0.0.1:80 trailing"
        };
        size_t i;
        for (i = 0; i < sizeof(bad_endpoints) / sizeof(bad_endpoints[0]); i++) {
            log_reset();
            ExternalAI_Configure("1", bad_endpoints[i]);
            CHECK(ExternalAI_ConfiguredPlayer() == 0);
            CHECK(t_log_lines == 1);
            CHECK(strstr(t_log, "Endpoint must be 127.0.0.1:<port 1..65535>") != NULL);
        }
    }
#ifdef MUGEN_EXTERNAL_AI
    log_reset();
    ExternalAI_Configure("1", "127.0.0.1:8765");
    CHECK(ExternalAI_ConfiguredPlayer() == 1 && ExternalAI_ConfiguredPort() == 8765);
    CHECK(t_log_lines == 0);
    ExternalAI_Configure("2", NULL);
    CHECK(ExternalAI_ConfiguredPlayer() == 2 && ExternalAI_ConfiguredPort() == 8765);
    CHECK(t_log_lines == 0);
#else
    /* Unsupported build: a nonzero Player reports the feature once and stays off. */
    log_reset();
    ExternalAI_Configure("1", NULL);
    CHECK(ExternalAI_ConfiguredPlayer() == 0);
    CHECK(t_log_lines == 1);
    CHECK(strstr(t_log, "no external AI") != NULL);
    ExternalAI_Configure("2", NULL);
    CHECK(ExternalAI_ConfiguredPlayer() == 0);
    CHECK(t_log_lines == 1);
#endif
    return 0;
}

#ifdef MUGEN_EXTERNAL_AI

/* ------------------------------------------------------------ synthetic world */

static GameVars g_world;
static Player g_root, g_enemy, g_helper;
static CharData g_root_data, g_enemy_data, g_helper_data;
static int g_root_keys[KEY_COUNT];
static int g_enemy_keys[KEY_COUNT];
static int g_helper_keys[KEY_COUNT];

static void world_reset(void)
{
    int i;

    if (g_ext.active) {
        ExternalAI_OnMatchEnd();
    }
    memset(&g_world, 0, sizeof(g_world));
    memset(&g_root, 0, sizeof(g_root));
    memset(&g_enemy, 0, sizeof(g_enemy));
    memset(&g_helper, 0, sizeof(g_helper));
    memset(&g_root_data, 0, sizeof(g_root_data));
    memset(&g_enemy_data, 0, sizeof(g_enemy_data));
    memset(&g_helper_data, 0, sizeof(g_helper_data));
    memset(g_root_keys, 0, sizeof(g_root_keys));
    memset(g_enemy_keys, 0, sizeof(g_enemy_keys));
    memset(g_helper_keys, 0, sizeof(g_helper_keys));
    for (i = 0; i < KEY_COUNT; i++) {
        g_root_keys[i] = 10 + i;
        g_enemy_keys[i] = 30 + i;
        g_helper_keys[i] = 50 + i;
    }
    g_game = &g_world;
    g_gameCoord[0] = 640.0;
    g_gameCoord[1] = 480.0;
    g_world.player_slots = 64;
    g_world.quick_vs = 1;
    g_world.team_variant = 0;
    g_world.screen_kind = 4;
    g_world.round_state = 2;
    g_world.input_enabled = 1;
    g_world.window_active = 1;
    g_world.teams[0].member_count = 1;
    g_world.teams[1].member_count = 1;
    g_world.match_members[0].mode = TEAM_SINGLE;
    g_world.match_members[0].count = 1;
    g_world.match_members[0].slots[0].player = 1;
    g_world.match_members[1].mode = TEAM_SINGLE;
    g_world.match_members[1].count = 1;
    g_world.match_members[1].slots[0].player = 2;

    g_root_data.localcoord[0] = 320.0;
    g_enemy_data.localcoord[0] = 320.0;
    g_helper_data.localcoord[0] = 320.0;

    g_root.active = 1;
    g_root.helper = 0;
    g_root.team_side = 1;
    g_root.id = 101;
    g_root.index = 1;
    g_root.ai = 0;
    g_root.data = &g_root_data;
    g_root.facing = 1;
    g_root.life = 1000;
    g_root.life_max = 1000;
    g_root.power = 150;
    g_root.power_ref = &g_root.power;
    g_root.state_no = 0;
    g_root.ctrl = 1;
    g_root.enemy = &g_enemy;
    g_root.input_keys = g_root_keys;
    g_root.pos.x = 100.0;
    g_root.pos.y = 0.0;
    g_root.vel.x = 0.0;
    g_root.vel.y = 0.0;

    g_enemy.active = 1;
    g_enemy.helper = 0;
    g_enemy.team_side = 2;
    g_enemy.id = 202;
    g_enemy.index = 2;
    g_enemy.ai = 0;
    g_enemy.data = &g_enemy_data;
    g_enemy.facing = -1;
    g_enemy.life = 800;
    g_enemy.life_max = 1000;
    g_enemy.power = 50;
    g_enemy.power_ref = &g_enemy.power;
    g_enemy.state_no = 210;
    g_enemy.ctrl = 0;
    g_enemy.enemy = &g_root;
    g_enemy.input_keys = g_enemy_keys;
    g_enemy.pos.x = 300.0;
    g_enemy.pos.y = 40.0;
    g_world.players[1] = &g_root;
    g_world.players[2] = &g_enemy;
    g_world.players[3] = NULL;

    memset(&g_ext, 0, sizeof(g_ext));
    g_ext.sock = EXT_INVALID_SOCKET;
    g_extGeneration = 0;
    g_testHaveMask = 0;
    g_testMask = 0;
    g_testClockSet = 1;
    g_testNowMs = 1000;
}

static void world_add_helper(int flipped)
{
    g_helper.active = 1;
    g_helper.helper = 1;
    g_helper.root = &g_root;
    g_helper.no_keyctrl = 0;
    g_helper.ai = 0;
    g_helper.team_side = 1;
    g_helper.id = 303;
    g_helper.index = 3;
    g_helper.data = &g_helper_data;
    g_helper.input_keys = g_root_keys;
    g_helper.input.flipped = flipped;
    g_helper.ctrl = 1;
    g_helper.pos.x = g_root.pos.x;
    g_helper.pos.y = g_root.pos.y;
    g_world.players[3] = &g_helper;
}

static int scripted_start(int slot)
{
    char endpoint[64];
    char player[8];

    (void)endpoint;
    (void)player;
    world_reset();
    ExternalAI_TestUseScripted(1);
    snprintf(endpoint, sizeof(endpoint), "127.0.0.1:%u", 1);
    snprintf(player, sizeof(player), "%d", slot);
    ExternalAI_Configure(player, endpoint);
    log_reset();
    ExternalAI_OnMatchInit();
    return g_ext.active;
}

static void tick(void)
{
    ExternalAI_BeginRoundTick();
    ExternalAI_ApplyInput();
    ExternalAI_PublishObservation();
}

/* ------------------------------------------------------- scripted input tests */

static int scripted_input_tests(void)
{
    ExternalAIObservation obs;
    int bit;
    (void)bit;

    CHECK(scripted_start(1));
    CHECK(g_ext.active && g_ext.socket_open == 0 && g_ext.scripted == 1);
    world_add_helper(1);
    ExternalAI_TestSetNowMs(1000);

    /* Right + A from neutral: one edge per tick, fixed bit order (Right before
     * A), with the helper's own facing conversion and ordinary (non-synthetic)
     * input codes in each ring. */
    ExternalAI_TestSetMask(1, EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A);
    tick();
    CHECK(g_ext.epoch == 1 && g_ext.next_tick == 1);
    CHECK(g_root.input.keys[KEY_RIGHT] == 1 && g_root.input.keys[KEY_A] == 0);
    CHECK(g_helper.input.keys[KEY_LEFT] == 1 && g_helper.input.keys[KEY_A] == 0);
    CHECK(g_root.input.write == 1 && (g_root.input.ring[0] & 0xF) == KEY_RIGHT &&
          (g_root.input.ring[0] & 0x30) == 0);
    CHECK(g_helper.input.write == 1 && (g_helper.input.ring[0] & 0xF) == KEY_LEFT &&
          (g_helper.input.ring[0] & 0x30) == 0);
    CHECK(ExternalAI_TestLastObservation(&obs));
    CHECK(obs.epoch == 1 && obs.tick == 0 && obs.slot == 1 && obs.facing == 1);
    CHECK(obs.flags == EXTERNAL_AI_FLAG_SELF_CTRL);
    CHECK(obs.applied_mask == EXTERNAL_AI_MASK_RIGHT);
    CHECK(obs.dx == 100 && obs.dy == 20);
    CHECK(obs.self_life == 1000 && obs.self_max_life == 1000 && obs.opp_life == 800);
    CHECK(obs.self_power == 150 && obs.self_state == 0 && obs.opp_state == 210);

    tick();
    CHECK(g_root.input.keys[KEY_RIGHT] == 1 && g_root.input.keys[KEY_A] == 1);
    CHECK(g_helper.input.keys[KEY_LEFT] == 1 && g_helper.input.keys[KEY_A] == 1);
    CHECK(ExternalAI_TestLastObservation(&obs));
    CHECK(obs.tick == 1 && obs.applied_mask == (EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A));

    /* Release two bits: lowest bit first, one per tick. */
    ExternalAI_TestSetMask(1, 0);
    tick();
    CHECK(g_root.input.keys[KEY_RIGHT] == 0 && g_root.input.keys[KEY_A] == 1);
    CHECK((g_root.input.ring[2] & 0x10) == 0x10 && (g_root.input.ring[2] & 0xF) == KEY_RIGHT);
    CHECK(g_helper.input.keys[KEY_LEFT] == 0 && g_helper.input.keys[KEY_A] == 1);
    tick();
    CHECK(g_root.input.keys[KEY_RIGHT] == 0 && g_root.input.keys[KEY_A] == 0);
    CHECK(g_helper.input.keys[KEY_LEFT] == 0 && g_helper.input.keys[KEY_A] == 0);
    CHECK(g_ext.next_tick == 4);

    /* Ineligible frames invalidate and clear held buttons/ring/command state
     * without emitting a release edge; a new epoch restarts at tick 0. */
    ExternalAI_TestSetMask(1, EXTERNAL_AI_MASK_X);
    tick();
    CHECK(g_root.input.keys[KEY_X] == 1);
    g_root.cmd_state.pending = 0x123;
    g_root.cmd_active[2] = 3;
    g_root.cmd_active_frame[2] = 9;
    g_world.defocus_paused = 1;
    {
        uint64_t old_epoch = g_ext.epoch;
        uint64_t tick_before_pause = g_ext.next_tick;
        tick();  /* Begin invalidates; Apply/Publish see ineligible */
        CHECK(g_root.input.keys[KEY_X] == 0 && g_helper.input.keys[KEY_X] == 0);
        CHECK(g_root.input.read == 0 && g_root.input.write == 0);
        CHECK(g_root.cmd_state.pending == 0 && g_root.cmd_active[2] == 0 &&
              g_root.cmd_active_frame[2] == 0);
        CHECK(g_ext.epoch_active == 0 && g_ext.next_tick == tick_before_pause);
        CHECK(ExternalAI_OwnsInput(&g_root) && ExternalAI_OwnsInput(&g_helper));
        g_world.defocus_paused = 0;
        tick();
        CHECK(g_ext.epoch == old_epoch + 1 && g_ext.next_tick == 1);
        CHECK(ExternalAI_TestLastObservation(&obs) && obs.tick == 0 && obs.epoch == g_ext.epoch);
    }

    /* Facing conversion: flipped root maps world Right to engine KEY_LEFT. */
    world_reset();
    ExternalAI_TestUseScripted(1);
    ExternalAI_TestSetNowMs(2000);
    ExternalAI_Configure("1", "127.0.0.1:1");
    ExternalAI_OnMatchInit();
    g_root.input.flipped = 1;
    ExternalAI_TestSetMask(1, EXTERNAL_AI_MASK_RIGHT);
    tick();
    CHECK(g_root.input.keys[KEY_LEFT] == 1 && g_root.input.keys[KEY_RIGHT] == 0);
    CHECK((g_root.input.ring[0] & 0xF) == KEY_LEFT && (g_root.input.ring[0] & 0x30) == 0);
    ExternalAI_OnMatchEnd();
    return 0;
}

static int lifecycle_tests(void)
{
    ExternalAIObservation obs;

    /* Match gate conflicts and unsupported modes must leave stock behavior. */
    {
        world_reset();
        ExternalAI_TestUseScripted(1);
        ExternalAI_Configure("1", "127.0.0.1:1");
        g_root.ai = 1;
        log_reset();
        ExternalAI_OnMatchInit();
        CHECK(!g_ext.active);
        CHECK(strstr(t_log, "computer-controlled") != NULL);
        CHECK(!ExternalAI_OwnsInput(&g_root));
    }
    {
        static const int cases[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
        size_t i;
        for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            world_reset();
            ExternalAI_TestUseScripted(1);
            ExternalAI_Configure("1", "127.0.0.1:1");
            switch (cases[i]) {
            case 0: g_world.quick_vs = 0; break;
            case 1: g_world.team_variant = 3; break;
            case 2: g_world.demo_mode = 1; break;
            case 3: g_world.speedtest = 1; break;
            case 4: g_world.stresstest = 5; break;
            case 5: g_world.match_members[0].count = 2; break;
            case 6: g_world.match_members[1].count = 0; break;
            case 7: g_world.match_members[0].slots[0].player = 3; break;
            case 8: g_world.players[3] = &g_helper; g_helper.active = 1; g_helper.helper = 0; break;
            default: break;
            }
            log_reset();
            ExternalAI_OnMatchInit();
            CHECK(!g_ext.active);
            CHECK(t_log_lines == 1);
        }
    }

    /* Focus loss is observed at the event callback even if focus returns
     * before the next tick, and radial invalidation clears held input. */
    CHECK(scripted_start(1));
    world_add_helper(0);
    ExternalAI_TestSetNowMs(3000);
    ExternalAI_TestSetMask(1, EXTERNAL_AI_MASK_UP);
    tick();
    CHECK(g_root.input.keys[KEY_JUMP] == 1);
    {
        uint64_t old_epoch = g_ext.epoch;
        ExternalAI_NotifyFocusLost();
        g_world.window_active = 0;
        g_world.window_active = 1;  /* regained in the same poll */
        ExternalAI_TestSetMask(1, 0);
        tick();
        CHECK(g_root.input.keys[KEY_JUMP] == 0);
        CHECK(g_ext.epoch == old_epoch + 1 && g_ext.epoch_active == 1 && g_ext.next_tick == 1);
        CHECK(ExternalAI_TestLastObservation(&obs) && obs.tick == 0 && obs.epoch == g_ext.epoch);
    }

    /* Pause, console/input block, input disable, speedup, slow motion and the
     * per-player input lock all leave the slot neutral and start a new epoch. */
    {
        static const int cases[] = { 0, 1, 2, 3, 4, 5, 6 };
        size_t i;
        for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
            uint64_t old_epoch;
            CHECK(scripted_start(1));
            ExternalAI_TestSetNowMs(4000);
            ExternalAI_TestSetMask(1, EXTERNAL_AI_MASK_X);
            tick();
            CHECK(g_root.input.keys[KEY_X] == 1);
            old_epoch = g_ext.epoch;
            switch (cases[i]) {
            case 0: g_world.console_open = 1; break;
            case 1: g_world.input_blocked = 1; break;
            case 2: g_world.input_enabled = 0; break;
            case 3: g_world.window_active = 0; break;
            case 4: g_world.speedup = 1; break;
            case 5: g_world.slow_counter = 100; break;
            case 6: g_root.input.locked = 1; break;
            default: break;
            }
            tick();
            CHECK(g_root.input.keys[KEY_X] == 0);
            CHECK(g_ext.epoch_active == 0);
            CHECK(ExternalAI_OwnsInput(&g_root));
            switch (cases[i]) {
            case 0: g_world.console_open = 0; break;
            case 1: g_world.input_blocked = 0; break;
            case 2: g_world.input_enabled = 1; break;
            case 3: g_world.window_active = 1; break;
            case 4: g_world.speedup = 0; break;
            case 5: g_world.slow_counter = 0; break;
            case 6: g_root.input.locked = 0; break;
            default: break;
            }
            tick();
            CHECK(g_ext.epoch == old_epoch + 1 && g_ext.next_tick == 1);
            ExternalAI_OnMatchEnd();
        }
    }

    /* Root replacement rotates the reference and epoch, clears the new root. */
    {
        uint64_t old_epoch;
        CHECK(scripted_start(1));
        ExternalAI_TestSetNowMs(5000);
        ExternalAI_TestSetMask(1, EXTERNAL_AI_MASK_DOWN);
        tick();
        CHECK(g_root.input.keys[KEY_CROUCH] == 1);
        old_epoch = g_ext.epoch;
        g_root.id = 999;
        g_root.input.keys[KEY_CROUCH] = 1;  /* stale state on the replacement */
        g_root.input.read = 1;
        g_root.input.write = 2;
        ExternalAI_TestSetMask(1, 0);
        tick();
        CHECK(g_ext.root_id == 999);
        CHECK(g_root.input.keys[KEY_CROUCH] == 0 && g_root.input.read == 0 && g_root.input.write == 0);
        CHECK(g_ext.epoch == old_epoch + 1 && g_ext.epoch_active == 1 && g_ext.next_tick == 1);
        CHECK(ExternalAI_TestLastObservation(&obs));
        CHECK(ExternalAI_OwnsInput(&g_root));
    }

    /* Round reset invalidates; match end clears ownership and is idempotent. */
    CHECK(scripted_start(1));
    world_add_helper(0);
    ExternalAI_TestSetNowMs(6000);
    ExternalAI_TestSetMask(1, EXTERNAL_AI_MASK_B);
    tick();
    CHECK(g_root.input.keys[KEY_B] == 1);
    ExternalAI_OnRoundReset();
    CHECK(g_root.input.keys[KEY_B] == 0 && g_helper.input.keys[KEY_B] == 0);
    CHECK(g_ext.epoch_active == 0);
    tick();
    CHECK(ExternalAI_TestLastObservation(&obs) && obs.tick == 0);
    ExternalAI_OnMatchEnd();
    CHECK(!g_ext.active);
    CHECK(!ExternalAI_OwnsInput(&g_root));
    ExternalAI_OnMatchEnd();
    CHECK(!g_ext.active);

    /* Observation is omitted for non-finite positions or a missing enemy. */
    CHECK(scripted_start(1));
    ExternalAI_TestSetNowMs(7000);
    g_enemy.pos.x = NAN;
    tick();
    CHECK(g_ext.next_tick == 1);
    CHECK(!g_ext.last_observation_valid);
    g_enemy.pos.x = 300.0;
    g_root.pos.x = 1e300;
    g_enemy.pos.x = -1e300;
    g_world.round_state = 2;
    tick();
    CHECK(g_ext.next_tick == 2 && !g_ext.last_observation_valid);
    ExternalAI_OnMatchEnd();
    return 0;
}

/* ---------------------------------------------------------- loopback UDP tests */

#ifdef _WIN32
typedef SOCKET PeerSocket;
#define PEER_INVALID INVALID_SOCKET
#else
typedef int PeerSocket;
#define PEER_INVALID (-1)
#endif

typedef struct Peer {
    PeerSocket fd;
    int wsa;
    uint16_t port;
    struct sockaddr_in engine;
    int have_engine;
} Peer;

static void peer_close(Peer *p)
{
    if (p->fd != PEER_INVALID) {
#ifdef _WIN32
        closesocket(p->fd);
        if (p->wsa) {
            WSACleanup();
        }
#else
        close(p->fd);
#endif
    }
    p->fd = PEER_INVALID;
    p->wsa = 0;
}

static int peer_open(Peer *p, uint16_t *port_out)
{
    struct sockaddr_in addr;
    int len = (int)sizeof(addr);

    memset(p, 0, sizeof(*p));
    p->fd = PEER_INVALID;
#ifdef _WIN32
    {
        WSADATA wsa;
        if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0) {
            return 0;
        }
        p->wsa = 1;
        p->fd = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (p->fd == INVALID_SOCKET) {
            peer_close(p);
            return 0;
        }
        {
            DWORD timeout = 2000;
            setsockopt(p->fd, SOL_SOCKET, SO_RCVTIMEO, (const char *)&timeout, sizeof(timeout));
        }
    }
#else
    p->fd = socket(AF_INET, SOCK_DGRAM, 0);
    if (p->fd < 0) {
        return 0;
    }
    {
        struct timeval tv;
        tv.tv_sec = 2;
        tv.tv_usec = 0;
        setsockopt(p->fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    }
#endif
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = 0;
    addr.sin_addr.s_addr = htonl(0x7F000001u);
#ifdef _WIN32
    if (bind(p->fd, (struct sockaddr *)&addr, (int)sizeof(addr)) != 0) {
        peer_close(p);
        return 0;
    }
    if (getsockname(p->fd, (struct sockaddr *)&addr, &len) != 0) {
        peer_close(p);
        return 0;
    }
#else
    if (bind(p->fd, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) != 0) {
        peer_close(p);
        return 0;
    }
    if (getsockname(p->fd, (struct sockaddr *)&addr, (socklen_t *)&len) != 0) {
        peer_close(p);
        return 0;
    }
#endif
    p->port = ntohs(addr.sin_port);
    *port_out = p->port;
    return 1;
}

static int peer_recv(Peer *p, unsigned char *buf, size_t cap, struct sockaddr_in *from)
{
    struct sockaddr_in addr;
#ifdef _WIN32
    int len = (int)sizeof(addr);
#else
    socklen_t len = sizeof(addr);
#endif
    int n;

    memset(from, 0, sizeof(*from));
    n = (int)recvfrom(p->fd, (char *)buf, (int)cap, 0, (struct sockaddr *)&addr, &len);
    if (n > 0) {
        *from = addr;
        if (!p->have_engine) {
            p->engine = addr;
            p->have_engine = 1;
        } else {
            p->engine = addr;
        }
    }
    return n;
}

static int peer_send_to(Peer *p, const void *data, size_t len, const struct sockaddr_in *addr)
{
    return (int)sendto(p->fd, (const char *)data, (int)len, 0, (const struct sockaddr *)addr,
                       (int)sizeof(*addr)) == (int)len;
}

static int udp_start(Peer *p)
{
    char endpoint[64];
    uint16_t port;

    world_reset();
    if (!peer_open(p, &port)) {
        return 0;
    }
    ExternalAI_TestUseScripted(0);
    snprintf(endpoint, sizeof(endpoint), "127.0.0.1:%u", (unsigned)port);
    ExternalAI_Configure("1", endpoint);
    ExternalAI_TestSetNowMs(10000);
    log_reset();
    ExternalAI_OnMatchInit();
    if (!(g_ext.active && g_ext.socket_open == 1 && g_ext.scripted == 0)) {
        peer_close(p);
        return 0;
    }
    return 1;
}

static void udp_finish(Peer *p)
{
    ExternalAI_OnMatchEnd();
    peer_close(p);
}

static int recv_observation(Peer *p, ExternalAIObservation *obs, uint64_t want_tick)
{
    unsigned char buf[256];
    struct sockaddr_in from;
    int n = peer_recv(p, buf, sizeof(buf), &from);

    if (n != EXTERNAL_AI_OBSERVATION_SIZE) {
        return 0;
    }
    if (!ExternalAI_DecodeObservation(buf, (size_t)n, obs)) {
        return 0;
    }
    if (obs->tick != want_tick) {
        return 0;
    }
    return 1;
}

static int send_action(Peer *p, uint64_t epoch, uint64_t tick, uint16_t mask)
{
    ExternalAIAction act;
    unsigned char buf[64];

    act.epoch = epoch;
    act.tick = tick;
    act.mask = mask;
    if (ExternalAI_EncodeAction(buf, sizeof(buf), &act) != 26) {
        return 0;
    }
    return peer_send_to(p, buf, 26, &p->engine);
}

static int udp_basic_scenario(void)
{
    Peer p;
    ExternalAIObservation obs;
    unsigned char act[64];
    ExternalAIAction good;
    int i;

    CHECK(udp_start(&p));
    ExternalAI_TestSetNowMs(10000);
    tick();
    CHECK(recv_observation(&p, &obs, 0) == 1);
    CHECK(obs.epoch == g_ext.epoch && obs.applied_mask == 0);
    CHECK(obs.dx == 100 && obs.dy == 20);
    CHECK(g_ext.have_desired == 0);

    CHECK(send_action(&p, obs.epoch, 0, EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A));
    tick();
    CHECK(g_ext.have_desired == 1 && g_ext.desired_mask == (EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A));
    CHECK(g_ext.have_last_accepted == 1 && g_ext.last_accepted_tick == 0);
    CHECK(g_ext.controller_live == 1 && g_ext.next_tick == 2);
    CHECK(recv_observation(&p, &obs, 1) == 1);
    CHECK(obs.applied_mask == 0);  /* accepted after this tick's edge phase */

    tick();
    CHECK(g_root.input.keys[KEY_RIGHT] == 1 && g_root.input.keys[KEY_A] == 0);
    CHECK(recv_observation(&p, &obs, 2) == 1);
    CHECK(obs.applied_mask == EXTERNAL_AI_MASK_RIGHT);

    /* Malformed, duplicate, conflicting, old-epoch, future, truncated and
     * oversized packets must not change the accepted state. */
    good.epoch = g_ext.epoch;
    good.tick = 0;
    good.mask = EXTERNAL_AI_MASK_LEFT;
    CHECK(ExternalAI_EncodeAction(act, sizeof(act), &good) == 26);
    CHECK(peer_send_to(&p, act, 26, &p.engine));          /* duplicate tick 0 */
    act[0] = 'N';
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[0] = 'M';
    act[4] = 2;
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[4] = 1;
    act[5] = EXTERNAL_AI_TYPE_OBSERVATION;
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[5] = EXTERNAL_AI_TYPE_ACTION;
    act[7] = 27;
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[7] = 26;
    act[24] = 0x04;
    act[25] = 0x0c;                                       /* Left+Right + bit 10 */
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[24] = 0x03;
    act[25] = 0xf0;                                       /* valid mask, duplicate tick */
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[24] = 0;
    act[25] = 0x18;
    act[15] = 9;                                          /* wrong epoch */
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[15] = 0;
    act[23] = 99;                                         /* future tick */
    CHECK(peer_send_to(&p, act, 26, &p.engine));
    act[23] = 0;
    CHECK(peer_send_to(&p, act, 25, &p.engine));          /* truncated */
    {
        unsigned char big[40];
        memset(big, 0, sizeof(big));
        memcpy(big, act, 26);
        CHECK(peer_send_to(&p, big, sizeof(big), &p.engine)); /* oversized */
    }
    tick();  /* tick 3: applies A, drains the first eight bad datagrams */
    CHECK(g_root.input.keys[KEY_RIGHT] == 1 && g_root.input.keys[KEY_A] == 1);
    CHECK(g_ext.last_accepted_tick == 0 && g_ext.desired_mask == (EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A));
    CHECK(recv_observation(&p, &obs, 3) == 1);
    CHECK(obs.applied_mask == (EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A));
    tick();  /* tick 4 drains the remaining truncated/oversized pair */
    CHECK(g_ext.last_accepted_tick == 0 && g_ext.desired_mask == (EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_A));
    CHECK(recv_observation(&p, &obs, 4) == 1);

    /* Two valid replies in one drain: the newer tick wins. */
    CHECK(send_action(&p, g_ext.epoch, 3, EXTERNAL_AI_MASK_X));
    CHECK(send_action(&p, g_ext.epoch, 4, EXTERNAL_AI_MASK_B));
    tick();  /* tick 5 drains both, accepts tick 4 */
    CHECK(g_ext.last_accepted_tick == 4 && g_ext.desired_mask == EXTERNAL_AI_MASK_B);
    CHECK(recv_observation(&p, &obs, 5) == 1);

    /* Duplicate and out-of-order replies after acceptance are rejected. */
    CHECK(send_action(&p, g_ext.epoch, 4, EXTERNAL_AI_MASK_Z));
    CHECK(send_action(&p, g_ext.epoch, 3, EXTERNAL_AI_MASK_Y));
    tick();
    CHECK(g_ext.last_accepted_tick == 4 && g_ext.desired_mask == EXTERNAL_AI_MASK_B);
    CHECK(recv_observation(&p, &obs, 6) == 1);
    (void)i;
    udp_finish(&p);
    return 0;
}

static int udp_age_window_scenario(void)
{
    Peer p;
    ExternalAIObservation obs;
    uint64_t tick_no;

    CHECK(udp_start(&p));
    ExternalAI_TestSetNowMs(20000);
    /* Publish 18 observations without accepting any action. */
    for (tick_no = 0; tick_no < 18; tick_no++) {
        tick();
        CHECK(recv_observation(&p, &obs, tick_no) == 1);
        CHECK(obs.epoch == g_ext.epoch);
    }
    /* current tick 18: a tick 5 observation is 13 ticks old and rejected. */
    CHECK(send_action(&p, g_ext.epoch, 5, EXTERNAL_AI_MASK_Y));
    tick();
    CHECK(g_ext.have_desired == 0 && g_ext.have_last_accepted == 0);
    CHECK(recv_observation(&p, &obs, 18) == 1);
    /* current tick 19: tick 7 is exactly 12 ticks old and still usable. */
    CHECK(send_action(&p, g_ext.epoch, 7, EXTERNAL_AI_MASK_Y));
    tick();
    CHECK(g_ext.have_desired == 1 && g_ext.last_accepted_tick == 7);
    CHECK(g_ext.desired_mask == EXTERNAL_AI_MASK_Y);
    CHECK(recv_observation(&p, &obs, 19) == 1);
    udp_finish(&p);
    return 0;
}

static int udp_wall_expiry_scenario(void)
{
    Peer p;
    ExternalAIObservation obs;

    CHECK(udp_start(&p));
    ExternalAI_TestSetNowMs(30000);
    tick();
    CHECK(recv_observation(&p, &obs, 0) == 1);
    CHECK(send_action(&p, obs.epoch, 0, EXTERNAL_AI_MASK_X));
    tick();
    CHECK(g_ext.have_desired == 1 && g_ext.last_accepted_tick == 0);
    CHECK(recv_observation(&p, &obs, 1) == 1 && obs.applied_mask == 0);
    tick();
    CHECK(g_root.input.keys[KEY_X] == 1);
    CHECK(recv_observation(&p, &obs, 2) == 1 && obs.applied_mask == EXTERNAL_AI_MASK_X);

    ExternalAI_TestSetNowMs(ExternalAI_TestNowMs() + EXT_ACTION_MAX_AGE_MS);
    log_reset();
    tick();  /* tick 3: wall-clock limit expired before applying more edges */
    CHECK(g_root.input.keys[KEY_X] == 0);
    CHECK(g_root.input.read == 0 && g_root.input.write == 0);
    CHECK(g_ext.have_desired == 0 && g_ext.controller_live == 0);
    CHECK(strstr(t_log, "companion silent") != NULL);
    CHECK(recv_observation(&p, &obs, 3) == 1 && obs.applied_mask == 0);
    /* A new reply to the post-expiry observation works again. */
    CHECK(send_action(&p, obs.epoch, obs.tick, EXTERNAL_AI_MASK_Y));
    tick();
    CHECK(g_ext.have_desired == 1 && g_ext.last_accepted_tick == 3);
    CHECK(g_ext.desired_mask == EXTERNAL_AI_MASK_Y);
    CHECK(recv_observation(&p, &obs, 4) == 1);
    udp_finish(&p);
    return 0;
}

static int udp_tick_expiry_scenario(void)
{
    Peer p;
    ExternalAIObservation obs;
    int i;

    CHECK(udp_start(&p));
    ExternalAI_TestSetNowMs(40000);
    tick();
    CHECK(recv_observation(&p, &obs, 0) == 1);
    CHECK(send_action(&p, obs.epoch, 0, EXTERNAL_AI_MASK_A));
    tick();  /* tick 1 drains and accepts tick 0 */
    CHECK(g_ext.have_desired == 1 && g_ext.last_accepted_tick == 0);
    CHECK(recv_observation(&p, &obs, 1) == 1);
    for (i = 0; i < 11; i++) {  /* ticks 2..12: source age 2..12 */
        tick();
        CHECK(g_ext.have_desired == 1);
        CHECK(recv_observation(&p, &obs, (uint64_t)(2 + i)) == 1);
    }
    log_reset();
    tick();  /* tick 13: age 13 exceeds the tick window */
    CHECK(g_ext.have_desired == 0 && g_ext.controller_live == 0);
    CHECK(strstr(t_log, "companion silent") != NULL);
    CHECK(recv_observation(&p, &obs, 13) == 1);
    udp_finish(&p);
    return 0;
}

static int udp_isolation_attach_scenario(void)
{
    Peer p;
    Peer other;
    unsigned char raw[64];
    struct sockaddr_in wrong_from;
    ExternalAIObservation obs;
    ExternalAIAction act;
    uint16_t other_port;
    int n;

    CHECK(udp_start(&p));
    ExternalAI_TestSetNowMs(50000);
    tick();
    CHECK(recv_observation(&p, &obs, 0) == 1);
    CHECK(peer_open(&other, &other_port));
    memset(&wrong_from, 0, sizeof(wrong_from));
    wrong_from.sin_family = AF_INET;
    wrong_from.sin_port = htons(other_port);
    wrong_from.sin_addr.s_addr = htonl(0x7F000001u);
    act.epoch = obs.epoch;
    act.tick = 0;
    act.mask = EXTERNAL_AI_MASK_Z;
    CHECK(ExternalAI_EncodeAction(raw, sizeof(raw), &act) == 26);
    /* A packet from another local source port is filtered by the connected socket. */
    CHECK(peer_send_to(&other, raw, 26, &p.engine));
    tick();
    CHECK(g_ext.have_desired == 0 && g_ext.have_last_accepted == 0);
    CHECK(recv_observation(&p, &obs, 1) == 1);
    peer_close(&other);

    /* The companion attaches after the match has already started. */
    CHECK(send_action(&p, obs.epoch, obs.tick, EXTERNAL_AI_MASK_A));
    tick();
    CHECK(g_ext.have_desired == 1 && g_ext.last_accepted_tick == 1);
    CHECK(g_ext.desired_mask == EXTERNAL_AI_MASK_A);
    CHECK(recv_observation(&p, &obs, 2) == 1);
    udp_finish(&p);
    (void)n;
    return 0;
}

static int udp_tests(void)
{
    if (udp_basic_scenario() != 0) {
        return 1;
    }
    if (udp_age_window_scenario() != 0) {
        return 1;
    }
    if (udp_wall_expiry_scenario() != 0) {
        return 1;
    }
    if (udp_tick_expiry_scenario() != 0) {
        return 1;
    }
    return udp_isolation_attach_scenario();
}

#endif /* MUGEN_EXTERNAL_AI */

int main(void)
{
    int failures = 0;

    failures += codec_tests();
    failures += config_tests();
#ifdef MUGEN_EXTERNAL_AI
    if (failures == 0) {
        failures += scripted_input_tests();
    }
    if (failures == 0) {
        failures += lifecycle_tests();
    }
    if (failures == 0) {
        failures += udp_tests();
    }
#endif
    if (failures != 0) {
        printf("FAIL: %d external AI check group(s)\n", failures);
        return 1;
    }
#ifdef MUGEN_EXTERNAL_AI
    printf("ok: external AI codec/config/scripted input/lifecycle and loopback UDP checks\n");
#else
    printf("ok: external AI feature-off codec/config checks\n");
#endif
    return 0;
}
