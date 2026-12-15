#define _POSIX_C_SOURCE 200809L
#include "xterm.h"

#include <GLES3/gl3.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

/* ============================================================================
 * Background Shaders (GIF Array, Streaming GIF 2D, and 4 Built-in Procedural)
 * ============================================================================ */

static const char *FS_GIF_ARRAY =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp sampler2DArray;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform sampler2DArray u_gif;\n"
    "uniform float u_layer;\n"
    "uniform vec2  u_res;\n"
    "uniform vec2  u_img_size;\n"
    "uniform float u_opacity;\n"
    "uniform float u_bg_dim;\n"
    "uniform vec2  u_parallax;\n"
    "uniform vec3  u_bg_base;\n"
    "void main() {\n"
    "    float win_ar = u_res.x / max(u_res.y, 1.0);\n"
    "    float img_ar = u_img_size.x / max(u_img_size.y, 1.0);\n"
    "    vec2 uv = vec2(v_uv.x, 1.0 - v_uv.y);\n"
    "    if (win_ar > img_ar) {\n"
    "        float sc = img_ar / win_ar;\n"
    "        uv.y = (uv.y - 0.5) * sc + 0.5;\n"
    "    } else {\n"
    "        float sc = win_ar / img_ar;\n"
    "        uv.x = (uv.x - 0.5) * sc + 0.5;\n"
    "    }\n"
    "    uv = (uv - 0.5) * 0.97 + 0.5 + u_parallax * 0.025;\n"
    "    uv = clamp(uv, 0.001, 0.999);\n"
    "    vec3 img = texture(u_gif, vec3(uv, u_layer)).rgb;\n"
    "    float dim = clamp(u_bg_dim, 0.0, 0.96);\n"
    "    vec3 col = mix(img * (1.0 - dim * 0.72), u_bg_base, dim * 0.65);\n"
    "    vec2 d = v_uv - 0.5;\n"
    "    col *= 1.0 - dot(d, d) * 0.32;\n"
    "    o_col = vec4(col * u_opacity, u_opacity);\n"
    "}\n";

static const char *FS_GIF_2D =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform sampler2D u_gif;\n"
    "uniform vec2  u_res;\n"
    "uniform vec2  u_img_size;\n"
    "uniform float u_opacity;\n"
    "uniform float u_bg_dim;\n"
    "uniform vec2  u_parallax;\n"
    "uniform vec3  u_bg_base;\n"
    "void main() {\n"
    "    float win_ar = u_res.x / max(u_res.y, 1.0);\n"
    "    float img_ar = u_img_size.x / max(u_img_size.y, 1.0);\n"
    "    vec2 uv = vec2(v_uv.x, 1.0 - v_uv.y);\n"
    "    if (win_ar > img_ar) {\n"
    "        float sc = img_ar / win_ar;\n"
    "        uv.y = (uv.y - 0.5) * sc + 0.5;\n"
    "    } else {\n"
    "        float sc = win_ar / img_ar;\n"
    "        uv.x = (uv.x - 0.5) * sc + 0.5;\n"
    "    }\n"
    "    uv = (uv - 0.5) * 0.97 + 0.5 + u_parallax * 0.025;\n"
    "    uv = clamp(uv, 0.001, 0.999);\n"
    "    vec3 img = texture(u_gif, uv).rgb;\n"
    "    float dim = clamp(u_bg_dim, 0.0, 0.96);\n"
    "    vec3 col = mix(img * (1.0 - dim * 0.72), u_bg_base, dim * 0.65);\n"
    "    vec2 d = v_uv - 0.5;\n"
    "    col *= 1.0 - dot(d, d) * 0.32;\n"
    "    o_col = vec4(col * u_opacity, u_opacity);\n"
    "}\n";

static const char *FS_SHADER_NEBULA =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform vec2  u_res;\n"
    "uniform float u_time;\n"
    "uniform float u_opacity;\n"
    "uniform float u_bg_dim;\n"
    "uniform vec2  u_parallax;\n"
    "uniform vec3  u_bg_base;\n"
    "uniform vec3  u_accent;\n"
    "float hash(vec2 p) {\n"
    "    vec3 p3 = fract(vec3(p.xyx) * 0.1031);\n"
    "    p3 += dot(p3, p3.yzx + 33.33);\n"
    "    return fract((p3.x + p3.y) * p3.z);\n"
    "}\n"
    "float noise(vec2 p) {\n"
    "    vec2 i = floor(p), f = fract(p);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(hash(i), hash(i + vec2(1,0)), f.x),\n"
    "               mix(hash(i + vec2(0,1)), hash(i + vec2(1,1)), f.x), f.y);\n"
    "}\n"
    "float fbm(vec2 p) {\n"
    "    float v = 0.0, a = 0.53;\n"
    "    for (int i = 0; i < 3; i++) { v += a * noise(p); p *= 2.03; a *= 0.5; }\n"
    "    return v;\n"
    "}\n"
    "void main() {\n"
    "    vec2 uv = v_uv + u_parallax * 0.03;\n"
    "    float t = u_time * 0.08;\n"
    "    float n1 = fbm(uv * 2.6 + vec2(t, -t * 0.6));\n"
    "    float n2 = fbm(uv * 4.2 + vec2(-t * 0.7, t * 0.5) + n1);\n"
    "    vec3 neb = u_bg_base;\n"
    "    neb += u_accent * (n2 * n2) * 0.30;\n"
    "    neb += vec3(0.48, 0.22, 0.85) * (n1 * n1 * sqrt(max(n1, 0.0))) * 0.28;\n"
    "    vec2 sp = floor((v_uv + u_parallax * 0.015) * u_res * 0.14);\n"
    "    float st = hash(sp);\n"
    "    if (st > 0.995) {\n"
    "        float tw = 0.5 + 0.5 * sin(u_time * 2.2 + st * 90.0);\n"
    "        neb += vec3(0.75, 0.90, 1.0) * tw * 0.40;\n"
    "    }\n"
    "    float dim = clamp(u_bg_dim, 0.0, 0.96);\n"
    "    vec3 col = mix(neb, u_bg_base, dim * 0.75);\n"
    "    vec2 d = v_uv - 0.5;\n"
    "    col *= 1.0 - dot(d, d) * 0.38;\n"
    "    o_col = vec4(col * u_opacity, u_opacity);\n"
    "}\n";

static const char *FS_SHADER_GRID =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform vec2  u_res;\n"
    "uniform float u_time;\n"
    "uniform float u_opacity;\n"
    "uniform float u_bg_dim;\n"
    "uniform vec2  u_parallax;\n"
    "uniform vec3  u_bg_base;\n"
    "uniform vec3  u_accent;\n"
    "void main() {\n"
    "    vec2 uv = v_uv + u_parallax * 0.025;\n"
    "    float hor = 0.54;\n"
    "    vec3 fx = u_bg_base;\n"
    "    if (uv.y < hor) {\n"
    "        float depth = 1.0 / max(hor - uv.y, 0.018);\n"
    "        float gx = (uv.x - 0.5) * depth * 1.4;\n"
    "        float gz = depth * 0.55 - u_time * 0.65;\n"
    "        vec2 g = abs(fract(vec2(gx, gz) - 0.5) - 0.5) / max(fwidth(vec2(gx, gz)), vec2(0.002));\n"
    "        float line = 1.0 - clamp(min(g.x, g.y), 0.0, 1.0);\n"
    "        float fade = smoothstep(0.0, 0.35, hor - uv.y);\n"
    "        fx += u_accent * line * fade * 0.40;\n"
    "    } else {\n"
    "        float sky = smoothstep(hor, 1.0, uv.y);\n"
    "        fx += mix(vec3(0.32, 0.12, 0.52), vec3(0.02, 0.04, 0.09), sky) * 0.42;\n"
    "    }\n"
    "    float glow = exp(-abs(uv.y - hor) * 18.0);\n"
    "    fx += mix(vec3(0.85, 0.25, 0.72), u_accent, 0.45) * glow * 0.32;\n"
    "    float dim = clamp(u_bg_dim, 0.0, 0.96);\n"
    "    vec3 col = mix(fx, u_bg_base, dim * 0.75);\n"
    "    o_col = vec4(col * u_opacity, u_opacity);\n"
    "}\n";

static const char *FS_SHADER_MATRIX =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform vec2  u_res;\n"
    "uniform float u_time;\n"
    "uniform float u_opacity;\n"
    "uniform float u_bg_dim;\n"
    "uniform vec2  u_parallax;\n"
    "uniform vec3  u_bg_base;\n"
    "uniform vec3  u_accent;\n"
    "float hash(float n) {\n"
    "    float p = fract(n * 0.1031);\n"
    "    p *= p + 33.33;\n"
    "    p *= p + p;\n"
    "    return fract(p);\n"
    "}\n"
    "void main() {\n"
    "    vec2 px = v_uv * u_res + u_parallax * 16.0;\n"
    "    float col_w = 14.0;\n"
    "    float cid = floor(px.x / col_w);\n"
    "    float cell_x = fract(px.x / col_w);\n"
    "    float speed = 0.45 + hash(cid * 17.3) * 0.85;\n"
    "    float phase = hash(cid * 91.7) * 20.0;\n"
    "    float y = fract(1.0 - v_uv.y - u_time * speed * 0.22 + phase);\n"
    "    float iy = max(1.0 - y, 0.0);\n"
    "    float iy2 = iy * iy;\n"
    "    float trail = iy2 * iy2 * sqrt(iy);\n"
    "    float head  = smoothstep(0.04, 0.0, y);\n"
    "    float seg   = step(0.28, fract(px.y / 14.0)) * step(0.22, cell_x) * step(cell_x, 0.78);\n"
    "    float flick = 0.65 + 0.35 * hash(floor(px.y / 14.0) + cid * 31.0 + floor(u_time * 6.0));\n"
    "    vec3 rain = vec3(0.10, 0.85, 0.48) * trail * seg * flick * 0.42\n"
    "              + vec3(0.75, 1.00, 0.88) * head * seg * 0.50;\n"
    "    float dim = clamp(u_bg_dim, 0.0, 0.96);\n"
    "    vec3 col = u_bg_base + rain * (1.0 - dim * 0.82);\n"
    "    o_col = vec4(col * u_opacity, u_opacity);\n"
    "}\n";

static const char *FS_SHADER_AURORA =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 v_uv;\n"
    "out vec4 o_col;\n"
    "uniform vec2  u_res;\n"
    "uniform float u_time;\n"
    "uniform float u_opacity;\n"
    "uniform float u_bg_dim;\n"
    "uniform vec2  u_parallax;\n"
    "uniform vec3  u_bg_base;\n"
    "uniform vec3  u_accent;\n"
    "void main() {\n"
    "    vec2 uv = v_uv + u_parallax * 0.03;\n"
    "    float t = u_time * 0.25;\n"
    "    float w1 = sin(uv.x * 4.5 + t) * 0.14 + sin(uv.x * 9.0 - t * 1.4) * 0.05;\n"
    "    float w2 = cos(uv.x * 3.8 - t * 0.8) * 0.16 + sin(uv.x * 7.2 + t) * 0.06;\n"
    "    float b1 = exp(-abs(uv.y - (0.62 + w1)) * 7.5);\n"
    "    float b2 = exp(-abs(uv.y - (0.38 + w2)) * 6.5);\n"
    "    vec3 fx = u_bg_base;\n"
    "    fx += vec3(0.14, 0.88, 0.65) * b1 * 0.34;\n"
    "    fx += mix(u_accent, vec3(0.55, 0.30, 0.95), uv.x) * b2 * 0.32;\n"
    "    float dim = clamp(u_bg_dim, 0.0, 0.96);\n"
    "    vec3 col = mix(fx, u_bg_base, dim * 0.75);\n"
    "    vec2 d = v_uv - 0.5;\n"
    "    col *= 1.0 - dot(d, d) * 0.32;\n"
    "    o_col = vec4(col * u_opacity, u_opacity);\n"
    "}\n";

/* ============================================================================
 * Self-Contained GIF87a/89a LZW Decoder (Compact Array + Unlimited Stream!)
 * ============================================================================ */

typedef struct {
    const uint8_t *data;
    size_t         len;
    size_t         pos;
} gif_rd_t;

static uint8_t  rd_u8(gif_rd_t *r)  { return (r->pos < r->len) ? r->data[r->pos++] : 0; }
static uint16_t rd_u16(gif_rd_t *r) { uint16_t lo = rd_u8(r); uint16_t hi = rd_u8(r); return (uint16_t)(lo | (hi << 8)); }

static bool gif_decode_lzw(gif_rd_t *r, uint8_t min_code_size, uint8_t *out, size_t out_len,
                           uint8_t **io_sub, size_t *io_sub_cap) {
    if (min_code_size < 2 || min_code_size > 11) return false;
    int clear_code = 1 << min_code_size;
    int eoi_code   = clear_code + 1;
    int code_size  = min_code_size + 1;
    int next_code  = eoi_code + 1;

    uint16_t prefix[4096];
    uint8_t  suffix[4096];
    uint8_t  stack[4096];
    for (int i = 0; i < clear_code; i++) { prefix[i] = 0xFFFFu; suffix[i] = (uint8_t)i; }

    size_t sub_len = 0;
    uint8_t *sub = *io_sub;
    size_t sub_cap = *io_sub_cap;
    if (!sub || sub_cap < 4096) {
        size_t ncap = 4096;
        uint8_t *ns = realloc(sub, ncap);
        if (!ns) return false;
        sub = ns;
        sub_cap = ncap;
        *io_sub = sub;
        *io_sub_cap = sub_cap;
    }
    for (;;) {
        uint8_t blen = rd_u8(r);
        if (blen == 0) break;
        if (r->pos + blen > r->len) return false;
        if (sub_len + blen > sub_cap) {
            size_t ncap = sub_cap * 2;
            while (ncap < sub_len + blen) ncap *= 2;
            uint8_t *ns = realloc(sub, ncap);
            if (!ns) return false;
            sub = ns;
            sub_cap = ncap;
            *io_sub = sub;
            *io_sub_cap = sub_cap;
        }
        memcpy(sub + sub_len, r->data + r->pos, blen);
        sub_len += blen;
        r->pos += blen;
    }

    size_t bit_pos = 0, total_bits = sub_len * 8;
    size_t out_pos = 0;
    int prev_code = -1;
    uint8_t first_char = 0;

    while (bit_pos + (size_t)code_size <= total_bits && out_pos < out_len) {
        size_t byte_i = bit_pos >> 3;
        int bit_off = (int)(bit_pos & 7);
        uint32_t bits = sub[byte_i];
        if (byte_i + 1 < sub_len) bits |= (uint32_t)sub[byte_i + 1] << 8;
        if (byte_i + 2 < sub_len) bits |= (uint32_t)sub[byte_i + 2] << 16;
        int code = (int)((bits >> bit_off) & ((1u << code_size) - 1u));
        bit_pos += (size_t)code_size;

        if (code == clear_code) {
            code_size = min_code_size + 1;
            next_code = eoi_code + 1;
            prev_code = -1;
            continue;
        }
        if (code == eoi_code) break;

        int in_code = code;
        int sp = 0;
        if (code >= next_code) {
            if (prev_code < 0) break;
            stack[sp++] = first_char;
            code = prev_code;
        }
        while (code >= clear_code && sp < 4095) {
            stack[sp++] = suffix[code];
            code = prefix[code];
            if (code == 0xFFFF) break;
        }
        if (code < 0 || code >= 4096) break;
        first_char = suffix[code];
        stack[sp++] = first_char;

        while (sp > 0 && out_pos < out_len) out[out_pos++] = stack[--sp];

        if (prev_code >= 0 && next_code < 4096) {
            prefix[next_code] = (uint16_t)prev_code;
            suffix[next_code] = first_char;
            next_code++;
            if (next_code == (1 << code_size) && code_size < 12) code_size++;
        }
        prev_code = in_code;
    }

    return out_pos > 0;
}

static int gif_prescan_frames(const uint8_t *data, size_t len, size_t start_pos) {
    gif_rd_t r = { data, len, start_pos };
    int count = 0;
    while (r.pos < r.len) {
        uint8_t intro = rd_u8(&r);
        if (intro == 0x3B) break;
        if (intro == 0x21) {
            (void)rd_u8(&r);
            while (r.pos < r.len) { uint8_t n = rd_u8(&r); if (!n) break; r.pos += n; }
        } else if (intro == 0x2C) {
            if (r.pos + 9 > r.len) break;
            r.pos += 8;
            uint8_t ip = rd_u8(&r);
            if (ip & 0x80) r.pos += (size_t)(1 << ((ip & 7) + 1)) * 3u;
            (void)rd_u8(&r); /* lzw min code size */
            while (r.pos < r.len) { uint8_t n = rd_u8(&r); if (!n) break; r.pos += n; }
            count++;
        }
    }
    return count;
}

/* Decode exactly ONE next GIF frame into canvas; returns true if a frame was decoded */
static bool gif_decode_one_frame(gif_rd_t *r, int w, int h, const uint8_t *gct,
                                 uint8_t *canvas, uint8_t *prev_canvas,
                                 int *io_prev_disposal, int *io_px, int *io_py, int *io_pw, int *io_ph,
                                 uint8_t **io_sub, size_t *io_sub_cap,
                                 uint8_t **io_idx, size_t *io_idx_cap,
                                 uint16_t *out_delay_ms,
                                 int *out_dx0, int *out_dy0, int *out_dx1, int *out_dy1) {
    size_t frame_bytes = (size_t)w * (size_t)h * 4u;
    int dx0 = w, dy0 = h, dx1 = 0, dy1 = 0;

    /* Apply previous frame's disposal before drawing this frame */
    if (*io_prev_disposal == 2) {
        int cx0 = *io_px < 0 ? 0 : *io_px;
        int cy0 = *io_py < 0 ? 0 : *io_py;
        int cx1 = *io_px + *io_pw; if (cx1 > w) cx1 = w;
        int cy1 = *io_py + *io_ph; if (cy1 > h) cy1 = h;
        if (cx0 < cx1 && cy0 < cy1) {
            size_t span_bytes = (size_t)(cx1 - cx0) * 4u;
            for (int dy = cy0; dy < cy1; dy++) {
                memset(canvas + ((size_t)dy * (size_t)w + (size_t)cx0) * 4u, 0, span_bytes);
            }
            dx0 = cx0; dy0 = cy0; dx1 = cx1; dy1 = cy1;
        }
    } else if (*io_prev_disposal == 3) {
        memcpy(canvas, prev_canvas, frame_bytes);
        dx0 = 0; dy0 = 0; dx1 = w; dy1 = h;
    }

    int disposal = 0;
    bool has_trans = false;
    uint8_t trans_idx = 0;
    uint16_t delay_ms = 60;

    while (r->pos < r->len) {
        uint8_t intro = rd_u8(r);
        if (intro == 0x3B) return false; /* end of GIF */
        if (intro == 0x21) {
            uint8_t label = rd_u8(r);
            if (label == 0xF9) {
                uint8_t bsz = rd_u8(r);
                if (bsz >= 4 && r->pos + bsz <= r->len) {
                    uint8_t gp = rd_u8(r);
                    uint16_t d10 = rd_u16(r);
                    trans_idx = rd_u8(r);
                    disposal  = (gp >> 2) & 7;
                    has_trans = (gp & 1) != 0;
                    delay_ms  = (uint16_t)(d10 < 2 ? 30 : d10 * 10);
                    if (bsz > 4) r->pos += (size_t)(bsz - 4);
                }
                while (r->pos < r->len) { uint8_t n = rd_u8(r); if (!n) break; r->pos += n; }
            } else {
                while (r->pos < r->len) { uint8_t n = rd_u8(r); if (!n) break; r->pos += n; }
            }
        } else if (intro == 0x2C) {
            int ix = rd_u16(r), iy = rd_u16(r), iw = rd_u16(r), ih = rd_u16(r);
            uint8_t ip = rd_u8(r);
            uint8_t lct[256 * 3];
            const uint8_t *pal = gct;
            if (ip & 0x80) {
                int lcnt = 1 << ((ip & 7) + 1);
                if (r->pos + (size_t)lcnt * 3 > r->len) return false;
                memcpy(lct, r->data + r->pos, (size_t)lcnt * 3);
                r->pos += (size_t)lcnt * 3;
                pal = lct;
            }
            bool interlace = (ip & 0x40) != 0;
            uint8_t min_cs = rd_u8(r);
            size_t npix = (size_t)iw * (size_t)ih;
            size_t need = npix ? npix : 1u;
            if (!*io_idx || *io_idx_cap < need) {
                uint8_t *ni = realloc(*io_idx, need);
                if (!ni) return false;
                *io_idx = ni;
                *io_idx_cap = need;
            }
            uint8_t *idx_buf = *io_idx;
            if (!gif_decode_lzw(r, min_cs, idx_buf, npix, io_sub, io_sub_cap)) {
                return false;
            }

            if (disposal == 3) memcpy(prev_canvas, canvas, frame_bytes);

            /* Prepack 256-color RGBA palette into 32-bit words for 1-store pixel writes */
            uint32_t pal32[256];
            for (int c = 0; c < 256; c++) {
                uint8_t rgba[4] = { pal[c * 3 + 0], pal[c * 3 + 1], pal[c * 3 + 2], 255u };
                memcpy(&pal32[c], rgba, 4);
            }

            int x_start = (ix < 0) ? -ix : 0;
            int x_end   = (ix + iw > w) ? (w - ix) : iw;

            static const int ip_start[4] = { 0, 4, 2, 1 };
            static const int ip_step[4]  = { 8, 8, 4, 2 };
            int src_row = 0;
            int passes = interlace ? 4 : 1;
            for (int p = 0; p < passes; p++) {
                int y_start = interlace ? ip_start[p] : 0;
                int y_step  = interlace ? ip_step[p]  : 1;
                for (int y = y_start; y < ih; y += y_step) {
                    int dy = iy + y;
                    if (dy >= 0 && dy < h && x_start < x_end) {
                        uint32_t *dst32 = (uint32_t *)(void *)(canvas + ((size_t)dy * (size_t)w + (size_t)(ix + x_start)) * 4u);
                        const uint8_t *src = idx_buf + (size_t)src_row * (size_t)iw + (size_t)x_start;
                        int span = x_end - x_start;
                        if (has_trans) {
                            for (int x = 0; x < span; x++) {
                                uint8_t ci = src[x];
                                if (ci != trans_idx) dst32[x] = pal32[ci];
                            }
                        } else {
                            for (int x = 0; x < span; x++) {
                                dst32[x] = pal32[src[x]];
                            }
                        }
                    }
                    src_row++;
                }
            }

            int fx0 = ix < 0 ? 0 : ix;
            int fy0 = iy < 0 ? 0 : iy;
            int fx1 = ix + iw; if (fx1 > w) fx1 = w;
            int fy1 = iy + ih; if (fy1 > h) fy1 = h;
            if (fx0 < fx1 && fy0 < fy1) {
                if (fx0 < dx0) dx0 = fx0;
                if (fy0 < dy0) dy0 = fy0;
                if (fx1 > dx1) dx1 = fx1;
                if (fy1 > dy1) dy1 = fy1;
            }
            if (dx0 >= dx1 || dy0 >= dy1) { dx0 = 0; dy0 = 0; dx1 = w; dy1 = h; }

            *io_prev_disposal = disposal;
            *io_px = ix; *io_py = iy; *io_pw = iw; *io_ph = ih;
            if (out_delay_ms) *out_delay_ms = delay_ms;
            if (out_dx0) *out_dx0 = dx0;
            if (out_dy0) *out_dy0 = dy0;
            if (out_dx1) *out_dx1 = dx1;
            if (out_dy1) *out_dy1 = dy1;
            return true;
        }
    }
    return false;
}

static bool load_gif_into_asset(bg_asset_t *a, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return false;
    fseek(f, 0, SEEK_END);
    long fsz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (fsz < 14 || fsz > 64 * 1024 * 1024) { fclose(f); return false; }

    uint8_t *file_buf = malloc((size_t)fsz);
    if (!file_buf) { fclose(f); return false; }
    if (fread(file_buf, 1, (size_t)fsz, f) != (size_t)fsz) { free(file_buf); fclose(f); return false; }
    fclose(f);

    if (memcmp(file_buf, "GIF87a", 6) != 0 && memcmp(file_buf, "GIF89a", 6) != 0) {
        free(file_buf);
        return false;
    }

    gif_rd_t r = { file_buf, (size_t)fsz, 6 };
    int w = rd_u16(&r);
    int h = rd_u16(&r);
    uint8_t packed = rd_u8(&r);
    (void)rd_u8(&r);
    (void)rd_u8(&r);
    if (w <= 0 || h <= 0 || w > 4096 || h > 4096) { free(file_buf); return false; }

    memset(a->gct, 0, sizeof(a->gct));
    if (packed & 0x80) {
        int gct_cnt = 1 << ((packed & 7) + 1);
        if (r.pos + (size_t)gct_cnt * 3 > r.len) { free(file_buf); return false; }
        memcpy(a->gct, r.data + r.pos, (size_t)gct_cnt * 3);
        r.pos += (size_t)gct_cnt * 3;
    }
    size_t frames_start = r.pos;
    int total_frames = gif_prescan_frames(file_buf, (size_t)fsz, frames_start);
    if (total_frames <= 0) { free(file_buf); return false; }

    size_t frame_bytes = (size_t)w * (size_t)h * 4u;
    size_t full_vram   = frame_bytes * (size_t)total_frames;

    /* Mode B: Streaming 1-texture mode for long/HD GIFs (> 24 MB raw RGBA) — ALL frames, tiny VRAM! */
    if (full_vram > 24u * 1024u * 1024u || total_frames > BG_MAX_GIF_FRAMES) {
        uint8_t *canvas = calloc(1, frame_bytes);
        uint8_t *prev_c = calloc(1, frame_bytes);
        if (!canvas || !prev_c) { free(canvas); free(prev_c); free(file_buf); return false; }

        a->gif_raw          = file_buf;
        a->gif_raw_len      = (size_t)fsz;
        a->gif_frames_start = frames_start;
        a->canvas           = canvas;
        a->prev_canvas      = prev_c;
        a->img_w            = w;
        a->img_h            = h;
        a->frame_count      = total_frames;
        a->stream_pos       = frames_start;
        a->stream_cur_frame = 0;
        a->stream_disposal  = 0;

        /* Decode frame 0 immediately */
        gif_rd_t sr = { a->gif_raw, a->gif_raw_len, a->stream_pos };
        uint16_t d0 = 50;
        gif_decode_one_frame(&sr, w, h, a->gct, a->canvas, a->prev_canvas,
                             &a->stream_disposal, &a->stream_prev_x, &a->stream_prev_y,
                             &a->stream_prev_w, &a->stream_prev_h,
                             &a->stream_sub_buf, &a->stream_sub_cap,
                             &a->stream_idx_buf, &a->stream_idx_cap,
                             &d0, NULL, NULL, NULL, NULL);
        a->stream_pos     = sr.pos;
        a->stream_next_ms = club_now_ms() + d0;

        GLuint tex = 0;
        glGenTextures(1, &tex);
        glBindTexture(GL_TEXTURE_2D, tex);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, a->canvas);

        a->kind   = BG_KIND_GIF_STREAM;
        a->tex_2d = tex;
        fprintf(stderr, "club-xterm: streaming GIF %s (%dx%d, ALL %d frames, %.1f MB VRAM + %.0f KB RAM)\n",
                path, w, h, total_frames, (double)frame_bytes / (1024.0 * 1024.0), (double)fsz / 1024.0);
        return true;
    }

    /* Mode A: Compact GIF -> upload all frames into GL_TEXTURE_2D_ARRAY (0% CPU playback) */
    uint8_t *canvas = calloc(1, frame_bytes);
    uint8_t *prev_c = calloc(1, frame_bytes);
    uint8_t *frames = malloc(full_vram);
    if (!canvas || !prev_c || !frames) {
        free(canvas); free(prev_c); free(frames); free(file_buf);
        return false;
    }

    int disp = 0, px = 0, py = 0, pw = 0, ph = 0;
    uint8_t *tmp_sub = NULL, *tmp_idx = NULL;
    size_t   tmp_sub_cap = 0, tmp_idx_cap = 0;
    int fcnt = 0;
    uint32_t total_ms = 0;
    while (fcnt < total_frames) {
        uint16_t dms = 60;
        if (!gif_decode_one_frame(&r, w, h, a->gct, canvas, prev_c, &disp, &px, &py, &pw, &ph,
                                  &tmp_sub, &tmp_sub_cap, &tmp_idx, &tmp_idx_cap,
                                  &dms, NULL, NULL, NULL, NULL)) break;
        memcpy(frames + (size_t)fcnt * frame_bytes, canvas, frame_bytes);
        a->delays_ms[fcnt] = dms;
        total_ms += dms;
        fcnt++;
    }
    free(tmp_sub);
    free(tmp_idx);

    free(canvas);
    free(prev_c);
    free(file_buf);
    if (fcnt <= 0) { free(frames); return false; }

    GLuint tex = 0;
    glGenTextures(1, &tex);
    glBindTexture(GL_TEXTURE_2D_ARRAY, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D_ARRAY, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage3D(GL_TEXTURE_2D_ARRAY, 0, GL_RGBA8, w, h, fcnt, 0, GL_RGBA, GL_UNSIGNED_BYTE, frames);
    free(frames);

    a->kind        = BG_KIND_GIF;
    a->tex_array   = tex;
    a->img_w       = w;
    a->img_h       = h;
    a->frame_count = fcnt;
    a->total_ms    = total_ms ? total_ms : 100u;
    fprintf(stderr, "club-xterm: loaded GIF %s (%dx%d, %d frames, %.1f MB VRAM)\n",
            path, w, h, fcnt, (double)((size_t)fcnt * frame_bytes) / (1024.0 * 1024.0));
    return true;
}

void bg_asset_sync_stream(bg_asset_t *a, uint64_t now_ms) {
    if (!a || a->kind != BG_KIND_GIF_STREAM || a->frame_count <= 1 || !a->gif_raw) return;
    if (now_ms < a->stream_next_ms) return;

    gif_rd_t sr = { a->gif_raw, a->gif_raw_len, a->stream_pos };
    uint16_t dms = 50;
    int dx0 = 0, dy0 = 0, dx1 = a->img_w, dy1 = a->img_h;
    bool got = gif_decode_one_frame(&sr, a->img_w, a->img_h, a->gct, a->canvas, a->prev_canvas,
                                    &a->stream_disposal, &a->stream_prev_x, &a->stream_prev_y,
                                    &a->stream_prev_w, &a->stream_prev_h,
                                    &a->stream_sub_buf, &a->stream_sub_cap,
                                    &a->stream_idx_buf, &a->stream_idx_cap,
                                    &dms, &dx0, &dy0, &dx1, &dy1);
    if (!got) {
        /* Loop cleanly back to frame 0 */
        memset(a->canvas, 0, (size_t)a->img_w * (size_t)a->img_h * 4u);
        a->stream_disposal  = 0;
        a->stream_cur_frame = 0;
        sr.pos = a->gif_frames_start;
        got = gif_decode_one_frame(&sr, a->img_w, a->img_h, a->gct, a->canvas, a->prev_canvas,
                                   &a->stream_disposal, &a->stream_prev_x, &a->stream_prev_y,
                                   &a->stream_prev_w, &a->stream_prev_h,
                                   &a->stream_sub_buf, &a->stream_sub_cap,
                                   &a->stream_idx_buf, &a->stream_idx_cap,
                                   &dms, NULL, NULL, NULL, NULL);
        dx0 = 0; dy0 = 0; dx1 = a->img_w; dy1 = a->img_h;
    } else {
        a->stream_cur_frame++;
    }
    a->stream_pos     = sr.pos;
    a->stream_next_ms = now_ms + (uint64_t)(dms < 16 ? 16 : dms);

    if (got && a->tex_2d && dx1 > dx0 && dy1 > dy0) {
        glBindTexture(GL_TEXTURE_2D, a->tex_2d);
        if (dx0 == 0 && dx1 == a->img_w) {
            glTexSubImage2D(GL_TEXTURE_2D, 0, 0, dy0, a->img_w, dy1 - dy0,
                            GL_RGBA, GL_UNSIGNED_BYTE,
                            a->canvas + (size_t)dy0 * (size_t)a->img_w * 4u);
        } else {
            glPixelStorei(GL_UNPACK_ROW_LENGTH, a->img_w);
            glTexSubImage2D(GL_TEXTURE_2D, 0, dx0, dy0, dx1 - dx0, dy1 - dy0,
                            GL_RGBA, GL_UNSIGNED_BYTE,
                            a->canvas + ((size_t)dy0 * (size_t)a->img_w + (size_t)dx0) * 4u);
            glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
        }
    }
}

static char *read_text_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 256 * 1024) { fclose(f); return NULL; }
    char *s = malloc((size_t)sz + 1);
    if (!s) { fclose(f); return NULL; }
    if (fread(s, 1, (size_t)sz, f) != (size_t)sz) { free(s); fclose(f); return NULL; }
    s[sz] = '\0';
    fclose(f);
    return s;
}

/* ============================================================================
 * Ref-Counted VRAM Background Cache API
 * ============================================================================ */

static void cache_gif_locs(GLuint p, bg_gif_locs_t *L) {
    if (!p || !L) return;
    L->u_gif      = glGetUniformLocation(p, "u_gif");
    L->u_layer    = glGetUniformLocation(p, "u_layer");
    L->u_res      = glGetUniformLocation(p, "u_res");
    L->u_img_size = glGetUniformLocation(p, "u_img_size");
    L->u_opacity  = glGetUniformLocation(p, "u_opacity");
    L->u_bg_dim   = glGetUniformLocation(p, "u_bg_dim");
    L->u_parallax = glGetUniformLocation(p, "u_parallax");
    L->u_bg_base  = glGetUniformLocation(p, "u_bg_base");
}

static void cache_shader_locs(GLuint p, bg_shader_locs_t *L) {
    if (!p || !L) return;
    L->u_res      = glGetUniformLocation(p, "u_res");
    L->u_time     = glGetUniformLocation(p, "u_time");
    L->u_opacity  = glGetUniformLocation(p, "u_opacity");
    L->u_bg_dim   = glGetUniformLocation(p, "u_bg_dim");
    L->u_parallax = glGetUniformLocation(p, "u_parallax");
    L->u_bg_base  = glGetUniformLocation(p, "u_bg_base");
    L->u_accent   = glGetUniformLocation(p, "u_accent");
}

void bg_cache_init(bg_cache_t *c) {
    memset(c, 0, sizeof(*c));
    c->prog_gif    = gpu_compile_program(gpu_fullscreen_vs(), FS_GIF_ARRAY);
    c->prog_gif_2d = gpu_compile_program(gpu_fullscreen_vs(), FS_GIF_2D);
    cache_gif_locs(c->prog_gif, &c->locs_gif);
    cache_gif_locs(c->prog_gif_2d, &c->locs_gif_2d);
}

static void free_asset_resources(bg_asset_t *a) {
    if (a->prog)        glDeleteProgram(a->prog);
    if (a->tex_array)   glDeleteTextures(1, &a->tex_array);
    if (a->tex_2d)      glDeleteTextures(1, &a->tex_2d);
    free(a->gif_raw);
    free(a->canvas);
    free(a->prev_canvas);
    free(a->stream_sub_buf);
    free(a->stream_idx_buf);
    memset(a, 0, sizeof(*a));
}

void bg_cache_destroy(bg_cache_t *c) {
    if (!c) return;
    for (int i = 0; i < BG_MAX_CACHE; i++) {
        if (c->items[i].in_use) free_asset_resources(&c->items[i]);
    }
    if (c->prog_gif)    glDeleteProgram(c->prog_gif);
    if (c->prog_gif_2d) glDeleteProgram(c->prog_gif_2d);
    memset(c, 0, sizeof(*c));
}

bg_asset_t *bg_cache_acquire(bg_cache_t *c, const char *spec) {
    if (!c || !spec || !spec[0] || strcmp(spec, "none") == 0 || strcmp(spec, "off") == 0) {
        return NULL;
    }

    for (int i = 0; i < BG_MAX_CACHE; i++) {
        if (c->items[i].in_use && strcmp(c->items[i].spec, spec) == 0) {
            c->items[i].refcount++;
            return &c->items[i];
        }
    }

    bg_asset_t *slot = NULL;
    for (int i = 0; i < BG_MAX_CACHE; i++) {
        if (!c->items[i].in_use) { slot = &c->items[i]; break; }
    }
    if (!slot) return NULL;
    memset(slot, 0, sizeof(*slot));

    bool ok = false;
    if (strncmp(spec, "shader:", 7) == 0) {
        const char *name = spec + 7;
        const char *src = NULL;
        int preset = 0;
        if (strcmp(name, "nebula") == 0)      { src = FS_SHADER_NEBULA; preset = 1; }
        else if (strcmp(name, "grid") == 0)   { src = FS_SHADER_GRID;   preset = 2; }
        else if (strcmp(name, "matrix") == 0) { src = FS_SHADER_MATRIX; preset = 3; }
        else if (strcmp(name, "aurora") == 0) { src = FS_SHADER_AURORA; preset = 4; }
        if (src) {
            slot->prog = gpu_compile_program(gpu_fullscreen_vs(), src);
            if (slot->prog) {
                slot->kind = BG_KIND_SHADER;
                slot->shader_preset = preset;
                cache_shader_locs(slot->prog, &slot->locs);
                ok = true;
            }
        }
    } else {
        size_t slen = strlen(spec);
        if (slen > 5 && strcmp(spec + slen - 5, ".glsl") == 0) {
            char *src = read_text_file(spec);
            if (src) {
                slot->prog = gpu_compile_program(gpu_fullscreen_vs(), src);
                free(src);
                if (slot->prog) {
                    slot->kind = BG_KIND_SHADER;
                    slot->shader_preset = 0;
                    cache_shader_locs(slot->prog, &slot->locs);
                    ok = true;
                }
            }
        } else {
            ok = load_gif_into_asset(slot, spec);
        }
    }

    if (!ok) {
        free_asset_resources(slot);
        return NULL;
    }

    slot->in_use   = true;
    slot->refcount = 1;
    snprintf(slot->spec, sizeof(slot->spec), "%s", spec);
    return slot;
}

void bg_cache_release(bg_cache_t *c, bg_asset_t *asset) {
    if (!c || !asset || !asset->in_use) return;
    asset->refcount--;
    if (asset->refcount <= 0) free_asset_resources(asset);
}

int bg_asset_frame_at(const bg_asset_t *a, uint64_t elapsed_ms) {
    if (!a || a->kind != BG_KIND_GIF || a->frame_count <= 1 || a->total_ms == 0) return 0;
    uint32_t t = (uint32_t)(elapsed_ms % a->total_ms);
    uint32_t acc = 0;
    for (int i = 0; i < a->frame_count; i++) {
        acc += a->delays_ms[i];
        if (t < acc) return i;
    }
    return 0;
}

uint32_t bg_asset_interval_ms(const bg_asset_t *a, bool focused) {
    if (!a || a->kind != BG_KIND_SHADER) return 0;
    if (!focused) return 250u; /* ~4 FPS low-power drift if bg_pause_unfocused=false */
    switch (a->shader_preset) {
        case 1:  return 125u; /* nebula: slow drift (~8 FPS, 1/3-res cached FBO) */
        case 4:  return 80u;  /* aurora: gentle wave (~12.5 FPS, 1/4-res cached FBO) */
        case 2:  return 50u;  /* grid: synthwave horizon (~20 FPS) */
        case 3:  return 50u;  /* matrix: rain (~20 FPS) */
        default: return 42u;  /* custom .glsl (~24 FPS) */
    }
}

uint32_t bg_asset_ms_until_next(const bg_asset_t *a, uint64_t now_ms, uint64_t elapsed_ms) {
    if (!a) return 0;
    if (a->kind == BG_KIND_GIF && a->frame_count > 1 && a->total_ms > 0) {
        uint32_t t = (uint32_t)(elapsed_ms % a->total_ms);
        uint32_t acc = 0;
        for (int i = 0; i < a->frame_count; i++) {
            acc += a->delays_ms[i];
            if (t < acc) {
                uint32_t rem = acc - t;
                return rem < 1u ? 1u : rem;
            }
        }
        return 16u;
    }
    if (a->kind == BG_KIND_GIF_STREAM && a->frame_count > 1) {
        if (now_ms >= a->stream_next_ms) return 0u;
        uint64_t rem = a->stream_next_ms - now_ms;
        return (rem > 10000u) ? 10000u : (uint32_t)rem;
    }
    return 0;
}

const char *bg_next_builtin_spec(const char *cur) {
    static const char *presets[] = {
        "none", "shader:nebula", "shader:aurora", "shader:grid", "shader:matrix"
    };
    const int n = (int)(sizeof(presets) / sizeof(presets[0]));
    if (!cur || !cur[0]) return presets[1];
    for (int i = 0; i < n; i++) {
        if (strcmp(cur, presets[i]) == 0) return presets[(i + 1) % n];
    }
    return presets[1];
}
