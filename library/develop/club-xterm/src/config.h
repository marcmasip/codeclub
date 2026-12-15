#ifndef CLUB_XTERM_CONFIG_H
#define CLUB_XTERM_CONFIG_H

/* ============================================================================
 * club-xterm — Compile-time configuration (suckless-style, <1s rebuild)
 * Runtime CLI flags & optional ~/.config/club-xterm/config override these.
 * ============================================================================ */

#define CLUB_XTERM_VERSION      "0.2.0"
#define CLUB_XTERM_APP_CLASS    "club-xterm"
#define CLUB_XTERM_DEFAULT_TITLE "club-xterm"

/* Default window grid & padding (pixels) */
#define CFG_DEFAULT_COLS        110
#define CFG_DEFAULT_ROWS        32
#define CFG_PAD_X               10
#define CFG_PAD_Y               8
#define CFG_SCROLLBACK_LINES    10000

/* Default font atlas search order (first existing wins; built-in 8x16 fallback) */
#define CFG_DEFAULT_ATLAS       "assets/hack14.catlas"
#define CFG_SYS_ATLAS           "/usr/share/club-xterm/hack14.catlas"
#define CFG_DEFAULT_FONT_SIZE   14

/* Font smoothing, stem darkening & bold behavior */
#define CFG_FONT_GAMMA          1.42f   /* 1.0 = raw sRGB, 1.35-1.55 = perceptual dark-bg weight */
#define CFG_FONT_BOOST          1.04f   /* 1.0 = neutral, 1.03-1.08 = subtle stem crispness */
#define CFG_BOLD_IS_BRIGHT      1       /* 1 = SGR 1 Bold brightens ANSI 0..7 & boosts FG */

/* Opacity, background & FX defaults */
#define CFG_BG_OPACITY          0.94f   /* Terminal backdrop opacity over X11/picom */
#define CFG_BG_DEFAULT          "shader:nebula" /* "", "shader:nebula|grid|matrix|aurora", or file.gif/.glsl */
#define CFG_BG_DIM              0.62f   /* Dim background image/shader for crisp readability (0..0.96) */
#define CFG_BG_PAUSE_UNFOCUSED  1       /* 1 = pause BG shader/GIF when unfocused (0% CPU/GPU) */
#define CFG_BG_IDLE_PAUSE_MS    0u      /* 0 = keep animated BG running while focused (>0 = pause after N ms idle) */
#define CFG_PARALLAX_STRENGTH   0.0f    /* Off by default; enable via --parallax 0.4 */
#define CFG_FX_DEFAULT          0       /* 0 = off, 1 = subtle, 2 = full, 3 = crt */
#define CFG_PARTICLES_DEFAULT   1       /* 1 = GPU typing sparks (on by default) */

/* Cursor: 0 = block, 1 = bar, 2 = underline */
#define CFG_CURSOR_STYLE        0
#define CFG_CURSOR_BLINK        1       /* 1 = allow cursor blink, 0 = steady cursor */
#define CFG_CURSOR_BLINK_MS     530
#define CFG_CURSOR_BLINK_IDLE_MS 8000u  /* Settle cursor solid after N ms idle (0 = blink forever) */

/* Palette (0x00RRGGBB) — Balanced dark slate theme (muted, easy on the eyes) */
#define CFG_COL_BG              0x0A0E15u
#define CFG_COL_FG              0xC0C8D4u
#define CFG_COL_FG_BOLD         0xE2E8F0u
#define CFG_COL_CURSOR          0x68B5C4u
#define CFG_COL_CURSOR_FG       0x0A0E15u
#define CFG_COL_SEL_BG          0x233B56u
#define CFG_COL_SEL_FG          0xE8EEF6u
#define CFG_COL_SEARCH_BG       0x4A3D1Eu
#define CFG_COL_SEARCH_CUR_BG   0xD4B36Au
#define CFG_COL_SEARCH_CUR_FG   0x0A0E15u
#define CFG_COL_ACCENT          0x68B5C4u
#define CFG_COL_GOLD            0xD4B36Au
#define CFG_COL_OK              0x78B884u
#define CFG_COL_ERR             0xD46A7Au
#define CFG_COL_PANEL_BG        0x111722u
#define CFG_COL_PANEL_HOVER     0x1D293Du
#define CFG_COL_PANEL_BORDER    0x5EA8C4u
#define CFG_COL_MUTED           0x6E7C94u

/* Context menu & clipboard behavior */
#define CFG_MENU_AUTO_SHORTCUT  1       /* 1 = auto-assign [Key] shortcut by item name */
#define CFG_SELECT_TO_PRIMARY   1       /* 1 = mouse selection also updates X11 PRIMARY */
#define CFG_WORD_DELIMITERS     " \t\"'()[]{}<>|,;`"

static const unsigned int CFG_ANSI16[16] = {
    0x1A202Cu, /* 0  black */
    0xD46A7Au, /* 1  red (muted rose) */
    0x78B884u, /* 2  green (soft sage) */
    0xD4B36Au, /* 3  yellow (warm ochre) */
    0x6B9BD2u, /* 4  blue (steel blue) */
    0xB088C8u, /* 5  magenta (soft lavender) */
    0x68B5C4u, /* 6  cyan (glacier teal) */
    0xB4BDCBu, /* 7  white (soft silver-gray) */
    0x5A667Au, /* 8  bright black (slate gray) */
    0xE28694u, /* 9  bright red */
    0x94CC9Eu, /* 10 bright green */
    0xE2C886u, /* 11 bright yellow */
    0x8BB6E6u, /* 12 bright blue */
    0xC6A4DCu, /* 13 bright magenta */
    0x84CBD8u, /* 14 bright cyan */
    0xE6ECF5u, /* 15 bright white */
};

/* Cell phosphor decay FX duration (ms) */
#define CFG_CELL_FX_MS          180u

#endif /* CLUB_XTERM_CONFIG_H */
