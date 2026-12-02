/*
 * Error reporting (original module around 0x40BAA0-0x40C7CA).
 *
 * Errors go to the error clipboard once the game variables exist, to stderr
 * before that. Error_Exit shows them in a dialog together with the tail of
 * the debug clipboard (or of mugen.log) and quits. Player warnings go to the
 * debug clipboard.
 */
#define WIN32_LEAN_AND_MEAN
#ifdef _WIN32
#include <windows.h>
#endif
#ifdef _WIN32
#include <richedit.h>
#endif
/* <SDL.h> comes from mugen.h, which pulls it in after glad.h. */
/* SDL_syswm.h gives access to the native window handle, used only by the
 * Win32 code paths. On Linux it pulls in <X11/Xlib.h>, which defines
 * "typedef XID Font" -- colliding with the engine's own Font typedef in
 * src/font.h. Not needed there, so not included. */
#ifdef _WIN32
#include <SDL_syswm.h>
#endif

#include "mugen.h"

#define ERROR_TEXT_SIZE      0x4000
#define ERROR_DIALOG_ID      200     /* dialog resource in mugen.exe */
#define ERROR_DIALOG_EDIT_ID 0xC9
#define ERROR_DIALOG_W       480
#define ERROR_DIALOG_H       384
#define ERROR_TAIL_LINES     20

typedef struct ErrorDialogText {
    const char *text;
    const char *title;
} ErrorDialogText;

/* 0x0040C0F0 */
void Error_Fatal(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    if (g_game != NULL && g_game->error_text != NULL) {
        TextRing_VPrintf(g_game->error_text, ap, fmt);
    } else {
        vfprintf(stderr, fmt, ap);
    }
    va_end(ap);
    Error_Exit();
}

/* 0x0040C140 */
void Error_Printf(const char *fmt, ...)
{
    va_list ap;

    va_start(ap, fmt);
    if (g_game != NULL && g_game->error_text != NULL) {
        TextRing_VPrintf(g_game->error_text, ap, fmt);
    } else {
        vfprintf(stderr, fmt, ap);
    }
    va_end(ap);
}

/* 0x0040C190 */
void Error_OutOfMemory(void)
{
    if (g_game != NULL && g_game->error_text != NULL) {
        TextRing_Printf(g_game->error_text, "Out of memory");
    } else {
        fprintf(stderr, "Out of memory");
    }
}

/* 0x0040BD90 */
void Error_Exit(void)
{
    char tmp[0x1000];
    char text[ERROR_TEXT_SIZE];
    TextRing *tail = g_game->clipboard;
    size_t len;

    if (tail == NULL) {
        tail = g_log != NULL ? g_log->mirror : NULL;
    }
    text[0] = '\0';
    if (g_libraryError != 0) {
        const char *msg;
        switch (g_libraryError) {
        case LIBERR_FONT:
            msg = "Can't load fonts";
            break;
        case LIBERR_SOUND:
            msg = "Can't init sound";
            break;
        case LIBERR_GRAPHICS:
            msg = "Can't init graphics";
            break;
        case LIBERR_VIDEO_MODE:
            msg = "Can't change video mode";
            break;
        default:
            msg = "Error not defined";
            break;
        }
        _snprintf(tmp, sizeof(tmp), "Library (built in) message: %s.\n\n", msg);
        Str_Append(text, tmp, sizeof(text));
    }
    if (g_libraryErrorText[0] != '\0') {
        _snprintf(tmp, sizeof(tmp), "Library error message: %s\n\n", g_libraryErrorText);
        Str_Append(text, tmp, sizeof(text));
    }
    if (g_outOfMemory) {
        _snprintf(tmp, sizeof(tmp), "Out of memory error.\n\n");
        Str_Append(text, tmp, sizeof(text));
    }
    Str_Append(text, "Error detected.\n\n", sizeof(text));
    if (g_game != NULL && g_game->error_text != NULL) {
        len = strlen(text);
        TextRing_Dump(g_game->error_text, text + len, -1, (unsigned int)(sizeof(text) - len));
        Str_Append(text, "\n", sizeof(text));
    }
    Str_Append(text, "Clipboard tail:\n", sizeof(text));
    len = strlen(text);
    TextRing_Dump(tail, text + len, ERROR_TAIL_LINES, (unsigned int)(sizeof(text) - len));

    if (g_game != NULL && g_game->sound_enabled) {
        Sound_Deinit();
    }
    g_onActivate = NULL;
    if (g_game != NULL && g_game->game_dir[0] != '\0') {
        /* A failed directory change must not prevent the error report. */
        int chdir_result = _chdir(g_game->game_dir);
        (void)chdir_result;
    }
    text[sizeof(text) - 1] = '\0';
#ifdef MUGEN_DEBUG
    /*
     * Port addition (debug builds only): skip the modal error dialog and rely on
     * mugen.log.
     *
     * The original Error_ShowDialog opens a RichEdit dialog and blocks until OK
     * is pressed. A debug build is the one that runs under a harness, a batch
     * script or a scripted repro, and there is nobody to click OK: the process
     * hung forever on any start-up error instead of finishing with a status and
     * a log. The message below is the same text the dialog would show, and the
     * Log_Printf that follows already writes it to mugen.log, so nothing is
     * lost -- only the blocking presentation is gone. Release builds keep the
     * original dialog.
     */
    Log_Printf("Error dialog skipped (debug build); see mugen.log.\n");
#else
    Error_ShowDialog(text, "M.U.G.E.N Error");
#endif
    Log_Printf("\n%s", text);
    Log_Printf("Exit with an error.\n");
    if (g_log != NULL) {
        Log_Printf("\nLog file successfully closed.\n");
        Log_Close();
        g_log = NULL;
    }
#ifdef MUGEN_VITA_GL
    /*
     * PS Vita port (port/psvita): skip the teardown.
     *
     * GameVars_Free assumes a fully initialised game, and Error_Exit frequently
     * runs because start-up did NOT get that far: a rejected video mode, a
     * missing font. Match_FreeAssets dereferences g_game->palgroups, which only
     * GameVars_Init allocates -- and GameVars_Init runs *after* video and font
     * setup. The cleanup therefore faulted on a NULL, so the process died with
     * SIGSEGV while reporting the error, and the message never reached the
     * user (the console only ever showed C2-12828-1 with PC in Match_FreeAssets).
     *
     * exit(1) follows immediately and the OS reclaims the process, so nothing
     * is leaked that matters. Windows and Linux keep the original order, where
     * this is reachable only after a successful start-up.
     */
    SDL_Quit();
    exit(1);
#else
    GameVars_Free();
    SDL_Quit();
    exit(1);
#endif
}

#ifdef _WIN32
/* 0x0040C4C0: read-only rich edit with the text, sized to the dialog, above the OK button. */
static INT_PTR CALLBACK ErrorDialog_Proc(HWND dlg, UINT msg, WPARAM wparam, LPARAM lparam)
{
    if (msg == WM_INITDIALOG) {
        const ErrorDialogText *data = (const ErrorDialogText *)lparam;
        int screen_w = GetSystemMetrics(SM_CXSCREEN);
        int screen_h = GetSystemMetrics(SM_CYSCREEN);
        SETTEXTEX settext;
        CHARFORMATA format;
        RECT client, ok_rect;
        HWND ok, edit;
        int ok_w, ok_h;

        CreateSolidBrush(0xFFFFFF);     /* unused, as in the original */
        settext.flags = ST_DEFAULT;
        settext.codepage = CP_UTF8;
        memset(&format, 0, sizeof(format));
        format.cbSize = sizeof(format);
        format.dwMask = CFM_FACE | CFM_SIZE;
        format.yHeight = 180;           /* twips: 9 pt */
        strcpy(format.szFaceName, "Courier New");
        ok = GetDlgItem(dlg, IDOK);
        if (g_richEditLib == NULL) {
            g_richEditLib = LoadLibraryA("Riched20.dll");
            if (g_richEditLib == NULL) {
                return FALSE;
            }
        }
        edit = CreateWindowExA(0, "RichEdit20A", "",
                               WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_BORDER | WS_TABSTOP |
                                   ES_MULTILINE | ES_AUTOVSCROLL | ES_AUTOHSCROLL | ES_READONLY,
                               0, 0, 100, 100, dlg, (HMENU)ERROR_DIALOG_EDIT_ID, GetModuleHandleA(NULL), NULL);
        if (edit == NULL || ok == NULL) {
            return FALSE;
        }
        SendMessageA(dlg, WM_SETTEXT, 0, (LPARAM)data->title);
        SendMessageA(edit, EM_SETTEXTMODE, TM_PLAINTEXT, 0);
        SendMessageA(edit, EM_SETCHARFORMAT, SCF_DEFAULT, (LPARAM)&format);
        SendMessageA(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELONG(10, 10));
        SendMessageA(edit, EM_SETTEXTEX, (WPARAM)&settext, (LPARAM)data->text);
        MoveWindow(dlg, (screen_w - ERROR_DIALOG_W) / 2, (int)((screen_h - ERROR_DIALOG_H) * 0.45),
                   ERROR_DIALOG_W, ERROR_DIALOG_H, FALSE);
        GetClientRect(dlg, &client);
        GetClientRect(ok, &ok_rect);
        ok_h = ok_rect.bottom - ok_rect.top;
        ok_w = ok_rect.right - ok_rect.left;
        MoveWindow(edit, 0, 0, client.right, client.bottom - ok_h - 22, FALSE);
        MoveWindow(ok, client.right - ok_w - 9, client.bottom - ok_h - 11, ok_w, ok_h, FALSE);
        return TRUE;
    }
    if (msg == WM_COMMAND) {
        char unused[0x100];
        switch (LOWORD(wparam)) {
        case IDOK:
            GetDlgItemTextA(dlg, ERROR_DIALOG_EDIT_ID, unused, sizeof(unused));
            EndDialog(dlg, IDOK);
            break;
        case IDCANCEL:
            EndDialog(dlg, IDCANCEL);
            break;
        }
        return TRUE;
    }
    return FALSE;
}
#else
/*
 * The dialog procedure above builds a RichEdit control from resource 200 of
 * mugen.exe and lays it out with GetSystemMetrics/MoveWindow. None of that
 * exists on Linux, and Error_ShowDialog below writes to stderr instead, so the
 * procedure is not compiled. Kept verbatim inside the #ifdef so the Windows
 * build is unchanged.
 */
#endif

/* 0x0040C770: modal, owned by the game window when there is one. */
int Error_ShowDialog(const char *text, const char *title)
{
#if defined(_WIN32) && !defined(ANDROID_PORT)
    ErrorDialogText data;
    HWND parent;

    parent = (HWND)Sdl2_GetWindowHandle();
    data.text = text;
    data.title = title;
    DialogBoxParamA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(ERROR_DIALOG_ID), parent, ErrorDialog_Proc,
                    (LPARAM)&data);
    return 0;
#elif defined(ANDROID_PORT)
    /* Native SDL2 logging reaches Android logcat and the host test logger. */
    {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION, "mugen: %s",
                            (text != NULL && text[0] != '\0') ? text
                            : (title != NULL ? title : "(no message)"));
    }
    return 0;
#elif defined(MUGEN_VITA_GL)
    /* Port fix: SDL's dialog starts its own GXM presenter. After native
     * vitaGL ownership that can collide with the live context and hide the
     * original startup failure. Log and return so Error_Exit can finish. */
    if (VitaGl_OwnsDisplay()) {
        Log_Printf("VitaGL error (see mugen.log): %s: %s\n",
                   title != NULL ? title : "Error",
                   text != NULL ? text : "");
        return 0;
    }
    /*
     * PS Vita port (port/psvita): there is no console and no stderr to read, so
     * an error that only went to stderr was completely invisible -- it looked
     * like a silent crash, or like nothing happening at all. SDL's Vita backend
     * exposes the system message box; show the text there instead.
     *
     * Same text as the original dialog, different presentation -- the same
     * trade-off already recorded for the Linux build below.
     */
    if (text != NULL && text[0] != '\0') {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title != NULL ? title : "M.U.G.E.N", text, NULL);
    } else if (title != NULL && title[0] != '\0') {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "M.U.G.E.N", title, NULL);
    }
    return 0;
#else
    /*
     * The original shows a modal RichEdit dialog built from resource 200 of
     * mugen.exe. There is no such resource on Linux (mugen.rc is a PE
     * resource script), so the message goes to stderr, which is where a Linux
     * program is expected to put diagnostics. Behavioural difference, recorded
     * in PLANS.md: the text is the same, the presentation is not.
     */
    if (title != NULL && title[0] != '\0') {
        fprintf(stderr, "%s: %s\n", title, (text != NULL) ? text : "");
    } else if (text != NULL) {
        fprintf(stderr, "%s\n", text);
    }
    return 0;
#endif
}

#define PLAYER_WARNING "%-4i: Warning: Player %s (%i) in state %i: %s\n"

/* 0x0040BAA0 */
void Player_Warn(Player *p, const char *msg)
{
    if (p != NULL) {
        TextRing_Printf(g_game->clipboard, PLAYER_WARNING, g_game->frames, p->name, p->id, p->state_no, msg);
    }
}

/* 0x0040BAE0: the message is not terminated when it fills the buffer. */
void Player_Warnf(Player *p, const char *fmt, ...)
{
    char msg[0x800];
    va_list ap;

    if (p != NULL) {
        va_start(ap, fmt);
        _vsnprintf(msg, sizeof(msg), fmt, ap);
        TextRing_Printf(g_game->clipboard, PLAYER_WARNING, g_game->frames, p->name, p->id, p->state_no, msg);
    }
}

/* 0x0040BB50: names the CNS line of the state controller when known. */
void Player_WarnAt(Player *p, const StateCtrl *sc, const char *fmt, ...)
{
    char msg[0x800];
    int line = -1;
    va_list ap;

    if (p == NULL) {
        return;
    }
    if (sc != NULL && sc->source != NULL) {
        line = sc->source->line;
    }
    va_start(ap, fmt);
    _vsnprintf(msg, sizeof(msg), fmt, ap);
    if (line != -1) {
        TextRing_Printf(g_game->clipboard, "%-4i: Warning: Player %s (%i) in state %i (line %i): %s\n",
                        g_game->frames, p->name, p->id, p->state_no, line, msg);
    } else {
        TextRing_Printf(g_game->clipboard, PLAYER_WARNING, g_game->frames, p->name, p->id, p->state_no, msg);
    }
}

/* 0x0040BC20: a trigger redirected from player "from" to p failed. */
void Player_WarnRedirected(Player *p, Player *from, const char *msg)
{
    if (p != NULL) {
        TextRing_Printf(g_game->clipboard,
                        "%-4i: Warning: Player %s (%i) in state %i: in redirected trigger from player %s (%i) in state %i: %s\n",
                        g_game->frames, p->name, p->id, p->state_no, from->name, from->id, from->state_no, msg);
    }
}

/* 0x0040BC70 */
void Clipboard_Printf(const char *fmt, ...)
{
    TextRing *ring = g_game->clipboard;
    char text[LOG_LINE_SIZE];
    va_list ap;

    va_start(ap, fmt);
    _vsnprintf(text, sizeof(text), fmt, ap);
    TextRing_Append(ring, text);
}
/*
 * 0x0040BCC0: draws the last max_lines lines of ring (all of them with -1)
 * from y downwards, then the line being written when it is not empty.
 */
void Clipboard_Draw(TextRing *ring, int max_lines, Font *font, int y)
{
    int saved_wrap;
    int i;
    const char *text;

    if (ring == NULL) {
        return;
    }
    saved_wrap = g_fontWrapMode;
    i = ring->head;
    g_fontWrapMode = FONT_WRAP_WORD;
    if (max_lines != -1) {
        int last = ring->cur;
        if (last < i) {
            last += ring->count;
        }
        if (last - i + 1 > max_lines) {
            i = ring->cur - max_lines;
            if (i < 0) {
                i += ring->count;
            }
        }
    }
    while (i != ring->cur) {
        Font_DrawText(ring->lines[i], font, 10, y, FONT_ALIGN_LEFT, 0, 0x100, 0x100, 0x100);
        y += (font->size_h + font->spacing_y) * g_fontLineCount;
        if (++i >= ring->count) {
            i = 0;
        }
    }
    text = ring->lines[i];
    if (*text != '\0') {
        Font_DrawText(text, font, 10, y, FONT_ALIGN_LEFT, 0, 0x100, 0x100, 0x100);
    }
    g_fontWrapMode = saved_wrap;
}
