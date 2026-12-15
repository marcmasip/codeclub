#include "xterm.h"

#include <GLES3/gl3.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ============================================================================
 * GLES 3.0 Shaders — 3-Pass F1 Pipeline + Perceptual Font Smoothing
 * ============================================================================ */

static const char *VS_FULLSCREEN =
    "#version 300 es\n"
    "out vec2 v_uv;\n"
    "void main() {\n"
    "    vec2 p = vec2((gl_VertexID == 1) ? 3.0 : -1.0,\n"
    "                  (gl_VertexID == 2) ? 3.0 : -1.0);\n"
    "    v_uv = p * 0.5 + 0.5;\n"
    "    gl_Position = vec4(p, 0.0, 1.0);\n"
    "}\n";

/* Pass 1 fallback: Clean minimal dark backdrop */
static const char *FS_BG_SOLID =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform float u_opacity;\n"
    "uniform int   u_fx_mode;\n"
    "uniform vec3  u_bg_base;\n"
    "uniform vec3  u_accent;\n"
    "void main() {\n"
    "    vec3 col = u_bg_base;\n"
    "    if (u_fx_mode > 0) {\n"
    "        vec2 d = v_uv - 0.5;\n"
    "        col *= 1.0 - dot(d, d) * 0.25;\n"
    "    }\n"
    "    o_col = vec4(col * u_opacity, u_opacity);\n"
    "}\n";

/* Pass 2: Single-Draw-Call Cell-Grid Shader with sRGB-aware Font Stem Darkening */
static const char *FS_GRID =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp usampler2D;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform usampler2D u_cells;\n"
    "uniform sampler2D u_atlas;\n"
    "uniform ivec2 u_res,u_pad,u_grid,u_cell,u_cursor_cell;\n"
    "uniform vec2 u_inv_cell;\n"
    "uniform int u_atlas_cols,u_atlas_rgba,u_fx_mode,u_cursor_style;\n"
    "uniform float u_inv_atlas_cols,u_font_gamma,u_inv_gamma,u_font_boost,u_time;\n"
    "uniform vec3 u_accent,u_cursor_bg,u_cursor_fg;\n"
    "vec4 unpack_rgba(uint v){\n"
    " return vec4(float((v>>16u)&255u),float((v>>8u)&255u),float(v&255u),float((v>>24u)&255u))*(1.0/255.0);\n"
    "}\n"
    "void main(){\n"
    " ivec2 px=ivec2(int(gl_FragCoord.x),u_res.y-1-int(gl_FragCoord.y));\n"
    " ivec2 rel=px-u_pad;\n"
    " if(rel.x<0||rel.y<0)discard;\n"
    " ivec2 cell=ivec2((vec2(rel)+0.5)*u_inv_cell);\n"
    " if(cell.x>=u_grid.x||cell.y>=u_grid.y)discard;\n"
    " uvec4 data=texelFetch(u_cells,cell,0);\n"
    " bool is_cursor=(cell.x==u_cursor_cell.x&&cell.y==u_cursor_cell.y);\n"
    " if(data.r==0xFFFFu&&data.b<0x01000000u&&data.a==0u&&!is_cursor)discard;\n"
    " ivec2 local=rel-cell*u_cell;\n"
    " int gid=int(data.r&0xFFFFu);\n"
    " uint flags=data.r>>16u;\n"
    " vec4 fg=unpack_rgba(data.g);\n"
    " vec4 bg=unpack_rgba(data.b);\n"
    " if(is_cursor&&u_cursor_style==0){\n"
    "  bg=vec4(u_cursor_bg,1.0);\n"
    "  fg=vec4(u_cursor_fg,1.0);\n"
    " }else if(u_fx_mode>0&&data.a>0u){\n"
    "  float fx_k=float(data.a&0xFFFFu)*(1.0/65535.0);\n"
    "  fg.rgb=mix(fg.rgb,vec3(0.84,0.98,1.0),fx_k*0.50);\n"
    "  bg.rgb=mix(bg.rgb,u_accent,fx_k*0.14);\n"
    "  bg.a=max(bg.a,fx_k*0.14);\n"
    " }\n"
    " bool is_color=(flags&4u)!=0u;\n"
    " bool is_hidden=(flags&512u)!=0u;\n"
    " vec4 tex=vec4(0.0);\n"
    " if(gid!=0xFFFF&&!is_hidden){\n"
    "  int sy=int((float(gid)+0.5)*u_inv_atlas_cols);\n"
    "  ivec2 slot=ivec2(gid-sy*u_atlas_cols,sy);\n"
    "  tex=texelFetch(u_atlas,slot*u_cell+local,0);\n"
    " }\n"
    " bool is_blink=(flags&256u)!=0u;\n"
    " vec4 out_c=bg;\n"
    " if(is_color&&!is_hidden){\n"
    "  float ta=tex.a;\n"
    "  if(is_blink)ta*=0.25+0.75*(0.5+0.5*sin(u_time*4.5));\n"
    "  if(bg.a>0.01){out_c.rgb=mix(bg.rgb,tex.rgb,ta);out_c.a=max(bg.a,ta);}\n"
    "  else{out_c.rgb=tex.rgb;out_c.a=ta;}\n"
    " }else{\n"
    "  float cov=(gid==0xFFFF||is_hidden)?0.0:((u_atlas_rgba!=0)?tex.a:tex.r);\n"
    "  if(is_blink)cov*=0.25+0.75*(0.5+0.5*sin(u_time*4.5));\n"
    "  if((flags&227u)!=0u){\n"
    "   if((flags&1u)!=0u&&local.y==u_cell.y-2)cov=max(cov,1.0);\n"
    "   if((flags&32u)!=0u&&(local.y==u_cell.y-1||local.y==u_cell.y-3))cov=max(cov,1.0);\n"
    "   if((flags&64u)!=0u){\n"
    "    float wave=float(u_cell.y-2)+sin(float(px.x)*0.95)*1.15;\n"
    "    float d=abs(float(local.y)-wave);\n"
    "    if(d<1.1)cov=max(cov,1.0-d*0.75);\n"
    "   }\n"
    "   if((flags&128u)!=0u&&local.y==0)cov=max(cov,1.0);\n"
    "   if((flags&2u)!=0u&&local.y==u_cell.y/2)cov=max(cov,1.0);\n"
    "  }\n"
    "  float c_adj=clamp(cov*u_font_boost,0.0,1.0);\n"
    "  if(bg.a>0.01){\n"
    "   if(c_adj<=0.001){out_c=bg;}\n"
    "   else if(c_adj>=0.999){out_c=vec4(fg.rgb,1.0);}\n"
    "   else{\n"
    "    vec3 bg_lin=pow(max(bg.rgb,0.0),vec3(u_font_gamma));\n"
    "    vec3 fg_lin=pow(max(fg.rgb,0.0),vec3(u_font_gamma));\n"
    "    out_c.rgb=pow(mix(bg_lin,fg_lin,c_adj),vec3(u_inv_gamma));\n"
    "    out_c.a=max(bg.a,c_adj);\n"
    "   }\n"
    "  }else{\n"
    "   if(c_adj>0.001&&c_adj<0.999){\n"
    "    float fg_lum=dot(fg.rgb,vec3(0.299,0.587,0.114));\n"
    "    float bg_lum=dot(bg.rgb,vec3(0.299,0.587,0.114));\n"
    "    float inv_g=(fg_lum>=bg_lum)?u_inv_gamma:u_font_gamma;\n"
    "    c_adj=pow(c_adj,inv_g);\n"
    "   }\n"
    "   out_c.rgb=fg.rgb;\n"
    "   out_c.a=c_adj;\n"
    "  }\n"
    " }\n"
    " if(is_cursor){\n"
    "  if(u_cursor_style==1&&local.x<2)out_c=vec4(u_accent,1.0);\n"
    "  else if(u_cursor_style==2&&local.y>=u_cell.y-2)out_c=vec4(u_accent,1.0);\n"
    " }\n"
    " if(u_fx_mode==3&&(px.y&1)==1)out_c.rgb*=0.85;\n"
    " if(out_c.a<=0.001)discard;\n"
    " o_col=vec4(out_c.rgb*out_c.a,out_c.a);\n"
    "}\n";

/* Pass 3: Batched HUD / Context Menu / Search Bar / Particles */
static const char *VS_HUD =
    "#version 300 es\n"
    "layout(location = 0) in vec2 a_pos;\n"
    "layout(location = 1) in vec2 a_uv;\n"
    "layout(location = 2) in vec4 a_col;\n"
    "layout(location = 3) in float a_mode;\n"
    "uniform vec2 u_res;\n"
    "out vec2 v_uv;\n"
    "out vec4 v_col;\n"
    "out float v_mode;\n"
    "void main() {\n"
    "    vec2 ndc = vec2((a_pos.x / u_res.x) * 2.0 - 1.0,\n"
    "                    1.0 - (a_pos.y / u_res.y) * 2.0);\n"
    "    gl_Position = vec4(ndc, 0.0, 1.0);\n"
    "    v_uv   = a_uv;\n"
    "    v_col  = a_col;\n"
    "    v_mode = a_mode;\n"
    "}\n";

static const char *FS_HUD =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "in vec4 v_col;\n"
    "in float v_mode;\n"
    "out vec4 o_col;\n"
    "uniform sampler2D u_atlas;\n"
    "uniform int u_atlas_rgba;\n"
    "uniform float u_font_gamma;\n"
    "uniform float u_font_boost;\n"
    "void main() {\n"
    "    if (v_mode < 0.5) {\n"
    "        o_col = vec4(v_col.rgb * v_col.a, v_col.a);\n"
    "        return;\n"
    "    }\n"
    "    vec4 tex = texelFetch(u_atlas, ivec2(floor(v_uv)), 0);\n"
    "    if (v_mode > 1.5) {\n"
    "        float a = tex.a * v_col.a;\n"
    "        if (a <= 0.001) discard;\n"
    "        o_col = vec4(tex.rgb * a, a);\n"
    "    } else {\n"
    "        float cov = (u_atlas_rgba != 0) ? tex.a : tex.r;\n"
    "        if (cov > 0.001) cov = pow(clamp(cov * u_font_boost, 0.0, 1.0), 1.0 / max(u_font_gamma, 0.5));\n"
    "        float a = cov * v_col.a;\n"
    "        if (a <= 0.001) discard;\n"
    "        o_col = vec4(v_col.rgb * a, a);\n"
    "    }\n"
    "}\n";

const char *gpu_fullscreen_vs(void) {
    return VS_FULLSCREEN;
}

static GLuint compile_shader(GLenum type, const char *src) {
    GLuint s = glCreateShader(type);
    glShaderSource(s, 1, &src, NULL);
    glCompileShader(s);
    GLint ok = 0;
    glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetShaderInfoLog(s, sizeof(log), NULL, log);
        fprintf(stderr, "club-xterm shader compile error:\n%s\n", log);
        glDeleteShader(s);
        return 0;
    }
    return s;
}

unsigned int gpu_compile_program(const char *vs_src, const char *fs_src) {
    GLuint vs = compile_shader(GL_VERTEX_SHADER, vs_src);
    GLuint fs = compile_shader(GL_FRAGMENT_SHADER, fs_src);
    if (!vs || !fs) {
        if (vs) glDeleteShader(vs);
        if (fs) glDeleteShader(fs);
        return 0;
    }
    GLuint p = glCreateProgram();
    glAttachShader(p, vs);
    glAttachShader(p, fs);
    glLinkProgram(p);
    glDeleteShader(vs);
    glDeleteShader(fs);
    GLint ok = 0;
    glGetProgramiv(p, GL_LINK_STATUS, &ok);
    if (!ok) {
        char log[1024];
        glGetProgramInfoLog(p, sizeof(log), NULL, log);
        fprintf(stderr, "club-xterm shader link error:\n%s\n", log);
        glDeleteProgram(p);
        return 0;
    }
    return p;
}

static void upload_atlas_slot(gpu_atlas_slot_t *s) {
    if (!s || !s->atlas.pixels) return;
    bool is_rgba = (s->atlas.hdr.flags & CATLAS_FLAG_RGBA) != 0;
    if (!s->tex) glGenTextures(1, &s->tex);
    glBindTexture(GL_TEXTURE_2D, s->tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    if (is_rgba) {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, s->atlas.hdr.atlas_w, s->atlas.hdr.atlas_h, 0,
                     GL_RGBA, GL_UNSIGNED_BYTE, s->atlas.pixels);
    } else {
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, s->atlas.hdr.atlas_w, s->atlas.hdr.atlas_h, 0,
                     GL_RED, GL_UNSIGNED_BYTE, s->atlas.pixels);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    s->loaded = true;
}

static bool try_load_atlas_for_size(catlas_t *out, int px_size) {
    char p[512];
    snprintf(p, sizeof(p), "assets/hack%d.catlas", px_size);
    if (atlas_load(out, p)) return true;

    const char *home = getenv("HOME");
    if (home && home[0]) {
        snprintf(p, sizeof(p), "%s/.config/club-xterm/hack%d.catlas", home, px_size);
        if (atlas_load(out, p)) return true;
    }
    snprintf(p, sizeof(p), "/usr/share/club-xterm/hack%d.catlas", px_size);
    if (atlas_load(out, p)) return true;
    return false;
}

int gpu_shared_load_size(gpu_shared_t *g, int px_size) {
    if (!g) return -1;
    for (int i = 0; i < GPU_MAX_ATLAS_SLOTS; i++) {
        if (g->atlases[i].loaded && g->atlases[i].px_size == px_size) return i;
    }
    int free_idx = -1;
    for (int i = 0; i < GPU_MAX_ATLAS_SLOTS; i++) {
        if (!g->atlases[i].loaded) { free_idx = i; break; }
    }
    if (free_idx < 0) return -1;
    if (!try_load_atlas_for_size(&g->atlases[free_idx].atlas, px_size)) return -1;
    g->atlases[free_idx].px_size = px_size;
    upload_atlas_slot(&g->atlases[free_idx]);
    return free_idx;
}

bool gpu_shared_init(gpu_shared_t *g, const char *initial_atlas_path) {
    memset(g, 0, sizeof(*g));
    g->prog_bg   = gpu_compile_program(VS_FULLSCREEN, FS_BG_SOLID);
    g->prog_grid = gpu_compile_program(VS_FULLSCREEN, FS_GRID);
    g->prog_hud  = gpu_compile_program(VS_HUD, FS_HUD);
    if (!g->prog_bg || !g->prog_grid || !g->prog_hud) return false;

    g->locs_bg.u_opacity = glGetUniformLocation(g->prog_bg, "u_opacity");
    g->locs_bg.u_fx_mode = glGetUniformLocation(g->prog_bg, "u_fx_mode");
    g->locs_bg.u_bg_base = glGetUniformLocation(g->prog_bg, "u_bg_base");
    g->locs_bg.u_accent  = glGetUniformLocation(g->prog_bg, "u_accent");

    g->locs_grid.u_cells          = glGetUniformLocation(g->prog_grid, "u_cells");
    g->locs_grid.u_atlas          = glGetUniformLocation(g->prog_grid, "u_atlas");
    g->locs_grid.u_res            = glGetUniformLocation(g->prog_grid, "u_res");
    g->locs_grid.u_pad            = glGetUniformLocation(g->prog_grid, "u_pad");
    g->locs_grid.u_grid           = glGetUniformLocation(g->prog_grid, "u_grid");
    g->locs_grid.u_cell           = glGetUniformLocation(g->prog_grid, "u_cell");
    g->locs_grid.u_inv_cell       = glGetUniformLocation(g->prog_grid, "u_inv_cell");
    g->locs_grid.u_atlas_cols     = glGetUniformLocation(g->prog_grid, "u_atlas_cols");
    g->locs_grid.u_inv_atlas_cols = glGetUniformLocation(g->prog_grid, "u_inv_atlas_cols");
    g->locs_grid.u_atlas_rgba     = glGetUniformLocation(g->prog_grid, "u_atlas_rgba");
    g->locs_grid.u_fx_mode        = glGetUniformLocation(g->prog_grid, "u_fx_mode");
    g->locs_grid.u_cursor_style   = glGetUniformLocation(g->prog_grid, "u_cursor_style");
    g->locs_grid.u_cursor_cell    = glGetUniformLocation(g->prog_grid, "u_cursor_cell");
    g->locs_grid.u_cursor_bg      = glGetUniformLocation(g->prog_grid, "u_cursor_bg");
    g->locs_grid.u_cursor_fg      = glGetUniformLocation(g->prog_grid, "u_cursor_fg");
    g->locs_grid.u_font_gamma     = glGetUniformLocation(g->prog_grid, "u_font_gamma");
    g->locs_grid.u_inv_gamma      = glGetUniformLocation(g->prog_grid, "u_inv_gamma");
    g->locs_grid.u_font_boost     = glGetUniformLocation(g->prog_grid, "u_font_boost");
    g->locs_grid.u_time           = glGetUniformLocation(g->prog_grid, "u_time");
    g->locs_grid.u_accent         = glGetUniformLocation(g->prog_grid, "u_accent");

    g->locs_hud.u_res        = glGetUniformLocation(g->prog_hud, "u_res");
    g->locs_hud.u_atlas      = glGetUniformLocation(g->prog_hud, "u_atlas");
    g->locs_hud.u_atlas_rgba = glGetUniformLocation(g->prog_hud, "u_atlas_rgba");
    g->locs_hud.u_font_gamma = glGetUniformLocation(g->prog_hud, "u_font_gamma");
    g->locs_hud.u_font_boost = glGetUniformLocation(g->prog_hud, "u_font_boost");

    /* Upload compile-time constant uniforms once instead of every frame */
    float bg_r  = ((CFG_COL_BG        >> 16) & 0xFFu) / 255.0f;
    float bg_g  = ((CFG_COL_BG        >>  8) & 0xFFu) / 255.0f;
    float bg_b  = ( CFG_COL_BG               & 0xFFu) / 255.0f;
    float ac_r  = ((CFG_COL_ACCENT    >> 16) & 0xFFu) / 255.0f;
    float ac_g  = ((CFG_COL_ACCENT    >>  8) & 0xFFu) / 255.0f;
    float ac_b  = ( CFG_COL_ACCENT           & 0xFFu) / 255.0f;
    float cbg_r = ((CFG_COL_CURSOR    >> 16) & 0xFFu) / 255.0f;
    float cbg_g = ((CFG_COL_CURSOR    >>  8) & 0xFFu) / 255.0f;
    float cbg_b = ( CFG_COL_CURSOR           & 0xFFu) / 255.0f;
    float cfg_r = ((CFG_COL_CURSOR_FG >> 16) & 0xFFu) / 255.0f;
    float cfg_g = ((CFG_COL_CURSOR_FG >>  8) & 0xFFu) / 255.0f;
    float cfg_b = ( CFG_COL_CURSOR_FG        & 0xFFu) / 255.0f;

    glUseProgram(g->prog_bg);
    glUniform3f(g->locs_bg.u_bg_base, bg_r, bg_g, bg_b);
    glUniform3f(g->locs_bg.u_accent,  ac_r, ac_g, ac_b);

    glUseProgram(g->prog_grid);
    glUniform1i(g->locs_grid.u_cells, 0);
    glUniform1i(g->locs_grid.u_atlas, 1);
    glUniform3f(g->locs_grid.u_cursor_bg, cbg_r, cbg_g, cbg_b);
    glUniform3f(g->locs_grid.u_cursor_fg, cfg_r, cfg_g, cfg_b);
    glUniform3f(g->locs_grid.u_accent,    ac_r,  ac_g,  ac_b);

    glUseProgram(g->prog_hud);
    glUniform1i(g->locs_hud.u_atlas, 1);
    glUseProgram(0);

    glGenVertexArrays(1, &g->vao_empty);

    glGenVertexArrays(1, &g->vao_hud);
    glGenBuffers(1, &g->vbo_hud);
    glBindVertexArray(g->vao_hud);
    glBindBuffer(GL_ARRAY_BUFFER, g->vbo_hud);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, sizeof(hud_vert_t), (void *)offsetof(hud_vert_t, x));
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(hud_vert_t), (void *)offsetof(hud_vert_t, u));
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(hud_vert_t), (void *)offsetof(hud_vert_t, r));
    glEnableVertexAttribArray(3);
    glVertexAttribPointer(3, 1, GL_FLOAT, GL_FALSE, sizeof(hud_vert_t), (void *)offsetof(hud_vert_t, mode));
    glBindVertexArray(0);

    g->hud_batch.verts = malloc(HUD_MAX_VERTICES * sizeof(hud_vert_t));
    g->hud_batch.cap   = g->hud_batch.verts ? HUD_MAX_VERTICES : 0;
    g->hud_batch.count = 0;

    /* Load default atlas into slot 0 */
    gpu_atlas_slot_t *s0 = &g->atlases[0];
    bool ok = false;
    if (initial_atlas_path && initial_atlas_path[0]) {
        ok = atlas_load(&s0->atlas, initial_atlas_path);
        s0->px_size = 0;
    }
    if (!ok) {
        ok = try_load_atlas_for_size(&s0->atlas, CFG_DEFAULT_FONT_SIZE);
        s0->px_size = CFG_DEFAULT_FONT_SIZE;
    }
    if (!ok) {
        const char *home = getenv("HOME");
        if (home && home[0]) {
            char p[512];
            snprintf(p, sizeof(p), "%s/.config/club-xterm/default.catlas", home);
            ok = atlas_load(&s0->atlas, p);
        }
    }
    if (!ok) {
        atlas_load_builtin(&s0->atlas);
        s0->px_size = 16;
    }
    upload_atlas_slot(s0);
    g->default_atlas_idx = 0;

    fprintf(stderr, "club-xterm: atlas=%s (%ux%u, %u glyphs, v%u, bold=%d, italic=%d)\n",
            s0->atlas.path, s0->atlas.hdr.cell_w, s0->atlas.hdr.cell_h,
            s0->atlas.hdr.glyph_count, s0->atlas.hdr.version,
            (s0->atlas.hdr.flags & CATLAS_FLAG_BOLD) ? 1 : 0,
            (s0->atlas.hdr.flags & CATLAS_FLAG_ITALIC) ? 1 : 0);

    bg_cache_init(&g->bg_cache);
    return true;
}

void gpu_shared_destroy(gpu_shared_t *g) {
    if (!g) return;
    bg_cache_destroy(&g->bg_cache);
    for (int i = 0; i < GPU_MAX_ATLAS_SLOTS; i++) {
        if (g->atlases[i].tex) glDeleteTextures(1, &g->atlases[i].tex);
        atlas_free(&g->atlases[i].atlas);
    }
    if (g->vbo_hud)   glDeleteBuffers(1, &g->vbo_hud);
    if (g->vao_hud)   glDeleteVertexArrays(1, &g->vao_hud);
    if (g->vao_empty) glDeleteVertexArrays(1, &g->vao_empty);
    if (g->prog_bg)   glDeleteProgram(g->prog_bg);
    if (g->prog_grid) glDeleteProgram(g->prog_grid);
    if (g->prog_hud)  glDeleteProgram(g->prog_hud);
    free(g->hud_batch.verts);
    memset(g, 0, sizeof(*g));
}

bool gpu_win_init(gpu_win_t *gw) {
    memset(gw, 0, sizeof(*gw));
    gw->last_atlas_idx = -1;
    glGenTextures(1, &gw->tex_cells);
    glBindTexture(GL_TEXTURE_2D, gw->tex_cells);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    return true;
}

static void gpu_win_free_bg_fbo(gpu_win_t *gw) {
    if (gw->bg_fbo) { glDeleteFramebuffers(1, &gw->bg_fbo); gw->bg_fbo = 0; }
    if (gw->bg_tex) { glDeleteTextures(1, &gw->bg_tex); gw->bg_tex = 0; }
    gw->bg_fbo_w = 0;
    gw->bg_fbo_h = 0;
    gw->bg_cache_asset = NULL;
}

void gpu_win_destroy(gpu_win_t *gw) {
    if (!gw) return;
    gpu_win_free_bg_fbo(gw);
    if (gw->tex_cells) glDeleteTextures(1, &gw->tex_cells);
    free(gw->cell_staging);
    memset(gw, 0, sizeof(*gw));
}

static bool gpu_ensure_bg_fbo(gpu_win_t *gw, int w, int h) {
    if (gw->bg_fbo && gw->bg_tex && gw->bg_fbo_w == w && gw->bg_fbo_h == h) return true;
    if (!gw->bg_fbo) glGenFramebuffers(1, &gw->bg_fbo);
    if (!gw->bg_tex) glGenTextures(1, &gw->bg_tex);
    glBindTexture(GL_TEXTURE_2D, gw->bg_tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, NULL);
    glBindFramebuffer(GL_FRAMEBUFFER, gw->bg_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, gw->bg_tex, 0);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    if (st != GL_FRAMEBUFFER_COMPLETE) {
        gpu_win_free_bg_fbo(gw);
        return false;
    }
    gw->bg_fbo_w = w;
    gw->bg_fbo_h = h;
    gw->bg_cache_asset = NULL;
    return true;
}

void gpu_render_frame(gpu_shared_t *gs, gpu_win_t *gw, const vt_t *vt,
                      const render_params_t *rp, uint64_t now_ms) {
    int aidx = (rp->atlas_idx >= 0 && rp->atlas_idx < GPU_MAX_ATLAS_SLOTS && gs->atlases[rp->atlas_idx].loaded)
               ? rp->atlas_idx : gs->default_atlas_idx;
    const gpu_atlas_slot_t *aslot = &gs->atlases[aidx];
    const catlas_t *atlas = &aslot->atlas;
    bool atlas_rgba = (atlas->hdr.flags & CATLAS_FLAG_RGBA) != 0;

    int cols = vt_cols(vt);
    int rows = vt_rows(vt);
    if (cols <= 0 || rows <= 0 || rp->fb_w <= 0 || rp->fb_h <= 0) return;

    bool show_cur = rp->focused ? rp->cursor_blink_on : true;
    bool cell_fx_active = (rp->fx_mode != FX_OFF && vt_has_active_anim(vt, now_ms));
    bool full_upload = (cols != gw->tex_cols || rows != gw->tex_rows ||
                        aidx != gw->last_atlas_idx ||
                        rp->fx_mode != gw->last_fx_mode ||
                        cell_fx_active || gw->had_cell_fx);

    int dy0 = 0, dy1 = -1;
    bool partial_upload = !full_upload && vt_dirty_rows(vt, &dy0, &dy1);
    if (full_upload) {
        dy0 = 0;
        dy1 = rows - 1;
    }

    if (full_upload || partial_upload) {
        size_t need = (size_t)cols * (size_t)rows * 4u;
        if (need > gw->staging_cap) {
            uint32_t *nb = realloc(gw->cell_staging, need * sizeof(uint32_t));
            if (!nb) return;
            gw->cell_staging = nb;
            gw->staging_cap  = need;
        }
        vt_pack_gpu_cells_rows(vt, atlas, gw->cell_staging, dy0, dy1, now_ms, rp->fx_mode);
    }

    float bg_r = ((CFG_COL_BG >> 16) & 0xFFu) / 255.0f;
    float bg_g = ((CFG_COL_BG >>  8) & 0xFFu) / 255.0f;
    float bg_b = ( CFG_COL_BG        & 0xFFu) / 255.0f;
    float ac_r = ((CFG_COL_ACCENT >> 16) & 0xFFu) / 255.0f;
    float ac_g = ((CFG_COL_ACCENT >>  8) & 0xFFu) / 255.0f;
    float ac_b = ( CFG_COL_ACCENT        & 0xFFu) / 255.0f;

    /* ── Pass 1: Background (Opaque write: GL_BLEND disabled!) ── */
    glViewport(0, 0, rp->fb_w, rp->fb_h);
    glDisable(GL_BLEND);

    int lowres_div = 0;
    if (rp->bg_asset && rp->bg_asset->kind == BG_KIND_SHADER && rp->bg_asset->prog) {
        if (rp->bg_asset->shader_preset == 1)      lowres_div = 3; /* nebula: 9x fewer shader px */
        else if (rp->bg_asset->shader_preset == 4) lowres_div = 4; /* aurora: 16x fewer shader px */
    }
    if (lowres_div == 0 && gw->bg_fbo) {
        gpu_win_free_bg_fbo(gw);
    }

    if (!rp->bg_asset && rp->fx_mode == FX_OFF) {
        /* Solid backdrop: pure hardware clear, ZERO shader & ZERO draw call! */
        glClearColor(bg_r * rp->opacity, bg_g * rp->opacity, bg_b * rp->opacity, rp->opacity);
        glClear(GL_COLOR_BUFFER_BIT);
    } else if (lowres_div > 0) {
        int bw = rp->fb_w / lowres_div;
        int bh = rp->fb_h / lowres_div;
        if (bw < 64) bw = rp->fb_w;
        if (bh < 64) bh = rp->fb_h;
        if (gpu_ensure_bg_fbo(gw, bw, bh)) {
            bool cache_hit = (gw->bg_cache_asset == rp->bg_asset &&
                              gw->bg_cache_ms == rp->bg_time_ms &&
                              gw->bg_cache_dim == rp->bg_dim &&
                              gw->bg_cache_opacity == rp->opacity &&
                              gw->bg_cache_px == rp->parallax_x &&
                              gw->bg_cache_py == rp->parallax_y);
            if (!cache_hit) {
                const bg_shader_locs_t *L = &rp->bg_asset->locs;
                glBindFramebuffer(GL_FRAMEBUFFER, gw->bg_fbo);
                glViewport(0, 0, bw, bh);
                glBindVertexArray(gs->vao_empty);
                glUseProgram(rp->bg_asset->prog);
                glUniform2f(L->u_res, (float)rp->fb_w, (float)rp->fb_h);
                glUniform1f(L->u_time, (float)rp->bg_time_ms * 0.001f);
                glUniform1f(L->u_opacity, rp->opacity);
                glUniform1f(L->u_bg_dim, rp->bg_dim);
                glUniform2f(L->u_parallax, rp->parallax_x, rp->parallax_y);
                glUniform3f(L->u_bg_base, bg_r, bg_g, bg_b);
                glUniform3f(L->u_accent, ac_r, ac_g, ac_b);
                glDrawArrays(GL_TRIANGLES, 0, 3);
                gw->bg_cache_asset   = rp->bg_asset;
                gw->bg_cache_ms      = rp->bg_time_ms;
                gw->bg_cache_dim     = rp->bg_dim;
                gw->bg_cache_opacity = rp->opacity;
                gw->bg_cache_px      = rp->parallax_x;
                gw->bg_cache_py      = rp->parallax_y;
                glViewport(0, 0, rp->fb_w, rp->fb_h);
            }
            glBindFramebuffer(GL_READ_FRAMEBUFFER, gw->bg_fbo);
            glBindFramebuffer(GL_DRAW_FRAMEBUFFER, 0);
            glBlitFramebuffer(0, 0, bw, bh, 0, 0, rp->fb_w, rp->fb_h,
                              GL_COLOR_BUFFER_BIT, GL_LINEAR);
            glBindFramebuffer(GL_FRAMEBUFFER, 0);
        } else {
            const bg_shader_locs_t *L = &rp->bg_asset->locs;
            glBindVertexArray(gs->vao_empty);
            glUseProgram(rp->bg_asset->prog);
            glUniform2f(L->u_res, (float)rp->fb_w, (float)rp->fb_h);
            glUniform1f(L->u_time, (float)rp->bg_time_ms * 0.001f);
            glUniform1f(L->u_opacity, rp->opacity);
            glUniform1f(L->u_bg_dim, rp->bg_dim);
            glUniform2f(L->u_parallax, rp->parallax_x, rp->parallax_y);
            glUniform3f(L->u_bg_base, bg_r, bg_g, bg_b);
            glUniform3f(L->u_accent, ac_r, ac_g, ac_b);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
    } else {
        glBindVertexArray(gs->vao_empty);
        if (rp->bg_asset && rp->bg_asset->kind == BG_KIND_GIF_STREAM && gs->bg_cache.prog_gif_2d) {
            const bg_gif_locs_t *L = &gs->bg_cache.locs_gif_2d;
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D, rp->bg_asset->tex_2d);
            glUseProgram(gs->bg_cache.prog_gif_2d);
            glUniform1i(L->u_gif, 2);
            glUniform2f(L->u_res, (float)rp->fb_w, (float)rp->fb_h);
            glUniform2f(L->u_img_size, (float)rp->bg_asset->img_w, (float)rp->bg_asset->img_h);
            glUniform1f(L->u_opacity, rp->opacity);
            glUniform1f(L->u_bg_dim, rp->bg_dim);
            glUniform2f(L->u_parallax, rp->parallax_x, rp->parallax_y);
            glUniform3f(L->u_bg_base, bg_r, bg_g, bg_b);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        } else if (rp->bg_asset && rp->bg_asset->kind == BG_KIND_GIF && gs->bg_cache.prog_gif) {
            const bg_gif_locs_t *L = &gs->bg_cache.locs_gif;
            int frame = bg_asset_frame_at(rp->bg_asset, rp->bg_time_ms);
            glActiveTexture(GL_TEXTURE2);
            glBindTexture(GL_TEXTURE_2D_ARRAY, rp->bg_asset->tex_array);
            glUseProgram(gs->bg_cache.prog_gif);
            glUniform1i(L->u_gif, 2);
            glUniform1f(L->u_layer, (float)frame);
            glUniform2f(L->u_res, (float)rp->fb_w, (float)rp->fb_h);
            glUniform2f(L->u_img_size, (float)rp->bg_asset->img_w, (float)rp->bg_asset->img_h);
            glUniform1f(L->u_opacity, rp->opacity);
            glUniform1f(L->u_bg_dim, rp->bg_dim);
            glUniform2f(L->u_parallax, rp->parallax_x, rp->parallax_y);
            glUniform3f(L->u_bg_base, bg_r, bg_g, bg_b);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        } else if (rp->bg_asset && rp->bg_asset->kind == BG_KIND_SHADER && rp->bg_asset->prog) {
            const bg_shader_locs_t *L = &rp->bg_asset->locs;
            glUseProgram(rp->bg_asset->prog);
            glUniform2f(L->u_res, (float)rp->fb_w, (float)rp->fb_h);
            glUniform1f(L->u_time, (float)rp->bg_time_ms * 0.001f);
            glUniform1f(L->u_opacity, rp->opacity);
            glUniform1f(L->u_bg_dim, rp->bg_dim);
            glUniform2f(L->u_parallax, rp->parallax_x, rp->parallax_y);
            glUniform3f(L->u_bg_base, bg_r, bg_g, bg_b);
            glUniform3f(L->u_accent, ac_r, ac_g, ac_b);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        } else {
            const gpu_bg_locs_t *L = &gs->locs_bg;
            glUseProgram(gs->prog_bg);
            glUniform1f(L->u_opacity, rp->opacity);
            glUniform1i(L->u_fx_mode, (int)rp->fx_mode);
            glDrawArrays(GL_TRIANGLES, 0, 3);
        }
    }

    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);

    /* ── Pass 2: Terminal Cell-Grid (1 Draw Call; partial-row upload only!) ── */
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gw->tex_cells);
    if (full_upload || partial_upload) {
        if (cols != gw->tex_cols || rows != gw->tex_rows) {
            glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32UI, cols, rows, 0,
                         GL_RGBA_INTEGER, GL_UNSIGNED_INT, gw->cell_staging);
            gw->tex_cols = cols;
            gw->tex_rows = rows;
        } else {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, dy0, cols, dy1 - dy0 + 1,
                            GL_RGBA_INTEGER, GL_UNSIGNED_INT,
                            gw->cell_staging + (size_t)dy0 * (size_t)cols * 4u);
        }
        gw->last_atlas_idx = aidx;
        gw->last_fx_mode   = rp->fx_mode;
        gw->had_cell_fx    = cell_fx_active;
    }

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, aslot->tex);

    int cur_x = -1, cur_y = -1;
    if (show_cur && vt_cursor_visible(vt) && rp->view_offset == 0) {
        vt_cursor_pos(vt, &cur_x, &cur_y);
    }
    float fg_gamma = (rp->font_gamma > 0.5f) ? rp->font_gamma : 0.5f;

    const gpu_grid_locs_t *G = &gs->locs_grid;
    glUseProgram(gs->prog_grid);
    glUniform2i(G->u_res, rp->fb_w, rp->fb_h);
    glUniform2i(G->u_pad, rp->pad_x, rp->pad_y);
    glUniform2i(G->u_grid, cols, rows);
    glUniform2i(G->u_cell, atlas->hdr.cell_w, atlas->hdr.cell_h);
    glUniform2f(G->u_inv_cell, 1.0f / (float)atlas->hdr.cell_w, 1.0f / (float)atlas->hdr.cell_h);
    glUniform2i(G->u_cursor_cell, cur_x, cur_y);
    glUniform1i(G->u_atlas_cols, atlas->hdr.cols);
    glUniform1f(G->u_inv_atlas_cols, 1.0f / (float)atlas->hdr.cols);
    glUniform1i(G->u_atlas_rgba, atlas_rgba ? 1 : 0);
    glUniform1i(G->u_fx_mode, (int)rp->fx_mode);
    glUniform1i(G->u_cursor_style, rp->cursor_style);
    glUniform1f(G->u_font_gamma, fg_gamma);
    glUniform1f(G->u_inv_gamma, 1.0f / fg_gamma);
    glUniform1f(G->u_font_boost, rp->font_boost);
    glUniform1f(G->u_time, rp->time_sec);
    glBindVertexArray(gs->vao_empty);

    int grid_w = cols * atlas->hdr.cell_w;
    int grid_h = rows * atlas->hdr.cell_h;
    int sc_x = rp->pad_x;
    int sc_y = rp->fb_h - rp->pad_y - grid_h;
    int sc_w = grid_w;
    int sc_h = grid_h;
    if (sc_y < 0) { sc_h += sc_y; sc_y = 0; }
    if (sc_x + sc_w > rp->fb_w) sc_w = rp->fb_w - sc_x;
    if (sc_w > 0 && sc_h > 0) {
        glEnable(GL_SCISSOR_TEST);
        glScissor(sc_x, sc_y, sc_w, sc_h);
        glDrawArrays(GL_TRIANGLES, 0, 3);
        glDisable(GL_SCISSOR_TEST);
    }

    /* ── Pass 3: GPU HUD + Typing Particles + Selection + Bell Rim + Menu + Search ── */
    bool any_hud = (rp->bell_alpha > 0.01f) ||
                   (rp->parts && rp->parts->any_active) ||
                   (rp->sel && rp->sel->active) ||
                   (rp->sb_count > 0 && (rp->view_offset > 0 || rp->scroll_vis > 0.01f)) ||
                   (rp->search && rp->search->active) ||
                   (rp->toast && rp->toast->msg[0] && now_ms < rp->toast->until_ms) ||
                   (rp->menu && rp->menu->open);
    if (!any_hud) return;

    hud_build_overlay(&gs->hud_batch, atlas, rp->fb_w, rp->fb_h, rp->pad_x, rp->pad_y,
                      rows, rp->view_offset, rp->sb_count, rp->scroll_vis, rp->bell_alpha,
                      rp->parts, rp->sel, rp->menu, rp->search, rp->search_cur, rp->search_tot,
                      rp->toast, now_ms);

    if (gs->hud_batch.count > 0) {
        const gpu_hud_locs_t *H = &gs->locs_hud;
        glActiveTexture(GL_TEXTURE1);
        glBindTexture(GL_TEXTURE_2D, aslot->tex);

        glUseProgram(gs->prog_hud);
        glUniform2f(H->u_res, (float)rp->fb_w, (float)rp->fb_h);
        glUniform1i(H->u_atlas_rgba, atlas_rgba ? 1 : 0);
        glUniform1f(H->u_font_gamma, rp->font_gamma);
        glUniform1f(H->u_font_boost, rp->font_boost);
        glBindVertexArray(gs->vao_hud);
        glBindBuffer(GL_ARRAY_BUFFER, gs->vbo_hud);
        glBufferData(GL_ARRAY_BUFFER,
                     (GLsizeiptr)((size_t)gs->hud_batch.count * sizeof(hud_vert_t)),
                     gs->hud_batch.verts, GL_STREAM_DRAW);
        glDrawArrays(GL_TRIANGLES, 0, gs->hud_batch.count);
    }
}
