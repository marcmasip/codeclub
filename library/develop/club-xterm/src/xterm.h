#ifndef CLUB_XTERM_H
#define CLUB_XTERM_H

#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>

#include "config.h"

/* ============================================================================
 * .catlas Binary Font & Color-Emoji Atlas Format
 * ============================================================================ */

#define CATLAS_MAGIC        0x4C544143u /* "CATL" little-endian */
#define CATLAS_VERSION      2u

#define CATLAS_FLAG_BOLD    (1u << 0)
#define CATLAS_FLAG_RGBA    (1u << 1)
#define CATLAS_FLAG_ITALIC  (1u << 2)

#define CATLAS_ENTRY_COLOR  (1u << 15)
#define CATLAS_ENTRY_WIDE   (1u << 14)
#define CATLAS_ID_MASK      0x3FFFu

typedef struct {
    uint32_t magic;
    uint32_t version;
    uint16_t cell_w;
    uint16_t cell_h;
    uint16_t baseline;
    uint16_t cols;
    uint16_t rows;
    uint16_t atlas_w;
    uint16_t atlas_h;
    uint16_t flags;
    uint32_t glyph_count;
    uint32_t pixel_offset;
    uint32_t pixel_bytes;
    uint32_t reserved[7];
} catlas_header_t;

/* v1 legacy 8-byte entry (still loadable!) */
typedef struct {
    uint32_t cp;
    uint16_t glyph_id;
    uint16_t bold_id;
} catlas_entry_v1_t;

/* v2 12-byte entry with dedicated Regular, Bold, and Italic slots */
typedef struct {
    uint32_t cp;
    uint16_t glyph_id;
    uint16_t bold_id;   /* low 14 bits: bold slot; bits 14-15: WIDE / COLOR */
    uint16_t italic_id; /* low 14 bits: italic slot */
    uint16_t pad;
} catlas_entry_t;

typedef struct {
    void                    *map_ptr;
    size_t                   map_size;
    bool                     is_mmap;
    catlas_header_t          hdr;
    const catlas_entry_t    *entries_v2;
    const catlas_entry_v1_t *entries_v1;
    const uint8_t           *pixels;
    uint16_t                 ascii_reg[256];
    uint16_t                 ascii_bold[256];
    uint16_t                 ascii_italic[256];
    uint16_t                 fallback_id;
    char                     path[512];
} catlas_t;

bool     atlas_load(catlas_t *a, const char *path);
void     atlas_load_builtin(catlas_t *a);
void     atlas_free(catlas_t *a);
uint16_t atlas_lookup(const catlas_t *a, uint32_t cp, bool bold, bool italic,
                      bool *out_color, bool *out_wide);
bool     atlas_is_wide(const catlas_t *a, uint32_t cp);

/* ============================================================================
 * Runtime Options & Config (conf.c)
 * ============================================================================ */

typedef enum {
    FX_OFF    = 0,
    FX_SUBTLE = 1,
    FX_FULL   = 2,
    FX_CRT    = 3
} fx_mode_t;

typedef struct {
    int       cols;
    int       rows;
    float     opacity;
    float     parallax;
    float     bg_dim;
    float     font_gamma;
    float     font_boost;
    fx_mode_t fx_mode;
    bool      particles;
    bool      bg_pause_unfocused;
    bool      cursor_blink;
    uint32_t  bg_idle_ms;       /* Pause BG animation after N ms idle (0 = never) */
    bool      standalone;
    bool      title_locked;     /* true when --title / config title= was set explicitly */
    char      atlas_path[512];
    char      bg_spec[512];     /* "", "shader:nebula|grid|matrix|aurora", file.gif, file.glsl */
    char      icon_spec[64];    /* "", "logo", or an emoji e.g. "🚀" / "🐳" */
    char      title[256];
    char      cwd[512];
    char     *exec_argv[32];
    char      exec_buf[1024];   /* backing storage for IPC-received exec_argv */
    int       exec_argc;
} win_opts_t;

void opts_init_defaults(win_opts_t *o);
void conf_load_user_file(win_opts_t *o);

/* ============================================================================
 * Shared Ref-Counted Background Asset Cache (bg.c) — GIF LZW + GLSL Shaders
 * ============================================================================ */

typedef enum {
    BG_KIND_NONE       = 0,
    BG_KIND_SHADER     = 1,
    BG_KIND_GIF        = 2, /* Compact GIF cached in GL_TEXTURE_2D_ARRAY (0% CPU) */
    BG_KIND_GIF_STREAM = 3  /* Long/HD GIF streamed into 1 GL_TEXTURE_2D (tiny VRAM, unlimited frames!) */
} bg_kind_t;

#define BG_MAX_CACHE      16
#define BG_MAX_GIF_FRAMES 512

typedef struct {
    int u_res;
    int u_time;
    int u_opacity;
    int u_bg_dim;
    int u_parallax;
    int u_bg_base;
    int u_accent;
} bg_shader_locs_t;

typedef struct {
    int u_gif;
    int u_layer;
    int u_res;
    int u_img_size;
    int u_opacity;
    int u_bg_dim;
    int u_parallax;
    int u_bg_base;
} bg_gif_locs_t;

typedef struct {
    bool             in_use;
    int              refcount;
    bg_kind_t        kind;
    char             spec[512];

    /* For BG_KIND_SHADER */
    unsigned int     prog;
    int              shader_preset; /* 0=custom, 1=nebula, 2=grid, 3=matrix, 4=aurora */
    bg_shader_locs_t locs;

    /* For BG_KIND_GIF (shared GL_TEXTURE_2D_ARRAY in VRAM!) */
    unsigned int tex_array;
    int          img_w;
    int          img_h;
    int          frame_count;
    uint16_t     delays_ms[BG_MAX_GIF_FRAMES];
    uint32_t     total_ms;

    /* For BG_KIND_GIF_STREAM (1 single GL_TEXTURE_2D + compressed GIF bytes in RAM) */
    unsigned int tex_2d;
    uint8_t     *gif_raw;
    size_t       gif_raw_len;
    size_t       gif_frames_start;
    uint8_t      gct[256 * 3];
    uint8_t     *canvas;
    uint8_t     *prev_canvas;
    uint8_t     *stream_sub_buf;
    size_t       stream_sub_cap;
    uint8_t     *stream_idx_buf;
    size_t       stream_idx_cap;
    size_t       stream_pos;
    int          stream_cur_frame;
    int          stream_disposal;
    int          stream_prev_x, stream_prev_y, stream_prev_w, stream_prev_h;
    uint64_t     stream_next_ms;
} bg_asset_t;

typedef struct {
    bg_asset_t    items[BG_MAX_CACHE];
    unsigned int  prog_gif;
    unsigned int  prog_gif_2d;
    bg_gif_locs_t locs_gif;
    bg_gif_locs_t locs_gif_2d;
} bg_cache_t;

void        bg_cache_init(bg_cache_t *c);
void        bg_cache_destroy(bg_cache_t *c);
bg_asset_t *bg_cache_acquire(bg_cache_t *c, const char *spec);
void        bg_cache_release(bg_cache_t *c, bg_asset_t *asset);
int         bg_asset_frame_at(const bg_asset_t *a, uint64_t elapsed_ms);
uint32_t    bg_asset_interval_ms(const bg_asset_t *a, bool focused);
uint32_t    bg_asset_ms_until_next(const bg_asset_t *a, uint64_t now_ms, uint64_t elapsed_ms);
void        bg_asset_sync_stream(bg_asset_t *a, uint64_t now_ms);
const char *bg_next_builtin_spec(const char *cur_spec);

/* ============================================================================
 * GPU Typing Particles (per-window, rendered in Pass 3 HUD batch)
 * ============================================================================ */

#define FX_MAX_PARTS 96

typedef struct {
    bool     active;
    float    x, y;
    float    vx, vy;
    float    grav;
    float    size;
    uint32_t col;
    int      life_ms;
    int      max_life_ms;
} fx_part_t;

typedef struct {
    fx_part_t parts[FX_MAX_PARTS];
    uint64_t  last_ms;
    uint32_t  rng;
    bool      any_active;
} fx_parts_t;

void fx_parts_init(fx_parts_t *fp);
void fx_parts_spawn_key(fx_parts_t *fp, float px, float py, uint32_t col, int count);
void fx_parts_spawn_enter(fx_parts_t *fp, float px, float py);
void fx_parts_update(fx_parts_t *fp, uint64_t now_ms);

/* ============================================================================
 * PTY (pty.c)
 * ============================================================================ */

typedef struct {
    int master_fd;
    int child_pid;
} pty_t;

int  pty_spawn(pty_t *p, const win_opts_t *opts, int cols, int rows, int cell_w, int cell_h);
void pty_resize(pty_t *p, int cols, int rows, int cell_w, int cell_h);
int  pty_write(pty_t *p, const void *buf, size_t len);
int  pty_read(pty_t *p, void *buf, size_t len);
bool pty_child_alive(pty_t *p);
void pty_close(pty_t *p);

/* ============================================================================
 * Terminal Emulator Core (vt.c)
 * ============================================================================ */

/* Cell attributes (uint16_t attr) */
#define ATTR_BOLD         (1u << 0)
#define ATTR_DIM          (1u << 1)
#define ATTR_ITALIC       (1u << 2)
#define ATTR_UNDERLINE    (1u << 3)
#define ATTR_DOUBLE_UNDER (1u << 4)
#define ATTR_UNDERCURL    (1u << 5)
#define ATTR_BLINK        (1u << 6)
#define ATTR_REVERSE      (1u << 7)
#define ATTR_HIDDEN       (1u << 8)
#define ATTR_STRIKE       (1u << 9)
#define ATTR_OVERLINE     (1u << 10)
#define ATTR_WIDE         (1u << 11)
#define ATTR_CONT         (1u << 12)
#define ATTR_DEFAULT_FG   (1u << 13)
#define ATTR_DEFAULT_BG   (1u << 14)

/* Packed GPU cell flags (upper 16 bits of RGBA32UI.r) */
#define GPU_GID_EMPTY         0xFFFFu
#define GPU_FLAG_UNDERLINE    (1u << 0)
#define GPU_FLAG_STRIKE       (1u << 1)
#define GPU_FLAG_COLOR_GLYPH  (1u << 2)
#define GPU_FLAG_CURSOR       (1u << 3)
#define GPU_FLAG_SELECTED     (1u << 4)
#define GPU_FLAG_DOUBLE_UNDER (1u << 5)
#define GPU_FLAG_UNDERCURL    (1u << 6)
#define GPU_FLAG_OVERLINE     (1u << 7)
#define GPU_FLAG_BLINK        (1u << 8)
#define GPU_FLAG_HIDDEN       (1u << 9)

typedef struct {
    uint32_t cp;
    uint32_t fg;
    uint32_t bg;
    uint64_t born_ms;
    uint16_t attr;
    int8_t   fg_ansi_idx; /* 0..7 for bold-is-bright, -1 otherwise */
} vt_cell_t;

typedef enum {
    SEL_NONE = 0,
    SEL_CHAR = 1,
    SEL_WORD = 2,
    SEL_LINE = 3,
    SEL_RECT = 4
} vt_sel_mode_t;

typedef struct vt vt_t;

typedef void (*vt_title_cb_t)(void *ud, const char *title);
typedef void (*vt_cwd_cb_t)(void *ud, const char *cwd);
typedef void (*vt_reply_cb_t)(void *ud, const uint8_t *data, size_t len);
typedef void (*vt_bell_cb_t)(void *ud);
typedef void (*vt_osc52_cb_t)(void *ud, const char *utf8, size_t len);

vt_t *vt_create(int cols, int rows, int scrollback_lines);
void  vt_destroy(vt_t *vt);
void  vt_set_atlas(vt_t *vt, const catlas_t *atlas);
void  vt_set_callbacks(vt_t *vt, vt_title_cb_t on_title, vt_cwd_cb_t on_cwd,
                       vt_reply_cb_t on_reply, vt_bell_cb_t on_bell,
                       vt_osc52_cb_t on_osc52, void *ud);
void  vt_resize(vt_t *vt, int cols, int rows);
void  vt_feed(vt_t *vt, const uint8_t *data, size_t len, uint64_t now_ms);
void  vt_reset(vt_t *vt);
void  vt_clear_scrollback(vt_t *vt);
void  vt_scroll_view(vt_t *vt, int delta_lines);
void  vt_scroll_reset(vt_t *vt);
bool  vt_is_dirty(const vt_t *vt);
bool  vt_dirty_rows(const vt_t *vt, int *out_y0, int *out_y1);
void  vt_clear_dirty(vt_t *vt);
bool  vt_is_sync_updating(const vt_t *vt, uint64_t now_ms);
bool  vt_has_active_anim(const vt_t *vt, uint64_t now_ms);
bool  vt_has_blink(const vt_t *vt);
bool  vt_is_alt_screen(const vt_t *vt);
bool  vt_app_cursor_mode(const vt_t *vt);
bool  vt_bracketed_paste(const vt_t *vt);
int   vt_kitty_kbd_flags(const vt_t *vt);
int   vt_modify_other_keys(const vt_t *vt);
int   vt_mouse_mode(const vt_t *vt);
bool  vt_mouse_sgr(const vt_t *vt);
int   vt_cursor_style(const vt_t *vt);       /* 0=block, 1=bar, 2=underline */
bool  vt_cursor_blink(const vt_t *vt);
int   vt_view_offset(const vt_t *vt);
int   vt_scrollback_count(const vt_t *vt);
void  vt_cursor_pos(const vt_t *vt, int *cx, int *cy);
bool  vt_cursor_visible(const vt_t *vt);
int   vt_cols(const vt_t *vt);
int   vt_rows(const vt_t *vt);

typedef struct {
    bool          active;
    bool          dragging;
    vt_sel_mode_t mode;
    int           x0, x1;       /* normalized column bounds [0..term_cols-1] */
    int           sy0, sy1;     /* screen-relative row bounds (may extend outside 0..rows-1) */
    int           lines;        /* total selected line count */
    int           chars;        /* exact UTF-8 character count matching clipboard copy */
    int           cols_span;    /* column width in SEL_RECT mode (x1 - x0 + 1) */
    int           term_cols;
    int           term_rows;
} vt_sel_info_t;

void  vt_sel_start(vt_t *vt, int col, int screen_y, vt_sel_mode_t mode);
void  vt_sel_update(vt_t *vt, int col, int screen_y);
void  vt_sel_set_mode(vt_t *vt, vt_sel_mode_t mode);
void  vt_sel_clear(vt_t *vt);
void  vt_sel_select_all(vt_t *vt);
bool  vt_sel_active(const vt_t *vt);
bool  vt_sel_info(vt_t *vt, bool dragging, vt_sel_info_t *out);
char *vt_sel_extract_utf8(const vt_t *vt, size_t *out_len);
bool  vt_extract_token_at(const vt_t *vt, int col, int screen_y,
                          char *out_buf, size_t out_sz, bool *out_is_url);

void  vt_search_set(vt_t *vt, const char *query);
void  vt_search_clear(vt_t *vt);
bool  vt_search_step(vt_t *vt, int delta);
void  vt_search_stats(const vt_t *vt, int *out_cur_idx, int *out_total);
bool  vt_dump_scrollback(const vt_t *vt, const char *path);

void  vt_pack_gpu_cells_rows(const vt_t *vt, const catlas_t *atlas, uint32_t *out_rgba32ui,
                             int y0, int y1, uint64_t now_ms, fx_mode_t fx_mode);

/* ============================================================================
 * GPU HUD Draw Batcher + Context Menu + Search Bar + Toasts (hud.c)
 * ============================================================================ */

#define HUD_MAX_VERTICES   16384
#define HUD_MENU_MAX_ITEMS 16

typedef struct {
    float x, y;
    float u, v;
    float r, g, b, a;
    float mode;       /* 0 = solid, 1 = tinted mono glyph, 2 = color emoji glyph */
} hud_vert_t;

typedef struct {
    hud_vert_t *verts;
    int         count;
    int         cap;
} hud_batch_t;

typedef enum {
    ACT_NONE = 0,
    ACT_OPEN_URL,
    ACT_COPY_TOKEN,
    ACT_COPY,
    ACT_PASTE,
    ACT_FIND,
    ACT_SELECT_ALL,
    ACT_SCROLL_BOTTOM,
    ACT_CLEAR,
    ACT_NEW_WINDOW,
    ACT_NEXT_BG,
    ACT_DIM_MORE,
    ACT_DIM_LESS,
    ACT_CYCLE_FX,
    ACT_TOGGLE_PARTICLES,
    ACT_ZOOM_IN,
    ACT_ZOOM_OUT,
    ACT_RESET,
    ACT_SAVE_LOG
} menu_action_t;

typedef struct {
    char          label[48];
    char          hint[16];
    menu_action_t action;
    char          mnemonic;
    int           mnemonic_idx;
    bool          enabled;
    bool          sep_before;
} hud_menu_item_t;

typedef struct {
    bool            open;
    int             x, y, w, h;
    int             hover_idx;
    int             count;
    hud_menu_item_t items[HUD_MENU_MAX_ITEMS];
    char            ctx_token[512];
    bool            ctx_is_url;
} hud_menu_t;

typedef struct {
    bool active;
    char query[128];
    int  len;
} hud_search_t;

typedef struct {
    char     msg[96];
    uint64_t until_ms;
    uint32_t col;
} hud_toast_t;

void hud_menu_open(hud_menu_t *m, int px, int py, int fb_w, int fb_h,
                   const catlas_t *atlas, bool has_sel, bool scrolled_up,
                   const char *token, bool is_url);
void hud_menu_close(hud_menu_t *m);
bool hud_menu_hit_test(hud_menu_t *m, int px, int py, int cell_h, int *out_idx);
menu_action_t hud_menu_key(hud_menu_t *m, uint32_t keysym_ascii, bool up, bool down, bool enter, bool esc);

void hud_toast_push(hud_toast_t *t, const char *msg, uint32_t col, uint64_t now_ms);

void hud_build_overlay(hud_batch_t *b, const catlas_t *atlas,
                       int fb_w, int fb_h, int pad_x, int pad_y,
                       int rows, int view_offset, int sb_count, float scroll_vis,
                       float bell_alpha,
                       const fx_parts_t *parts,
                       const vt_sel_info_t *sel,
                       const hud_menu_t *menu, const hud_search_t *search,
                       int search_cur, int search_tot,
                       const hud_toast_t *toast, uint64_t now_ms);

/* ============================================================================
 * GPU Renderer (gpu.c)
 * ============================================================================ */

unsigned int gpu_compile_program(const char *vs_src, const char *fs_src);
const char  *gpu_fullscreen_vs(void);

#define GPU_MAX_ATLAS_SLOTS 5

typedef struct {
    catlas_t     atlas;
    unsigned int tex;
    int          px_size;
    bool         loaded;
} gpu_atlas_slot_t;

typedef struct {
    int u_opacity, u_fx_mode, u_bg_base, u_accent;
} gpu_bg_locs_t;

typedef struct {
    int u_cells, u_atlas, u_res, u_pad, u_grid, u_cell, u_inv_cell;
    int u_atlas_cols, u_inv_atlas_cols, u_atlas_rgba, u_fx_mode, u_cursor_style;
    int u_cursor_cell, u_cursor_bg, u_cursor_fg;
    int u_font_gamma, u_inv_gamma, u_font_boost, u_time, u_accent;
} gpu_grid_locs_t;

typedef struct {
    int u_res, u_atlas, u_atlas_rgba, u_font_gamma, u_font_boost;
} gpu_hud_locs_t;

typedef struct {
    unsigned int     prog_bg;
    unsigned int     prog_grid;
    unsigned int     prog_hud;
    gpu_bg_locs_t    locs_bg;
    gpu_grid_locs_t  locs_grid;
    gpu_hud_locs_t   locs_hud;
    unsigned int     vao_empty;
    unsigned int     vao_hud;
    unsigned int     vbo_hud;
    gpu_atlas_slot_t atlases[GPU_MAX_ATLAS_SLOTS];
    int              default_atlas_idx;
    hud_batch_t      hud_batch;
    bg_cache_t       bg_cache;
} gpu_shared_t;

typedef struct {
    unsigned int      tex_cells;
    int               tex_cols;
    int               tex_rows;
    int               last_atlas_idx;
    fx_mode_t         last_fx_mode;
    bool              had_cell_fx;
    uint32_t         *cell_staging;
    size_t            staging_cap;

    /* Cached low-res FBO for smooth procedural shaders (nebula/aurora) */
    unsigned int      bg_fbo;
    unsigned int      bg_tex;
    int               bg_fbo_w;
    int               bg_fbo_h;
    const bg_asset_t *bg_cache_asset;
    uint64_t          bg_cache_ms;
    float             bg_cache_dim;
    float             bg_cache_opacity;
    float             bg_cache_px;
    float             bg_cache_py;
} gpu_win_t;

bool gpu_shared_init(gpu_shared_t *g, const char *initial_atlas_path);
int  gpu_shared_load_size(gpu_shared_t *g, int px_size);
void gpu_shared_destroy(gpu_shared_t *g);

bool gpu_win_init(gpu_win_t *gw);
void gpu_win_destroy(gpu_win_t *gw);

typedef struct {
    int                 fb_w;
    int                 fb_h;
    int                 pad_x;
    int                 pad_y;
    int                 atlas_idx;
    float               time_sec;
    float               opacity;
    float               bg_dim;
    float               font_gamma;
    float               font_boost;
    float               parallax_x;
    float               parallax_y;
    float               scroll_frac;
    float               scroll_vis;
    float               bell_alpha;
    int                 view_offset;
    int                 sb_count;
    int                 cursor_style;
    fx_mode_t           fx_mode;
    bool                focused;
    bool                cursor_blink_on;
    bg_asset_t         *bg_asset;
    uint64_t            elapsed_ms;
    uint64_t            bg_time_ms;
    const fx_parts_t    *parts;
    const vt_sel_info_t *sel;
    const hud_menu_t    *menu;
    const hud_search_t  *search;
    int                 search_cur;
    int                 search_tot;
    const hud_toast_t  *toast;
} render_params_t;

void gpu_render_frame(gpu_shared_t *gs, gpu_win_t *gw, const vt_t *vt,
                      const render_params_t *rp, uint64_t now_ms);

/* ============================================================================
 * IPC Auto-Daemon Unix Socket (ipc.c)
 * ============================================================================ */

void ipc_socket_path(char *out, size_t sz);
bool ipc_try_send_spawn(const win_opts_t *opts); /* returns true if sent to running daemon */
int  ipc_server_listen(void);                    /* returns listen_fd or -1 */
bool ipc_server_accept_opts(int listen_fd, win_opts_t *out_opts);
void ipc_server_close(int listen_fd);

/* ============================================================================
 * X11 + EGL Multi-Window Manager (x11_egl.c)
 * ============================================================================ */

typedef struct win_state win_state_t;
typedef struct app_state app_state_t;

app_state_t *x11_app_create(const char *atlas_path, int ipc_listen_fd);
void         x11_app_destroy(app_state_t *app);
win_state_t *x11_win_open(app_state_t *app, const win_opts_t *opts);
void         x11_win_close(app_state_t *app, win_state_t *w);
int          x11_app_run(app_state_t *app);

uint64_t     club_now_ms(void);

#endif /* CLUB_XTERM_H */
