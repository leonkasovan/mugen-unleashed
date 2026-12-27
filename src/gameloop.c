/*
 * The game loop and the common screen loop (original module 0x40C7D0-0x40EBBF,
 * strings "Reloading match" to "Common loop deinit failed").
 *
 * Every screen of the game (title, select, versus, options, storyboards and
 * the fight itself) runs through Screen_Run with a ScreenLoop describing it:
 * callbacks for init, end, update, tick, draw, an optional background and
 * BGM. A ScreenLoop that is not inner is the fight: the game loop functions
 * (Game_*) run around the callbacks.
 */
/* <SDL.h> comes from mugen.h, which pulls it in after glad.h. */
#include <SDL_mixer.h>
#define HAVE_STRUCT_TIMESPEC 1      /* the CRT's time.h already has it */
#include <pthread.h>

#include "mugen.h"
#include "sprite_shader.h"
#include "rollback.h"
#include "memprof.h"
#ifdef MUGEN_GLES
#include "gles_render.h"
#include "gputime.h"
#endif

/* The BGM mutex. BGM_MUTEX_LOCK takes no argument: see src/bgm.h for why the
 * storage differs between the 32-bit reconstruct and 64-bit builds. */
#define SCREEN_LOCK(m)      (BGM_MUTEX_LOCK())
#define SCREEN_UNLOCK(m)    (BGM_MUTEX_UNLOCK())

#ifdef MUGEN_PS5
#include "storage.h"

static int ps5_pause_end_match;
#endif

/* The global PalFX back to neutral, with a new serial (inlined by the original). */
static void Gl_ResetPalFx(void)
{
    g_palFx.color = 0x100;
    g_palFx.add[0] = 0;
    g_palFx.add[1] = 0;
    g_palFx.add[2] = 0;
    g_palFx.mul[0] = 0x100;
    g_palFx.mul[1] = 0x100;
    g_palFx.mul[2] = 0x100;
    g_palFx.unused_1c = 0;
    g_palFx.invertall = 0;
    g_palFx.serial = g_palFxSerial++;
}

/* ------------------------------------------------------------------ the fight in the screen loop */

/*
 * 0x0040C7D0: before a fight: a match to reload (GameVars.match_reload) is
 * unloaded with the player cache, then the match is loaded
 * (ScreenLoop.loads_match) or unloaded; the training menu starts with training
 * fights, and the pause overlay is installed. Returns 1.
 */
int Game_LoopInit(ScreenLoop *screen)
{
    GameVars *g = g_game;

    if (g->match_reload != 0) {
        Log_Printf("Reloading match\n");
        Log_Printf("Unloading match assets\n");
        Match_FreeAssets();
        Players_ReleaseSlots();
        Players_Free();
        Stage_Unload(&g_game->stage);
        g_game->match_loaded = 0;
        PersistVars_Reset(0);
        PersistVars_Reset(1);
        PlayerCache_Clear();
        g_game->match_reload = 0;
    }
    if (screen->loads_match != 0) {
        Match_LoadAssets();
        g = g_game;
    } else {
        Log_Printf("Unloading match assets\n");
#ifdef MUGEN_PS5
        MugenPs5_BeginAssetIo("return to screen cleanup");
#endif
        Match_FreeAssets();
        Players_ReleaseSlots();
        Players_Free();
        Stage_Unload(&g_game->stage);
#ifdef MUGEN_PS5
        MugenPs5_EndAssetIo();
#endif
        g = g_game;
        g->match_loaded = 0;
    }
    g->training_value = 0;
    g->training_cursor = 0;
    g->training_menu = g->team_variant == 3 && g->screen_kind == 4;
    g_gfxPrePresent = Game_PrePresent;
    Log_Printf("Game loop init\n");
    return 1;
}

/* 0x0040C8E0: after a fight: palettes, assets, sounds and the explods are cleared. Returns 1. */
int Game_LoopDeinit(ScreenLoop *screen)
{
    PalGroups_ResetAll();
    Match_FreeAssets();
    if (g_sndActive == 1) {
        Mix_HaltChannel(-1);
    }
    SysDraw_Clear(g_game->explods);
    SysDraw_Clear(g_game->sysexplods);
    if (screen->loads_match != 0) {
        Match_Unload();
    }
    g_gfxPrePresent = NULL;
    Log_Printf("Game loop deinit\n");
    return 1;
}

/*
 * 0x0040C950: the fight keys: Pause (or any key with [Input]
 * AnyKeyUnpauses outside the training menu) pauses and unpauses, Scroll Lock
 * steps one frame while paused, Escape cancels the pause; then the debug
 * keys. Nothing while GameVars.console_open is set. Returns 1.
 */
int Game_ReadInput(ScreenLoop *screen)
{
    GameVars *g = g_game;
    int key = screen->key;

    if (g->console_open != 0) {
        return 1;
    }
    /* SDL2 system controls are translated by Screen_ReadInput before the
     * screen's Escape handling; this also handles non-fight inner screens. */
    if (screen->kind != 8 && screen->kind != 7 && g->defocus_paused == 0 && key == ENGINE_KEY_PAUSE &&
        screen->ticks > 0) {
        g->defocus_paused = 1;
        key = 0;
    }
    if (g->defocus_paused != 0 && key != 0 && !(key & 0x200) && key != ENGINE_KEY_F12) {
        if (key == ENGINE_KEY_PAUSE || (g->any_key_unpauses != 0 && g->training_menu == 0) || key == ENGINE_KEY_SCROLLOCK) {
            g->defocus_paused = 0;
            if (key == ENGINE_KEY_SCROLLOCK) {
                g->frame_step = 1;
                Game_DebugKeys(screen);
                return 1;
            }
        }
    }
    if (key == 27) {
        g->defocus_paused = 0;
        g_pauseToggled = 0;
    }
    Game_DebugKeys(screen);
    return 1;
}

/*
 * 0x0040CA20: Ctrl + key: V vertical retrace, S speedup, F frame skipping
 * (with GameVars.debug_player or [Debug] AllowDebugKeys), D the debug display
 * of each player in turn ([Debug] AllowDebugMode). Returns 1.
 */
int Game_DebugKeys(ScreenLoop *screen)
{
    GameVars *g = g_game;
    int keys = g->debug_player != 0 || g->allow_debug_keys != 0;
    int key = screen->key;

    /*
     * The engine's key identifiers are SDL 1.2's numbering (RCTRL is 305, LCTRL
     * 306), which is what g_keyState is indexed by. Under SDL2 the constants
     * named SDLK_RCTRL are scancode|0x40000000 instead, so the index comes from
     * the engine's own value; events.c converts every key to that numbering
     * before it reaches g_keyState.
     */

    if (!g_keyState[ENGINE_KEY_RCTRL] && !g_keyState[ENGINE_KEY_LCTRL]) {
        return 1;
    }
    if (keys) {
        if (key == 'v') {
            int v = g->vretrace_on == 0;
            g->vretrace_on = v;
            if (g_vretrace != v) {
                if (g_renderMode == 2 || g_renderMode == 1) {
#ifndef ANDROID_PORT
                    Video_SetSwapInterval(v != 0);
#endif
                    g = g_game;
                }
                g_vretrace = v;
            }
        } else if (key == 's') {
            if (g->speedup == 0) {
                g->speedup = 1;
            } else {
                g->speedup = 0;
                Timer_ResetFrame();
                g = g_game;
            }
        } else if (key == 'f') {
            g->frame_skip++;
            if (g->frame_skip == 3) {
                g->frame_skip = 2000;
                g->sound_enabled = 0;
            }
            if (g->frame_skip > 2000) {
                g->frame_skip = -1;
                g->sound_enabled = 1;
            }
        }
        if (g->frame_skip >= 2000 && g->speedup == 0) {
            g->frame_skip = -1;
            g->sound_enabled = 1;
        }
    }
    if (!g_keyState[ENGINE_KEY_RCTRL] && !g_keyState[ENGINE_KEY_LCTRL]) {
        return 1;
    }
    if (key == 'd' && g->allow_debug_mode != 0) {
        if (g->match_loaded != 0) {
            Player *p;
            do {
                g->debug_player++;
                g->debug = 1;
                p = g->players[g->debug_player];
            } while ((p == NULL || !p->active) && g->debug_player < g->players_last);
            if (g->debug_player > g->players_last) {
                g->debug = 0;
                g->debug_player = 0;
            }
            return 1;
        }
        g->debug_player = 0;
        g->debug = g->debug == 0;
    }
    return 1;
}

/* Ends a PalFX definition whose time is over (inlined three times by Game_Tick). */
static void Game_TickPalFxDef(PalFxDef *def, int run)
{
    GameVars *g = g_game;
    int dur = def->active;

    if (dur == 0) {
        return;
    }
    if (g->defocus_paused == 0 && g->slow_counter == 0 && run) {
        def->time++;
    }
    if (def->time >= dur && dur != -1) {
        memset(def, 0, sizeof(PalFxDef));
        def->mul[2] = 0x100;
        def->mul[1] = 0x100;
        def->mul[0] = 0x100;
        def->color = 0x100;
        def->reset = 1;
    }
}

/*
 * 0x0040CBF0: the tick of a fight: the console, a pending match reload, the
 * Pause / SuperPause timers, the end of the PalFX definitions (BGPalFX, the
 * players', AllPalFX), the round (Round_Tick: 0 ends the screen), the
 * darkening of a Pause / SuperPause and the application of the palette
 * groups. Returns 0 when the round asks to end the screen, else 1.
 */
int Game_Tick(ScreenLoop *screen)
{
    GameVars *g;
    Console *c;
    int i, k;

    Console_Tick();
    c = g_console;
    if (c->open != 0) {
        c->ticks[1]++;
        c->ticks[0]++;
        c->ticks[2]++;
    }
    g = g_game;
    if (g->match_reload != 0) {
        screen->fade_out = 1;
        screen->fade_ticks = 0;
    }
    if (g->slow_step > 0 && g->defocus_paused == 0) {
        int v = g->slow_counter;
        g->slow_counter = v <= 0 ? v + g->slow_step : v - 100;
    }
    if (g->defocus_paused == 0) {
        PalGroups_ResetAll();
    }
    if (g->defocus_paused == 0) {
        g->pause_kind = -1;
        for (k = 1; k >= 0; k--) {
            if (g->pauses[k][6] > 0) {
                g->pause_kind = k;
                break;
            }
        }
        if (g->pause_kind != -1) {
            int *t = &g->pauses[g->pause_kind][6];
            if (*t > 0 && g->slow_counter == 0) {
                (*t)--;
            }
        }
    }
    Game_TickPalFxDef(&g->bg_palfx_def, 1);
    for (i = g->players_last; i >= g->players_first; i--) {
        Player *p = g->players[i];
        int run;
        if (p == NULL || !p->active) {
            continue;
        }
        for (k = 0; k < 5; k++) {
            if (p->pal_groups[k] != 0) {
                break;
            }
        }
        if (k == 5) {
            continue;
        }
        run = g->pause_kind == -1 || p->pause_movetime[g->pause_kind] != 0;
        Game_TickPalFxDef(&p->palfx_def, run);
    }
    Game_TickPalFxDef(&g->all_palfx_def, 1);
    if (Round_Tick(screen)) {
        return 0;
    }
    g = g_game;
    if (g->defocus_paused == 0 && g->pause_kind != -1) {
        int *pause = g->pauses[g->pause_kind];
        if (pause[6] != 0 && pause[5] != 0) {
            PalGroups *pg = g->palgroups;
            unsigned int serial = g_palFxSerial;
            screen->palgroup_masks[0] = 0xB00;
            screen->palgroup_masks[1] = 0;
            screen->palgroup_masks[2] = 0;
            screen->palgroup_masks[3] = 0;
            screen->palgroup_masks[4] = 0;
            for (i = 0; i < pg->count; i++) {
                PalGroupEntry *e = &pg->entries[i];
                if (e->mask[0] & 0xB00) {
                    PalFx *fx = e->fx;
                    fx->mul[0] = (int)((unsigned int)(fx->mul[0] * 5) << 4) >> 8;
                    fx->mul[1] = (int)((unsigned int)(fx->mul[1] * 5) << 4) >> 8;
                    fx->mul[2] = (int)((unsigned int)fx->mul[2] << 7) >> 8;
                    fx->serial = serial++;
                }
            }
            g = g_game;
            g_palFxSerial = serial;
            pg = g->palgroups;
            for (i = 0; i < pg->count; i++) {
                PalGroupEntry *e = &pg->entries[i];
                for (k = 0; k < 5; k++) {
                    if ((unsigned int)pause[k] & e->mask[k]) {
                        PalFx *fx = e->fx;
                        fx->mul[0] = (int)((unsigned int)fx->mul[0] << 7) >> 8;
                        fx->mul[1] = (int)((unsigned int)fx->mul[1] << 7) >> 8;
                        fx->mul[2] = (int)((unsigned int)(fx->mul[2] * 3) << 6) >> 8;
                        fx->serial = serial++;
                        break;
                    }
                }
            }
            g = g_game;
            g_palFxSerial = serial;
        }
    }
    PalGroups_Apply(&g->bg_palfx_def, 0x100, 0, 0, 0, 0, 0);
    for (i = g->players_last; i >= g->players_first; i--) {
        Player *p = g->players[i];
        if (p == NULL || !p->active) {
            continue;
        }
        for (k = 0; k < 5; k++) {
            if (p->pal_groups[k] != 0) {
                break;
            }
        }
        if (k == 5) {
            continue;
        }
        PalGroups_Apply(&p->palfx_def, p->pal_groups[0], p->pal_groups[1], p->pal_groups[2], p->pal_groups[3],
                        p->pal_groups[4], 0);
    }
    PalGroups_Apply(&g->all_palfx_def, screen->palgroup_masks[0], screen->palgroup_masks[1], screen->palgroup_masks[2],
                    screen->palgroup_masks[3], screen->palgroup_masks[4], 1);
    if (g->defocus_paused == 0 && g->slow_counter == 0 && g->envcolor_time > 0) {
        g->envcolor_time--;
    }
    return 1;
}

/* The persistent animations of layer mask `mask`, placed by the camera (in game units). */
static void Gl_DrawAnims(unsigned int mask)
{
    GameVars *g = g_game;
    double scale = g_gameCoord[0] / g->stage.unit;
    float fy = (float)((double)g->camera_zoom * g->camera_offset_y + g->camera_y * scale);
    float fx;
    int x, y;

    fy = (float)floor(fy + 0.5);
    y = -Ftol(fy);
    fx = (float)(g->camera_x * scale + g->camera_offset_x);
    fx = (float)floor(fx + 0.5);
    x = -Ftol(fx);
    AnimSet_Draw(g->anims, x, y, mask, 1.0f);
}

/* Updates (draws) the items of an explod list of layer `layer` (SysDrawItem.layer; -1: all) not drawn yet. */
static void Gl_DrawExplods(SysDrawList *list, int layer)
{
    int i, n = 0;

    for (i = 0; i < list->capacity; i++) {
        SysDrawItem *e = &list->items[i];
        if (n > list->count) {
            break;
        }
        if (e->used) {
            n++;
            if ((layer == -1 || e->layer == layer) && e->drawn == 0) {
                SysDraw_Update(e);
            }
        }
    }
}

/*
 * 0x0040D1C0: draws a frame of the fight: the stage's back layer (or a
 * clear with nobg), the HUD layer 0 (fight screens only) and the bar ticks,
 * the shadows (players, projectiles, explods; not with noshadow), the
 * persistent animations of mask 2, EnvColor (under), the players (first
 * to last), projectiles and explods (last to first), afterimages, the
 * layer-1 sprite queue, the explods of layer 1, the HUD layer 1, the stage
 * front layer (not with nofg), the system elements, EnvColor (over), the
 * animations of mask 1, the ontop explods; then on fight screens the HUD
 * layer 2, the debug collision boxes, the combo counters (drawn and
 * ticked). Nothing but the HUD and the counters with skip_draw. The HUD
 * is drawn when GameVars.hud_enabled is set without nobardisplay, and not
 * in attract mode without [Demo Mode] fight.bars.display. Returns 1.
 */
int Game_Draw(ScreenLoop *screen)
{
    GameVars *g = g_game;
    int hud = 0;
    int i;

    if (g->skip_draw == 0 && g->envcolor_time == 0) {
        if (g->assert_nobg == 0) {
            Match_DrawStageBack();
        } else {
            g_gfxClear(0);
        }
        g = g_game;
    }
    if (g->match_loaded != 0) {
        if (screen->kind == 4) {
            hud = g->hud_enabled != 0 && g->assert_nobardisplay == 0;
            if (g->demo_mode != 0 && g->demo_fight_bars_display == 0) {
                hud = 0;
            } else if (hud) {
                Fight_DrawHud(0);
            }
        }
#ifdef MUGEN_ROLLBACK
        if (!Rollback_Active())
#endif
            Lifebars_Tick();
        g = g_game;
    }
    if (g->skip_draw == 0) {
        if (g->envcolor_time == 0) {
            if (g->assert_globalnoshadow == 0) {
                for (i = g->players_last; i >= g->players_first; i--) {
                    Player *p = g->players[i];
                    if (p != NULL && p->active && p->noshadow == 0 && p->visible != 0) {
                        Player_DrawShadow(p, g->stage.shadow, &g->stage.reflection_intensity);
                        g = g_game;
                    }
                }
                for (i = g->players_last; i >= g->players_first; i--) {
                    Player *p = g->players[i];
                    if (p != NULL && p->active) {
                        Projectiles_DrawShadow((ProjectileList *)p->projectiles);
                        g = g_game;
                    }
                }
                Explods_DrawShadows(g->explods);
                g = g_game;
            }
            Gl_DrawAnims(2);
            g = g_game;
        }
        if (g->skip_draw == 0) {
            SpriteQueue *queue;
            KeyedArray *items;
            if (g->envcolor_time > 0 && g->envcolor_under != 0) {
                g_gfxClear(g->envcolor_color);
                g = g_game;
            }
            for (i = g->players_first; i <= g->players_last; i++) {
                Player *p = g->players[i];
                if (p != NULL && p->active && p->visible != 0) {
                    Player_Draw(p);
                    g = g_game;
                }
            }
            for (i = g->players_last; i >= g->players_first; i--) {
                Player *p = g->players[i];
                if (p != NULL && p->active) {
                    Projectiles_Draw((ProjectileList *)p->projectiles);
                    g = g_game;
                }
            }
            Gl_DrawExplods(g->explods, 0);
            g = g_game;
            for (i = g->players_last; i >= g->players_first; i--) {
                Player *p = g->players[i];
                if (p != NULL && p->active) {
                    if (p->afterimage != NULL) {
                        AfterImage_Draw(p->afterimage, p->sprpriority);
                    }
                    Projectiles_DrawAfterImages((ProjectileList *)g->players[i]->projectiles);
                }
            }
            queue = g->sprite_layer1;
            items = queue->items;
            if (items->count > 0) {
                PalFx *fx = g_palFxCur;
                PalRemap *remap = g_palRemapCur;
                for (i = 0; i < items->count; i++) {
                    SpriteQueueItem *it = (SpriteQueueItem *)(queue->order[i] * items->elem_size + items->data);
                    if (it == NULL) {
                        continue;
                    }
                    g_palFxCur = it->palfx;
                    g_palRemapCur = it->remap;
                    if (it->sprites != NULL) {
#if !defined(ANDROID_PORT) || defined(MUGEN_GLES)
        /* M8: the GL drawer exists on Android when the GLES backend is built. */
                        if (g_renderMode == 2) {
                            const SpriteShaderState *effect = &((SpriteShaderQueueItem *)it)->effect;
                            SpriteShader_Draw(it->sprites, it->sprite, &it->dp, effect->asset ? effect : NULL);
                        } else
#endif
                        {
                            Sprite_DrawSoft(it->sprites, it->sprite, &it->dp);
                        }
                    }
                    g_palFxCur = fx;
                    g_palRemapCur = remap;
                }
                g = g_game;
            }
            Gl_DrawExplods(g->explods, 1);
            g = g_game;
        }
    }
    if (g->match_loaded != 0 && hud) {
        Fight_DrawHud(1);
        g = g_game;
    }
    if (g->skip_draw == 0) {
        if (g->assert_nofg == 0 && g->stage_bg != NULL) {
            g_palFxCur = &g->stage_palfx;
            Bg_Draw(g->stage_bg, 1);
            g = g_game;
            g_palFxCur = NULL;
        }
        if (g->skip_draw == 0) {
            Gl_DrawExplods(g->sysexplods, -1);
            g = g_game;
            if (g->skip_draw == 0) {
                if (g->envcolor_time > 0 && g->envcolor_under == 0) {
                    g_gfxClear(g->envcolor_color);
                }
                Gl_DrawAnims(1);
                g = g_game;
                Gl_DrawExplods(g->explods, 2);
                g = g_game;
            }
        }
    }
    if (screen->kind != 4) {
        return 1;
    }
    if (hud) {
        Fight_DrawHud(2);
        g = g_game;
    }
    if (g->skip_draw == 0) {
        if (g->clsn_draw_mode != 0) {
            for (i = g->players_last; i >= g->players_first; i--) {
                Player *p = g->players[i];
                if (p != NULL && p->active) {
                    Player_DrawDebug(p);
                    g = g_game;
                }
            }
            for (i = g->players_last; i >= g->players_first; i--) {
                Player *p = g->players[i];
                if (p != NULL && p->active) {
                    Projectiles_DrawClsn((ProjectileList *)p->projectiles);
                    g = g_game;
                }
            }
        }
        if (g->hud_enabled != 0) {
            /* team 1 is inlined by the original, without Combo_Draw's team check */
            Combo_Draw(1);
            Combo_Draw(2);
            g = g_game;
        }
    }
    if (g->defocus_paused == 0 && g->slow_counter == 0
#ifdef MUGEN_ROLLBACK
        && !Rollback_Active()
#endif
    ) {
        /* team 1 is inlined as well */
        Combo_Tick(1);
        Combo_Tick(2);
    }
    return 1;
}

/* ------------------------------------------------------------------ the common screen loop */

/*
 * 0x0040E110: prepares a screen: the motif's coordinate space, empty input
 * queues, the key maps of both players for the menus, an empty system
 * element list, the screen as the render target (cleared), the vertical crop,
 * no fade; then reloads the motif (ScreenLoop.reload_motif) or unloads it when
 * [Misc] UnloadSystem is set. Returns 1.
 */
int Screen_Init(ScreenLoop *screen)
{
    GameVars *g = g_game;
    float f;

    Gfx_SetCoordSpace(Ftol(g->motif_coord[0]), Ftol(g->motif_coord[1]), g->system_fit);
    Events_Poll();
    g_keyboardQueueWrite = 0;
    g_keyboardQueueRead = 0;
    g_padQueueWrite = 0;
    g_padQueueRead = 0;
    Input_ResetState();
    g = g_game;
    g_keyQueue.write = 0;
    g_keyQueue.read = 0;
    g_screenKeys[0] = g->input_keys[0];
    g_screenKeys[1] = g->input_keys[1];
    screen->key_table = (intptr_t)g_screenKeys;
    screen->key_count = 2;
    SysDraw_Clear(g->sysexplods);
    Gfx_SetRenderTarget(g_game->screen, 0);
    Gfx_SetClipRect(0, 0, g_targetWidth, g_targetHeight);
    g_gfxClear(0);
    f = (float)floor(0.0 + 0.5);
    g = g_game;
    g->camera_y_base = Ftol(f);
    Camera_UpdateCrop();
    g->fade.bar_size = 0;
    g->fade.progress = 0.0f;
    g->fade.type = FADE_NONE;
    g->fade.unused_04 = 0x100;
    g->fade.ticks = 0;
    g->fade.time = 0;
    g->fade.out = 0;
    screen->palgroup_masks[0] = -1;
    screen->palgroup_masks[1] = 0;
    screen->palgroup_masks[2] = 0;
    screen->palgroup_masks[3] = 0;
    screen->palgroup_masks[4] = 0;
    if (screen->reload_motif != 0) {
        System_ReloadMotif();
        return 1;
    }
    if (g->unload_system != 0) {
        System_UnloadMotif();
    }
    return 1;
}

/*
 * 0x0040E280: starts a screen: its background from the start, a fade in of
 * ScreenLoop.fadein_time ticks unless a fade is running, the frame rate
 * (ScreenLoop.fps) and the frame timer. Returns 1.
 */
int Screen_Start(ScreenLoop *screen)
{
    GameVars *g;
    int fps;

    if (screen->bg != NULL) {
        Bg_Reset(screen->bg);
    }
    g = g_game;
    if (g->fade.type == FADE_NONE) {
        g->fade.type = FADE_PALETTE;
        g->fade.ticks = 0;
        g->fade.time = screen->fadein_time;
        g->fade.out = 0;
    }
    fps = screen->fps;
    g_timerFrameRate = fps;
    g_frameRate = fps;
    g_timerFrameTicks = (g_timerFrequency * 2 + 1) / fps / 2;
    Timer_ResetFrame();
    g = g_game;
    g->frame_skip_count = 0;
    g->skip_draw = 0;
    Timer_ResetFrame();
    return 1;
}

/*
 * 0x0040E330: ends a screen: after a fight (kind 4) the BGM goes on (demo
 * fights that keep it) or is unloaded; frame skipping and the global PalFX
 * are reset. Returns 1.
 */
int Screen_Finish(ScreenLoop *screen)
{
    GameVars *g = g_game;

    if (screen->kind == 4) {
        if (g->demo_mode != 0 && g->demo_fight_playbgm == 0 && g->demo_fight_stopbgm == 0) {
            Bgm_Unpause();
            g = g_game;
        } else if (g_bgmActive) {
            SCREEN_LOCK(&g_bgmMutex);
            BgmQueue_Unload(g_bgmGetHandle());
            SCREEN_UNLOCK(&g_bgmMutex);
            g_bgmBackgroundChanged = 1;
            g = g_game;
        }
    }
    g->frame_skip_count = 0;
    g->skip_draw = 0;
    Timer_ResetFrame();
    Gl_ResetPalFx();
    return 1;
}

/*
 * 0x0040E420: the input of a frame: the key pressed (ScreenLoop.key), the
 * joystick button (input2), the input code queued last (key_code, also copied
 * to GameVars.key_codes) and its menu meaning for both players (input,
 * input_side). Escape ends the screen, F12 takes a screenshot. A pending
 * code with an empty queue hangs the game (the original loops forever).
 * Returns 1.
 */
int Screen_ReadInput(ScreenLoop *screen)
{
    GameVars *g;
    int key;

    screen->key_code = 0;
    screen->key = 0;
    screen->input2 = 0;
    screen->input = 0;
    screen->input_side = 0;
    Events_Poll();
    if (g_keyboardQueueRead != g_keyboardQueueWrite) {
        if (!g_keyboardActive) {
            key = 0;
        } else {
            key = g_keyboardQueue[g_keyboardQueueRead];
            g_keyboardQueueRead++;
            if (g_keyboardQueueRead >= INPUT_RING_SIZE) {
                g_keyboardQueueRead = 0;
            }
        }
        screen->key = key;
    }
    if (g_padsActive && g_padQueueRead != g_padQueueWrite) {
        screen->input2 = (unsigned int)Pads_PopCode();
    }
    g = g_game;
    if (g->safe_mode == 0) {
        g = g_game;
    } else {
        /* Port addition: safe mode skips the full-screen handler outright,
         * which is one more way for Alt+Enter to do nothing without leaving a
         * trace anywhere. Say it once. */
        static int logged_safe;

        if (!logged_safe) {
            logged_safe = 1;
            Log_Printf("fullscreen key: not handled, the game is in safe mode\n");
        }
    }
    g->key_codes.write = 0;
    g->key_codes.read = 0;
    while (Input_CodePending()) {
        int code;
        if (!g_padsActive && !g_keyboardActive) {
            code = 0;
        } else {
            if (g_keyQueue.read == g_keyQueue.write) {
                for (;;) {
                }
            }
            code = g_keyQueue.data[g_keyQueue.read];
            g_keyQueue.read++;
            if (g_keyQueue.read >= g_keyQueue.capacity) {
                g_keyQueue.read = 0;
            }
        }
        screen->key_code = code;
        if (code != 0) {
            IntArray *q = &g->key_codes;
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
    }
    if (screen->key_count > 0) {
        long long r = Input_FindKey((int *const *)(intptr_t)screen->key_table, screen->key_count, screen->key_code);
        screen->input = (unsigned int)r;
        screen->input_side = (int)(r >> 32);
    }
    /* Port addition: SELECT backs out of menus and pauses/resumes a match;
     * R3 is Escape. Title_Update handles its own Back action so R3 can select
     * Exit without triggering the keyboard Escape's immediate exit path. */
    if (screen->kind != 1) {
        PadMenuContext context = screen->kind == 4 ? PAD_CONTEXT_MATCH : PAD_CONTEXT_MENU;
#ifdef MUGEN_PS5
        if (context == PAD_CONTEXT_MATCH && g->defocus_paused) {
            context = g->training_menu ? PAD_CONTEXT_TRAINING_PAUSE : PAD_CONTEXT_PAUSED_MATCH;
        }
#endif
        PadMenuAction action = Pads_MenuAction(screen->input2, context);
        if (action != PAD_MENU_NONE) screen->input2 = 0;
#ifdef MUGEN_PS5
        if (action == PAD_MENU_UP || action == PAD_MENU_DOWN) {
            ps5_pause_end_match = action == PAD_MENU_DOWN;
        } else if (action == PAD_MENU_ACCEPT) {
            action = ps5_pause_end_match ? PAD_MENU_BACK : PAD_MENU_PAUSE;
        } else if (action == PAD_MENU_BACK && (context == PAD_CONTEXT_PAUSED_MATCH ||
                                              context == PAD_CONTEXT_TRAINING_PAUSE)) {
            action = PAD_MENU_PAUSE;
        }
        if (action == PAD_MENU_PAUSE && !g->defocus_paused) {
            ps5_pause_end_match = 0;
        }
#endif
        if (action == PAD_MENU_BACK || action == PAD_MENU_PAUSE) {
            screen->key = action == PAD_MENU_BACK ? SDLK_ESCAPE : ENGINE_KEY_PAUSE;
            screen->key_code = 0;
            screen->input = 0;
            g->key_codes.read = g->key_codes.write = 0;
            screen->idle_ticks = 0;
        }
    }
#ifdef MUGEN_VITA_GL
    /*
     * PS Vita port (port/psvita): trace what each screen frame actually acts on.
     *
     * Placed after the key/input decode on purpose. The menus do not read
     * screen->key -- they read screen->input, which is
     * Input_FindKey(input_keys, 2, screen->key_code) against the built-in
     * keyboard table. Logging only key/pad (as an earlier revision did) shows
     * the input arriving but not what the screen makes of it, which is why
     * "the button does X" kept being unanswerable.
     *
     *   key        keyboard queue value (0x200 = release)
     *   key_code   the input code after g_keyMap translation -- what
     *              Input_FindKey matches (273 = up, 274 = down, 276 = left,
     *              275 = right, 13 = Return/Start, 44/46/47/108/59/39 = A..Z)
     *   input      SCREEN_IN_* bitmask the screen acts on
     *   side       which player's row matched
     *   pad        raw joystick queue code (9 + button, 0x100 = release)
     */
    if (g_logVerbose != 0 &&
        (screen->key != 0 || screen->key_code != 0 || screen->input != 0 || screen->input2 != 0)) {
        Log_Printf("input: kind=%d key=%d key_code=%d input=0x%X side=%d pad=%u\n", screen->kind,
                   screen->key, screen->key_code, screen->input, screen->input_side, screen->input2);
    }
#endif
    key = screen->key;
    if (key != 0 || screen->key_code != 0) {
        screen->idle_ticks = 0;
    }
    if (key == 27) {
        screen->done = 1;
    }
    if (key == ENGINE_KEY_F12) {
        g->screenshot_requested = 1;
        g->skip_draw = 0;
    }
    return 1;
}

/* The current BGM stream is paused (BgmStream.flags), under the BGM lock. */
static int Screen_BgmPaused(void)
{
    unsigned int flags;

    if (!g_bgmActive) {
        return 0;
    }
    SCREEN_LOCK(&g_bgmMutex);
    flags = g_bgmStream->flags;
    SCREEN_UNLOCK(&g_bgmMutex);
    return flags != 0;
}

/*
 * 0x0040E5D0: the tick of a screen: the BGM is paused or resumed (fights
 * play it unless AssertSpecial nomusic is set, menus play it; screen kinds
 * 6-8 never do), the background and the storyboard advance (not while paused
 * by the focus), the end of the storyboard or a quit request starts the fade
 * out, which then counts down, and the screen fade advances. Returns 1.
 */
int Screen_Tick(ScreenLoop *screen)
{
    GameVars *g = g_game;
    int paused = 0;
    int play = 0;

    if (g->defocus_paused != 0 && screen->ticks > 0) {
        paused = 1;
    }
    if (screen->inner != 0 || g->assert_nomusic == 0) {
        play = 1;
    }
    if (screen->inner == 0 && (g->screen_kind == 6 || g->screen_kind == 7 || g->screen_kind == 8)) {
        play = 0;
    }
    if (!Screen_BgmPaused() && !play) {
        Bgm_Pause();
    }
    if (Screen_BgmPaused() && play) {
        Bgm_Unpause();
    }
    if (screen->bg != NULL) {
        Bg_SetCamera(screen->bg, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f);
        if (!paused) {
            Bg_Tick(screen->bg);
        }
    }
    if (screen->cutscene != 0 && !paused) {
        Cutscene *cs = (Cutscene *)(intptr_t)screen->cutscene;
        if (cs->type != CUTSCENE_STORYBOARD || Storyboard_Tick(cs->storyboard) != 0) {
            screen->fade_out = 1;
            screen->fade_ticks = 0;
        }
    }
    if (g_quitRequested && screen->fade_out == 0) {
        Log_Printf("CloseWindow event forced common loop quit.\n");
        screen->fade_out = 1;
        screen->fade_ticks = 0;
        screen->done = 1;
    }
    /*
     * Port addition (M8, RENDERING_PLAN 12.6): a renderer recovery requested
     * from the event pump is consumed here, at the frame boundary.
     *
     * The request used to be honoured only after Gameflow_Run returned, but the
     * gameflow loop never checked it, so the engine kept drawing into a dead
     * renderer for as long as the current screen lasted -- indefinitely on the
     * title screen. Ending the screen through the same fields as the quit path
     * makes the loop break and run its normal cleanup, which is what leaves the
     * renderer safe to tear down.
     */
    if (g_rendererFallbackRequested && screen->fade_out == 0) {
        Log_Printf("Renderer fallback requested; unwinding the current screen.\n");
        screen->fade_out = 1;
        screen->fade_ticks = 0;
        screen->done = 1;
    }
    /*
     * A game-folder switch requested from the Android overlay is consumed at the
     * frame boundary for the same reason as the renderer fallback above: the
     * request used to be noticed only between gameflow states, which on a title
     * screen with the attract demo disabled can be indefinitely. Ending the
     * screen through the normal fields makes the loop break and run its usual
     * cleanup before the engine is torn down and reopened in the new tree.
     */
    if (Folder_RestartRequested() && screen->fade_out == 0) {
        Log_Printf("Game folder change requested; unwinding the current screen.\n");
        screen->fade_out = 1;
        screen->fade_ticks = 0;
        screen->done = 1;
    }
    if (screen->fade_out != 0 && screen->fade_ticks > 0 && !paused) {
        screen->fade_ticks--;
    }
    if (screen->cutscene != 0 && ((Cutscene *)(intptr_t)screen->cutscene)->type == CUTSCENE_STORYBOARD) {
        Storyboard_ApplyFade(((Cutscene *)(intptr_t)screen->cutscene)->storyboard);
    }
    g = g_game;
    Fade_Update(&g->fade, g->defocus_paused == 0);
    return 1;
}

/* Empties a sprite queue (its KeyedArray and lookup cache), as inlined by Screen_Run. */
static void Gl_ClearQueue(SpriteQueue *q)
{
    KeyedArray *a = q->items;
    int i;

    memset(a->slots, 0, a->capacity << 4);
    a->count = 0;
    a->last = 0;
    a->first = 0;
    a->iter = 0;
    for (i = 0; i < a->cache_size; i++) {
        a->cache[i].key1 = 0x7FFFFFFF;
        a->cache[i].key2 = (int)0x80000000;
        a->cache[i].index = -1;
    }
    a->cache_pos = 0;
}

#ifdef MUGEN_ROLLBACK
/* Presentation is called only for a forward frame, never by GGPO replay. */
void Rollback_DrawFrame(ScreenLoop *screen)
{
    BatchProf_FrameBegin();
    Gl_ClearQueue(g_game->sprite_layer1);
    Perf_LogicDone();
#ifdef MUGEN_GLES
    GpuTime_BeginDraw();
#endif
    Game_Draw(screen);
    if (!g_game->skip_draw && g_game->fade.type == FADE_BARS)
        Fade_DrawBars(&g_game->fade);
#ifdef MUGEN_GLES
    GlesBatch_Flush();
    GpuTime_EndDraw();
#endif
    Perf_DrawDone();
    BatchProf_FrameEnd();
    Screen_EndFrame();
}
#endif

/*
 * 0x0040E7C0: runs a screen until it fades out: one frame per iteration
 * (input, update, tick, drawing between the background layers, the frame
 * end). Speed tests and stress tests (kind 4) skip the drawing; a pending
 * round reset (GameVars.round_reset_pending) is done first. Returns 1.
 */
int Screen_Run(ScreenLoop *screen)
{
    GameVars *g;
    int i;

    g_game->screen_kind = screen->kind;
    Screen_Init(screen);
    if (screen->inner == 0) {
        Game_LoopInit(screen);
    }
    if (screen->init != NULL && !screen->init(screen, screen->state)) {
        goto end;
    }
    Screen_Start(screen);
    screen->start_ticks = (int)Timer_GetTicks();
#ifdef MUGEN_ROLLBACK
    if (screen->kind == 4 && screen->loads_match && Rollback_Requested()) {
        Rollback_Run(screen);
        goto end;
    }
#endif
    if (screen->bgm != NULL && !Bgm_Play(screen->bgm)) {
        Log_Printf("Could not load BGM %s\n", (const char *)screen->bgm);
    }
    g = g_game;
    for (;;) {
        if (g->speedtest != 0) {
            g->frame_skip = 2000;
            g->speedup = 1;
            if ((int)g->frames >= 30000) {
                break;
            }
        } else if (g->stresstest != 0 && screen->kind == 4 && g->stresstest != -1) {
            g->frame_skip = g->stresstest;
            g->speedup = 1;
        }
        if (g->round_reset_pending != 0) {
            SCREEN_LOCK(&g->precache_mutex);
            if (g->precache_running) {
                g->precache_stop = 1;
            }
            SCREEN_UNLOCK(&g->precache_mutex);
            Precache_Stop();
            Round_Reset();
            g = g_game;
            g->round_reset_pending = 0;
        }
        Perf_BeginFrame();
        BatchProf_FrameBegin();
        Gl_ClearQueue(g->sprite_layer1);
        Screen_ReadInput(screen);
        if (screen->inner == 0) {
            Game_ReadInput(screen);
        }
        if (screen->update != NULL && g_game->console_open == 0) {
            screen->update(screen, screen->state);
        }
        Screen_Tick(screen);
        if (screen->inner == 0) {
            Game_Tick(screen);
        }
        if (screen->tick != NULL && !screen->tick(screen, screen->state)) {
            g = g_game;
        } else {
            g = g_game;
            if (g->defocus_paused == 0) {
                SysDrawList *list = g->sysexplods;
                for (i = 0; i < list->capacity; i++) {
                    SysDraw_Start(list, i);
                }
            }
            g = g_game;
            /* Port addition: everything above is logic, everything below draws. */
            Perf_LogicDone();
#ifdef MUGEN_GLES
            /* GPU-side timing of the draw span (gputime.h). */
            GpuTime_BeginDraw();
#endif
            if (g->skip_draw == 0) {
                if (screen->bg != NULL) {
                    Bg_SetScale(screen->bg, screen->scale, screen->scale);
                    Bg_Draw(screen->bg, 0);
                }
                if (screen->cutscene != 0 && ((Cutscene *)(intptr_t)screen->cutscene)->type == CUTSCENE_STORYBOARD) {
                    Storyboard_Draw(((Cutscene *)(intptr_t)screen->cutscene)->storyboard);
                }
            }
            if (screen->inner == 0) {
#ifdef MUGEN_VITA_GL
                Uint64 start = SDL_GetPerformanceCounter();
#endif
                Game_Draw(screen);
#ifdef MUGEN_VITA_GL
                Perf_VitaSpan(PERF_VITA_GAME_DRAW, start);
#endif
            }
            if (screen->draw != NULL) {
                screen->draw(screen, screen->state);
            }
            g = g_game;
            if (g->skip_draw == 0 && screen->bg != NULL) {
                Bg_SetScale(screen->bg, screen->scale, screen->scale);
                Bg_Draw(screen->bg, 1);
            }
            g = g_game;
            if (g->skip_draw == 0 && g->fade.type == FADE_BARS) {
                Fade_DrawBars(&g->fade);
            }
            if (screen->overlay != NULL) {
                screen->overlay(screen, screen->state);
            }
            if (g_game->skip_draw != 0) {
                screen->skipped_frames++;
            }
            /*
             * Port addition: the frame's sprite quads are queued; submit them
             * here so everything that reads the frame afterwards -- the
             * screenshot hook, pre-present overlays, the present blit -- sees a
             * complete frame (gles_render.h).
             */
#ifdef MUGEN_GLES
            GlesBatch_Flush();
            GpuTime_EndDraw();
#else
            GlBatch_Flush();
#endif
            Perf_DrawDone();
            /* MUGEN_DEBUG: the submission for this frame is complete here. */
            BatchProf_FrameEnd();
            Screen_EndFrame();
            g = g_game;
            g->no_sounds = 0;
            if (g->defocus_paused == 0) {
                g->frames++;
                screen->ticks++;
                screen->idle_ticks++;
            }
            if (g->frame_step != 0) {
                g->frame_step = 0;
                g->defocus_paused = 1;
            }
        }
        if (screen->fade_out != 0 && screen->fade_ticks <= 0) {
            break;
        }
    }
    if (g->precache_enabled != 0) {
        int running;
        SCREEN_LOCK(&g->precache_mutex);
        running = g->precache_running;
        SCREEN_UNLOCK(&g->precache_mutex);
        if (running && screen->done) {
            Precache_RequestStop();
            Precache_Stop();
        }
    }
end:
    screen->end_ticks = (int)Timer_GetTicks();
    screen->end_frame = (int)g_game->frames;
    if (screen->end != NULL && !screen->end(screen, screen->state)) {
        Log_Printf("Common loop deinit failed\n");
    }
    if (screen->inner == 0) {
        Game_LoopDeinit(screen);
    }
    Screen_Finish(screen);
    return 1;
}

/* ------------------------------------------------------------------ pause and fps overlays */

/* 0x0040E080: the frame rate in the top right corner ([Debug] ShowFPS... GameVars.show_fps). */
void Game_DrawFps(void)
{
    char text[0x100];
    float fps = Timer_GetFps();

    if (!(fps > 0.0f)) {
        fps = 0.0f;
    }
    /* Port addition: show submissions from the previous complete frame. */
    snprintf(text, sizeof(text), "FPS %.1f  Draw %u", (double)fps,
             Perf_LastDrawCount());
    Font_DrawText(text, g_game->font_small, g_targetWidth - 2, 7, -1, 0, 0x100, 0x100, 0x100);
}

/*
 * Port addition: renderer measurement (docs/PERFORMANCE.md).
 *
 * With [Debug] ShowFPS = 1 the frame rate is drawn in the corner, but it is
 * erased again before the next present -- every frame the renderer starts by
 * clearing the target it draws into -- so a phone camera or a screenshot never
 * catches it. It was also the only number available, and behind the vsync cap
 * every renderer reads the same 60.0.
 *
 * So once a second the same measurement is written to mugen.log, stamped with
 * the renderer that produced it:
 *
 *     perf: renderer=opengl fps=59.9 frames=60
 *
 * Lines of that shape are the input to tools/measure_perf.sh. `frames` is the
 * count since the previous line, so a reader can tell a real 60 from a sample
 * that covered a stall. It costs one snprintf and one log write per second,
 * none per frame.
 */
static const char *Game_PerfRendererName(int mode)
{
    switch (mode) {
    case RENDER_SYSTEM:
        return "system";
    case RENDER_OPENGL_SCREEN:
        return "openglscreen";
    case RENDER_OPENGL:
        return "opengl";
    default:
        return "unknown";
    }
}

static void Game_PerfLog(void)
{
    static __int64 last_ticks = -1;
    static int last_frames = -1;
    __int64 now = Timer_GetTicks();
    int frames = g_game->frames;

    if (last_ticks < 0) {
        last_ticks = now;
        last_frames = frames;
        return;
    }
    /* One line per second of engine time, not per frame: this runs once per
     * drawn frame, and a per-frame write would tax the very thing it measures.
     * Timer_GetTicks is the engine clock System_Deinit reports in "ticks:". */
    if (now - last_ticks < g_timerTicksPerSecond) {
        return;
    }
    if (frames > last_frames) {
        PerfAverages perf;
        /*
         * Port addition: the same line now carries where the frame went. The
         * prefix is unchanged so tools/measure_perf.sh keeps parsing it; the
         * fields after it say whether logic, draw submission, the frame-limiter
         * wait or the present owns the frame, and how much work the draw was.
         *
         *   logic/draw/wait/present  milliseconds, mean per frame
         *   calls/tris               GL draw calls and triangles, mean per frame
         */
#ifdef MUGEN_GLES
        /*
         * GPU-side counterpart of the perf line: `gput draw` is the time the GPU
         * spent executing the draw span, `gput present` the present blit. Both
         * are the driver's own timestamps, so comparing them with the wall-clock
         * numbers above shows what is work and what is waiting.
         */
        {
            double gpu_draw = 0.0, gpu_present = 0.0;

            if (GpuTime_TakeAverages(&gpu_draw, &gpu_present) > 0) {
                Log_Printf("gput: draw=%.1fms present=%.1fms (GPU time)\n", gpu_draw, gpu_present);
            }
        }
#endif
        if (Perf_TakeAverages(&perf)) {
            Log_Printf("perf: renderer=%s fps=%.1f frames=%d logic=%.1fms draw=%.1fms "
                       "wait=%.1fms present=%.1fms calls=%.0f tris=%.0f\n",
                       Game_PerfRendererName(g_renderMode), (double)Timer_GetFps(),
                       frames - last_frames, perf.logic_ms, perf.draw_ms, perf.wait_ms,
                       perf.present_ms, perf.calls, perf.triangles);
#ifdef MUGEN_VITA_GL
            /* A few high-resolution counter reads per frame, never per quad.
             * CPU wall times include time spent waiting in the GL driver;
             * they are NOT GPU-execution timestamps. */
            Log_Printf("vphase: game=%.1fms stage back=%.1f front=%.1f bind=%.1f clear=%.1f model=%.1f restore=%.1f composite=%.1f direct=%.1f\n",
                       perf.vita_ms[PERF_VITA_GAME_DRAW],
                       perf.vita_ms[PERF_VITA_STAGE_BACK],
                       perf.vita_ms[PERF_VITA_STAGE_FRONT],
                       perf.vita_ms[PERF_VITA_STAGE_BIND],
                       perf.vita_ms[PERF_VITA_STAGE_CLEAR],
                       perf.vita_ms[PERF_VITA_STAGE_MODEL],
                       perf.vita_ms[PERF_VITA_STAGE_RESTORE],
                       perf.vita_ms[PERF_VITA_STAGE_COMPOSITE],
                       perf.vita_ms[PERF_VITA_STAGE_DIRECT]);
            Log_Printf("vphase: present bind=%.1f blit=%.1f restore=%.1f swap=%.1fms\n",
                       perf.vita_ms[PERF_VITA_PRESENT_BIND],
                       perf.vita_ms[PERF_VITA_PRESENT_BLIT],
                       perf.vita_ms[PERF_VITA_PRESENT_RESTORE],
                       perf.vita_ms[PERF_VITA_SWAP]);
            /*
             * Port addition (Esaka stall diagnosis): the worst present of the
             * second, decomposed. The lines above are means over a mixed
             * population (drawn and skipped iterations), so a one-frame stall
             * disappears into them; this reports the stall itself.
             *
             *   present   whole Screen_Present for that frame
             *   gl        the whole of Gl_Present inside it
             *   outside   present - gl: the rest of Screen_Present (screenshot
             *             check, KeepAspect maths, Sdl2_PresentFrame)
             *   other     gl - the parts listed: work inside Gl_Present that no
             *             timer covers
             */
            {
                PerfVitaWorst worst;

                Perf_VitaWorstTake(&worst);
                if (worst.frames > 0) {
                    double gl_ms = (double)worst.total_us / 1000.0;
                    double parts_ms = (double)(worst.bind_us + worst.clear_us +
                                               worst.blit_us + worst.restore_us +
                                               worst.pre_us + worst.swap_us +
                                               worst.post_us) / 1000.0;

                    Log_Printf("vphase-worst: frame=%llu present=%.2fms gl=%.2fms "
                               "outside=%.2fms other=%.2fms | bind=%.2f clear=%.2f "
                               "blit=%.2f restore=%.2f pre=%.2f swap=%.2f post=%.2f\n",
                               worst.game_frames, worst.present_ms, gl_ms,
                               worst.present_ms - gl_ms, gl_ms - parts_ms,
                               (double)worst.bind_us / 1000.0,
                               (double)worst.clear_us / 1000.0,
                               (double)worst.blit_us / 1000.0,
                               (double)worst.restore_us / 1000.0,
                               (double)worst.pre_us / 1000.0,
                               (double)worst.swap_us / 1000.0,
                               (double)worst.post_us / 1000.0);
                }
            }
            Log_Printf("vphase-max: game=%.1f back=%.1f front=%.1f bind=%.1f clear=%.1f model=%.1f restore=%.1f composite=%.1f direct=%.1f present bind=%.1f blit=%.1f restore=%.1f swap=%.1fms\n",
                       perf.vita_max_ms[PERF_VITA_GAME_DRAW],
                       perf.vita_max_ms[PERF_VITA_STAGE_BACK],
                       perf.vita_max_ms[PERF_VITA_STAGE_FRONT],
                       perf.vita_max_ms[PERF_VITA_STAGE_BIND],
                       perf.vita_max_ms[PERF_VITA_STAGE_CLEAR],
                       perf.vita_max_ms[PERF_VITA_STAGE_MODEL],
                       perf.vita_max_ms[PERF_VITA_STAGE_RESTORE],
                       perf.vita_max_ms[PERF_VITA_STAGE_COMPOSITE],
                       perf.vita_max_ms[PERF_VITA_STAGE_DIRECT],
                       perf.vita_max_ms[PERF_VITA_PRESENT_BIND],
                       perf.vita_max_ms[PERF_VITA_PRESENT_BLIT],
                       perf.vita_max_ms[PERF_VITA_PRESENT_RESTORE],
                       perf.vita_max_ms[PERF_VITA_SWAP]);
#endif
        } else {
            Log_Printf("perf: renderer=%s fps=%.1f frames=%d\n",
                       Game_PerfRendererName(g_renderMode), (double)Timer_GetFps(),
                       frames - last_frames);
        }
        Memprof_Log("heap/lua");
#ifdef MUGEN_DEBUG
        /*
         * Port addition (debug builds only): how fragmented the submission was.
         *
         *   calls/quads      GL draw calls and sprite quads per frame
         *   quads/call       the batching ratio: 1.00 means every quad is its
         *                    own draw call, which is what both backends do
         *   stream           vertex bytes re-uploaded per frame
         *   prog/tex         program and texture binds that actually changed
         *   cpu              microseconds inside the submission code
         *
         * Read it against the perf line above: high `calls` with a low
         * `quads/call` and a `draw` that tracks `cpu` means the frame is bound
         * by per-quad driver overhead, which is exactly what batching removes.
         */
        {
            BatchProfAverages batch;

            if (BatchProf_TakeAverages(&batch)) {
                Log_Printf("batch: calls=%.0f quads=%.0f quads/call=%.2f verts=%.0f stream=%.1fKiB "
                           "prog=%.1f tex=%.1f cpu=%.0fus\n",
                           batch.calls, batch.quads,
                           batch.calls > 0.0 ? batch.quads / batch.calls : 0.0,
                           batch.vertices, batch.stream_kib, batch.programs, batch.textures,
                           batch.cpu_us);
/* Where the per-quad cost actually goes. `up` is sprite plus
                 * palette upload; `up_sp` is the sprite part of it, so the
                 * palette's share is up - up_sp. */
                Log_Printf("batch:   split up=%.0fus up_sp=%.0fus st=%.0fus buf=%.0fus dr=%.0fus\n",
                           batch.split_us[BATCHPROF_SPLIT_UPLOAD],
                           batch.split_us[BATCHPROF_SPLIT_UPLOAD_SPRITE],
                           batch.split_us[BATCHPROF_SPLIT_STATE],
                           batch.split_us[BATCHPROF_SPLIT_BUFFER],
                           batch.split_us[BATCHPROF_SPLIT_DRAW]);
                Log_Printf("batch:   split px=%.0fus pal=%.0fus pass1=%.0fus pass1_calls=%.0f\n",
                           batch.split_us[BATCHPROF_SPLIT_PIXELS],
                           batch.split_us[BATCHPROF_SPLIT_PALETTE],
                           batch.pass1_us, batch.pass1_calls);
                /* Nominal scaled area of the 2D quads: how much 2D the frame
                 * asked for, not the fragments the GPU executed. */
                Log_Printf("batch:   quad_area=%.0fpx vquad=%.0fus\n",
                           batch.quad_area_pixels, batch.vita_quad_us);
                Log_Printf("stage: zoom=%.3f scale=%.3f target=%dx%d\n",
                           (double)g_game->camera_zoom, (double)g_game->stage_scale,
                           g_targetWidth, g_targetHeight);
                /* How much of the submission the clip rectangle rejects. */
                Log_Printf("batch:   cull outside=%.1f zero_area=%.1f of %.0f quads\n",
                           batch.outside_clip, batch.zero_area, batch.quads);
                /* Model draws are separate from the sprite batch; on a 3D stage
                 * this separates driver calls from the rest of the pass. */
                if (batch.model_calls > 0.0) {
                    Log_Printf("model: calls=%.0f tris=%.0f draw=%.0fus pass=%.0fus\n",
                               batch.model_calls, batch.model_triangles,
                               batch.model_cpu_us, batch.model_pass_us);
                    Log_Printf("model: layer0 calls=%.0f tris=%.0f layer1 calls=%.0f tris=%.0f\n",
                               batch.layer_calls[0], batch.layer_triangles[0],
                               batch.layer_calls[1], batch.layer_triangles[1]);
                }
            }
        }
#endif
    }
    last_ticks = now;
    last_frames = frames;
}

/* 0x0040DEC0: drawn over the screen buffer before it is shown during a fight
 * (g_gfxPrePresent): the "PAUSED" box or the training menu while paused by
 * the focus, the debug display (or the frame rate) and the console.
 */
void Game_PrePresent(SpriteSet *set, int sprite)
{
    GameVars *g;

    Gfx_SetRenderTarget(set, sprite);
    Gl_ResetPalFx();
    g = g_game;
    if (g->defocus_paused != 0 && g->screenshot_requested == 0) {
        if (g->training_menu == 0) {
            int cx = g_targetWidth / 2;
#ifdef MUGEN_PS5
            int cy = g_targetHeight / 2;
            ((GfxRectFn)g_gfxDrawRect)(cx - 104, cy - 42, cx + 104, cy + 42, Video_MapRGB(0x50, 0x50, 0x80));
            g_gfxBlendRect(cx - 103, cy - 41, cx + 103, cy + 41, Video_MapRGB(0x18, 0x18, 0x28), 0x100, 0x30);
            Font_DrawText("PAUSED", g_game->font_medium, cx, cy - 24, 0, 0, 0x100, 0x100, 0x100);
            Font_DrawText(ps5_pause_end_match ? "Resume" : "> Resume", g_game->font_medium,
                          cx, cy, 0, 0, 0x100, 0x100, 0x100);
            Font_DrawText(ps5_pause_end_match ? "> End Match" : "End Match", g_game->font_medium,
                          cx, cy + 21, 0, 0, 0x100, 0x100, 0x100);
#else
            ((GfxRectFn)g_gfxDrawRect)(cx - 27, 8, cx + 27, 27, Video_MapRGB(0x50, 0x50, 0x80));
            ((GfxRectFn)g_gfxDrawRect)(cx - 26, 9, cx + 26, 26, Video_MapRGB(0xC0, 0xC0, 0xF0));
            g_gfxBlendRect(cx - 25, 10, cx + 25, 25, Video_MapRGB(0, 0, 0x18), 0x100, 0x80);
            Font_DrawText("PAUSED", g_game->font_medium, cx, 20, 0, 0, 0x100, 0x100, 0x100);
#endif
        } else {
            Training_Draw();
        }
        g = g_game;
    }
    if (g->debug != 0 && (g->demo_mode == 0 || g->demo_debuginfo != 0)) {
        Debug_Draw(g->match_loaded != 0 ? g->debug_player : 0);
        Console_Draw();
        return;
    }
    /*
     * Port addition: [Debug] Verbose asks for the perf line too. ShowFPS alone
     * was the gate, which meant a tree without that key (the desktop reference
     * config) could not produce the breakdown at all; Verbose is the project's
     * general diagnostics switch and costs one line per second.
     */
    if (g->show_fps != 0 || g_logVerbose != 0) {
        if (g->show_fps != 0) {
            Game_DrawFps();
        }
        Game_PerfLog();
    }
    Console_Draw();
}
