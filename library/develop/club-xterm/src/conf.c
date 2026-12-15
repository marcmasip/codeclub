#define _POSIX_C_SOURCE 200809L
#include "xterm.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char *trim_ws(char *s) {
    while (*s && isspace((unsigned char)*s)) s++;
    size_t n = strlen(s);
    while (n > 0 && isspace((unsigned char)s[n - 1])) s[--n] = '\0';
    return s;
}

static bool parse_bool(const char *v) {
    return strcmp(v, "1") == 0 || strcmp(v, "true") == 0 ||
           strcmp(v, "yes") == 0 || strcmp(v, "on") == 0;
}

void conf_load_user_file(win_opts_t *o) {
    if (!o) return;
    const char *xdg  = getenv("XDG_CONFIG_HOME");
    const char *home = getenv("HOME");
    char path[512];
    if (xdg && xdg[0])       snprintf(path, sizeof(path), "%s/club-xterm/config", xdg);
    else if (home && home[0]) snprintf(path, sizeof(path), "%s/.config/club-xterm/config", home);
    else return;

    FILE *f = fopen(path, "r");
    if (!f) return;

    char line[768];
    while (fgets(line, sizeof(line), f)) {
        char *hash = strchr(line, '#');
        if (hash) *hash = '\0';
        char *eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char *k = trim_ws(line);
        char *v = trim_ws(eq + 1);
        if (!k[0]) continue;

        if (strcmp(k, "atlas") == 0)       snprintf(o->atlas_path, sizeof(o->atlas_path), "%s", v);
        else if (strcmp(k, "bg") == 0)     snprintf(o->bg_spec, sizeof(o->bg_spec), "%s", v);
        else if (strcmp(k, "icon") == 0)   snprintf(o->icon_spec, sizeof(o->icon_spec), "%s", v);
        else if (strcmp(k, "title") == 0) {
            snprintf(o->title, sizeof(o->title), "%s", v);
            o->title_locked = (v[0] != '\0');
        }
        else if (strcmp(k, "cols") == 0)   o->cols = atoi(v);
        else if (strcmp(k, "rows") == 0)   o->rows = atoi(v);
        else if (strcmp(k, "opacity") == 0)    o->opacity = (float)atof(v);
        else if (strcmp(k, "bg_dim") == 0 || strcmp(k, "dim") == 0) o->bg_dim = (float)atof(v);
        else if (strcmp(k, "parallax") == 0)   o->parallax = (float)atof(v);
        else if (strcmp(k, "font_gamma") == 0) o->font_gamma = (float)atof(v);
        else if (strcmp(k, "font_boost") == 0) o->font_boost = (float)atof(v);
        else if (strcmp(k, "particles") == 0)  o->particles = parse_bool(v);
        else if (strcmp(k, "bg_pause_unfocused") == 0) o->bg_pause_unfocused = parse_bool(v);
        else if (strcmp(k, "bg_idle_ms") == 0) {
            int ms = atoi(v);
            o->bg_idle_ms = (ms > 0) ? (uint32_t)ms : 0u;
        }
        else if (strcmp(k, "cursor_blink") == 0) o->cursor_blink = parse_bool(v);
        else if (strcmp(k, "standalone") == 0) o->standalone = parse_bool(v);
        else if (strcmp(k, "fx") == 0) {
            if (strcmp(v, "off") == 0) o->fx_mode = FX_OFF;
            else if (strcmp(v, "subtle") == 0) o->fx_mode = FX_SUBTLE;
            else if (strcmp(v, "full") == 0) o->fx_mode = FX_FULL;
            else if (strcmp(v, "crt") == 0) o->fx_mode = FX_CRT;
        }
    }
    fclose(f);
}
