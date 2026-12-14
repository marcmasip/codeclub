#define _POSIX_C_SOURCE 200809L
#include "xterm.h"
#include "font8x16.h"

#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

static void build_ascii_cache(catlas_t *a) {
    a->fallback_id = 0;
    for (uint32_t i = 0; i < a->hdr.glyph_count; i++) {
        uint32_t cp  = a->entries_v2 ? a->entries_v2[i].cp       : a->entries_v1[i].cp;
        uint16_t gid = a->entries_v2 ? a->entries_v2[i].glyph_id : a->entries_v1[i].glyph_id;
        if (cp == 0xFFFD || cp == '?') {
            a->fallback_id = gid;
            if (cp == 0xFFFD) break;
        }
    }
    for (int i = 0; i < 256; i++) {
        a->ascii_reg[i]    = a->fallback_id;
        a->ascii_bold[i]   = a->fallback_id;
        a->ascii_italic[i] = a->fallback_id;
    }
    for (uint32_t i = 0; i < a->hdr.glyph_count; i++) {
        if (a->entries_v2) {
            uint32_t cp = a->entries_v2[i].cp;
            if (cp >= 256) break;
            a->ascii_reg[cp]    = a->entries_v2[i].glyph_id;
            a->ascii_bold[cp]   = (uint16_t)(a->entries_v2[i].bold_id & CATLAS_ID_MASK);
            a->ascii_italic[cp] = (uint16_t)(a->entries_v2[i].italic_id & CATLAS_ID_MASK);
        } else {
            uint32_t cp = a->entries_v1[i].cp;
            if (cp >= 256) break;
            a->ascii_reg[cp]    = a->entries_v1[i].glyph_id;
            a->ascii_bold[cp]   = (uint16_t)(a->entries_v1[i].bold_id & CATLAS_ID_MASK);
            a->ascii_italic[cp] = a->entries_v1[i].glyph_id;
        }
    }
}

bool atlas_load(catlas_t *a, const char *path) {
    if (!a || !path || !path[0]) return false;
    memset(a, 0, sizeof(*a));

    int fd = open(path, O_RDONLY);
    if (fd < 0) return false;

    struct stat st;
    if (fstat(fd, &st) != 0 || (size_t)st.st_size < sizeof(catlas_header_t)) {
        close(fd);
        return false;
    }

    size_t sz = (size_t)st.st_size;
    void *ptr = mmap(NULL, sz, PROT_READ, MAP_SHARED, fd, 0);
    close(fd);
    if (ptr == MAP_FAILED) return false;

    const catlas_header_t *hdr = (const catlas_header_t *)ptr;
    if (hdr->magic != CATLAS_MAGIC || (hdr->version != 1u && hdr->version != 2u) ||
        hdr->cell_w == 0 || hdr->cell_h == 0 || hdr->cols == 0 || hdr->rows == 0) {
        munmap(ptr, sz);
        return false;
    }

    size_t ent_sz = (hdr->version == 2u) ? sizeof(catlas_entry_t) : sizeof(catlas_entry_v1_t);
    size_t table_end = sizeof(catlas_header_t) + (size_t)hdr->glyph_count * ent_sz;
    size_t pix_end   = (size_t)hdr->pixel_offset + (size_t)hdr->pixel_bytes;
    if (table_end > hdr->pixel_offset || pix_end > sz) {
        munmap(ptr, sz);
        return false;
    }

    a->map_ptr  = ptr;
    a->map_size = sz;
    a->is_mmap  = true;
    a->hdr      = *hdr;
    if (hdr->version == 2u) {
        a->entries_v2 = (const catlas_entry_t *)((const uint8_t *)ptr + sizeof(catlas_header_t));
    } else {
        a->entries_v1 = (const catlas_entry_v1_t *)((const uint8_t *)ptr + sizeof(catlas_header_t));
    }
    a->pixels = (const uint8_t *)ptr + hdr->pixel_offset;
    snprintf(a->path, sizeof(a->path), "%s", path);
    build_ascii_cache(a);
    return true;
}

void atlas_load_builtin(catlas_t *a) {
    memset(a, 0, sizeof(*a));
    const int cw = 8, ch = 16;
    const int cols = 32, rows = 8;
    const int aw = cols * cw, ah = rows * ch;
    const uint32_t count = 95;

    size_t pix_sz = (size_t)aw * (size_t)ah;
    size_t ent_sz = count * sizeof(catlas_entry_t);
    uint8_t *buf  = calloc(1, sizeof(catlas_header_t) + ent_sz + pix_sz);
    if (!buf) return;

    catlas_entry_t *ent = (catlas_entry_t *)(buf + sizeof(catlas_header_t));
    uint8_t *pix = buf + sizeof(catlas_header_t) + ent_sz;

    for (uint32_t i = 0; i < count; i++) {
        uint32_t cp = 0x20 + i;
        uint16_t reg_id  = (uint16_t)i;
        uint16_t bold_id = (uint16_t)(count + i);
        ent[i].cp        = cp;
        ent[i].glyph_id  = reg_id;
        ent[i].bold_id   = bold_id;
        ent[i].italic_id = reg_id;

        const uint8_t *bm = g_font8x16_ascii[cp];
        int rx = (reg_id % cols) * cw,  ry = (reg_id / cols) * ch;
        int bx = (bold_id % cols) * cw, by = (bold_id / cols) * ch;
        for (int y = 0; y < ch; y++) {
            uint8_t row = bm[y];
            uint8_t brow = row | (row >> 1);
            for (int x = 0; x < cw; x++) {
                if (row & (0x80u >> x))  pix[(ry + y) * aw + (rx + x)] = 255;
                if (brow & (0x80u >> x)) pix[(by + y) * aw + (bx + x)] = 255;
            }
        }
    }

    a->map_ptr           = buf;
    a->map_size          = sizeof(catlas_header_t) + ent_sz + pix_sz;
    a->is_mmap           = false;
    a->hdr.magic         = CATLAS_MAGIC;
    a->hdr.version       = CATLAS_VERSION;
    a->hdr.cell_w        = (uint16_t)cw;
    a->hdr.cell_h        = (uint16_t)ch;
    a->hdr.baseline      = 13;
    a->hdr.cols          = (uint16_t)cols;
    a->hdr.rows          = (uint16_t)rows;
    a->hdr.atlas_w       = (uint16_t)aw;
    a->hdr.atlas_h       = (uint16_t)ah;
    a->hdr.flags         = CATLAS_FLAG_BOLD;
    a->hdr.glyph_count   = count;
    a->hdr.pixel_offset  = (uint32_t)(sizeof(catlas_header_t) + ent_sz);
    a->hdr.pixel_bytes   = (uint32_t)pix_sz;
    a->entries_v2        = ent;
    a->pixels            = pix;
    snprintf(a->path, sizeof(a->path), "<builtin-8x16>");
    build_ascii_cache(a);
}

void atlas_free(catlas_t *a) {
    if (!a || !a->map_ptr) return;
    if (a->is_mmap) munmap(a->map_ptr, a->map_size);
    else            free(a->map_ptr);
    memset(a, 0, sizeof(*a));
}

uint16_t atlas_lookup(const catlas_t *a, uint32_t cp, bool bold, bool italic,
                      bool *out_color, bool *out_wide) {
    if (out_color) *out_color = false;
    if (out_wide)  *out_wide  = false;
    if (!a || (!a->entries_v2 && !a->entries_v1)) return 0;

    if (cp < 256) {
        if (bold)   return a->ascii_bold[cp];
        if (italic) return a->ascii_italic[cp];
        return a->ascii_reg[cp];
    }

    int lo = 0, hi = (int)a->hdr.glyph_count - 1;
    while (lo <= hi) {
        int mid = (lo + hi) >> 1;
        uint32_t mcp = a->entries_v2 ? a->entries_v2[mid].cp : a->entries_v1[mid].cp;
        if (mcp == cp) {
            uint16_t b = a->entries_v2 ? a->entries_v2[mid].bold_id : a->entries_v1[mid].bold_id;
            bool is_col  = (b & CATLAS_ENTRY_COLOR) != 0;
            bool is_wide = (b & CATLAS_ENTRY_WIDE) != 0;
            if (out_color) *out_color = is_col;
            if (out_wide)  *out_wide  = is_wide;
            if (is_col) return a->entries_v2 ? a->entries_v2[mid].glyph_id : a->entries_v1[mid].glyph_id;
            if (bold)   return (uint16_t)(b & CATLAS_ID_MASK);
            if (italic && a->entries_v2) return (uint16_t)(a->entries_v2[mid].italic_id & CATLAS_ID_MASK);
            return a->entries_v2 ? a->entries_v2[mid].glyph_id : a->entries_v1[mid].glyph_id;
        }
        if (mcp < cp) lo = mid + 1;
        else          hi = mid - 1;
    }
    return a->fallback_id;
}

bool atlas_is_wide(const catlas_t *a, uint32_t cp) {
    if (!a || cp < 256) return false;
    bool wide = false;
    (void)atlas_lookup(a, cp, false, false, NULL, &wide);
    return wide;
}
