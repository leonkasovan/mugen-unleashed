/*
 * Port addition: external AI controller for offline 1v1 Quick VS matches.
 *
 * The engine owns a loopback UDP socket and talks to a local companion. The
 * companion sends complete held button masks; this module applies at most one
 * ordinary press/release edge per fighting tick through PlayerInput_Push, the
 * same path a keyboard player uses. The original CPU AI is not involved.
 *
 * MUGEN_EXTERNAL_AI=0 builds keep only configuration validation and the wire
 * codec; the session/transport code and its socket headers are not compiled.
 */
#include "mugen.h"
#include "external_ai.h"

#ifdef MUGEN_EXTERNAL_AI
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <fcntl.h>
#include <unistd.h>
#include <errno.h>
#endif
#include <math.h>
#include <time.h>
#endif

#include <stddef.h>
#include <string.h>

/* Action window: the last 13 ticks (age 0..12) and 250 ms from send. */
#define EXT_WINDOW_TICKS 12
#define EXT_WINDOW_SLOTS 13
#define EXT_ACTION_MAX_AGE_MS 250

static int g_extPlayer;
static uint16_t g_extPort = EXTERNAL_AI_DEFAULT_PORT;

/* ------------------------------------------------------------ configuration */

static void Ext_Trim(const char *value, const char **begin, const char **end)
{
    const char *a = value;
    const char *b = value;

    while (*a == ' ' || *a == '\t' || *a == '\r' || *a == '\n') {
        a++;
    }
    while (*b != '\0') {
        b++;
    }
    while (b > a && (b[-1] == ' ' || b[-1] == '\t' || b[-1] == '\r' || b[-1] == '\n')) {
        b--;
    }
    *begin = a;
    *end = b;
}

static int Ext_ParsePlayer(const char *value, int *out)
{
    const char *a;
    const char *b;

    if (value == NULL) {
        return 0;
    }
    Ext_Trim(value, &a, &b);
    if (b - a != 1 || a[0] < '0' || a[0] > '2') {
        return 0;
    }
    *out = a[0] - '0';
    return 1;
}

static int Ext_ParsePort(const char *a, const char *b, uint16_t *out)
{
    unsigned long v = 0;

    if (a == b) {
        return 0;
    }
    for (; a < b; a++) {
        if (*a < '0' || *a > '9') {
            return 0;
        }
        v = v * 10ul + (unsigned long)(*a - '0');
        if (v > 65535ul) {
            return 0;
        }
    }
    if (v < 1ul) {
        return 0;
    }
    *out = (uint16_t)v;
    return 1;
}

static int Ext_ParseEndpoint(const char *value, uint16_t *port_out)
{
    static const char loopback[] = "127.0.0.1:";
    const char *a;
    const char *b;
    size_t prefix = sizeof(loopback) - 1;

    if (value == NULL) {
        return 0;
    }
    Ext_Trim(value, &a, &b);
    if ((size_t)(b - a) <= prefix || memcmp(a, loopback, prefix) != 0) {
        return 0;
    }
    return Ext_ParsePort(a + prefix, b, port_out);
}

void ExternalAI_Configure(const char *player_value, const char *endpoint_value)
{
    int player;
    uint16_t port = EXTERNAL_AI_DEFAULT_PORT;

    g_extPlayer = 0;
    g_extPort = EXTERNAL_AI_DEFAULT_PORT;
    if (player_value == NULL) {
        return;
    }
    if (!Ext_ParsePlayer(player_value, &player)) {
        Log_Printf("ExternalAI: [ExternalAI] Player must be 0, 1 or 2; external control disabled.\n");
        return;
    }
    if (player == 0) {
        return;
    }
    if (endpoint_value != NULL && !Ext_ParseEndpoint(endpoint_value, &port)) {
        Log_Printf("ExternalAI: [ExternalAI] Endpoint must be 127.0.0.1:<port 1..65535>; external control disabled.\n");
        return;
    }
#ifdef MUGEN_EXTERNAL_AI
    g_extPlayer = player;
    g_extPort = port;
#else
    {
        static int unavailable_logged;

        if (!unavailable_logged) {
            unavailable_logged = 1;
            Log_Printf("ExternalAI: [ExternalAI] Player = %d requested, but this build has no external AI; disabled.\n",
                       player);
        }
    }
#endif
}

int ExternalAI_ConfiguredPlayer(void)
{
    return g_extPlayer;
}

uint16_t ExternalAI_ConfiguredPort(void)
{
    return g_extPort;
}

/* -------------------------------------------------------------- wire codec */

static void Ext_PutU16(unsigned char *p, uint16_t v)
{
    p[0] = (unsigned char)(v >> 8);
    p[1] = (unsigned char)v;
}

static uint16_t Ext_GetU16(const unsigned char *p)
{
    return (uint16_t)(((uint16_t)p[0] << 8) | (uint16_t)p[1]);
}

static void Ext_PutU32(unsigned char *p, uint32_t v)
{
    p[0] = (unsigned char)(v >> 24);
    p[1] = (unsigned char)(v >> 16);
    p[2] = (unsigned char)(v >> 8);
    p[3] = (unsigned char)v;
}

static uint32_t Ext_GetU32(const unsigned char *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static int32_t Ext_I32FromU32(uint32_t u)
{
    if (u <= 0x7FFFFFFFu) {
        return (int32_t)u;
    }
    return (int32_t)(-(int64_t)(0xFFFFFFFFu - u) - 1);
}

static void Ext_PutU64(unsigned char *p, uint64_t v)
{
    Ext_PutU32(p, (uint32_t)(v >> 32));
    Ext_PutU32(p + 4, (uint32_t)v);
}

static uint64_t Ext_GetU64(const unsigned char *p)
{
    return ((uint64_t)Ext_GetU32(p) << 32) | (uint64_t)Ext_GetU32(p + 4);
}

static void Ext_PutI32(unsigned char *p, int32_t v)
{
    Ext_PutU32(p, (uint32_t)v);
}

static int32_t Ext_GetI32(const unsigned char *p)
{
    return Ext_I32FromU32(Ext_GetU32(p));
}

int ExternalAI_MaskValid(uint16_t mask)
{
    if ((mask & ~EXTERNAL_AI_MASK_ALL) != 0) {
        return 0;
    }
    if ((mask & EXTERNAL_AI_MASK_LEFT) && (mask & EXTERNAL_AI_MASK_RIGHT)) {
        return 0;
    }
    if ((mask & EXTERNAL_AI_MASK_UP) && (mask & EXTERNAL_AI_MASK_DOWN)) {
        return 0;
    }
    return 1;
}

int ExternalAI_EncodeAction(unsigned char *buf, size_t capacity, const ExternalAIAction *action)
{
    unsigned char *p;

    if (buf == NULL || action == NULL || capacity < EXTERNAL_AI_ACTION_SIZE ||
        !ExternalAI_MaskValid(action->mask)) {
        return 0;
    }
    p = buf;
    memcpy(p, "MEAI", 4);
    p[4] = EXTERNAL_AI_VERSION;
    p[5] = EXTERNAL_AI_TYPE_ACTION;
    Ext_PutU16(p + 6, EXTERNAL_AI_ACTION_SIZE);
    Ext_PutU64(p + 8, action->epoch);
    Ext_PutU64(p + 16, action->tick);
    Ext_PutU16(p + 24, action->mask);
    return EXTERNAL_AI_ACTION_SIZE;
}

int ExternalAI_DecodeAction(const unsigned char *buf, size_t length, ExternalAIAction *out)
{
    if (buf == NULL || out == NULL || length != EXTERNAL_AI_ACTION_SIZE) {
        return 0;
    }
    if (memcmp(buf, "MEAI", 4) != 0 || buf[4] != EXTERNAL_AI_VERSION ||
        buf[5] != EXTERNAL_AI_TYPE_ACTION || Ext_GetU16(buf + 6) != EXTERNAL_AI_ACTION_SIZE) {
        return 0;
    }
    {
        uint16_t mask = Ext_GetU16(buf + 24);
        if (!ExternalAI_MaskValid(mask)) {
            return 0;
        }
        out->epoch = Ext_GetU64(buf + 8);
        out->tick = Ext_GetU64(buf + 16);
        out->mask = mask;
    }
    return 1;
}

int ExternalAI_EncodeObservation(unsigned char *buf, size_t capacity, const ExternalAIObservation *obs)
{
    unsigned char *p;

    if (buf == NULL || obs == NULL || capacity < EXTERNAL_AI_OBSERVATION_SIZE) {
        return 0;
    }
    if ((obs->slot != 1 && obs->slot != 2) || (obs->facing != 1 && obs->facing != -1) ||
        (obs->flags & ~(EXTERNAL_AI_FLAG_SELF_CTRL | EXTERNAL_AI_FLAG_OPP_CTRL)) != 0 ||
        !ExternalAI_MaskValid(obs->applied_mask)) {
        return 0;
    }
    p = buf;
    memcpy(p, "MEAI", 4);
    p[4] = EXTERNAL_AI_VERSION;
    p[5] = EXTERNAL_AI_TYPE_OBSERVATION;
    Ext_PutU16(p + 6, EXTERNAL_AI_OBSERVATION_SIZE);
    Ext_PutU64(p + 8, obs->epoch);
    Ext_PutU64(p + 16, obs->tick);
    p[24] = obs->slot;
    p[25] = (unsigned char)obs->facing;
    Ext_PutU16(p + 26, obs->flags);
    Ext_PutU16(p + 28, obs->applied_mask);
    Ext_PutI32(p + 30, obs->dx);
    Ext_PutI32(p + 34, obs->dy);
    Ext_PutI32(p + 38, obs->self_life);
    Ext_PutI32(p + 42, obs->self_max_life);
    Ext_PutI32(p + 46, obs->opp_life);
    Ext_PutI32(p + 50, obs->opp_max_life);
    Ext_PutI32(p + 54, obs->self_power);
    Ext_PutI32(p + 58, obs->self_state);
    Ext_PutI32(p + 62, obs->opp_state);
    return EXTERNAL_AI_OBSERVATION_SIZE;
}

int ExternalAI_DecodeObservation(const unsigned char *buf, size_t length, ExternalAIObservation *out)
{
    if (buf == NULL || out == NULL || length != EXTERNAL_AI_OBSERVATION_SIZE) {
        return 0;
    }
    if (memcmp(buf, "MEAI", 4) != 0 || buf[4] != EXTERNAL_AI_VERSION ||
        buf[5] != EXTERNAL_AI_TYPE_OBSERVATION || Ext_GetU16(buf + 6) != EXTERNAL_AI_OBSERVATION_SIZE) {
        return 0;
    }
    if ((buf[24] != 1 && buf[24] != 2) || ((int8_t)buf[25] != 1 && (int8_t)buf[25] != -1)) {
        return 0;
    }
    if ((Ext_GetU16(buf + 26) & ~(EXTERNAL_AI_FLAG_SELF_CTRL | EXTERNAL_AI_FLAG_OPP_CTRL)) != 0) {
        return 0;
    }
    if (!ExternalAI_MaskValid(Ext_GetU16(buf + 28))) {
        return 0;
    }
    out->epoch = Ext_GetU64(buf + 8);
    out->tick = Ext_GetU64(buf + 16);
    out->slot = buf[24];
    out->facing = (int8_t)buf[25];
    out->flags = Ext_GetU16(buf + 26);
    out->applied_mask = Ext_GetU16(buf + 28);
    out->dx = Ext_GetI32(buf + 30);
    out->dy = Ext_GetI32(buf + 34);
    out->self_life = Ext_GetI32(buf + 38);
    out->self_max_life = Ext_GetI32(buf + 42);
    out->opp_life = Ext_GetI32(buf + 46);
    out->opp_max_life = Ext_GetI32(buf + 50);
    out->self_power = Ext_GetI32(buf + 54);
    out->self_state = Ext_GetI32(buf + 58);
    out->opp_state = Ext_GetI32(buf + 62);
    return 1;
}

#ifdef MUGEN_EXTERNAL_AI

/* ------------------------------------------------------------ session state */

#ifdef _WIN32
typedef SOCKET ExtSocket;
#define EXT_INVALID_SOCKET INVALID_SOCKET
#else
typedef int ExtSocket;
#define EXT_INVALID_SOCKET (-1)
#endif

typedef struct ExternalAISession {
    int active;
    int slot;
    int root_index;
    int root_id;
    int scripted;
    int socket_open;
    int wsa_started;
    ExtSocket sock;
    uint64_t epoch;
    int epoch_active;
    uint64_t next_tick;
    uint64_t win_tick[EXT_WINDOW_SLOTS];
    uint64_t win_ms[EXT_WINDOW_SLOTS];
    unsigned char win_valid[EXT_WINDOW_SLOTS];
    int have_desired;
    uint16_t desired_mask;
    uint64_t desired_source_tick;
    uint64_t desired_sent_ms;
    int have_last_accepted;
    uint64_t last_accepted_tick;
    uint64_t min_action_tick;
    int controller_live;
    int responsive_logged;
    int unreachable_logged;
    uint64_t focus_lost_events;
    uint64_t focus_handled_events;
    int focus_pending;
    int tick_live;
    int last_observation_valid;
    ExternalAIObservation last_observation;
} ExternalAISession;

static ExternalAISession g_ext;
static uint64_t g_extGeneration;

#ifdef MUGEN_EXTERNAL_AI_TEST
static int g_testScripted;
static int g_testIgnoreFocus;
static int g_testHaveMask;
static uint16_t g_testMask;
static int g_testClockSet;
static uint64_t g_testNowMs;
#else
#define g_testIgnoreFocus 0
#endif

static uint64_t Ext_NowMs(void)
{
#ifdef MUGEN_EXTERNAL_AI_TEST
    if (g_testClockSet) {
        return g_testNowMs;
    }
#endif
#ifdef _WIN32
    {
        static LARGE_INTEGER freq;
        LARGE_INTEGER counter;
        if (freq.QuadPart == 0) {
            QueryPerformanceFrequency(&freq);
        }
        QueryPerformanceCounter(&counter);
        if (freq.QuadPart <= 0) {
            return 0;
        }
        return (uint64_t)(counter.QuadPart * 1000 / freq.QuadPart);
    }
#else
    {
        struct timespec ts;
        if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0) {
            return 0;
        }
        return (uint64_t)ts.tv_sec * 1000u + (uint64_t)(ts.tv_nsec / 1000000l);
    }
#endif
}

/* ------------------------------------------------------------ input helpers */

static uint16_t Ext_WorldMask(const InputBuf *in)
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

static int Ext_KeyForBit(int bit, int flipped)
{
    switch (bit) {
    case 0:
        return KEY_JUMP;
    case 1:
        return KEY_CROUCH;
    case 2:
        return flipped ? KEY_RIGHT : KEY_LEFT;
    case 3:
        return flipped ? KEY_LEFT : KEY_RIGHT;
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

static Player *Ext_RootPlayer(void)
{
    GameVars *g = g_game;

    if (g == NULL || g_ext.root_index < 1 || g_ext.root_index > g->player_slots) {
        return NULL;
    }
    return g->players[g_ext.root_index];
}

static int Ext_IsHelperRecipient(const Player *root, const Player *p)
{
    return p != NULL && p->active && p->helper != 0 && p->root == root && p->no_keyctrl == 0 &&
           p->ai == 0 && p->input_keys == root->input_keys;
}

static int Ext_IsRecipient(const Player *root, const Player *p)
{
    return p != NULL && p->active && (p == root || Ext_IsHelperRecipient(root, p));
}

static void Ext_ClearPlayerInput(Player *p)
{
    InputBuf *in = &p->input;

    memset(in->keys, 0, sizeof(in->keys));
    in->read = 0;
    in->write = 0;
    memset(&p->cmd_state, 0, sizeof(p->cmd_state));
    memset(p->cmd_active, 0, sizeof(p->cmd_active));
    memset(p->cmd_active_frame, 0, sizeof(p->cmd_active_frame));
}

static void Ext_ClearOwnedInput(Player *root)
{
    GameVars *g = g_game;
    int i;

    if (root == NULL || g == NULL) {
        return;
    }
    for (i = 1; i <= g->player_slots; i++) {
        Player *p = g->players[i];
        if (p == NULL) {
            continue;
        }
        if (p == root) {
            Ext_ClearPlayerInput(p);
        } else if (Ext_IsHelperRecipient(root, p)) {
            Ext_ClearPlayerInput(p);
        }
    }
}

static int Ext_Eligible(Player **root_out)
{
    GameVars *g = g_game;
    Player *root;

    if (!g_ext.active || g == NULL) {
        return 0;
    }
    root = Ext_RootPlayer();
    if (root == NULL || !root->active || root->helper != 0 || root->id != g_ext.root_id) {
        return 0;
    }
    if (root->ai != 0 || root->input.locked != 0 || root->suspended != 0) {
        return 0;
    }
    if (g->screen_kind != 4 || g->round_state != 2) {
        return 0;
    }
    if (g->defocus_paused != 0 || g->console_open != 0 || g->input_blocked != 0 ||
        g->input_enabled == 0) {
        return 0;
    }
    if (g->window_active == 0 && !g_testIgnoreFocus) {
        return 0;
    }
    if (g->speedup != 0 || g->slow_counter != 0) {
        return 0;
    }
    *root_out = root;
    return 1;
}

static void Ext_Invalidate(Player *root, const char *reason)
{
    (void)reason;
    if (!g_ext.active) {
        return;
    }
    if (!(g_ext.epoch_active || g_ext.have_desired || g_ext.controller_live || g_ext.tick_live)) {
        return;
    }
    if (root != NULL) {
        Ext_ClearOwnedInput(root);
    }
    g_ext.epoch_active = 0;
    g_ext.have_desired = 0;
    g_ext.desired_mask = 0;
    g_ext.desired_source_tick = 0;
    g_ext.desired_sent_ms = 0;
    g_ext.have_last_accepted = 0;
    g_ext.last_accepted_tick = 0;
    g_ext.min_action_tick = 0;
    g_ext.controller_live = 0;
    memset(g_ext.win_valid, 0, sizeof(g_ext.win_valid));
    g_ext.tick_live = 0;
}

static void Ext_StartEpoch(Player *root)
{
    g_ext.epoch_active = 1;
    g_ext.epoch = ++g_extGeneration;
    if (g_ext.epoch == 0) {
        g_ext.epoch = ++g_extGeneration;
    }
    g_ext.next_tick = 0;
    memset(g_ext.win_valid, 0, sizeof(g_ext.win_valid));
    memset(g_ext.win_tick, 0, sizeof(g_ext.win_tick));
    memset(g_ext.win_ms, 0, sizeof(g_ext.win_ms));
    g_ext.have_desired = 0;
    g_ext.desired_mask = 0;
    g_ext.desired_source_tick = 0;
    g_ext.desired_sent_ms = 0;
    g_ext.have_last_accepted = 0;
    g_ext.last_accepted_tick = 0;
    g_ext.min_action_tick = 0;
    g_ext.controller_live = 0;
    g_ext.tick_live = 0;
    if (root != NULL) {
        Ext_ClearOwnedInput(root);
    }
}

static void Ext_PushWorldEdge(Player *p, int bit, int release)
{
    uint16_t bitmask = (uint16_t)(1u << bit);
    int already;
    int key;

    if (p == NULL || p->input.locked != 0) {
        return;
    }
    already = (Ext_WorldMask(&p->input) & bitmask) != 0;
    if (release ? !already : already) {
        return;
    }
    key = Ext_KeyForBit(bit, p->input.flipped);
    PlayerInput_Push(&p->input, key | (release ? 0x10 : 0));
}

static void Ext_ApplyEdge(Player *root, int bit, int release)
{
    GameVars *g = g_game;
    int i;

    Ext_PushWorldEdge(root, bit, release);
    if (g == NULL) {
        return;
    }
    for (i = 1; i <= g->player_slots; i++) {
        Player *p = g->players[i];
        if (p != NULL && p != root && Ext_IsHelperRecipient(root, p)) {
            Ext_PushWorldEdge(p, bit, release);
        }
    }
}

static int Ext_ActionFresh(uint64_t tick, uint64_t now_ms)
{
    if (!g_ext.have_desired) {
        return 0;
    }
    if (tick < g_ext.desired_source_tick) {
        return 0;
    }
    if (tick - g_ext.desired_source_tick > EXT_WINDOW_TICKS) {
        return 0;
    }
    if (now_ms < g_ext.desired_sent_ms) {
        return 0;
    }
    if (now_ms - g_ext.desired_sent_ms >= EXT_ACTION_MAX_AGE_MS) {
        return 0;
    }
    return 1;
}

static void Ext_ExpireController(Player *root, uint64_t tick, uint64_t now_ms)
{
    int was_live = g_ext.controller_live;

    (void)now_ms;
    Ext_ClearOwnedInput(root);
    g_ext.have_desired = 0;
    g_ext.desired_mask = 0;
    g_ext.desired_source_tick = 0;
    g_ext.desired_sent_ms = 0;
    g_ext.controller_live = 0;
    g_ext.min_action_tick = tick;
    g_ext.responsive_logged = 0;
    if (was_live) {
        Log_Printf("ExternalAI: P%d companion silent; slot neutral\n", g_ext.slot);
    }
}

/* --------------------------------------------------------------- transport */

static int Ext_LastSocketError(void)
{
#ifdef _WIN32
    return WSAGetLastError();
#else
    return errno;
#endif
}

static int Ext_WouldBlock(int err)
{
#ifdef _WIN32
    return err == WSAEWOULDBLOCK || err == WSAEINPROGRESS;
#else
    return err == EAGAIN || err == EWOULDBLOCK || err == EINTR;
#endif
}

static int Ext_Unreachable(int err)
{
#ifdef _WIN32
    return err == WSAECONNRESET || err == WSAECONNREFUSED;
#else
    return err == ECONNREFUSED || err == ECONNRESET;
#endif
}

static void Ext_FormatSocketError(char *buf, size_t size, int err)
{
    if (buf == NULL || size == 0) {
        return;
    }
    buf[0] = '\0';
#ifdef _WIN32
    if (FormatMessageA(FORMAT_MESSAGE_FROM_SYSTEM | FORMAT_MESSAGE_IGNORE_INSERTS, NULL,
                       (DWORD)err, 0, buf, (DWORD)size, NULL) != 0) {
        size_t len = strlen(buf);
        while (len > 0 && (buf[len - 1] == '\r' || buf[len - 1] == '\n')) {
            buf[len - 1] = '\0';
            len--;
        }
        return;
    }
    snprintf(buf, size, "Winsock error %d", err);
#else
    snprintf(buf, size, "%s", strerror(err));
#endif
}

static void Ext_CloseTransport(void)
{
    if (g_ext.socket_open) {
#ifdef _WIN32
        closesocket(g_ext.sock);
#else
        close(g_ext.sock);
#endif
        g_ext.socket_open = 0;
    }
    g_ext.sock = EXT_INVALID_SOCKET;
#ifdef _WIN32
    if (g_ext.wsa_started) {
        WSACleanup();
        g_ext.wsa_started = 0;
    }
#endif
}

static int Ext_OpenTransport(char *errbuf, size_t errcap)
{
    struct sockaddr_in addr;
    int err;

    if (g_ext.scripted) {
        return 1;
    }
#ifdef _WIN32
    {
        WSADATA wsa;
        int r = WSAStartup(MAKEWORD(2, 2), &wsa);
        if (r != 0) {
            Ext_FormatSocketError(errbuf, errcap, r);
            return 0;
        }
        g_ext.wsa_started = 1;
        g_ext.sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (g_ext.sock == INVALID_SOCKET) {
            err = WSAGetLastError();
            Ext_FormatSocketError(errbuf, errcap, err);
            Ext_CloseTransport();
            return 0;
        }
        {
            unsigned long one = 1;
            if (ioctlsocket(g_ext.sock, FIONBIO, &one) != 0) {
                err = WSAGetLastError();
                Ext_FormatSocketError(errbuf, errcap, err);
                Ext_CloseTransport();
                return 0;
            }
        }
    }
#else
    g_ext.sock = socket(AF_INET, SOCK_DGRAM, 0);
    if (g_ext.sock < 0) {
        err = errno;
        Ext_FormatSocketError(errbuf, errcap, err);
        return 0;
    }
    {
        int flags = fcntl(g_ext.sock, F_GETFL, 0);
        if (flags < 0 || fcntl(g_ext.sock, F_SETFL, flags | O_NONBLOCK) != 0) {
            err = errno;
            Ext_FormatSocketError(errbuf, errcap, err);
            Ext_CloseTransport();
            return 0;
        }
    }
#endif
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port = htons(g_extPort);
    addr.sin_addr.s_addr = htonl(0x7F000001u);
#ifdef _WIN32
    if (connect(g_ext.sock, (struct sockaddr *)&addr, (int)sizeof(addr)) != 0) {
        err = WSAGetLastError();
        Ext_FormatSocketError(errbuf, errcap, err);
        Ext_CloseTransport();
        return 0;
    }
#else
    if (connect(g_ext.sock, (struct sockaddr *)&addr, (socklen_t)sizeof(addr)) != 0) {
        err = errno;
        Ext_FormatSocketError(errbuf, errcap, err);
        Ext_CloseTransport();
        return 0;
    }
#endif
    g_ext.socket_open = 1;
    return 1;
}

static void Ext_NoteUnreachable(void)
{
    if (!g_ext.unreachable_logged) {
        g_ext.unreachable_logged = 1;
        Log_Printf("ExternalAI: P%d companion unreachable at 127.0.0.1:%u; slot neutral\n",
                   g_ext.slot, (unsigned)g_extPort);
    }
}

static int Ext_LookupSent(uint64_t tick, uint64_t *sent_ms)
{
    size_t index = (size_t)(tick % EXT_WINDOW_SLOTS);

    if (!g_ext.win_valid[index] || g_ext.win_tick[index] != tick) {
        return 0;
    }
    *sent_ms = g_ext.win_ms[index];
    return 1;
}

static void Ext_DrainActions(uint64_t current_tick, uint64_t now_ms)
{
    int i;
    int have_best = 0;
    ExternalAIAction best = { 0, 0, 0 };
    uint64_t best_ms = 0;

    if (!g_ext.socket_open) {
        return;
    }
    for (i = 0; i < 8; i++) {
        unsigned char buf[128];
        int n = (int)recv(g_ext.sock, (char *)buf, (int)sizeof(buf), 0);

        if (n > 0) {
            ExternalAIAction action;
            uint64_t sent_ms;
            if (ExternalAI_DecodeAction(buf, (size_t)n, &action) &&
                action.epoch == g_ext.epoch &&
                action.tick <= current_tick &&
                current_tick - action.tick <= EXT_WINDOW_TICKS &&
                action.tick >= g_ext.min_action_tick &&
                (!g_ext.have_last_accepted || action.tick > g_ext.last_accepted_tick) &&
                Ext_LookupSent(action.tick, &sent_ms) &&
                now_ms >= sent_ms && now_ms - sent_ms < EXT_ACTION_MAX_AGE_MS) {
                if (!have_best || action.tick > best.tick) {
                    best = action;
                    best_ms = sent_ms;
                    have_best = 1;
                }
            }
        } else if (n == 0) {
            continue;
        } else {
            int err = Ext_LastSocketError();
            if (Ext_WouldBlock(err)) {
                break;
            }
            if (Ext_Unreachable(err)) {
                Ext_NoteUnreachable();
                break;
            }
            break;
        }
    }
    if (have_best) {
        g_ext.desired_mask = best.mask;
        g_ext.desired_source_tick = best.tick;
        g_ext.desired_sent_ms = best_ms;
        g_ext.have_desired = 1;
        g_ext.last_accepted_tick = best.tick;
        g_ext.have_last_accepted = 1;
        g_ext.unreachable_logged = 0;
        if (!g_ext.controller_live) {
            g_ext.controller_live = 1;
            if (!g_ext.responsive_logged) {
                g_ext.responsive_logged = 1;
                Log_Printf("ExternalAI: P%d companion responsive\n", g_ext.slot);
            }
        }
    }
}

/* ------------------------------------------------------------- observations */

static int Ext_LocalI32(Player *root, double value, int32_t *out)
{
    double local;
    double truncated;

    if (root == NULL || root->data == NULL || !isfinite(value)) {
        return 0;
    }
    local = Player_ToLocalCoord(root, value);
    if (!isfinite(local)) {
        return 0;
    }
    truncated = trunc(local);
    if (truncated < -2147483648.0 || truncated > 2147483647.0) {
        return 0;
    }
    *out = (int32_t)truncated;
    return 1;
}

static int Ext_BuildObservation(Player *root, Player *enemy, uint64_t epoch, uint64_t tick,
                                ExternalAIObservation *out)
{
    uint16_t mask;
    int32_t dx;
    int32_t dy;
    int32_t power;

    if (root == NULL || enemy == NULL || !root->active || !enemy->active ||
        root->helper != 0 || enemy->helper != 0) {
        return 0;
    }
    if ((root->facing != 1 && root->facing != -1) ||
        !isfinite((double)root->pos.x) || !isfinite((double)root->pos.y) ||
        !isfinite((double)enemy->pos.x) || !isfinite((double)enemy->pos.y)) {
        return 0;
    }
    if (!Ext_LocalI32(root, (double)enemy->pos.x - (double)root->pos.x, &dx) ||
        !Ext_LocalI32(root, (double)enemy->pos.y - (double)root->pos.y, &dy)) {
        return 0;
    }
    mask = Ext_WorldMask(&root->input);
    if (!ExternalAI_MaskValid(mask)) {
        return 0;
    }
    power = root->power_ref != NULL ? *root->power_ref : root->power;
    out->epoch = epoch;
    out->tick = tick;
    out->slot = (uint8_t)g_ext.slot;
    out->facing = (int8_t)root->facing;
    out->flags = (uint16_t)((root->ctrl != 0 ? EXTERNAL_AI_FLAG_SELF_CTRL : 0) |
                            (enemy->ctrl != 0 ? EXTERNAL_AI_FLAG_OPP_CTRL : 0));
    out->applied_mask = mask;
    out->dx = dx;
    out->dy = dy;
    out->self_life = (int32_t)root->life;
    out->self_max_life = (int32_t)root->life_max;
    out->opp_life = (int32_t)enemy->life;
    out->opp_max_life = (int32_t)enemy->life_max;
    out->self_power = (int32_t)power;
    out->self_state = (int32_t)root->state_no;
    out->opp_state = (int32_t)enemy->state_no;
    return 1;
}

/* -------------------------------------------------------------------- hooks */

static int Ext_MatchGate(Player **root_out)
{
    GameVars *g = g_game;
    int side;
    int active_roots = 0;
    int i;
    Player *roots[2];

    if (g == NULL || g_extPlayer < 1 || g_extPlayer > 2) {
        return 0;
    }
    if (g->quick_vs == 0 || g->team_variant != 0 || g->demo_mode != 0 || g->arcade_side != 0 ||
        g->survival_side != 0 || g->speedtest != 0 || g->stresstest != 0 || g->screen_kind != 4) {
        Log_Printf("ExternalAI: P%d requested; requires an offline 1v1 Quick VS match; disabled\n",
                   g_extPlayer);
        return 0;
    }
#ifdef MUGEN_ROLLBACK
    if (Rollback_Requested()) {
        Log_Printf("ExternalAI: P%d requested; rollback sessions are not supported; disabled\n", g_extPlayer);
        return 0;
    }
#endif
    if (g->teams[0].member_count != 1 || g->teams[1].member_count != 1 ||
        g->match_members[0].count != 1 || g->match_members[1].count != 1 ||
        g->match_members[0].mode != TEAM_SINGLE || g->match_members[1].mode != TEAM_SINGLE) {
        Log_Printf("ExternalAI: P%d requested; needs one root fighter per side; disabled\n", g_extPlayer);
        return 0;
    }
    for (side = 0; side < 2; side++) {
        TeamSlot *slot = &g->match_members[side].slots[0];
        Player *p;
        if (slot->player != side + 1 || slot->player < 1 || slot->player > g->player_slots) {
            Log_Printf("ExternalAI: P%d requested; unexpected player slots; disabled\n", g_extPlayer);
            return 0;
        }
        p = g->players[slot->player];
        if (p == NULL || !p->active || p->helper != 0 || p->team_side != side + 1) {
            Log_Printf("ExternalAI: P%d requested; root fighter unavailable; disabled\n", g_extPlayer);
            return 0;
        }
        roots[side] = p;
    }
    for (i = 1; i <= g->player_slots; i++) {
        Player *p = g->players[i];
        if (p != NULL && p->active && p->helper == 0) {
            active_roots++;
        }
    }
    if (active_roots != 2) {
        Log_Printf("ExternalAI: P%d requested; needs exactly two root fighters; disabled\n", g_extPlayer);
        return 0;
    }
    *root_out = roots[g_extPlayer - 1];
    if ((*root_out)->ai != 0) {
        Log_Printf("ExternalAI: P%d is computer-controlled; external control disabled for this match\n",
                   g_extPlayer);
        return 0;
    }
    return 1;
}

void ExternalAI_OnMatchInit(void)
{
    Player *root = NULL;
    char errbuf[192];

    if (g_extPlayer == 0) {
        return;
    }
    if (g_ext.active) {
        ExternalAI_OnMatchEnd();
    }
    if (!Ext_MatchGate(&root)) {
        return;
    }
    memset(&g_ext, 0, sizeof(g_ext));
    g_ext.sock = EXT_INVALID_SOCKET;
    g_ext.active = 1;
    g_ext.slot = g_extPlayer;
    g_ext.root_index = g_extPlayer;
    g_ext.root_id = root->id;
#ifdef MUGEN_EXTERNAL_AI_TEST
    g_ext.scripted = g_testScripted;
#endif
    Ext_ClearOwnedInput(root);
    if (g_ext.scripted) {
        Log_Printf("ExternalAI: P%d scripted control active (test build)\n", g_ext.slot);
    } else if (Ext_OpenTransport(errbuf, sizeof(errbuf))) {
        Log_Printf("ExternalAI: P%d external control active (companion 127.0.0.1:%u)\n",
                   g_ext.slot, (unsigned)g_extPort);
    } else {
        Log_Printf("ExternalAI: P%d enabled, but loopback UDP socket failed (%s); slot stays neutral\n",
                   g_ext.slot, errbuf);
    }
}

void ExternalAI_OnMatchEnd(void)
{
    if (g_ext.active) {
        Player *root = Ext_RootPlayer();
        if (root != NULL && root->helper == 0) {
            Ext_ClearOwnedInput(root);
        }
    }
    Ext_CloseTransport();
    memset(&g_ext, 0, sizeof(g_ext));
    g_ext.sock = EXT_INVALID_SOCKET;
}

void ExternalAI_OnRoundReset(void)
{
    if (!g_ext.active) {
        return;
    }
    Ext_Invalidate(Ext_RootPlayer(), "round reset");
}

void ExternalAI_NotifyFocusLost(void)
{
    if (!g_ext.active) {
        return;
    }
    g_ext.focus_lost_events++;
}

void ExternalAI_BeginRoundTick(void)
{
    Player *root;
    int invalidate = 0;

    if (!g_ext.active) {
        return;
    }
    g_ext.tick_live = 0;
    if (g_ext.focus_lost_events != g_ext.focus_handled_events) {
        g_ext.focus_handled_events = g_ext.focus_lost_events;
        g_ext.focus_pending = 1;
    }
    root = Ext_RootPlayer();
    if (root != NULL && root->active && root->helper == 0 && root->id != g_ext.root_id) {
        g_ext.root_id = root->id;
        Ext_Invalidate(root, "replacement");
        Ext_ClearOwnedInput(root);
    }
    if (g_ext.focus_pending) {
        g_ext.focus_pending = 0;
        invalidate = 1;
    }
    if (!Ext_Eligible(&root)) {
        invalidate = 1;
    }
    if (invalidate) {
        Ext_Invalidate(root != NULL ? root : Ext_RootPlayer(), "not eligible");
    }
}

void ExternalAI_ApplyInput(void)
{
    Player *root = NULL;
    uint64_t tick;
    uint64_t now_ms;

    if (!g_ext.active) {
        return;
    }
    if (!Ext_Eligible(&root)) {
        Ext_Invalidate(Ext_RootPlayer(), "not eligible");
        return;
    }
    if (!g_ext.epoch_active) {
        Ext_StartEpoch(root);
    }
    tick = g_ext.next_tick;
    now_ms = Ext_NowMs();
#ifdef MUGEN_EXTERNAL_AI_TEST
    if (g_ext.scripted) {
        g_ext.have_desired = 1;
        g_ext.desired_mask = (g_testHaveMask && ExternalAI_MaskValid(g_testMask)) ? g_testMask : 0;
        g_ext.desired_source_tick = tick;
        g_ext.desired_sent_ms = now_ms;
        g_ext.controller_live = 1;
    }
#endif
    if (g_ext.have_desired && !Ext_ActionFresh(tick, now_ms)) {
        Ext_ExpireController(root, tick, now_ms);
    }
    if (g_ext.have_desired) {
        uint16_t held = Ext_WorldMask(&root->input);
        uint16_t releases = (uint16_t)(held & ~g_ext.desired_mask & EXTERNAL_AI_MASK_ALL);
        uint16_t presses = (uint16_t)((~held) & g_ext.desired_mask & EXTERNAL_AI_MASK_ALL);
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
            Ext_ApplyEdge(root, bit, release);
        }
    }
    g_ext.tick_live = 1;
}

void ExternalAI_PublishObservation(void)
{
    Player *root = NULL;
    Player *enemy;
    uint64_t tick;
    uint64_t now_ms;
    ExternalAIObservation obs;
    int have_obs;

    if (!g_ext.active) {
        return;
    }
    if (!Ext_Eligible(&root)) {
        Ext_Invalidate(Ext_RootPlayer(), "not eligible");
        return;
    }
    if (!g_ext.epoch_active || !g_ext.tick_live) {
        return;
    }
    tick = g_ext.next_tick;
    now_ms = Ext_NowMs();
    enemy = root->enemy;
    have_obs = Ext_BuildObservation(root, enemy, g_ext.epoch, tick, &obs);
    g_ext.last_observation_valid = have_obs;
    if (have_obs) {
        g_ext.last_observation = obs;
    }
    if (!g_ext.scripted && g_ext.socket_open) {
        if (have_obs) {
            unsigned char buf[EXTERNAL_AI_OBSERVATION_SIZE];
            int len = ExternalAI_EncodeObservation(buf, sizeof(buf), &obs);
            if (len == EXTERNAL_AI_OBSERVATION_SIZE) {
                int sent = (int)send(g_ext.sock, (const char *)buf, len, 0);
                if (sent == len) {
                    size_t index = (size_t)(tick % EXT_WINDOW_SLOTS);
                    g_ext.win_valid[index] = 1;
                    g_ext.win_tick[index] = tick;
                    g_ext.win_ms[index] = now_ms;
                } else if (sent < 0) {
                    int err = Ext_LastSocketError();
                    if (Ext_Unreachable(err)) {
                        Ext_NoteUnreachable();
                    }
                }
            }
        }
        Ext_DrainActions(tick, now_ms);
    }
    g_ext.next_tick++;
    g_ext.tick_live = 0;
}

int ExternalAI_OwnsInput(const Player *player)
{
    Player *root;

    if (!g_ext.active || player == NULL) {
        return 0;
    }
    root = Ext_RootPlayer();
    if (root == NULL || root->id != g_ext.root_id || root->helper != 0) {
        return 0;
    }
    return Ext_IsRecipient(root, player);
}

#ifdef MUGEN_EXTERNAL_AI_TEST
void ExternalAI_TestUseScripted(int enabled)
{
    g_testScripted = enabled != 0;
    if (g_ext.active && g_testScripted) {
        Ext_CloseTransport();
        g_ext.scripted = 1;
    }
}

void ExternalAI_TestSetMask(int have_mask, uint16_t mask)
{
    g_testHaveMask = have_mask != 0;
    g_testMask = mask;
}

void ExternalAI_TestSetNowMs(uint64_t now_ms)
{
    g_testClockSet = 1;
    g_testNowMs = now_ms;
}

uint64_t ExternalAI_TestNowMs(void)
{
    return g_testNowMs;
}

int ExternalAI_TestLastObservation(ExternalAIObservation *out)
{
    if (!g_ext.last_observation_valid || out == NULL) {
        return 0;
    }
    *out = g_ext.last_observation;
    return 1;
}

/* The current input epoch rotates on every invalidation, so a host harness can
 * tell "the controller was made neutral by a focus loss" from a real input
 * difference without reading engine internals. */
uint64_t ExternalAI_TestEpoch(void)
{
    return g_ext.active ? g_ext.epoch : 0;
}

/* Host harness only: keep the session eligible while the harness window sits in
 * the background. A window that never gains focus otherwise blocks every
 * injected input, and the harness drives the focus rotations itself through
 * System_OnActivate(), which still reaches Ext_Invalidate unchanged. */
void ExternalAI_TestIgnoreFocus(int enabled)
{
    g_testIgnoreFocus = enabled != 0;
}
#endif

#else /* !MUGEN_EXTERNAL_AI */

/* No session/transport in this build: configuration stays off and logs once. */

#endif /* MUGEN_EXTERNAL_AI */
