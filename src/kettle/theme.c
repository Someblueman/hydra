#include "style.h"

/* Built-in themes. Colours are 24-bit; a 256-colour terminal gets the nearest
 * fixed palette entry, a 16-colour one the nearest of its own sixteen. Where
 * that would lose the point of a token (a selection that ends up the colour
 * of the surface), the entry names the palette entry to use instead. `plain`
 * says how a token shows when there is no colour at all. */

const struct kt_theme kt_theme_dark = {"dark", {
    [KT_TOKEN_TEXT] = {KT_HEX(0xDCE3EA), 0, 0, 0, 0},
    [KT_TOKEN_MUTED] = {KT_HEX(0x93A1AF), 0, 0, 0, KT_DIM},
    [KT_TOKEN_FAINT] = {KT_HEX(0x7E8E9D), 0, KT_INDEX(8), 0, KT_DIM},
    [KT_TOKEN_SURFACE] = {KT_HEX(0x12181F), 0, KT_INDEX(0), 0, 0},
    [KT_TOKEN_RAISED] = {KT_HEX(0x1B242E), 0, KT_INDEX(0), 0, 0},
    [KT_TOKEN_SUNKEN] = {KT_HEX(0x0C1116), 0, KT_INDEX(0), 0, 0},
    [KT_TOKEN_SELECTION] = {KT_HEX(0x1D3644), KT_INDEX(238), KT_INDEX(4), 0, KT_REVERSE},
    [KT_TOKEN_ON_SELECTION] = {KT_HEX(0xF2F7FA), KT_INDEX(255), KT_INDEX(15), 0, 0},
    [KT_TOKEN_BORDER] = {KT_HEX(0x33414E), 0, KT_INDEX(8), 0, 0},
    [KT_TOKEN_ACCENT] = {KT_HEX(0x5CC8E8), 0, KT_INDEX(12), 0, 0},
    [KT_TOKEN_ON_ACCENT] = {KT_HEX(0x06141A), 0, KT_INDEX(0), 0, 0},
    [KT_TOKEN_SUCCESS] = {KT_HEX(0x7BD88F), 0, KT_INDEX(10), 0, 0},
    [KT_TOKEN_WARNING] = {KT_HEX(0xF2B84B), 0, KT_INDEX(11), 0, 0},
    [KT_TOKEN_DANGER] = {KT_HEX(0xF4726B), 0, KT_INDEX(9), 0, 0},
    [KT_TOKEN_INFO] = {KT_HEX(0xB79CF0), 0, KT_INDEX(14), 0, 0}
}};

const struct kt_theme kt_theme_light = {"light", {
    [KT_TOKEN_TEXT] = {KT_HEX(0x1C2630), 0, KT_INDEX(0), 0, 0},
    [KT_TOKEN_MUTED] = {KT_HEX(0x566472), 0, KT_INDEX(8), 0, KT_DIM},
    [KT_TOKEN_FAINT] = {KT_HEX(0x606E7C), 0, KT_INDEX(8), 0, KT_DIM},
    [KT_TOKEN_SURFACE] = {KT_HEX(0xFFFFFF), 0, KT_INDEX(15), 0, 0},
    [KT_TOKEN_RAISED] = {KT_HEX(0xF1F4F6), 0, KT_INDEX(15), 0, 0},
    [KT_TOKEN_SUNKEN] = {KT_HEX(0xE9EDF0), 0, KT_INDEX(7), 0, 0},
    [KT_TOKEN_SELECTION] = {KT_HEX(0xD8ECF4), KT_INDEX(195), KT_INDEX(4), 0, KT_REVERSE},
    [KT_TOKEN_ON_SELECTION] = {KT_HEX(0x0B1A22), KT_INDEX(16), KT_INDEX(15), 0, 0},
    [KT_TOKEN_BORDER] = {KT_HEX(0xC2CCD4), 0, KT_INDEX(7), 0, 0},
    [KT_TOKEN_ACCENT] = {KT_HEX(0x00708F), 0, KT_INDEX(4), 0, 0},
    [KT_TOKEN_ON_ACCENT] = {KT_HEX(0xFFFFFF), 0, KT_INDEX(15), 0, 0},
    [KT_TOKEN_SUCCESS] = {KT_HEX(0x187338), 0, KT_INDEX(2), 0, 0},
    [KT_TOKEN_WARNING] = {KT_HEX(0x8C5900), 0, KT_INDEX(3), 0, 0},
    [KT_TOKEN_DANGER] = {KT_HEX(0xBE2F2B), 0, KT_INDEX(1), 0, 0},
    [KT_TOKEN_INFO] = {KT_HEX(0x6B46C1), 0, KT_INDEX(6), 0, 0}
}};

/* Only the terminal's own sixteen colours, on its own background: whatever
 * palette the user chose stays in charge. Muted text is dim and the
 * selection is reverse video, which every palette can show. */
const struct kt_theme kt_theme_terminal = {"terminal", {
    [KT_TOKEN_MUTED] = {KT_DEFAULT, 0, 0, KT_DIM, 0},
    [KT_TOKEN_FAINT] = {KT_DEFAULT, 0, 0, KT_DIM, 0},
    [KT_TOKEN_SELECTION] = {KT_DEFAULT, 0, 0, KT_REVERSE, 0},
    [KT_TOKEN_ON_SELECTION] = {KT_DEFAULT, 0, 0, KT_BOLD, 0},
    [KT_TOKEN_BORDER] = {KT_INDEX(6), 0, 0, 0, 0},
    [KT_TOKEN_ACCENT] = {KT_INDEX(6), 0, 0, 0, 0},
    [KT_TOKEN_ON_ACCENT] = {KT_INDEX(0), 0, 0, 0, 0},
    [KT_TOKEN_SUCCESS] = {KT_INDEX(2), 0, 0, 0, 0},
    [KT_TOKEN_WARNING] = {KT_INDEX(3), 0, 0, 0, 0},
    [KT_TOKEN_DANGER] = {KT_INDEX(1), 0, 0, 0, 0},
    [KT_TOKEN_INFO] = {KT_INDEX(4), 0, 0, 0, 0}
}};
