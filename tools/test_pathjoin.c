/*
 * Path_JoinChecked: the capacity-aware Path_Join.
 *
 * The join is used at every asset boundary in the engine, so its contract is
 * pinned here: an exact result when the path fits, a truncated (but always
 * NUL-terminated) result when it does not, and one warning per process rather
 * than one per call. The tests run in order because that warning is
 * deliberately once-only -- test_truncation_and_warning must see the first
 * truncation of the process. The warning is the part that matters for diagnosis -- the
 * load continues either way, and without the line a DEF naming an overlong path
 * resolved to a different file with no trace in mugen.log.
 *
 * Links the real src/util.c, so the weak hook and its "report once" flag are
 * the shipped ones. Log_Printf is stubbed: this test is about the path helper,
 * not the logger.
 */
#include "mugen.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static int warnings;
static char last_warning[0x400];

void Log_Printf(const char *fmt, ...)
{
    va_list ap;

    warnings++;
    va_start(ap, fmt);
    vsnprintf(last_warning, sizeof(last_warning), fmt, ap);
    va_end(ap);
}

static void test_exact_fit(void)
{
    char out[32];

    /* "chars/" + "kfm.def" fits with room to spare. */
    assert(Path_JoinChecked("kfm.def", "chars", out, sizeof(out)) == 1);
    assert(strcmp(out, "chars/kfm.def") == 0);

    /* A trailing separator in dir is not doubled. */
    assert(Path_JoinChecked("kfm.def", "chars/", out, sizeof(out)) == 1);
    assert(strcmp(out, "chars/kfm.def") == 0);

    /* Exactly filling cap - 1 bytes still fits (the NUL needs the last one):
     * 29 + separator + 1 == 31, and cap is 32. One more character would not. */
    assert(Path_JoinChecked("b", "01234567890123456789012345678", out, sizeof(out)) == 1);
    assert(strlen(out) == 31);
    assert(strcmp(out, "01234567890123456789012345678/b") == 0);

    /* An absolute file ignores dir, as the original did. */
    assert(Path_JoinChecked("/abs/path.def", "chars", out, sizeof(out)) == 1);
    assert(strcmp(out, "/abs/path.def") == 0);
    assert(Path_JoinChecked("C:/abs.def", "chars", out, sizeof(out)) == 1);
    assert(strcmp(out, "C:/abs.def") == 0);
}

static void test_truncation_and_warning(void)
{
    char out[16];
    int before = warnings;

    /* This is the first truncation in the process, so it is the one that must
     * report. (test_warns_once covers the rest.) */

    /* The load continues (the caller ignores the result) but the answer says
     * the name did not fit. */
    assert(Path_JoinChecked("a-very-long-character-file-name.def", "chars", out, sizeof(out)) == 0);
    assert(strlen(out) == sizeof(out) - 1);
    assert(out[sizeof(out) - 1] == '\0');
    assert(strncmp(out, "chars/a-very-lo", 15) == 0);

    /* Reported, and the message names the buffer size and what was used. */
    assert(warnings == before + 1);
    assert(strstr(last_warning, "16-byte") != NULL);   /* cap, not the used length */
    assert(strstr(last_warning, "chars/a-very-lo") != NULL);

    /* The other two truncating paths behave the same way (silently now). */

    /* Absolute paths truncate too, and stay terminated. */
    {
        char small[8];
        assert(Path_JoinChecked("/absolutely/too/long.def", "", small, sizeof(small)) == 0);
        assert(strlen(small) == sizeof(small) - 1);
        assert(strcmp(small, "/absolu") == 0);
    }

    /* dir alone overflowing the buffer is the third truncating path. */
    {
        char small[8];
        assert(Path_JoinChecked("f.def", "0123456789abcdef", small, sizeof(small)) == 0);
        assert(strlen(small) == sizeof(small) - 1);
        assert(strcmp(small, "0123456") == 0);
    }
}

static void test_warns_once(void)
{
    char out[8];
    int before = warnings;
    int i;

    /* A hot path (one sprite load per element) must not flood the log. */
    for (i = 0; i < 50; i++) {
        Path_JoinChecked("0123456789abcdef.def", "chars", out, sizeof(out));
    }
    assert(warnings == before);
}

static void test_degenerate_arguments(void)
{
    char out[8];

    /* NULL parts are treated as empty rather than dereferenced; the capacity
     * is what decides. */
    out[0] = 'x';
    assert(Path_JoinChecked(NULL, "d", out, sizeof(out)) == 1);
    assert(strcmp(out, "d/") == 0);

    /* A zero capacity cannot hold even the terminator: nothing is written. */
    out[0] = 'x';
    assert(Path_JoinChecked("f", "d", out, 0) == 0);
    assert(out[0] == 'x');

    /* A one-byte buffer holds only the terminator. */
    out[0] = 'x';
    assert(Path_JoinChecked("f", "d", out, 1) == 0);
    assert(out[0] == '\0');
}

int main(void)
{
    test_exact_fit();
    test_truncation_and_warning();   /* first truncation: must warn */
    test_warns_once();
    test_degenerate_arguments();
    puts("Path_JoinChecked: exact fit, truncation, single warning and edge cases passed");
    return 0;
}
