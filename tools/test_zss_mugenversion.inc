/* mugenVersion(major|minor): the acting character's [Info] mugenversion.
 * Port addition, ZSS only: the legacy CNS parser must keep rejecting the name.
 * The value is the character's own encoding (major<<24 | minor<<16 | patch<<8),
 * read from the redirected target so an enemy's version can be compared. */
static void test_zss_mugenversion(void)
{
    const char *bad[]={"mugenVersion()","mugenVersion(maj)","mugenVersion(1)",
        "mugenVersion(major,minor)","mugenVersion(\"major\")","mugenVersion($x)"};
    Expr expression={0}, copy={0};
    ExprCompileCtx compile={&owner,context_slot,0};
    ExprEvalCtx frame={0};
    const char *end;
    unsigned saved=owner.mugenversion;
    int result, i;
    float f;

    /* The shared fixture must arrive intact from the previous test. */
    assert(player.data==&owner && player.id==1001 && !player.ai && !player.ai_level);
    assert(saved==0x01010000);   /* main() seeds 1.1 */
    assert(Expr_CompileCtx("mugenVersion(major)",&expression,&owner,&end,EXPR_WANT_ANY,&compile) && !*end);
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    Expr_Free(&expression);zss_no_allocs();
    assert(Expr_CompileCtx("mugenVersion(minor)",&expression,&owner,&end,EXPR_WANT_ANY,&compile) && !*end);
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    Expr_Free(&expression);zss_no_allocs();

    /* Ikemen normalizes: only exactly 1.0 and 1.1 keep their parts. Everything
     * else -- WinMugen 0.98, the missing value 0, a date-style or future
     * version -- reports WinMugen as 0.5. */
    owner.mugenversion=0x01000000;
    assert(Expr_CompileCtx("mugenVersion(major)",&expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    Expr_Free(&expression);
    assert(Expr_CompileCtx("mugenVersion(minor)",&expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==0);
    Expr_Free(&expression);zss_no_allocs();
    owner.mugenversion=0x01010000;

    {
        /* raw encoding -> (major, minor) reported */
        struct {unsigned raw;int major,minor;} norm[]={
            {0x01010000,1,1},   /* 1.1 keeps its parts */
            {0x01000000,1,0},   /* 1.0 keeps its parts */
            {0x00090008,0,5},   /* WinMugen 0.98 normalizes */
            {0x00000000,0,5},   /* missing [Info] mugenversion */
            {0x02030000,0,5},   /* a future/unknown version */
            {0x01020000,0,5},   /* 1.2 is not one Ikemen accepts */
        };
        for(i=0;i<(int)(sizeof(norm)/sizeof(*norm));i++) {
            owner.mugenversion=norm[i].raw;
            assert(Expr_CompileCtx("mugenVersion(major)",&expression,&owner,&end,EXPR_WANT_ANY,&compile));
            assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==norm[i].major);
            Expr_Free(&expression);
            assert(Expr_CompileCtx("mugenVersion(minor)",&expression,&owner,&end,EXPR_WANT_ANY,&compile));
            assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==norm[i].minor);
            Expr_Free(&expression);zss_no_allocs();
        }
        owner.mugenversion=saved;
    }

    /* Reads the character data at evaluation time, not the parse-time copy. */
    owner.mugenversion=0x00090008;
    assert(Expr_CompileCtx("mugenVersion(major)=0 && mugenVersion(minor)=5",
        &expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    owner.mugenversion=0x01010000;
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==0);
    assert(Expr_Clone(&copy,&expression));Expr_Free(&expression);Expr_Free(&copy);
    owner.mugenversion=0x01000000;
    assert(Expr_CompileCtx("mugenVersion(major)=1 && mugenVersion(minor)=0",
        &expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    Expr_Free(&expression);owner.mugenversion=saved;zss_no_allocs();

    /* A player with no character data reports 0 rather than dereferencing. */
    player.data=NULL;
    assert(Expr_CompileCtx("mugenVersion(major)+mugenVersion(minor)",
        &expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==0);
    Expr_Free(&expression);player.data=&owner;zss_no_allocs();

    /* The trigger reads the player it is given, which after redirection is the
     * retargeted one (Trigger_EvalCtx sets target from the redirect). Feed the
     * evaluator two different characters to pin that: caller 1.1, enemy 1.0. */
    {
        static Player caller, enemy;
        static CharData enemy_data;
        Trigger trig;
        ExprValue tok;

        enemy_data.mugenversion=0x01000000;   /* enemy is 1.0 */
        owner.mugenversion=0x01010000;        /* caller is 1.1 */
        caller.data=&owner;enemy.data=&enemy_data;

        memset(&trig,0,sizeof(trig));
        trig.id=TRIGGER_ZSS_MUGENVERSION;trig.value=1;   /* minor */
        assert(Trigger_EvalZssNumeric(&caller,&trig));
        tok=g_exprStackValue[g_exprStackTop];
        assert(g_exprStackType[g_exprStackTop]==EXPR_INT && tok.i==1);  /* caller 1.1 */
        g_exprStackTop--;

        assert(Trigger_EvalZssNumeric(&enemy,&trig));                   /* retargeted */
        tok=g_exprStackValue[g_exprStackTop];
        assert(g_exprStackType[g_exprStackTop]==EXPR_INT && tok.i==0);  /* enemy 1.0 */
        g_exprStackTop--;

        /* major is the same for both, so minor is what distinguishes them */
        trig.value=0;
        assert(Trigger_EvalZssNumeric(&enemy,&trig));
        assert(g_exprStackValue[g_exprStackTop].i==1);
        g_exprStackTop--;
        zss_no_allocs();
    }

    for(i=0;i<(int)(sizeof(bad)/sizeof(*bad));i++) {
        assert(!Expr_CompileCtx(bad[i],&expression,&owner,&end,EXPR_WANT_ANY,&compile));
        Expr_Free(&expression);zss_no_allocs();
    }
    /* Legacy CNS expressions have no ZSS context and must not gain the trigger. */
    assert(!Expr_Compile("mugenVersion(major)",&expression,&owner,NULL,EXPR_WANT_ANY));
    Expr_Free(&expression);zss_no_allocs();
    puts("ok: ZSS mugenVersion(major|minor) reads 1.1/1.0/WinMugen parts and stays out of CNS");
}
