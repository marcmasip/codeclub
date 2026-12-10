#include "watch.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>

const char *cw_op_name(cw_op_t op) {
    switch (op) {
        case OP_DOWNLOAD:  return "Descargando";
        case OP_EXTRACT:   return "Extrayendo";
        case OP_PATCH:     return "Parcheando";
        case OP_CONFIGURE: return "Comprobando";
        case OP_GENERATE:  return "Generando";
        case OP_COMPILE:   return "Compilando";
        case OP_LINK:      return "Enlazando";
        case OP_INSTALL:   return "Instalando";
        case OP_PACKAGE:   return "Empaquetando";
        default:           return "Ejecutando";
    }
}

const char *cw_op_emoji(cw_op_t op) {
    switch (op) {
        case OP_DOWNLOAD:  return "⬇️";
        case OP_EXTRACT:   return "📦";
        case OP_PATCH:     return "🩹";
        case OP_CONFIGURE: return "🔍";
        case OP_GENERATE:  return "🛠️";
        case OP_COMPILE:   return "⚙️";
        case OP_LINK:      return "🔗";
        case OP_INSTALL:   return "🚚";
        case OP_PACKAGE:   return "📦";
        default:           return "🧾";
    }
}

static cw_op_t op_from_hint(const char *h) {
    if (!h || !h[0]) return OP_UNKNOWN;
    if (strcasecmp(h, "download") == 0 || strcasecmp(h, "fetch") == 0 || strcasecmp(h, "descarga") == 0)
        return OP_DOWNLOAD;
    if (strcasecmp(h, "extract") == 0 || strcasecmp(h, "unpack") == 0 || strcasecmp(h, "extraer") == 0)
        return OP_EXTRACT;
    if (strcasecmp(h, "patch") == 0 || strcasecmp(h, "parche") == 0)
        return OP_PATCH;
    if (strcasecmp(h, "configure") == 0 || strcasecmp(h, "config") == 0 || strcasecmp(h, "cf") == 0 || strcasecmp(h, "check") == 0)
        return OP_CONFIGURE;
    if (strcasecmp(h, "build") == 0 || strcasecmp(h, "compile") == 0 || strcasecmp(h, "mo") == 0 || strcasecmp(h, "make") == 0)
        return OP_COMPILE;
    if (strcasecmp(h, "link") == 0)
        return OP_LINK;
    if (strcasecmp(h, "install") == 0 || strcasecmp(h, "mi") == 0)
        return OP_INSTALL;
    if (strcasecmp(h, "package") == 0 || strcasecmp(h, "pkg") == 0)
        return OP_PACKAGE;
    return OP_UNKNOWN;
}

void cw_parser_init(cw_state_t *st, const cw_cfg_t *cfg) {
    st->op_init = op_from_hint(cfg->op_hint);
    st->op = st->op_init;
    snprintf(st->op_label, sizeof(st->op_label), "%s", cw_op_name(st->op));
    snprintf(st->last_emoji, sizeof(st->last_emoji), "%s", cw_op_emoji(st->op));
    st->last_item[0] = '\0';
}

/* Elimina secuencias ANSI CSI/OSC y caracteres de control; conserva UTF-8 valido. */
static size_t sanitize_line(const char *raw, size_t raw_len, char *dst, size_t dst_sz) {
    /* Si la linea trae '\r' (p. ej. curl/ninja/cargo reescribiendo), tomar el ultimo tramo no vacio */
    const char *start = raw;
    size_t len = raw_len;
    while (len > 0 && (start[len - 1] == '\n' || start[len - 1] == '\r')) {
        len--;
    }
    const char *last_cr = NULL;
    for (size_t i = 0; i < len; i++) {
        if (start[i] == '\r') last_cr = start + i;
    }
    if (last_cr && (size_t)(last_cr - start + 1) < len) {
        size_t skip = (size_t)(last_cr - start + 1);
        start += skip;
        len -= skip;
    }

    size_t out = 0;
    for (size_t i = 0; i < len && out + 1 < dst_sz; ) {
        unsigned char c = (unsigned char)start[i];
        if (c == 0x1b) {
            i++;
            if (i < len && start[i] == '[') {
                /* CSI: ESC [ ... final byte 0x40..0x7E */
                i++;
                while (i < len && !((unsigned char)start[i] >= 0x40 && (unsigned char)start[i] <= 0x7e)) {
                    i++;
                }
                if (i < len) i++;
            } else if (i < len && start[i] == ']') {
                /* OSC: ESC ] ... BEL o ESC \ */
                i++;
                while (i < len) {
                    if (start[i] == '\a') { i++; break; }
                    if (start[i] == 0x1b && i + 1 < len && start[i + 1] == '\\') { i += 2; break; }
                    i++;
                }
            } else if (i < len) {
                i++;
            }
            continue;
        }
        if (c == '\t') {
            dst[out++] = ' ';
            i++;
            continue;
        }
        if (c < 0x20 || c == 0x7f) {
            i++;
            continue;
        }
        dst[out++] = (char)c;
        i++;
    }
    /* Quitar espacios finales */
    while (out > 0 && dst[out - 1] == ' ') out--;
    dst[out] = '\0';
    return out;
}

static int has_prefix(const char *s, const char *pfx) {
    return strncmp(s, pfx, strlen(pfx)) == 0;
}

static int ends_with(const char *s, size_t len, const char *sfx) {
    size_t slen = strlen(sfx);
    if (len < slen) return 0;
    return memcmp(s + len - slen, sfx, slen) == 0;
}

static const char *skip_ws(const char *s) {
    while (*s == ' ' || *s == '\t') s++;
    return s;
}

static void set_item(cw_state_t *st, const char *item, const char *emoji) {
    if (item && item[0]) {
        /* Recortar comillas o dos puntos sobrantes al final */
        size_t n = strlen(item);
        while (n > 0 && (item[n - 1] == '\'' || item[n - 1] == '"' ||
                         item[n - 1] == ':'  || item[n - 1] == ',' ||
                         item[n - 1] == ';'  || item[n - 1] == ')')) {
            n--;
        }
        const char *p = item;
        while (n > 0 && (*p == '\'' || *p == '"' || *p == '(')) {
            p++;
            n--;
        }
        if (n >= sizeof(st->last_item)) {
            /* Quedarse con la cola de la ruta si es larguisima */
            p += (n - (sizeof(st->last_item) - 4));
            snprintf(st->last_item, sizeof(st->last_item), "...%s", p);
        } else {
            memcpy(st->last_item, p, n);
            st->last_item[n] = '\0';
        }
    }
    if (emoji && emoji[0]) {
        snprintf(st->last_emoji, sizeof(st->last_emoji), "%s", emoji);
    }
}

static void set_op(cw_state_t *st, cw_op_t op) {
    st->op = op;
    snprintf(st->op_label, sizeof(st->op_label), "%s", cw_op_name(op));
}

static const char *emoji_for_file(const char *tok, size_t len, cw_op_t fallback_op) {
    if (ends_with(tok, len, ".c") || ends_with(tok, len, ".h"))
        return "⚙️";
    if (ends_with(tok, len, ".cpp") || ends_with(tok, len, ".cc") ||
        ends_with(tok, len, ".cxx") || ends_with(tok, len, ".hpp") ||
        ends_with(tok, len, ".hh"))
        return "🧩";
    if (ends_with(tok, len, ".S") || ends_with(tok, len, ".s") || ends_with(tok, len, ".asm"))
        return "🔩";
    if (ends_with(tok, len, ".rs"))
        return "🦀";
    if (ends_with(tok, len, ".py"))
        return "🐍";
    if (ends_with(tok, len, ".go"))
        return "🐹";
    if (ends_with(tok, len, ".o") || ends_with(tok, len, ".lo") ||
        ends_with(tok, len, ".a") || ends_with(tok, len, ".la") ||
        ends_with(tok, len, ".so"))
        return "🔗";
    if (ends_with(tok, len, ".tar.gz") || ends_with(tok, len, ".tar.xz") ||
        ends_with(tok, len, ".tar.bz2") || ends_with(tok, len, ".tar.zst") ||
        ends_with(tok, len, ".zip") || ends_with(tok, len, ".whl"))
        return "📦";
    return cw_op_emoji(fallback_op);
}

static int is_source_ext(const char *tok, size_t len) {
    return ends_with(tok, len, ".c")   || ends_with(tok, len, ".cc")  ||
           ends_with(tok, len, ".cpp") || ends_with(tok, len, ".cxx") ||
           ends_with(tok, len, ".S")   || ends_with(tok, len, ".s")   ||
           ends_with(tok, len, ".m")   || ends_with(tok, len, ".mm")  ||
           ends_with(tok, len, ".rs")  || ends_with(tok, len, ".go")  ||
           ends_with(tok, len, ".f90") || ends_with(tok, len, ".y")   ||
           ends_with(tok, len, ".l");
}

static int is_object_ext(const char *tok, size_t len) {
    return ends_with(tok, len, ".o")  || ends_with(tok, len, ".lo") ||
           ends_with(tok, len, ".a")  || ends_with(tok, len, ".la") ||
           ends_with(tok, len, ".so") || strstr(tok, ".so.") != NULL;
}

/* Intenta extraer progreso tipo [142/850] (Ninja) o [ 42%] (CMake) o NN.N% (curl/wget). */
static const char *parse_progress(cw_state_t *st, const char *s) {
    const char *p = skip_ws(s);

    /* Ninja: [cur/tot] ... */
    if (*p == '[') {
        const char *q = p + 1;
        while (*q == ' ') q++;
        if (isdigit((unsigned char)*q)) {
            char *end1 = NULL;
            long v1 = strtol(q, &end1, 10);
            if (end1 && *end1 == '/') {
                char *end2 = NULL;
                long v2 = strtol(end1 + 1, &end2, 10);
                if (end2 && *end2 == ']' && v2 > 0 && v1 >= 0 && v1 <= v2) {
                    st->has_pct = 1;
                    st->prog_cur = (int)v1;
                    st->prog_tot = (int)v2;
                    st->pct = (int)((v1 * 100L) / v2);
                    return skip_ws(end2 + 1);
                }
            } else if (end1 && *end1 == '%' && end1[1] == ']' && v1 >= 0 && v1 <= 100) {
                /* CMake: [ 42%] */
                st->has_pct = 1;
                st->pct = (int)v1;
                st->prog_cur = 0;
                st->prog_tot = 0;
                return skip_ws(end1 + 2);
            }
        }
    }

    /* Descarga curl/wget/git: buscar NN% o NN.N% */
    if (st->op == OP_DOWNLOAD || strstr(p, "Receiving objects:") || strstr(p, "Resolving deltas:")) {
        const char *pct = strchr(p, '%');
        if (pct && pct > p) {
            const char *d = pct - 1;
            while (d > p && (isdigit((unsigned char)*d) || *d == '.')) d--;
            if (!isdigit((unsigned char)*d)) d++;
            if (isdigit((unsigned char)*d)) {
                double val = strtod(d, NULL);
                if (val >= 0.0 && val <= 100.0) {
                    st->has_pct = 1;
                    st->pct = (int)(val + 0.5);
                }
            }
        }
    }
    return p;
}

/* Clasifica operacion y extrae el fichero/item actual en O(len) sin allocs. */
static void parse_activity(cw_state_t *st, const char *line) {
    const char *p = parse_progress(st, line);
    if (!*p) return;

    /* 1. Autoconf / Meson / CMake checks */
    if (has_prefix(p, "checking ") || has_prefix(p, "Checking ")) {
        set_op(st, OP_CONFIGURE);
        st->checks_count++;
        const char *q = p + 9;
        if (has_prefix(q, "for ")) q += 4;
        else if (has_prefix(q, "whether ")) q += 8;
        /* Cortar en "..." si existe */
        char buf[CW_NAME_MAX];
        const char *dots = strstr(q, "...");
        size_t n = dots ? (size_t)(dots - q) : strlen(q);
        if (n >= sizeof(buf)) n = sizeof(buf) - 1;
        memcpy(buf, q, n);
        buf[n] = '\0';
        set_item(st, buf, "🔍");
        return;
    }
    if (has_prefix(p, "-- Looking for ") || has_prefix(p, "-- Check ") ||
        has_prefix(p, "-- Found ") || has_prefix(p, "-- Detecting ") ||
        has_prefix(p, "Run-time dependency ") || has_prefix(p, "Library ") ||
        has_prefix(p, "Program ") || has_prefix(p, "Header ")) {
        set_op(st, OP_CONFIGURE);
        st->checks_count++;
        const char *q = has_prefix(p, "-- ") ? p + 3 : p;
        set_item(st, q, "🔍");
        return;
    }

    /* 2. Descargas / Git */
    if (has_prefix(p, "Cloning into ") || has_prefix(p, "Receiving objects:") ||
        has_prefix(p, "Resolving deltas:") || has_prefix(p, "Downloading ") ||
        has_prefix(p, "Fetching ") || strstr(p, "####") != NULL) {
        set_op(st, OP_DOWNLOAD);
        if (has_prefix(p, "Cloning into ")) set_item(st, p + 13, "⬇️");
        else if (has_prefix(p, "Downloading ")) set_item(st, p + 12, "⬇️");
        return;
    }

    /* 3. Parches */
    if (has_prefix(p, "patching file ")) {
        set_op(st, OP_PATCH);
        set_item(st, skip_ws(p + 14), "🩹");
        return;
    }

    /* 4. Ninja / CMake verbose lines */
    if (has_prefix(p, "Compiling ") || has_prefix(p, "Building C object ") ||
        has_prefix(p, "Building CXX object ") || has_prefix(p, "Building ASM object ")) {
        set_op(st, OP_COMPILE);
        st->files_count++;
        /* Tomar el ultimo token o el token con extension fuente/objeto */
        const char *best = NULL;
        size_t best_len = 0;
        const char *cur = p;
        while (*cur) {
            cur = skip_ws(cur);
            if (!*cur) break;
            const char *tok = cur;
            while (*cur && *cur != ' ' && *cur != '\t') cur++;
            size_t tlen = (size_t)(cur - tok);
            if (is_source_ext(tok, tlen) || ends_with(tok, tlen, ".o")) {
                best = tok;
                best_len = tlen;
            }
        }
        if (best) {
            char buf[CW_NAME_MAX];
            if (best_len >= sizeof(buf)) best_len = sizeof(buf) - 1;
            memcpy(buf, best, best_len);
            buf[best_len] = '\0';
            set_item(st, buf, emoji_for_file(buf, best_len, OP_COMPILE));
        } else {
            /* Rust Cargo: "Compiling serde v1.0.200" */
            set_item(st, skip_ws(p + 10), "⚙️");
        }
        return;
    }

    if (has_prefix(p, "Linking ") || has_prefix(p, "Archiving ") ||
        has_prefix(p, "Creating library ")) {
        set_op(st, OP_LINK);
        const char *last_sp = strrchr(p, ' ');
        set_item(st, last_sp ? last_sp + 1 : p, "🔗");
        return;
    }

    if (has_prefix(p, "Installing ") || has_prefix(p, "-- Installing: ") ||
        has_prefix(p, "Copying ") || has_prefix(p, "Creating symlink ")) {
        set_op(st, OP_INSTALL);
        st->files_count++;
        const char *q = has_prefix(p, "-- Installing: ") ? p + 15 :
                        (strchr(p, ' ') ? skip_ws(strchr(p, ' ')) : p);
        set_item(st, q, "🚚");
        return;
    }

    /* 5. Automake silent / Kbuild: "  CC      foo.o", "  CCLD    bar", "  AR      lib.a", "  GEN     x" */
    {
        const char *tok = p;
        while (*tok && *tok != ' ' && *tok != '\t') tok++;
        size_t tlen = (size_t)(tok - p);
        const char *rest = skip_ws(tok);
        if (*rest && tlen >= 2 && tlen <= 8) {
            if ((tlen == 2 && memcmp(p, "CC", 2) == 0) ||
                (tlen == 3 && memcmp(p, "CXX", 3) == 0) ||
                (tlen == 2 && memcmp(p, "AS", 2) == 0) ||
                (tlen == 4 && memcmp(p, "CCAS", 4) == 0) ||
                (tlen == 6 && memcmp(p, "HOSTCC", 6) == 0) ||
                (tlen == 7 && memcmp(p, "HOSTCXX", 7) == 0)) {
                set_op(st, OP_COMPILE);
                st->files_count++;
                /* Primer token de rest */
                const char *end = rest;
                while (*end && *end != ' ' && *end != '\t') end++;
                char buf[CW_NAME_MAX];
                size_t n = (size_t)(end - rest);
                if (n >= sizeof(buf)) n = sizeof(buf) - 1;
                memcpy(buf, rest, n);
                buf[n] = '\0';
                set_item(st, buf, emoji_for_file(buf, n, OP_COMPILE));
                return;
            }
            if ((tlen == 2 && memcmp(p, "LD", 2) == 0) ||
                (tlen == 2 && memcmp(p, "AR", 2) == 0) ||
                (tlen == 4 && memcmp(p, "CCLD", 4) == 0) ||
                (tlen == 5 && memcmp(p, "CXXLD", 5) == 0) ||
                (tlen == 6 && memcmp(p, "RANLIB", 6) == 0) ||
                (tlen == 6 && memcmp(p, "HOSTLD", 6) == 0)) {
                set_op(st, OP_LINK);
                const char *end = rest;
                while (*end && *end != ' ' && *end != '\t') end++;
                char buf[CW_NAME_MAX];
                size_t n = (size_t)(end - rest);
                if (n >= sizeof(buf)) n = sizeof(buf) - 1;
                memcpy(buf, rest, n);
                buf[n] = '\0';
                set_item(st, buf, "🔗");
                return;
            }
            if ((tlen == 3 && memcmp(p, "GEN", 3) == 0) ||
                (tlen == 4 && memcmp(p, "YACC", 4) == 0) ||
                (tlen == 3 && memcmp(p, "LEX", 3) == 0) ||
                (tlen == 3 && memcmp(p, "MOC", 3) == 0)) {
                set_op(st, OP_GENERATE);
                const char *end = rest;
                while (*end && *end != ' ' && *end != '\t') end++;
                char buf[CW_NAME_MAX];
                size_t n = (size_t)(end - rest);
                if (n >= sizeof(buf)) n = sizeof(buf) - 1;
                memcpy(buf, rest, n);
                buf[n] = '\0';
                set_item(st, buf, "🛠️");
                return;
            }
        }
    }

    /* 6. Comandos verbosos de compilacion / instalacion / enlazado (gcc, clang, libtool, ar, install) */
    if (strstr(p, " -c ") != NULL || has_prefix(p, "gcc ") || has_prefix(p, "g++ ") ||
        has_prefix(p, "cc ") || has_prefix(p, "c++ ") || has_prefix(p, "clang ") ||
        has_prefix(p, "clang++ ") || strstr(p, "-gcc ") != NULL || strstr(p, "-g++ ") != NULL) {
        const char *found_src = NULL;
        size_t found_src_len = 0;
        const char *found_out = NULL;
        size_t found_out_len = 0;
        int is_compile = (strstr(p, " -c ") != NULL);

        const char *cur = p;
        int next_is_o = 0;
        while (*cur) {
            cur = skip_ws(cur);
            if (!*cur) break;
            const char *tok = cur;
            while (*cur && *cur != ' ' && *cur != '\t') cur++;
            size_t tlen = (size_t)(cur - tok);

            if (next_is_o) {
                found_out = tok;
                found_out_len = tlen;
                next_is_o = 0;
                continue;
            }
            if (tlen == 2 && tok[0] == '-' && tok[1] == 'o') {
                next_is_o = 1;
                continue;
            }
            if (tok[0] == '-') continue;
            if (is_source_ext(tok, tlen)) {
                found_src = tok;
                found_src_len = tlen;
            }
        }

        if (found_src) {
            set_op(st, OP_COMPILE);
            st->files_count++;
            char buf[CW_NAME_MAX];
            if (found_src_len >= sizeof(buf)) found_src_len = sizeof(buf) - 1;
            memcpy(buf, found_src, found_src_len);
            buf[found_src_len] = '\0';
            set_item(st, buf, emoji_for_file(buf, found_src_len, OP_COMPILE));
            return;
        }
        if (!is_compile && found_out) {
            set_op(st, OP_LINK);
            char buf[CW_NAME_MAX];
            if (found_out_len >= sizeof(buf)) found_out_len = sizeof(buf) - 1;
            memcpy(buf, found_out, found_out_len);
            buf[found_out_len] = '\0';
            set_item(st, buf, is_object_ext(buf, found_out_len) ? "🔗" : "🔗");
            return;
        }
    }

    if (has_prefix(p, "ar ") || has_prefix(p, "ranlib ") || strstr(p, "-ar ") != NULL) {
        set_op(st, OP_LINK);
        const char *cur = p;
        while (*cur) {
            cur = skip_ws(cur);
            if (!*cur) break;
            const char *tok = cur;
            while (*cur && *cur != ' ' && *cur != '\t') cur++;
            size_t tlen = (size_t)(cur - tok);
            if (ends_with(tok, tlen, ".a") || ends_with(tok, tlen, ".la")) {
                char buf[CW_NAME_MAX];
                if (tlen >= sizeof(buf)) tlen = sizeof(buf) - 1;
                memcpy(buf, tok, tlen);
                buf[tlen] = '\0';
                set_item(st, buf, "🔗");
                return;
            }
        }
    }

    if (strstr(p, "/install ") != NULL || has_prefix(p, "install ")) {
        set_op(st, OP_INSTALL);
        st->files_count++;
        const char *last_sp = strrchr(p, ' ');
        if (last_sp && last_sp[1]) set_item(st, last_sp + 1, "🚚");
        return;
    }
}

/* Detecta warnings reales de compilacion (sin confundir flags -W...). */
static int detect_warning(const char *s) {
    if (has_prefix(s, "checking ")) return 0;
    if (strstr(s, ": warning:") != NULL) return 1;
    if (has_prefix(s, "warning:") || has_prefix(s, "WARNING:")) return 1;
    if (strstr(s, "CMake Warning") != NULL) return 1;
    return 0;
}

/* Detecta el primer error REAL (evitando ruido de make: *** Waiting... y flags -Werror). */
static const char *detect_error_trigger(const char *s, int is_stderr) {
    const char *p = skip_ws(s);
    if (!*p) return NULL;

    /* Descartar falsos positivos habituales */
    if (has_prefix(p, "checking ") || has_prefix(p, "Checking ")) return NULL;
    if (has_prefix(p, "-- Looking for ") || has_prefix(p, "-- Checking ")) return NULL;
    if (strstr(p, "Waiting for unfinished jobs") != NULL) return NULL;

    /* Configure / CMake / Meson / pkg-config (antes que ": error:" generico) */
    if (strstr(p, "configure: error:") != NULL)        return "configure error";
    if (strstr(p, "CMake Error") != NULL)              return "CMake Error";
    if (has_prefix(p, "ninja: error:"))                return "ninja error";
    if (strstr(p, "collect2: error:") != NULL)         return "collect2 link error";

    /* Compilador C/C++ (GCC/Clang) */
    if (strstr(p, ": fatal error:") != NULL)           return "fatal error";
    if (strstr(p, ": error:") != NULL)                 return "compiler error";
    if (strstr(p, "internal compiler error") != NULL)  return "internal compiler error";
    if (has_prefix(p, "error:") || has_prefix(p, "Error:")) return "error";

    /* Linker */
    if (strstr(p, "undefined reference to") != NULL)   return "undefined reference";
    if (strstr(p, "multiple definition of") != NULL)   return "multiple definition";
    if (strstr(p, "cannot find -l") != NULL)           return "missing library";
    if (strstr(p, "ld returned 1 exit status") != NULL) return "ld error";
    if (strstr(p, "DSO missing from command line") != NULL) return "DSO missing";

    /* Meson / pkg-config */
    if (has_prefix(p, "ERROR:") || strstr(p, " ERROR: ") != NULL) return "Meson/build ERROR";
    if (strstr(p, "was not found in the pkg-config") != NULL)     return "pkg-config missing";
    if (strstr(p, "No package '") != NULL && strstr(p, "' found") != NULL) return "pkg-config missing";

    /* Rust / Python / Sistema */
    if (strstr(p, "error[E") != NULL)                  return "rustc error";
    if (has_prefix(p, "Traceback (most recent call last):")) return "python traceback";
    if (strstr(p, "No space left on device") != NULL)  return "no space left";
    if (strstr(p, "Segmentation fault") != NULL)       return "segfault";
    if (strstr(p, "Cannot allocate memory") != NULL)   return "out of memory";

    /* En stderr, "No such file or directory" o "command not found" suele ser error real */
    if (is_stderr) {
        if (strstr(p, "No such file or directory") != NULL) return "file not found";
        if (strstr(p, "command not found") != NULL)         return "command not found";
        if (strstr(p, "Permission denied") != NULL)         return "permission denied";
        if (strstr(p, "No rule to make target") != NULL)    return "missing make target";
        if (has_prefix(p, "make:") && strstr(p, "*** [") != NULL) return "make target failed";
    }

    return NULL;
}

static void ring_push(cw_line_t *ring, int cap, int *head, int *count, const cw_line_t *item) {
    ring[*head] = *item;
    *head = (*head + 1) % cap;
    if (*count < cap) (*count)++;
}

void cw_parser_feed_line(cw_state_t *st, const char *raw, size_t len, int is_stderr, uint64_t now_ms) {
    char clean[CW_LINE_MAX];
    size_t clen = sanitize_line(raw, len, clean, sizeof(clean));

    st->last_out_ms = now_ms;
    st->lines_total++;
    if (is_stderr) st->lines_stderr++;

    /* Log completo opcional en streaming (sin ANSI para que sea facil de grep) */
    if (st->log_fp) {
        fwrite(clean, 1, clen, st->log_fp);
        fputc('\n', st->log_fp);
    }

    if (clen == 0) return;

    /* Detectar espacio lleno / OOM en el texto */
    if (strstr(clean, "No space left on device") != NULL) st->suspected_nospace = 1;
    if (strstr(clean, "Cannot allocate memory") != NULL)  st->suspected_oom = 1;

    /* Clasificar operacion, progreso y fichero actual */
    parse_activity(st, clean);

    int is_warn = detect_warning(clean);
    const char *err_trig = detect_error_trigger(clean, is_stderr);
    int is_err = (err_trig != NULL);

    if (is_warn) st->warn_count++;
    if (is_err)  st->err_count++;

    cw_line_t entry;
    memcpy(entry.text, clean, clen + 1);
    entry.line_no   = st->lines_total;
    entry.is_stderr = (uint8_t)(is_stderr ? 1 : 0);
    entry.is_error  = (uint8_t)(is_err ? 1 : 0);
    entry.is_warn   = (uint8_t)(is_warn ? 1 : 0);

    /* Viewport circular */
    ring_push(st->view, CW_VIEWPORT_MAX, &st->view_head, &st->view_count, &entry);

    /* Cola global y cola de stderr */
    ring_push(st->tail, CW_TAIL_MAX, &st->tail_head, &st->tail_count, &entry);
    if (is_stderr) {
        ring_push(st->err_tail, CW_STDERR_TAIL_MAX, &st->err_tail_head, &st->err_tail_count, &entry);
    }

    /* Ventana congelada del PRIMER error real */
    if (!st->first_err_found) {
        if (is_err) {
            st->first_err_found = 1;
            st->first_err_from_stderr = is_stderr ? 1 : 0;
            st->first_err_line_no = entry.line_no;
            snprintf(st->first_err_trigger, sizeof(st->first_err_trigger), "%s", err_trig);
            st->err_win_count = 0;

            /* Copiar las ultimas CW_PRE_ERR_LINES anteriores en orden cronologico */
            int start_idx = (st->pre_count < CW_PRE_ERR_LINES)
                                ? 0
                                : st->pre_head;
            for (int i = 0; i < st->pre_count && st->err_win_count < CW_ERR_WIN_MAX; i++) {
                int idx = (start_idx + i) % CW_PRE_ERR_LINES;
                st->err_win[st->err_win_count++] = st->pre_ring[idx];
            }
            /* Copiar la linea disparadora */
            if (st->err_win_count < CW_ERR_WIN_MAX) {
                st->err_win[st->err_win_count++] = entry;
            }
            st->err_post_rem = CW_POST_ERR_LINES;
            /* Si el error vino por stderr (tipico en make -j16), limitar ruido stdout de otros hilos */
            st->err_post_stdout_budget = is_stderr ? 3 : CW_POST_ERR_LINES;
        } else {
            ring_push(st->pre_ring, CW_PRE_ERR_LINES, &st->pre_head, &st->pre_count, &entry);
        }
    } else if (st->err_post_rem > 0 && st->err_win_count < CW_ERR_WIN_MAX) {
        if (!st->first_err_from_stderr || is_stderr) {
            st->err_win[st->err_win_count++] = entry;
            st->err_post_rem--;
        } else if (st->err_post_stdout_budget > 0) {
            st->err_win[st->err_win_count++] = entry;
            st->err_post_stdout_budget--;
            st->err_post_rem--;
        }
    }
}
