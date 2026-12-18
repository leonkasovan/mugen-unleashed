/*
 * Port addition: external AI controller for offline 1v1 Quick VS matches.
 *
 * The module owns one human-side fighter slot, reads a loopback UDP companion
 * protocol (see docs/EXTERNAL_AI.md), and feeds ordinary button edges through
 * the same input path as a human player. The original CPU/AI remains untouched.
 */
#ifndef MUGEN_EXTERNAL_AI_H
#define MUGEN_EXTERNAL_AI_H

#include <stddef.h>
#include <stdint.h>

#define EXTERNAL_AI_VERSION 1
#define EXTERNAL_AI_TYPE_OBSERVATION 1
#define EXTERNAL_AI_TYPE_ACTION 2
#define EXTERNAL_AI_OBSERVATION_SIZE 66
#define EXTERNAL_AI_ACTION_SIZE 26
#define EXTERNAL_AI_DEFAULT_PORT 8765

/* Action mask bits, in wire order. */
#define EXTERNAL_AI_MASK_UP    0x0001u
#define EXTERNAL_AI_MASK_DOWN  0x0002u
#define EXTERNAL_AI_MASK_LEFT  0x0004u
#define EXTERNAL_AI_MASK_RIGHT 0x0008u
#define EXTERNAL_AI_MASK_A     0x0010u
#define EXTERNAL_AI_MASK_B     0x0020u
#define EXTERNAL_AI_MASK_C     0x0040u
#define EXTERNAL_AI_MASK_X     0x0080u
#define EXTERNAL_AI_MASK_Y     0x0100u
#define EXTERNAL_AI_MASK_Z     0x0200u
#define EXTERNAL_AI_MASK_ALL   0x03FFu

/* Observation flags (u16). */
#define EXTERNAL_AI_FLAG_SELF_CTRL 0x0001u
#define EXTERNAL_AI_FLAG_OPP_CTRL  0x0002u

typedef struct ExternalAIObservation {
    uint64_t epoch;
    uint64_t tick;
    uint8_t slot;
    int8_t facing;
    uint16_t flags;
    uint16_t applied_mask;
    int32_t dx;
    int32_t dy;
    int32_t self_life;
    int32_t self_max_life;
    int32_t opp_life;
    int32_t opp_max_life;
    int32_t self_power;
    int32_t self_state;
    int32_t opp_state;
} ExternalAIObservation;

typedef struct ExternalAIAction {
    uint64_t epoch;
    uint64_t tick;
    uint16_t mask;
} ExternalAIAction;

/* Configuration (Config_Load): raw "Player" and "Endpoint" values, or NULL. */
void ExternalAI_Configure(const char *player_value, const char *endpoint_value);
int ExternalAI_ConfiguredPlayer(void);
uint16_t ExternalAI_ConfiguredPort(void);

/* Wire codec. Sizes and byte order are pinned by tests. */
int ExternalAI_MaskValid(uint16_t mask);
int ExternalAI_EncodeObservation(unsigned char *buf, size_t capacity, const ExternalAIObservation *obs);
int ExternalAI_DecodeObservation(const unsigned char *buf, size_t length, ExternalAIObservation *out);
int ExternalAI_EncodeAction(unsigned char *buf, size_t capacity, const ExternalAIAction *action);
int ExternalAI_DecodeAction(const unsigned char *buf, size_t length, ExternalAIAction *out);

#ifdef MUGEN_EXTERNAL_AI
/* Match lifecycle and tick hooks (call sites are under this guard). */
void ExternalAI_OnMatchInit(void);
void ExternalAI_OnMatchEnd(void);
void ExternalAI_OnRoundReset(void);
void ExternalAI_NotifyFocusLost(void);
void ExternalAI_BeginRoundTick(void);
void ExternalAI_ApplyInput(void);
void ExternalAI_PublishObservation(void);
int ExternalAI_OwnsInput(const Player *player);
#endif

#ifdef MUGEN_EXTERNAL_AI_TEST
/* Test-only scripted producer (no transport) and deterministic time. */
void ExternalAI_TestUseScripted(int enabled);
void ExternalAI_TestSetMask(int have_mask, uint16_t mask);
void ExternalAI_TestSetNowMs(uint64_t now_ms);
uint64_t ExternalAI_TestNowMs(void);
int ExternalAI_TestLastObservation(ExternalAIObservation *out);
uint64_t ExternalAI_TestEpoch(void);
void ExternalAI_TestIgnoreFocus(int enabled);
#endif

#endif /* MUGEN_EXTERNAL_AI_H */
