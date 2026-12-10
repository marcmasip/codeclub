#ifdef HAVE_SDL2
#include "backend.h"

#include <SDL2/SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    SDL_Window   *win;
    SDL_Renderer *ren;
    SDL_Texture  *tex;
    int log_w, log_h;
    int scale;
} sdl_priv_t;

static int sdl_init(backend_t *b, const backend_cfg_t *cfg, int *out_w, int *out_h) {
    if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_EVENTS) != 0) {
        fprintf(stderr, "club-term(sdl): SDL_Init failed: %s\n", SDL_GetError());
        return -1;
    }

    sdl_priv_t *p = calloc(1, sizeof(*p));
    if (!p) return -1;

    p->log_w = cfg->req_w > 0 ? cfg->req_w : 960;
    p->log_h = cfg->req_h > 0 ? cfg->req_h : 540;
    p->scale = cfg->scale > 0 ? cfg->scale : 1;

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "0"); /* crisp pixel-art nearest */

    p->win = SDL_CreateWindow(
        "club-term [pixel-art fb preview]",
        SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
        p->log_w * p->scale, p->log_h * p->scale,
        SDL_WINDOW_RESIZABLE | SDL_WINDOW_SHOWN
    );
    if (!p->win) {
        fprintf(stderr, "club-term(sdl): CreateWindow failed: %s\n", SDL_GetError());
        free(p);
        return -1;
    }

    p->ren = SDL_CreateRenderer(p->win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!p->ren) p->ren = SDL_CreateRenderer(p->win, -1, SDL_RENDERER_SOFTWARE);
    if (!p->ren) {
        SDL_DestroyWindow(p->win);
        free(p);
        return -1;
    }

    p->tex = SDL_CreateTexture(p->ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, p->log_w, p->log_h);
    if (!p->tex) {
        SDL_DestroyRenderer(p->ren);
        SDL_DestroyWindow(p->win);
        free(p);
        return -1;
    }

    SDL_StartTextInput();
    b->priv = p;
    *out_w = p->log_w;
    *out_h = p->log_h;
    return 0;
}

static void sdl_present(backend_t *b, const surface_t *s) {
    sdl_priv_t *p = (sdl_priv_t *)b->priv;
    if (!p || !p->tex) return;
    if (s->w != p->log_w || s->h != p->log_h) {
        SDL_DestroyTexture(p->tex);
        p->log_w = s->w;
        p->log_h = s->h;
        p->tex = SDL_CreateTexture(p->ren, SDL_PIXELFORMAT_XRGB8888, SDL_TEXTUREACCESS_STREAMING, p->log_w, p->log_h);
    }
    SDL_UpdateTexture(p->tex, NULL, s->px, s->w * (int)sizeof(uint32_t));
    SDL_RenderClear(p->ren);
    SDL_RenderCopy(p->ren, p->tex, NULL, NULL);
    SDL_RenderPresent(p->ren);
}

static void emit_str(const backend_cb_t *cb, const char *s) {
    if (cb && cb->on_input) cb->on_input(cb->ud, (const uint8_t *)s, strlen(s));
}

static void handle_keydown(const SDL_KeyboardEvent *k, const backend_cb_t *cb) {
    SDL_Keycode sym = k->keysym.sym;
    Uint16 mod = k->keysym.mod;
    bool ctrl  = (mod & KMOD_CTRL) != 0;
    bool alt   = (mod & KMOD_ALT) != 0;
    bool shift = (mod & KMOD_SHIFT) != 0;

    /* F12 or Alt+H cycles HUD: TOP -> FLOAT -> OFF */
    if (sym == SDLK_F12 || (alt && sym == SDLK_h)) {
        if (cb->on_toggle_hud) cb->on_toggle_hud(cb->ud);
        return;
    }
    /* F11 cycles FX: FULL -> SUBTLE -> OFF */
    if (sym == SDLK_F11) {
        if (cb->on_toggle_fx) cb->on_toggle_fx(cb->ud);
        return;
    }
    /* F10 or Alt+D toggles Codeclub Diagnostics modal */
    if (sym == SDLK_F10 || (alt && sym == SDLK_d)) {
        if (cb->on_toggle_panel) cb->on_toggle_panel(cb->ud);
        return;
    }
    /* F9 toggles CRT scanlines */
    if (sym == SDLK_F9) {
        if (cb->on_toggle_scanlines) cb->on_toggle_scanlines(cb->ud);
        return;
    }
    /* F8 saves PPM screenshot */
    if (sym == SDLK_F8) {
        if (cb->on_screenshot) cb->on_screenshot(cb->ud);
        return;
    }

    /* Scrollback shortcuts */
    if (shift && sym == SDLK_PAGEUP)   { if (cb->on_scroll) cb->on_scroll(cb->ud,  8); return; }
    if (shift && sym == SDLK_PAGEDOWN) { if (cb->on_scroll) cb->on_scroll(cb->ud, -8); return; }

    /* Ctrl+A..Z and common Ctrl combos */
    if (ctrl && !alt) {
        if (sym >= SDLK_a && sym <= SDLK_z) {
            uint8_t c = (uint8_t)(sym - SDLK_a + 1);
            if (cb->on_input) cb->on_input(cb->ud, &c, 1);
            return;
        }
        if (sym == SDLK_LEFTBRACKET)  { uint8_t c = 0x1B; cb->on_input(cb->ud, &c, 1); return; }
        if (sym == SDLK_BACKSLASH)    { uint8_t c = 0x1C; cb->on_input(cb->ud, &c, 1); return; }
        if (sym == SDLK_RIGHTBRACKET) { uint8_t c = 0x1D; cb->on_input(cb->ud, &c, 1); return; }
        if (sym == SDLK_SPACE)        { uint8_t c = 0x00; cb->on_input(cb->ud, &c, 1); return; }
    }

    switch (sym) {
        case SDLK_RETURN:
        case SDLK_KP_ENTER: emit_str(cb, "\r"); break;
        case SDLK_BACKSPACE: emit_str(cb, "\x7f"); break;
        case SDLK_TAB:       emit_str(cb, shift ? "\033[Z" : "\t"); break;
        case SDLK_ESCAPE:    emit_str(cb, "\033"); break;
        case SDLK_UP:        emit_str(cb, "\033[A"); break;
        case SDLK_DOWN:      emit_str(cb, "\033[B"); break;
        case SDLK_RIGHT:     emit_str(cb, "\033[C"); break;
        case SDLK_LEFT:      emit_str(cb, "\033[D"); break;
        case SDLK_HOME:      emit_str(cb, "\033[H"); break;
        case SDLK_END:       emit_str(cb, "\033[F"); break;
        case SDLK_INSERT:    emit_str(cb, "\033[2~"); break;
        case SDLK_DELETE:    emit_str(cb, "\033[3~"); break;
        case SDLK_PAGEUP:    emit_str(cb, "\033[5~"); break;
        case SDLK_PAGEDOWN:  emit_str(cb, "\033[6~"); break;
        case SDLK_F1:        emit_str(cb, "\033OP"); break;
        case SDLK_F2:        emit_str(cb, "\033OQ"); break;
        case SDLK_F3:        emit_str(cb, "\033OR"); break;
        case SDLK_F4:        emit_str(cb, "\033OS"); break;
        case SDLK_F5:        emit_str(cb, "\033[15~"); break;
        case SDLK_F6:        emit_str(cb, "\033[17~"); break;
        case SDLK_F7:        emit_str(cb, "\033[18~"); break;
        default:
            if (alt && sym >= 32 && sym < 127) {
                uint8_t seq[2] = { 0x1B, (uint8_t)sym };
                cb->on_input(cb->ud, seq, 2);
            }
            break;
    }
}

static void sdl_poll(backend_t *b, const backend_cb_t *cb, int wait_ms) {
    sdl_priv_t *p = (sdl_priv_t *)b->priv;
    SDL_Event ev;
    int got = (wait_ms > 0) ? SDL_WaitEventTimeout(&ev, wait_ms) : SDL_PollEvent(&ev);
    while (got) {
        switch (ev.type) {
            case SDL_QUIT:
                if (cb->on_quit) cb->on_quit(cb->ud);
                break;
            case SDL_KEYDOWN:
                handle_keydown(&ev.key, cb);
                break;
            case SDL_TEXTINPUT: {
                SDL_Keymod mod = SDL_GetModState();
                if (!(mod & (KMOD_CTRL | KMOD_ALT))) {
                    emit_str(cb, ev.text.text);
                }
                break;
            }
            case SDL_MOUSEWHEEL:
                if (cb->on_scroll && ev.wheel.y != 0) {
                    cb->on_scroll(cb->ud, ev.wheel.y * 3);
                }
                break;
            case SDL_WINDOWEVENT:
                if (ev.window.event == SDL_WINDOWEVENT_SIZE_CHANGED) {
                    int nw = ev.window.data1 / p->scale;
                    int nh = ev.window.data2 / p->scale;
                    if (nw < 320) nw = 320;
                    if (nh < 200) nh = 200;
                    if (cb->on_resize) cb->on_resize(cb->ud, nw, nh);
                }
                break;
            default:
                break;
        }
        got = SDL_PollEvent(&ev);
    }
}

static bool sdl_is_active(backend_t *b) { (void)b; return true; }

static void sdl_shutdown(backend_t *b) {
    sdl_priv_t *p = (sdl_priv_t *)b->priv;
    if (p) {
        SDL_StopTextInput();
        if (p->tex) SDL_DestroyTexture(p->tex);
        if (p->ren) SDL_DestroyRenderer(p->ren);
        if (p->win) SDL_DestroyWindow(p->win);
        free(p);
        b->priv = NULL;
    }
    SDL_Quit();
}

backend_t *backend_sdl_create(void) {
    backend_t *b = calloc(1, sizeof(*b));
    if (!b) return NULL;
    b->name        = "sdl2";
    b->init        = sdl_init;
    b->present     = sdl_present;
    b->poll_events = sdl_poll;
    b->is_active   = sdl_is_active;
    b->shutdown    = sdl_shutdown;
    return b;
}
#endif /* HAVE_SDL2 */
