/* mugenVersion(major|minor): the M.U.G.E.N version of the acting character,
 * read the way Ikemen reads it.
 *
 * Two independent things are pinned here:
 *  1. Version_ParseZss, which Char_LoadDef uses for CharData.mugenversion_zss.
 *     Ikemen splits the DEF value on '.' and parses each component as its own
 *     integer, so "1.10" is 1.10 (not 1.1) and "1.01" is 1.1 (not 1.0 plus
 *     hundredths). Version_Parse's decimal encoding cannot express either.
 *  2. The trigger reports that parsed word, from the player it is given.
 * Port addition, ZSS only: the legacy CNS parser must keep rejecting the name.
 */
static void test_zss_mugenversion(void)
{
    /* char text -> Version_ParseZss result. 0x0005xxxx is WinMugen 0.5. */
    static const struct {const char *text; unsigned int want;} parse[]={
        {"1.1",    0x00010001u},   /* 1.1 */
        {"1.0",    0x00010000u},   /* 1.0 */
        {" 1.1 ",  0x00010001u},   /* Ikemen trims each component */
        {"01.1",   0x00010001u},   /* a leading zero does not change the value */
        {"1.1.5",  0x00010001u},   /* a third component is never read */
        {"1.00",   0x00010000u},   /* "00" is minor 0 */
        /* Ikemen reads these digit by digit, so neither is what one expects: */
        {"1.10",   0x00000005u},   /* minor 10: neither 1.0 nor 1.1 -> WinMugen */
        {"1.01",   0x00010001u},   /* minor 1: 1.1 */
        /* Everything else is WinMugen, including a missing or broken value. */
        {"0.98",   0x00000005u},
        {"",       0x00000005u},
        {"1.",     0x00000005u},
        {".1",     0x00000005u},
        {"abc",    0x00000005u},
        {"1.2",    0x00000005u},
        {"2.0",    0x00000005u},
        {"1.1x",   0x00000005u},
        {"1.99999",0x00000005u},   /* a component past uint16 is an error */
        {"1.1 ",   0x00010001u},   /* a trailing space is trimmed too */
        {" 01.01", 0x00010001u},   /* leading zeros on both components */
    };
    const char *bad[]={"mugenVersion()","mugenVersion(maj)","mugenVersion(1)",
        "mugenVersion(major,minor)","mugenVersion(\"major\")","mugenVersion($x)"};
    /* word -> (major, minor) reported, and the contradicting legacy value that
     * the trigger must ignore. */
    static const struct {unsigned int word, legacy; int major, minor;} read[]={
        {0x00010001u, 0x00010000u, 1, 1},   /* 1.1, legacy says 1.0 */
        {0x00010000u, 0x00010001u, 1, 0},   /* 1.0, legacy says 1.1 */
        {0x00000005u, 0x01010000u, 0, 5},   /* WinMugen, legacy says 1.1 */
        {0x00000000u, 0x01010000u, 0, 0},   /* no data recorded */
    };
    Expr expression={0}, copy={0};
    ExprCompileCtx compile={&owner,context_slot,0};
    ExprEvalCtx frame={0};
    const char *end;
    unsigned saved_word=owner.mugenversion_zss;
    unsigned saved_legacy=owner.mugenversion;
    int result, i;
    float f;
    size_t j;

    /* The shared fixture must arrive intact from the previous test. */
    assert(player.data==&owner && player.id==1001 && !player.ai && !player.ai_level);
    assert(saved_legacy==0x01010000);   /* main() seeds 1.1 */

    /* The parser, independently of any character. */
    for (j=0;j<sizeof(parse)/sizeof(*parse);j++) {
        unsigned int got=Version_ParseZss(parse[j].text);
        if (got!=parse[j].want)
            fprintf(stderr,"Version_ParseZss(\"%s\") = 0x%08x, want 0x%08x\n",
                    parse[j].text,got,parse[j].want);
        assert(got==parse[j].want);
    }
    assert(Version_ParseZss(NULL)==0x00000005u);

    /* The trigger reports the parsed word -- and not the legacy value, which
     * may disagree -- so the two paths cannot drift apart silently. */
    for (j=0;j<sizeof(read)/sizeof(*read);j++) {
        owner.mugenversion_zss=read[j].word;
        owner.mugenversion=read[j].legacy;
        assert(Expr_CompileCtx("mugenVersion(major)",&expression,&owner,&end,EXPR_WANT_ANY,&compile) && !*end);
        if (!(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==read[j].major))
            fprintf(stderr,"read[%u] word=0x%08x legacy=0x%08x major: got %d want %d\n",
                    (unsigned)j,read[j].word,read[j].legacy,result,read[j].major);
        assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==read[j].major);
        Expr_Free(&expression);
        assert(Expr_CompileCtx("mugenVersion(minor)",&expression,&owner,&end,EXPR_WANT_ANY,&compile) && !*end);
        assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==read[j].minor);
        Expr_Free(&expression);zss_no_allocs();
    }

    /* A parsed DEF value reaches the trigger unchanged. */
    owner.mugenversion_zss=Version_ParseZss("1.10");
    assert(Expr_CompileCtx("mugenVersion(major)=0 && mugenVersion(minor)=5",
        &expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    Expr_Free(&expression);
    owner.mugenversion_zss=Version_ParseZss("1.01");
    assert(Expr_CompileCtx("mugenVersion(major)=1 && mugenVersion(minor)=1",
        &expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    Expr_Free(&expression);zss_no_allocs();

    /* Reads the character data at evaluation time, not the parse-time copy. */
    owner.mugenversion_zss=0x00000005u;
    assert(Expr_CompileCtx("mugenVersion(major)=0 && mugenVersion(minor)=5",
        &expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==1);
    owner.mugenversion_zss=0x00010001u;
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==0);
    assert(Expr_Clone(&copy,&expression));Expr_Free(&expression);Expr_Free(&copy);
    zss_no_allocs();

    /* A player with no character data reports 0 rather than dereferencing. */
    player.data=NULL;
    assert(Expr_CompileCtx("mugenVersion(major)+mugenVersion(minor)",
        &expression,&owner,&end,EXPR_WANT_ANY,&compile));
    assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==0);
    Expr_Free(&expression);player.data=&owner;zss_no_allocs();

    /* The bare form, which the stock common1.cns.zss uses. It is the version
     * as a float, so a 1.x character must fail "< 1.0" and WinMugen pass it. */
    {
        static const struct {unsigned int word; int lt, ge;} cmp[]={
            {0x00010000u, 0, 1},   /* 1.0 */
            {0x00010001u, 0, 1},   /* 1.1 */
            {0x00000005u, 1, 0},   /* WinMugen 0.5 */
            {0x00000000u, 1, 0},   /* no data: 0.0 */
        };
        for (j=0;j<sizeof(cmp)/sizeof(*cmp);j++) {
            owner.mugenversion_zss=cmp[j].word;
            assert(Expr_CompileCtx("mugenVersion < 1.0",&expression,&owner,&end,EXPR_WANT_ANY,&compile) && !*end);
            if (!(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==cmp[j].lt))
                fprintf(stderr,"word=0x%08x: (mugenVersion < 1.0) got %d/%g want %d\n",
                        cmp[j].word,result,f,cmp[j].lt);
            assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==cmp[j].lt);
            Expr_Free(&expression);
            assert(Expr_CompileCtx("mugenVersion >= 1.0",&expression,&owner,&end,EXPR_WANT_ANY,&compile) && !*end);
            assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1 && result==cmp[j].ge);
            Expr_Free(&expression);zss_no_allocs();
        }
        owner.mugenversion_zss=saved_word;
    }

    /* The float value itself, so an equality comparison works too. */
    {
        static const struct {unsigned int word; float value;} val[]={
            {0x00010000u, 1.0f}, {0x00010001u, 1.1f}, {0x00000005u, 0.5f},
        };
        for (j=0;j<sizeof(val)/sizeof(*val);j++) {
            owner.mugenversion_zss=val[j].word;
            assert(Expr_CompileCtx("mugenVersion",&expression,&owner,&end,EXPR_WANT_ANY,&compile) && !*end);
            {
                int r = Expr_EvalCtx(&player,&expression,&result,&f,&frame);
                if (r != 2 || f != val[j].value)
                    fprintf(stderr,"word=0x%08x bare: eval=%d f=%g want %g result=%d\n",
                            val[j].word, r, f, val[j].value, result);
                assert(r == 2 && f == val[j].value);
            }
            Expr_Free(&expression);
            assert(Expr_CompileCtx("mugenVersion = 1.1",&expression,&owner,&end,EXPR_WANT_ANY,&compile));
            assert(Expr_EvalCtx(&player,&expression,&result,&f,&frame)==1
                   && result==(val[j].value==1.1f));
            Expr_Free(&expression);zss_no_allocs();
        }
        owner.mugenversion_zss=saved_word;
    }

    for(i=0;i<(int)(sizeof(bad)/sizeof(*bad));i++) {
        assert(!Expr_CompileCtx(bad[i],&expression,&owner,&end,EXPR_WANT_ANY,&compile));
        Expr_Free(&expression);zss_no_allocs();
    }
    owner.mugenversion_zss=saved_word;
    owner.mugenversion=saved_legacy;

    /* Legacy CNS expressions have no ZSS context and must not gain the trigger. */
    assert(!Expr_Compile("mugenVersion(major)",&expression,&owner,NULL,EXPR_WANT_ANY));
    Expr_Free(&expression);zss_no_allocs();
    puts("ok: ZSS mugenVersion parses DEF components like Ikemen and reports them from the given player");
}
