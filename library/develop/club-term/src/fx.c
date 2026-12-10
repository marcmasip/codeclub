#define _POSIX_C_SOURCE 200809L
#include "term.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define FX_MAX_PARTICLES  96
#define FX_MAX_TOASTS     3
#define FX_TOAST_LOG_MAX  16
#define TOAST_DURATION_MS 4000

typedef struct {
    bool     active;
    float    x, y;
    float    vx, vy;
    float    grav;
    uint32_t col;
    uint32_t emoji_cp;  /* 0 = pixel spark, >0 = arcade sprite */
    bool     half_emoji;
    uint8_t  size;      /* 2 or 3 px for pixel sparks */
    int      life_ms;
    int      max_life_ms;
} particle_t;

typedef struct {
    bool     active;
    uint64_t start_ms;
    uint32_t emoji_cp;
    uint32_t accent;
    char     title[32];
    char     msg[64];
} toast_t;

struct fx_state {
    particle_t        parts[FX_MAX_PARTICLES];
    int               active_parts;
    toast_t           toasts[FX_MAX_TOASTS];
    toast_log_entry_t log[FX_TOAST_LOG_MAX];
    int               log_head;
    int               log_count;
    uint64_t          last_update_ms;
    uint32_t          rng;
};

static uint32_t xorshift32(uint32_t *s) {
    uint32_t x = *s;
    if (x == 0) x = 0xCAFEBABEu;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    *s = x;
    return x;
}

static float rand_range(uint32_t *s, float lo, float hi) {
    uint32_t r = xorshift32(s) & 0xFFFFu;
    return lo + (hi - lo) * ((float)r / 65535.0f);
}

fx_state_t *fx_create(void) {
    fx_state_t *fx = calloc(1, sizeof(*fx));
    if (fx) fx->rng = 0x13579BDFu;
    return fx;
}

void fx_destroy(fx_state_t *fx) {
    free(fx);
}

static particle_t *alloc_part(fx_state_t *fx) {
    for (int i = 0; i < FX_MAX_PARTICLES; i++) {
        if (!fx->parts[i].active) return &fx->parts[i];
    }
    /* Recycle oldest particle */
    int best = 0;
    for (int i = 1; i < FX_MAX_PARTICLES; i++) {
        if (fx->parts[i].life_ms < fx->parts[best].life_ms) best = i;
    }
    return &fx->parts[best];
}

void fx_spawn_key_sparks(fx_state_t *fx, int px, int py, uint32_t col, int count) {
    if (!fx) return;
    static const uint32_t spark_cols[4] = { COL_ACCENT, COL_TEXT, COL_GOLD, COL_OK };
    for (int i = 0; i < count; i++) {
        particle_t *p = alloc_part(fx);
        p->active      = true;
        p->x           = (float)px + rand_range(&fx->rng, -3.0f, 5.0f);
        p->y           = (float)py + rand_range(&fx->rng, 0.0f, 10.0f);
        p->vx          = rand_range(&fx->rng, -125.0f, 155.0f);
        p->vy          = rand_range(&fx->rng, -175.0f, -75.0f);
        p->grav        = 225.0f;
        p->col         = (i == 0 && col) ? col : spark_cols[xorshift32(&fx->rng) & 3u];
        p->emoji_cp    = 0;
        p->half_emoji  = false;
        p->size        = (uint8_t)(3 + (xorshift32(&fx->rng) % 3u)); /* 3..5 px */
        p->max_life_ms = 440 + (int)(xorshift32(&fx->rng) % 240u);
        p->life_ms     = p->max_life_ms;
    }
    fx->active_parts = 1;
}

void fx_spawn_enter_burst(fx_state_t *fx, int px, int py, bool with_emoji) {
    if (!fx) return;
    fx_spawn_key_sparks(fx, px, py, COL_GOLD, 9);

    if (with_emoji) {
        static const uint32_t pop_emojis[5] = { 0x26A1u, 0x2B50u, 0x1F525u, 0x1F680u, 0x1F389u };
        int n = 3;
        for (int i = 0; i < n; i++) {
            particle_t *p = alloc_part(fx);
            p->active      = true;
            p->x           = (float)px + rand_range(&fx->rng, -6.0f, 10.0f);
            p->y           = (float)py - 4.0f;
            p->vx          = rand_range(&fx->rng, -160.0f, 185.0f);
            p->vy          = rand_range(&fx->rng, -245.0f, -145.0f);
            p->grav        = 285.0f;
            p->col         = COL_GOLD;
            p->emoji_cp    = pop_emojis[xorshift32(&fx->rng) % 5u];
            p->half_emoji  = false; /* full crisp 16x16 pixel-art emoji */
            p->size        = 16;
            p->max_life_ms = 680 + (int)(xorshift32(&fx->rng) % 260u);
            p->life_ms     = p->max_life_ms;
        }
    }
    fx->active_parts = 1;
}

void fx_spawn_emoji_burst(fx_state_t *fx, int px, int py, uint32_t cp) {
    if (!fx || cp == 0) return;
    fx_spawn_key_sparks(fx, px + 6, py + 4, COL_ACCENT, 7);

    /* Launch 2 full 16x16 bouncy clones of the printed emoji across a wide arcade arc */
    for (int i = 0; i < 2; i++) {
        particle_t *p = alloc_part(fx);
        p->active      = true;
        p->x           = (float)(px + 2);
        p->y           = (float)(py - 2);
        p->vx          = (i == 0 ? -1.0f : 1.0f) * rand_range(&fx->rng, 75.0f, 165.0f);
        p->vy          = rand_range(&fx->rng, -235.0f, -140.0f);
        p->grav        = 275.0f;
        p->col         = COL_TEXT;
        p->emoji_cp    = cp;
        p->half_emoji  = false; /* full 16x16 */
        p->size        = 16;
        p->max_life_ms = 720 + (int)(xorshift32(&fx->rng) % 240u);
        p->life_ms     = p->max_life_ms;
    }
    fx->active_parts = 1;
}

static void record_toast_log(fx_state_t *fx, uint32_t emoji_cp, uint32_t accent,
                             const char *title, const char *msg) {
    toast_log_entry_t *e = &fx->log[fx->log_head];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    snprintf(e->time_str, sizeof(e->time_str), "%02d:%02d:%02d", tm.tm_hour, tm.tm_min, tm.tm_sec);
    e->emoji_cp = emoji_cp;
    e->accent   = accent;
    snprintf(e->title, sizeof(e->title), "%s", title);
    snprintf(e->msg,   sizeof(e->msg),   "%s", msg);
    fx->log_head = (fx->log_head + 1) % FX_TOAST_LOG_MAX;
    if (fx->log_count < FX_TOAST_LOG_MAX) fx->log_count++;
}

void fx_push_toast(fx_state_t *fx, uint32_t emoji_cp, uint32_t accent, const char *title, const char *msg, uint64_t now_ms) {
    if (!fx) return;
    const char *t_str = (title && title[0]) ? title : "CLUB-TERM";
    const char *m_str = msg ? msg : "";
    uint32_t col = accent ? accent : COL_ACCENT;

    /* Deduplicate identical active toast within 1.5s */
    for (int i = 0; i < FX_MAX_TOASTS; i++) {
        if (!fx->toasts[i].active) continue;
        if (strcmp(fx->toasts[i].title, t_str) == 0 &&
            strcmp(fx->toasts[i].msg, m_str) == 0 &&
            now_ms >= fx->toasts[i].start_ms &&
            (now_ms - fx->toasts[i].start_ms) < 1500ULL) {
            fx->toasts[i].start_ms = now_ms;
            return;
        }
    }

    /* Find free slot, or recycle oldest toast */
    int slot = -1;
    for (int i = 0; i < FX_MAX_TOASTS; i++) {
        if (!fx->toasts[i].active) { slot = i; break; }
    }
    if (slot < 0) {
        slot = 0;
        for (int i = 1; i < FX_MAX_TOASTS; i++) {
            if (fx->toasts[i].start_ms < fx->toasts[slot].start_ms) slot = i;
        }
    }

    toast_t *t = &fx->toasts[slot];
    t->active   = true;
    t->start_ms = now_ms;
    t->emoji_cp = emoji_cp;
    t->accent   = col;
    snprintf(t->title, sizeof(t->title), "%s", t_str);
    snprintf(t->msg,   sizeof(t->msg),   "%s", m_str);

    record_toast_log(fx, emoji_cp, col, t_str, m_str);
}

int fx_toast_log_count(const fx_state_t *fx) {
    return fx ? fx->log_count : 0;
}

bool fx_toast_log_get(const fx_state_t *fx, int idx_newest_first, toast_log_entry_t *out) {
    if (!fx || !out || idx_newest_first < 0 || idx_newest_first >= fx->log_count) return false;
    int pos = (fx->log_head - 1 - idx_newest_first + FX_TOAST_LOG_MAX * 2) % FX_TOAST_LOG_MAX;
    *out = fx->log[pos];
    return true;
}

void fx_update(fx_state_t *fx, uint64_t now_ms) {
    if (!fx) return;
    if (fx->last_update_ms == 0) {
        fx->last_update_ms = now_ms;
        return;
    }
    uint64_t dt_ms = (now_ms > fx->last_update_ms) ? (now_ms - fx->last_update_ms) : 0;
    fx->last_update_ms = now_ms;
    if (dt_ms > 50) dt_ms = 50; /* clamp after idle pause */
    float dt = (float)dt_ms / 1000.0f;

    int alive = 0;
    for (int i = 0; i < FX_MAX_PARTICLES; i++) {
        particle_t *p = &fx->parts[i];
        if (!p->active) continue;
        p->life_ms -= (int)dt_ms;
        if (p->life_ms <= 0) {
            p->active = false;
            continue;
        }
        p->x  += p->vx * dt;
        p->y  += p->vy * dt;
        p->vy += p->grav * dt;
        alive++;
    }
    fx->active_parts = alive;

    for (int i = 0; i < FX_MAX_TOASTS; i++) {
        if (fx->toasts[i].active && now_ms >= fx->toasts[i].start_ms + TOAST_DURATION_MS) {
            fx->toasts[i].active = false;
        }
    }
}

bool fx_is_active(const fx_state_t *fx, uint64_t now_ms) {
    if (!fx) return false;
    if (fx->active_parts > 0) return true;
    for (int i = 0; i < FX_MAX_TOASTS; i++) {
        if (fx->toasts[i].active && now_ms < fx->toasts[i].start_ms + TOAST_DURATION_MS) return true;
    }
    return false;
}

void fx_render_particles(const fx_state_t *fx, surface_t *s) {
    if (!fx || fx->active_parts <= 0) return;

    for (int i = 0; i < FX_MAX_PARTICLES; i++) {
        const particle_t *p = &fx->parts[i];
        if (!p->active) continue;

        int frac = (p->life_ms * 255) / (p->max_life_ms > 0 ? p->max_life_ms : 1);
        if (frac < 0) frac = 0;
        if (frac > 255) frac = 255;
        uint8_t alpha = (uint8_t)frac;

        int px = (int)p->x;
        int py = (int)p->y;

        if (p->emoji_cp != 0) {
            gfx_draw_emoji_alpha(s, px, py, p->emoji_cp, alpha, p->half_emoji);
        } else {
            /* Crisp pixel spark with bright 2x2 highlight core */
            gfx_blend_rect(s, px, py, p->size, p->size, p->col, alpha);
            if (alpha > 120 && p->size >= 3) {
                int core = p->size >= 4 ? 2 : 1;
                gfx_blend_rect(s, px + 1, py + 1, core, core, 0xFFFFFFu, alpha);
            }
        }
    }
}

void fx_render_toast(const fx_state_t *fx, surface_t *s, uint64_t now_ms) {
    if (!fx) return;

    /* Collect active toasts sorted newest-bottom */
    int order[FX_MAX_TOASTS];
    int n_act = 0;
    for (int i = 0; i < FX_MAX_TOASTS; i++) {
        const toast_t *t = &fx->toasts[i];
        if (!t->active || now_ms < t->start_ms) continue;
        if (now_ms - t->start_ms >= TOAST_DURATION_MS) continue;
        order[n_act++] = i;
    }
    if (n_act == 0) return;

    /* Sort by start_ms descending so newest sits at bottom */
    for (int i = 0; i < n_act; i++) {
        for (int j = i + 1; j < n_act; j++) {
            if (fx->toasts[order[j]].start_ms > fx->toasts[order[i]].start_ms) {
                int tmp = order[i]; order[i] = order[j]; order[j] = tmp;
            }
        }
    }

    int tw = 292;
    int th = 50;
    if (tw > s->w - 32) tw = s->w - 32;
    int max_chars = (tw - 42) / CELL_W;
    if (max_chars < 8) max_chars = 8;

    for (int k = 0; k < n_act; k++) {
        const toast_t *t = &fx->toasts[order[k]];
        uint64_t age = now_ms - t->start_ms;

        /* Smooth slide-in (180ms) and slide-out (220ms) */
        int slide = 0;
        if (age < 180) {
            slide = (int)(((180 - age) * (uint64_t)(tw + 24)) / 180);
        } else if (age > TOAST_DURATION_MS - 220) {
            uint64_t out = age - (TOAST_DURATION_MS - 220);
            slide = (int)((out * (uint64_t)(tw + 24)) / 220);
        }

        int cy = s->h - 18 - (k + 1) * th - k * 8;
        if (cy < 12) break;

        rect_t card = { s->w - tw - 18 + slide, cy, tw, th };
        gfx_draw_frame_alpha(s, card, COL_PANEL_BG2, 232, t->accent, NULL);

        int x = card.x + 10;
        int y = card.y + 8;
        if (t->emoji_cp) {
            gfx_draw_emoji(s, x, y + 6, t->emoji_cp, COL_PANEL_BG2, false);
            x += 22;
        }

        char t_clip[36], m_clip[68];
        snprintf(t_clip, sizeof(t_clip), "%.*s", max_chars, t->title);
        snprintf(m_clip, sizeof(m_clip), "%.*s", max_chars, t->msg);

        gfx_draw_text(s, x, y, t_clip, t->accent, 0, false, true);
        gfx_draw_text(s, x, y + 17, m_clip, COL_TEXT, 0, false, false);

        /* Shrinking time bar at bottom of toast */
        int bar_max = tw - 16;
        int bar_rem = (int)(((TOAST_DURATION_MS - age) * (uint64_t)bar_max) / TOAST_DURATION_MS);
        if (bar_rem > 0) {
            gfx_hline(s, card.x + 8, card.y + card.h - 6, bar_rem, t->accent);
        }
    }
}
