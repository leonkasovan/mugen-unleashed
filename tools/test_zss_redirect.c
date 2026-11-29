/* Redirection through the real trigger dispatcher, rather than the numeric
 * helper alone.
 *
 * The call chain a ZSS statement actually takes is
 *   Expr_Eval  ->  Trigger_EvalCtx  ->  Trigger_EvalZssNumeric(target, t)
 * and Trigger_EvalCtx is what turns `t->redirect` into a different Player. A
 * test that calls Trigger_EvalZssNumeric with the two players already chosen
 * says nothing about that: it would still pass if Trigger_EvalCtx handed over
 * the caller after resolving `enemy`. This drives the dispatcher, with a caller
 * and an enemy reporting different versions.
 *
 * trigger.c and expr.c are included (as test_cns_abi.c does) so the engine's
 * own expressions are what run. Engine subsystems the trigger branches under
 * test never reach are explicit aborting boundaries at the bottom.
 */
#include "mugen.h"
#include <assert.h>
#include "test_abi.h"
#ifdef main
#undef main
#endif

static GameVars game;
static Player caller, enemy;
static CharData caller_data, enemy_data;

/* Globals the expression and trigger code reads. Defined here rather than
 * linked from globals.c, whose tables pull in the whole engine. */
GameVars *g_game;
ExprValue g_exprStackValue[EXPR_STACK_SIZE];
int g_exprStackType[EXPR_STACK_SIZE];
int g_exprStackTop;
char g_libraryErrorText[0x100];
int g_outOfMemory;
/* g_triggerConsts is only indexed by const(name), which this test never
 * compiles; an empty table keeps the symbol without its 88 entries. */
TriggerConstInfo g_triggerConsts[TRIGGER_CONST_COUNT];
int g_triggersV10[] = {-1};
int g_triggersV11[] = {-1};
int g_frameRate = 60;

static unsigned int resolve_calls;
Player *Player_GetEnemy(Player *p, int n)
{
    (void)n;
    resolve_calls++;
    /* Honor a dead enemy the way the engine's lookup does: no enemy, no
     * redirect target. */
    if (p != &caller || p->enemy == NULL) return NULL;
    return &enemy;
}

/* Diagnostics: recorded, not printed, so a passing run stays quiet. */
static int warnings;
void Player_Warn(Player *p, const char *msg) { (void)p; (void)msg; warnings++; }
void Player_Warnf(Player *p, const char *fmt, ...) { (void)p; (void)fmt; warnings++; }
void Player_WarnRedirected(Player *p, Player *from, const char *msg)
{ (void)p; (void)from; (void)msg; warnings++; }
void Console_Printf(const char *fmt, ...) { (void)fmt; }
void Error_Printf(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "expr: ");
    vfprintf(stderr, fmt, ap);
    va_end(ap);
}
void Log_Printf(const char *fmt, ...) { (void)fmt; }
void Error_Exit(void) { abort(); }
void Error_Fatal(const char *fmt, ...) { (void)fmt; abort(); }
void Error_OutOfMemory(void) { abort(); }
void TextRing_Printf(TextRing *ring, const char *fmt, ...) { (void)ring; (void)fmt; }
void SDL_AtomicLock(SDL_SpinLock *lock) { assert(*lock == 0); *lock = 1; }
void SDL_AtomicUnlock(SDL_SpinLock *lock) { assert(*lock == 1); *lock = 0; }
int Version_ParseTriple(const char *s) { (void)s; return 0; }

#include "../src/trigger.c"
#include "../src/expr.c"

/* Camera and units: the trigger dispatcher references them for the other
 * triggers in the same switch; this test never evaluates one. */
float Camera_GetX(void) { abort(); }
float Camera_GetY(void) { abort(); }
float Units_From320(float v) { (void)v; abort(); }
int Anim_GetElemStart(AnimState *st, int index) { (void)st; (void)index; abort(); }
int Anim_ElemAtOffset(AnimState *st, int offset) { (void)st; (void)offset; abort(); }
int ZssMap_ParseKey(const char *source, char key[ZSS_MAP_KEY_MAX + 1], const char **end)
{ (void)source; (void)key; (void)end; return 0; }
int ZssMap_Read(Player *p, const char *key, ExprValue *value)
{ (void)p; (void)key; (void)value; abort(); }
float Zss_AiLevelF(const Player *p) { (void)p; abort(); }
float Camera_GetRawX(void) { abort(); }
float Camera_GetRawY(void) { abort(); }

/* --- Boundaries: not reached by `enemy, mugenVersion(...)`. --- */
int Ai_AddCommand(int *list, int label) { (void)list; (void)label; abort(); }
Coord *Coord_ScreenToStage(Coord *out, double x, double y, double z, double unit, int type, int pad)
{ (void)out; (void)x; (void)y; (void)z; (void)unit; (void)type; (void)pad; abort(); }
int Explods_Count(SysDrawList *list, int owner_id, int id)
{ (void)list; (void)owner_id; (void)id; abort(); }
Player *Helper_Find(Player *p, int id) { (void)p; (void)id; abort(); }
int Helpers_Count(Player *p, int id) { (void)p; (void)id; abort(); }
int Match_CheckOver(void) { abort(); }
int Match_Random(void) { abort(); }
int Player_AnimExists(Player *p, int action) { (void)p; (void)action; abort(); }
float Player_BodyDistX(Player *p, Player *other) { (void)p; (void)other; abort(); }
int Player_CountEnemies(Player *p) { (void)p; abort(); }
int Player_CountPartners(Player *p) { (void)p; abort(); }
float Player_DistX(Player *p, Player *other) { (void)p; (void)other; abort(); }
double Player_EdgeDist(Player *p, int body, int front) { (void)p; (void)body; (void)front; abort(); }
Player *Player_GetNearEnemy(Player *p, int n) { (void)p; (void)n; abort(); }
Player *Player_GetPartner(Player *p, int n) { (void)p; (void)n; abort(); }
Coord *Player_GetScreenPos(Player *p, Coord *out) { (void)p; (void)out; abort(); }
int Player_InEnemyGuardDist(Player *p) { (void)p; abort(); }
int Player_SelfAnimExists(Player *p, int action) { (void)p; (void)action; abort(); }
double Player_ToLocalCoord(Player *p, double v) { (void)p; (void)v; abort(); }
int Projectiles_Count(ProjectileList *pl) { (void)pl; abort(); }
int Projectiles_CountId(ProjectileList *pl, int id) { (void)pl; (void)id; abort(); }
int Targets_Count(KeyedArray *targets, int hit_id) { (void)targets; (void)hit_id; abort(); }
Player **Targets_Find(KeyedArray *targets, int hit_id) { (void)targets; (void)hit_id; abort(); }
int Team_HasFullLife(int side) { (void)side; abort(); }
Player *Player_FindById(int id) { (void)id; abort(); }
TargetEntry *Targets_FindPlayer(KeyedArray *targets, Player *p) { (void)targets; (void)p; abort(); }
void *Mem_Calloc(size_t n, size_t size) { return calloc(n, size); }

static void eval(const char *text, Player *p, int *out)
{
    Expr e = {0};
    ExprCompileCtx compile = {&caller_data, NULL, 0};
    ExprEvalCtx frame = {0};
    const char *end = NULL;
    float f = 0.0f;

    /* ZSS goes through the explicit-context entry point; the legacy one has no
     * context and deliberately rejects mugenVersion. */
    assert(Expr_CompileCtx(text, &e, &caller_data, &end, EXPR_WANT_ANY, &compile));
    if (*end != '\0') fprintf(stderr, "%s: stopped at '%s'\n", text, end);
    assert(*end == '\0');
    assert(Expr_EvalCtx(p, &e, out, &f, &frame) == 1);
    Expr_Free(&e);
}

int main(void)
{
    int major, minor;

    TEST_REPORT_ABI();
    g_game = &game;
    g_exprStackTop = -1;
    caller_data.mugenversion_zss = 0x00010001u;   /* caller is 1.1 */
    enemy_data.mugenversion_zss = 0x00010000u;    /* enemy is 1.0 */
    caller.data = &caller_data;
    enemy.data = &enemy_data;
    caller.enemy = &enemy;

    /* The dispatcher must resolve the redirect: one lookup, not zero. */
    resolve_calls = 0; warnings = 0;
    eval("enemy,mugenVersion(minor)", &caller, &minor);
    assert(resolve_calls == 1);
    assert(minor == 0);          /* the enemy's minor, not the caller's 1 */
    assert(warnings == 0);

    eval("enemy,mugenVersion(major)", &caller, &major);
    assert(major == 1);

    /* Unredirected reads stay on the caller and resolve nothing. */
    resolve_calls = 0;
    eval("mugenVersion(minor)", &caller, &minor);
    assert(resolve_calls == 0);
    assert(minor == 1);

    /* Same expression, other acting player: the answer follows the caller. */
    eval("mugenVersion(minor)", &enemy, &minor);
    assert(minor == 0);

    /* Swap the versions: the redirect must still report the enemy, so a
     * dispatcher that leaked the caller would now disagree. */
    caller_data.mugenversion_zss = 0x00010000u;
    enemy_data.mugenversion_zss = 0x00010001u;
    eval("enemy,mugenVersion(minor)", &caller, &minor);
    assert(minor == 1);

    /* Ikemen's WinMugen normalization is visible through the dispatcher too. */
    enemy_data.mugenversion_zss = 0x00000005u;
    eval("enemy,mugenVersion(major)", &caller, &major);
    eval("enemy,mugenVersion(minor)", &caller, &minor);
    assert(major == 0 && minor == 5);

    /* A dead enemy is a failed redirect: the dispatcher resolves, finds nothing
     * and pushes bottom rather than quietly reporting the caller's version. */
    caller_data.mugenversion_zss = 0x00010001u;
    caller.enemy = NULL;
    resolve_calls = 0; warnings = 0;
    {
        Expr e = {0};
        ExprCompileCtx compile = {&caller_data, NULL, 0};
        ExprEvalCtx frame = {0};
        const char *end = NULL;
        float f = 0.0f;
        int result;
        assert(Expr_CompileCtx("enemy,mugenVersion(minor)", &e, &caller_data, &end, EXPR_WANT_ANY, &compile));
        assert(Expr_EvalCtx(&caller, &e, &result, &f, &frame) == 3);   /* bottom */
        assert(resolve_calls == 1 && warnings == 1);
        Expr_Free(&e);
    }
    assert(g_exprStackTop == -1);

    puts("ok: enemy,mugenVersion(...) resolves through Trigger_EvalCtx and reports the enemy");
    return 0;
}
