/* Port addition: ZSS scripting compiled out (MUGEN_ZSS=0).
 *
 * The eight zss_*.c units and scriptparams.c leave the build, but their
 * call sites stay in char.c, sctrl.c, trigger.c, statedef.c, round.c,
 * helper.c, playerstate.c and rollback.c. This file supplies the symbols
 * those files still reference, the same way src/model_stub.c does for
 * MUGEN_MODEL3D. Nothing here runs in a ZSS-enabled build.
 *
 * If a caller globs the source directory without passing MUGEN_ZSS (as the
 * Android host test does), mugen.h defaults it to 1. The caller then gets
 * the real ZSS units and an empty stub.
 *
 * The load path is guarded separately: Char_LoadZssStates (char.c) reports a
 * disabled build and fails, so no ZSS program is ever installed and the
 * remaining entry points are reached only by legacy CNS code. */
#include "mugen.h"
#include "zss_binding.h"
#include "zss_map.h"
#include "zss_assert.h"

#if !MUGEN_ZSS

/* AssertSpecial extensions: accepted and discarded, so a CNS character that
 * carries them still parses. Test is always false, which is what "the flag
 * was never set" means to the legacy code. */
int ZssAssert_Set(Player *player, int index)
{
    (void)player; (void)index;
    return 1;
}
int ZssAssert_Test(Player *player, int index)
{
    (void)player; (void)index;
    return 0;
}
void ZssAssert_ClearPlayer(Player *player) { (void)player; }
void ZssAssert_BeginTick(Player *player, int running) { (void)player; (void)running; }

#ifdef MUGEN_ROLLBACK
/* Region_Add treats a NULL region as "nothing to snapshot" and succeeds. */
void *ZssAssert_RollbackStorage(size_t *size)
{
    if (size != NULL) *size = 0;
    return NULL;
}
#endif

/* A map key cannot be parsed without the compiler, so map()/mapset never
 * produce a controller and Read stays bottom. */
int ZssMap_ParseKey(const char *source, char key[ZSS_MAP_KEY_MAX+1], const char **end)
{
    (void)source; (void)key; (void)end;
    return 0;
}
int ZssMap_Read(Player *player, const char *key, ExprValue *value)
{
    (void)player; (void)key;
    if (value != NULL) memset(value, 0, sizeof(*value));
    return EXPR_BOTTOM;
}
void ZssMap_ResetPlayer(Player *player) { (void)player; }
void ZssMap_FreeDefaults(CharData *owner) { (void)owner; }
/* Unreachable: char.c calls this only for a character that loaded .zss. */
int ZssMap_LoadDefaults(Ini *ini, CharData *owner, const char **error)
{
    (void)ini; (void)owner;
    if (error != NULL) *error = NULL;
    return 1;
}
int ZssMap_Apply(Player *player, StateCtrl *controller, ExprEvalCtx *frame)
{
    (void)player; (void)controller; (void)frame;
    return 0;
}
float Zss_AiLevelF(const Player *player) { (void)player; return 0.0f; }

/* No state is ever bound to a ZSS program, so the whole installed-program
 * surface is inert. */
int Zss_IsBoundState(const StateDef *state) { (void)state; return 0; }
void Zss_PrepareStateCounters(Player *player, const StateDef *state, int force)
{
    (void)player; (void)state; (void)force;
}
void Zss_RunGlobalState(Player *player) { (void)player; }
int Zss_RunBoundBody(Player *player, void *binding, StateRunCtx *context)
{
    (void)player; (void)binding; (void)context;
    return 0;
}
void Zss_FreeBoundBody(void *binding) { (void)binding; }

#endif /* !MUGEN_ZSS */
