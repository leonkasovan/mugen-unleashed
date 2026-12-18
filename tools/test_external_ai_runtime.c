/*
 * Runtime qualification adapter for the external AI controller, linked into a
 * test binary with --wrap=Round_Tick. It is not part of the production engine.
 *
 * MUGEN_EXT_AI_TEST_MODE:
 *   unset/"trace" : trace only (used with the UDP companion).
 *   "scripted"    : test-only scripted producer, no transport, P<n> owned by
 *                   the external AI controller.
 *   "human"       : the same one-edge-per-tick timeline injected through
 *                   GameVars.key_codes (the physical keyboard path), with the
 *                   external controller disabled.
 * MUGEN_EXT_AI_TEST_SLOT (1/2), MUGEN_EXT_AI_TEST_TICKS (stop after N fight
 * ticks), MUGEN_EXT_AI_TEST_FOCUS_TICK (same-poll focus loss/regain),
 * MUGEN_EXT_AI_TRACE (CSV filename, default ext-trace.csv).
 */
#include "mugen.h"
#include "external_ai.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int __real_Round_Tick(ScreenLoop *screen);

static uint16_t TraceTimelineMask(int tick)
{
    /* Each phase changes by one or two bits; both producers serialize changed
     * edges at one per tick, releases before presses.
     *
     * The round-start state holds ctrl = 0 for roughly the first 30 fight
     * ticks, and a command can only activate once ctrl is granted, so the
     * first measurable press starts after it: a light punch, then the walk. */
    if (tick < 32) {
        return 0;
    }
    if (tick < 36) {
        return EXTERNAL_AI_MASK_A;                 /* light punch, state 200 */
    }
    if (tick < 60) {
        return EXTERNAL_AI_MASK_RIGHT;
    }
    if (tick < 64) {
        return 0;
    }
    if (tick < 68) {
        return EXTERNAL_AI_MASK_DOWN;
    }
    if (tick < 72) {
        return EXTERNAL_AI_MASK_DOWN | EXTERNAL_AI_MASK_RIGHT;
    }
    if (tick < 76) {
        return EXTERNAL_AI_MASK_RIGHT;
    }
    if (tick < 80) {
        return EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_X;  /* QCF_x motion + x */
    }
    if (tick < 84) {
        return 0;
    }
    if (tick < 92) {
        return EXTERNAL_AI_MASK_A | EXTERNAL_AI_MASK_B;      /* button chord */
    }
    if (tick < 96) {
        return 0;
    }
    if (tick < 100) {
        return EXTERNAL_AI_MASK_LEFT;                        /* held direction */
    }
    if (tick < 108) {
        return 0;
    }
    if (tick < 116) {
        return EXTERNAL_AI_MASK_UP;
    }
    if (tick < 124) {
        return 0;
    }
    if (tick < 132) {
        return EXTERNAL_AI_MASK_DOWN;
    }
    if (tick < 140) {
        return EXTERNAL_AI_MASK_DOWN | EXTERNAL_AI_MASK_X;
    }
    if (tick < 148) {
        return 0;
    }
    if (tick < 156) {
        return EXTERNAL_AI_MASK_RIGHT | EXTERNAL_AI_MASK_Y;
    }
    return 0;
}

static uint16_t TraceWorldMask(const InputBuf *in)
{
    uint16_t mask = 0;

    if (in->keys[KEY_JUMP]) {
        mask |= EXTERNAL_AI_MASK_UP;
    }
    if (in->keys[KEY_CROUCH]) {
        mask |= EXTERNAL_AI_MASK_DOWN;
    }
    if (in->flipped) {
        if (in->keys[KEY_RIGHT]) {
            mask |= EXTERNAL_AI_MASK_LEFT;
        }
        if (in->keys[KEY_LEFT]) {
            mask |= EXTERNAL_AI_MASK_RIGHT;
        }
    } else {
        if (in->keys[KEY_LEFT]) {
            mask |= EXTERNAL_AI_MASK_LEFT;
        }
        if (in->keys[KEY_RIGHT]) {
            mask |= EXTERNAL_AI_MASK_RIGHT;
        }
    }
    if (in->keys[KEY_A]) {
        mask |= EXTERNAL_AI_MASK_A;
    }
    if (in->keys[KEY_B]) {
        mask |= EXTERNAL_AI_MASK_B;
    }
    if (in->keys[KEY_C]) {
        mask |= EXTERNAL_AI_MASK_C;
    }
    if (in->keys[KEY_X]) {
        mask |= EXTERNAL_AI_MASK_X;
    }
    if (in->keys[KEY_Y]) {
        mask |= EXTERNAL_AI_MASK_Y;
    }
    if (in->keys[KEY_Z]) {
        mask |= EXTERNAL_AI_MASK_Z;
    }
    return mask;
}

static int TraceKeyForWorldBit(int bit)
{
    switch (bit) {
    case 0:
        return KEY_JUMP;
    case 1:
        return KEY_CROUCH;
    case 2:
        return KEY_LEFT;
    case 3:
        return KEY_RIGHT;
    case 4:
        return KEY_A;
    case 5:
        return KEY_B;
    case 6:
        return KEY_C;
    case 7:
        return KEY_X;
    case 8:
        return KEY_Y;
    default:
        return KEY_Z;
    }
}

static void TracePushKeyCode(int code)
{
    IntArray *q = &g_game->key_codes;

    if (q->data == NULL || q->capacity <= 0) {
        return;
    }
    q->data[q->write] = code;
    q->write++;
    if (q->write >= q->capacity) {
        q->write = 0;
    }
    if (q->write == q->read) {
        q->read++;
        if (q->read >= q->capacity) {
            q->read = 0;
        }
    }
}

static uint32_t TraceCmdMask(const unsigned char *active, int base)
{
    uint32_t mask = 0;
    int i;

    for (i = 0; i < 32; i++) {
        int label = base + i;
        if (label >= 0 && label < CMD_MAX_LABELS && active[label] != 0) {
            mask |= 1u << i;
        }
    }
    return mask;
}

static void TraceRow(FILE *f, int slot)
{
    GameVars *g = g_game;
    Player *p1 = g->players[1];
    Player *p2 = g->players[2];
    int keys1 = 0;
    int keys2 = 0;
    int i;

    if (p1 != NULL) {
        for (i = 1; i < KEY_COUNT; i++) {
            if (p1->input.keys[i]) {
                keys1 |= 1 << i;
            }
        }
    }
    if (p2 != NULL) {
        for (i = 1; i < KEY_COUNT; i++) {
            if (p2->input.keys[i]) {
                keys2 |= 1 << i;
            }
        }
    }
    fprintf(f,
            "%u,%d,%d,%d,"
            "%d,%d,%d,%d,%d,%d,%.4f,%.4f,%d,%d,%d,%08x,%08x,"
            "%d,%d,%d,%d,%d,%d,%.4f,%.4f,%d,%d,%d,%08x,%08x,%llu\n",
            g->frames, g->round_state, g->round_state_time, g->round_no,
            p1 ? p1->state_no : -1, p1 ? p1->state_time : -1, p1 ? p1->movetype : -1,
            p1 ? p1->statetype : -1, p1 ? p1->ctrl : -1, p1 ? p1->life : -1,
            p1 ? p1->pos.x : 0.0, p1 ? p1->pos.y : 0.0, p1 ? p1->facing : 0, keys1,
            p1 ? p1->input.flipped : 0,
            p1 ? TraceCmdMask(p1->cmd_active, 0) : 0,
            p1 ? TraceCmdMask(p1->cmd_active, 32) : 0,
            p2 ? p2->state_no : -1, p2 ? p2->state_time : -1, p2 ? p2->movetype : -1,
            p2 ? p2->statetype : -1, p2 ? p2->ctrl : -1, p2 ? p2->life : -1,
            p2 ? p2->pos.x : 0.0, p2 ? p2->pos.y : 0.0, p2 ? p2->facing : 0, keys2,
            p2 ? p2->input.flipped : 0,
            p2 ? TraceCmdMask(p2->cmd_active, 0) : 0,
            p2 ? TraceCmdMask(p2->cmd_active, 32) : 0,
            (unsigned long long)ExternalAI_TestEpoch());
    (void)slot;
}

int __wrap_Round_Tick(ScreenLoop *screen)
{
    static int init;
    static int scripted_enabled;
    static int focus_ignored;
    static int fight_ticks;
    static int focus_done;
    static int exit_set;
    static FILE *trace;
    static const char *mode_env;
    static char mode[16];
    static int slot = 1;
    static int tick_limit;
    static int focus_tick;
    int result;
    GameVars *g = g_game;

    if (!init) {
        const char *s;
        const char *path;
        init = 1;
        memset(mode, 0, sizeof(mode));
        s = getenv("MUGEN_EXT_AI_TEST_MODE");
        if (s != NULL) {
            strncpy(mode, s, sizeof(mode) - 1);
        }
        s = getenv("MUGEN_EXT_AI_TEST_SLOT");
        if (s != NULL && (*s == '1' || *s == '2')) {
            slot = *s - '0';
        }
        s = getenv("MUGEN_EXT_AI_TEST_TICKS");
        tick_limit = s != NULL ? atoi(s) : 0;
        s = getenv("MUGEN_EXT_AI_TEST_FOCUS_TICK");
        focus_tick = s != NULL ? atoi(s) : 0;
        mode_env = mode;
        path = getenv("MUGEN_EXT_AI_TRACE");
        if (path == NULL || path[0] == '\0') {
            path = "ext-trace.csv";
        }
        trace = fopen(path, "w");
        if (trace != NULL) {
            fputs("frame,rs,rst,round,"
                  "p1_state,p1_time,p1_mv,p1_st,p1_ctrl,p1_life,p1_x,p1_y,p1_face,p1_keys,p1_flip,p1_cmdlo,p1_cmdhi,"
                  "p2_state,p2_time,p2_mv,p2_st,p2_ctrl,p2_life,p2_x,p2_y,p2_face,p2_keys,p2_flip,p2_cmdlo,p2_cmdhi,epoch\n",
                  trace);
        }
    }
#ifdef MUGEN_EXTERNAL_AI_TEST
    if (!scripted_enabled && strcmp(mode, "scripted") == 0) {
        scripted_enabled = 1;
        ExternalAI_TestUseScripted(1);
    }
    if (!focus_ignored) {
        /* The parity producers run as separate processes and the harness window
         * usually sits in the background, so a real focus loss would neutralise
         * one side only. Focus handling keeps its own case: the wrapper drives
         * System_OnActivate() itself when MUGEN_EXT_AI_TEST_FOCUS_TICK is set,
         * which still rotates the session epoch. */
        focus_ignored = 1;
        ExternalAI_TestIgnoreFocus(1);
    }
#else
    (void)scripted_enabled;
    (void)focus_ignored;
#endif

    if (g != NULL && g->screen_kind == 4 && g->round_state == 2) {
        Player *p = slot >= 1 && slot <= 2 ? g->players[slot] : NULL;
        uint16_t desired = TraceTimelineMask(fight_ticks);

        if (strcmp(mode, "scripted") == 0) {
#ifdef MUGEN_EXTERNAL_AI_TEST
            ExternalAI_TestSetMask(1, desired);
#else
            (void)desired;
#endif
        } else if (strcmp(mode, "human") == 0 && p != NULL && p->active) {
            uint16_t held = TraceWorldMask(&p->input);
            uint16_t releases = (uint16_t)(held & ~desired & EXTERNAL_AI_MASK_ALL);
            uint16_t presses = (uint16_t)((~held) & desired & EXTERNAL_AI_MASK_ALL);
            int bit = -1;
            int release = 0;
            int i;
            for (i = 0; i < 10; i++) {
                if (releases & (1u << i)) {
                    bit = i;
                    release = 1;
                    break;
                }
            }
            if (bit < 0) {
                for (i = 0; i < 10; i++) {
                    if (presses & (1u << i)) {
                        bit = i;
                        release = 0;
                        break;
                    }
                }
            }
            if (bit >= 0) {
                int key = TraceKeyForWorldBit(bit);
                int code = p->input_keys[key] | (release ? 0x1000 : 0);
                TracePushKeyCode(code);
            }
        }
        if (focus_tick > 0 && !focus_done && fight_ticks == focus_tick) {
            focus_done = 1;
            System_OnActivate(0);
            System_OnActivate(1);
        }
        fight_ticks++;
        if (tick_limit > 0 && fight_ticks >= tick_limit && !exit_set) {
            exit_set = 1;
            g->exit_frame = (int)g->frames + 1;
        }
    }

    result = __real_Round_Tick(screen);
    if (trace != NULL) {
        TraceRow(trace, slot);
        fflush(trace);
    }
    (void)mode_env;
    return result;
}
