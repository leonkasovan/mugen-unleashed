/*
 * Command line parsing (original module 0x40B070-0x40B9C9).
 */
#include "mugen.h"
#include "rollback.h"

#define CMDLINE_DEFAULT_ROUNDS   1000000
#define CMDLINE_DEFAULT_SPEED    999
#define CMDLINE_DEFAULT_AI_LEVEL 4

static const char cmdline_usage[] =
    "Options (case sensitive):\n"
    " -h -?               Help\n"
    " -log <logfile>      Records match data to <logfile>\n"
    " -r <sysfile>        Loads motif <sysfile>. eg. -r motifdir or -r motifdir/system.def\n"
    " -pack <zipfile>     Reads assets from <zipfile> as well as the game tree\n"
    "                     (port addition; needs a build with MUGEN_PHYSFS=1)\n"
    "\n"
    "Quick VS Options:\n"
    " -p<n> <playername>  Loads player n, eg. -p3 kfm\n"
    " -p<n>.ai 1          Enables AI for player ?, eg. -p1.ai 1\n"
    " -p<n>.color <col>   Set player n's color to <col>\n"
    " -p<n>.life <life>   Sets player n's life to <life>\n"
    " -p<n>.power <power> Sets player n's power to <power>\n"
    " -rounds <num>       Plays for <num> rounds, and then quits\n"
    " -s <stagename>      Loads stage <stagename>\n"
    "\n"
    "Debug Options:\n"
    " -nojoy              Disables joysticks\n"
    " -nomusic            Disables music\n"
    " -nosound            Disables all sound effects and music\n"
#ifdef MUGEN_ROLLBACK
    " -rollback <1|2> <port> <peer-ip> <peer-port>   Play direct UDP quick VS\n"
    " -rollbacktest <n>   Checks rollback determinism for n quick VS frames\n"
#endif
    "\n";

/* 0x0040B960: shows the usage in the error dialog and quits. */
void CmdLine_Help(void)
{
    char text[0x4000];

    sprintf(text, "M.U.G.E.N ver %i.%i%i (%i.%02i.%02i)\n(c)%i Elecbyte\n\n",
            MUGEN_VERSION_MAJOR, MUGEN_VERSION_MINOR, MUGEN_VERSION_PATCH,
            MUGEN_BUILD_YEAR, MUGEN_BUILD_MONTH, MUGEN_BUILD_DAY, MUGEN_BUILD_YEAR);
    strcat(text, cmdline_usage);
    Error_ShowDialog(text, "M.U.G.E.N Command line options");
    exit(0);
}

static void CmdLine_Copy(char *dst, const char *src)
{
    dst[0] = '\0';
    strncat(dst, src, 0x3F);
}

/*
 * Port addition (Android): append the whitespace-separated options in `path` to
 * argv and return the new count.
 *
 * The list is copied into caller-owned storage that outlives this call, because
 * CmdLine_Parse keeps pointers into argv (player names, file names). The caller
 * supplies both buffers; when the file is missing or empty the count is
 * unchanged, which is the normal case -- most installs have no cmdline file.
 *
 * A file that cannot be opened is not an error: a tree without one simply has
 * no extra options, exactly as on desktop.
 */
int CmdLine_AppendFile(char **argv, int argc, int argv_max,
                       char *store, size_t store_size, const char *path)
{
    FILE *f;
    char *tok;
    size_t used;

    if (argv == NULL || store == NULL || store_size < 2 || argc < 1 || path == NULL) {
        return argc;
    }
    f = fopen(path, "rb");
    if (f == NULL) {
        return argc;            /* no cmdline file: no extra options */
    }
    /*
     * Read the whole file, not one line: fgets would stop at the first newline
     * and silently drop the rest of a multi-line cmdline, and a file longer than
     * the buffer would be cut mid-token and then parsed as a valid option with
     * the wrong value. Reading it all and refusing to parse a truncated buffer
     * are both better than a half-applied command line.
     */
    used = fread(store, 1, store_size - 1, f);
    if (ferror(f) || (!feof(f) && used >= store_size - 1)) {
        fclose(f);
        store[0] = '\0';
        Log_Printf("cmdline file is too large or unreadable; ignoring it\n");
        return argc;
    }
    fclose(f);
    store[used] = '\0';

    tok = strtok(store, " \t\r\n");
    while (tok != NULL) {
        if (argc >= argv_max - 1) {
            /* Keep argv NUL-terminated; the remaining tokens are dropped. */
            Log_Printf("cmdline has more than %d options; ignoring the rest\n", argv_max - 1);
            break;
        }
        argv[argc++] = tok;
        tok = strtok(NULL, " \t\r\n");
    }
    return argc;
}

/*
 * 0x0040B070. Unknown options show the usage and quit. Quirks kept from the
 * original: "-log" only checks that an argument follows and does not consume
 * it (it then counts as a player name), "-rubric" is an alias of "-r", and
 * unknown "-g..." options as well as -m/-q/-t are silently ignored.
 */
void CmdLine_Parse(int argc, char **argv)
{
    CmdLineArgs *args = g_cmdline;
    int positional = 0;
    int i, p;

    Log_Printf("Command line: %s", argv[0]);
    memset(args, 0, sizeof(CmdLineArgs));
    args->rounds = CMDLINE_DEFAULT_ROUNDS;
    args->speed = CMDLINE_DEFAULT_SPEED;
    for (p = 0; p < 4; p++) {
        args->ai[p] = CMDLINE_UNSET;
        args->color[p] = CMDLINE_UNSET;
        args->life[p] = CMDLINE_UNSET;
        args->power[p] = CMDLINE_UNSET;
    }

    for (i = 1; i < argc; i++) {
        const char *arg = argv[i];
        const char *opt = arg + 1;
        int has_value = i + 1 < argc;

        Log_Printf(" %s", arg);
        if (strcmp(arg, "-rollback") == 0) {
#ifdef MUGEN_ROLLBACK
            if (i + 4 >= argc || !Rollback_ParsePeer(argv[i + 1], argv[i + 2], argv[i + 3], argv[i + 4])) {
                fputs("Usage: -rollback <1|2> <local-port> <peer-IPv4> <peer-port>\n", stderr);
                exit(EXIT_FAILURE);
            }
            i += 4;
            continue;
#else
            fputs("-rollback requires a build with MUGEN_ROLLBACK=1.\n", stderr);
            exit(EXIT_FAILURE);
#endif
        }
        if (strcmp(arg, "-rollbacktest") == 0) {
#ifdef MUGEN_ROLLBACK
            if (!has_value || !Rollback_ParseFrames(argv[++i])) {
                fputs("-rollbacktest expects a frame count in 1..100000.\n", stderr);
                exit(EXIT_FAILURE);
            }
            continue;
#else
            fputs("-rollbacktest requires a build with MUGEN_ROLLBACK=1.\n", stderr);
            exit(EXIT_FAILURE);
#endif
        }
        if (arg[0] != '-') {
            if (positional == 0) {
                CmdLine_Copy(args->player[0], arg);
            } else if (positional == 1) {
                CmdLine_Copy(args->player[1], arg);
            }
            positional++;
            continue;
        }
        switch (arg[1]) {
        case '?':
        case 'h':
            CmdLine_Help();
        default:
            printf("Error: Invalid option %s\n\n", argv[i]);
            CmdLine_Help();
        case 'a':
            if (strcmp(opt, "ailevel") != 0 || !has_value) {
                CmdLine_Help();
            }
            args->ai_level = atoi(argv[++i]);
            if (args->ai_level < 1 || args->ai_level > 9) {
                args->ai_level = CMDLINE_DEFAULT_AI_LEVEL;
            }
            break;
        case 'g':
            if (strcmp(opt, "gamedir") == 0) {
                if (!has_value) {
                    CmdLine_Help();
                }
                args->game_dir[0] = '\0';
                strncat(args->game_dir, argv[++i], 0x1FF);
            }
            break;
        case 'l':
            if (strcmp(opt, "log") != 0 || !has_value) {
                CmdLine_Help();
            }
            break;
        case 'm':
        case 'q':
        case 't':
            break;
        case 'n':
            if (strcmp(opt, "nomusic") == 0) {
                args->nomusic = 1;
            } else if (strcmp(opt, "nosound") == 0) {
                args->nosound = 1;
            } else if (strcmp(opt, "nojoy") == 0) {
                args->nojoy = 1;
            } else {
                CmdLine_Help();
            }
            break;
        case 'p': {
            int n;
            /*
             * Port addition (docs/FILE_IO_PLAN.md): -pack names a read-only ZIP
             * the asset loaders consult when a loose file is absent. It shares
             * the 'p' prefix with -p<n>, which requires a digit in arg[2], so
             * the two cannot be confused. A build without the backend refuses
             * the option instead of silently reading nothing from the pack.
             */
            if (strcmp(opt, "pack") == 0) {
#ifndef MUGEN_PHYSFS
                fputs("-pack requires a build with MUGEN_PHYSFS=1.\n", stderr);
                exit(EXIT_FAILURE);
#else
                if (!has_value) {
                    CmdLine_Help();
                }
                AssetIO_SetPackPath(argv[++i]);
                break;
#endif
            }
            if (arg[2] < '1' || arg[2] > '4' || !has_value) {
                CmdLine_Help();
            }
            n = arg[2] - '1';
            if (arg[3] == '.') {
                const char *field = arg + 4;
                if (strcmp(field, "ai") == 0) {
                    args->ai[n] = atoi(argv[++i]);
                } else if (strcmp(field, "color") == 0) {
                    args->color[n] = atoi(argv[++i]) - 1;
                } else if (strcmp(field, "life") == 0) {
                    args->life[n] = atoi(argv[++i]);
                } else if (strcmp(field, "power") == 0) {
                    args->power[n] = atoi(argv[++i]);
                } else {
                    CmdLine_Help();
                }
                break;
            }
            if (arg[3] != '\0') {
                CmdLine_Help();
            }
            CmdLine_Copy(args->player[n], argv[++i]);
            break;
        }
        case 'r':
            if (arg[2] != '\0' && strcmp(opt, "rubric") != 0) {
                if (strcmp(opt, "rounds") != 0 || !has_value) {
                    CmdLine_Help();
                }
                args->rounds = atoi(argv[++i]);
                if (args->rounds < 2) {
                    args->rounds = 1;
                }
                break;
            }
            if (!has_value) {
                CmdLine_Help();
            }
            CmdLine_Copy(args->motif, argv[++i]);
            if (strlen(args->motif) > 3 && _stricmp(args->motif + strlen(args->motif) - 4, ".def") == 0) {
                break;
            }
            Str_Append(args->motif, "/system.def", sizeof(args->motif));
            break;
        case 's':
            if (arg[2] == '\0' || strcmp(opt, "stage") == 0) {
                if (!has_value) {
                    CmdLine_Help();
                }
                CmdLine_Copy(args->stage, argv[++i]);
            } else if (strcmp(opt, "speedtest") == 0) {
                args->speedtest = 1;
            } else if (strcmp(opt, "storyboard") == 0) {
                if (!has_value) {
                    CmdLine_Help();
                }
                CmdLine_Copy(args->storyboard, argv[++i]);
            } else if (strcmp(opt, "stresstest") == 0) {
                if (!has_value) {
                    CmdLine_Help();
                }
                args->stresstest = atoi(argv[++i]);
            } else if (strcmp(opt, "speed") == 0) {
                if (!has_value) {
                    CmdLine_Help();
                }
                args->speed = atoi(argv[++i]);
                if (args->speed < -9 || args->speed > 9) {
                    args->speed = CMDLINE_DEFAULT_SPEED;
                }
            } else if (strcmp(opt, "sessionseed") == 0) {
                if (!has_value) {
                    CmdLine_Help();
                }
                args->session_seed = atoi(argv[++i]);
            } else {
                CmdLine_Help();
            }
            break;
        }
    }
    Log_Printf("\n");
}
