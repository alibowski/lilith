/* --- Focus --- */
static const int sloppyfocus                       = 1;  /* 1 = focus follows the mouse pointer */
static const int bypass_surface_visibility         = 0;  /* 1 = idle inhibitors from any surface count, even invisible ones; 0 = only visible surfaces inhibit idle */

/* Background color of the empty canvas (0xRRGGBBAA). */
static const float rootcolor[]                     = COLOR(0x222222ff);

/* --- Wallpaper (leave wallpaper_path empty to disable it) --- */
static const char *wallpaper_path = "";  /* path to the image file; "" = no wallpaper */
static const int wallpaper_mode = 1;  /* 1 = wallpaper follows canvas zoom and pan, 0 = static image fitted to the monitor (see wallpaper_fit) */
static const float wallpaper_bgcolor[] = COLOR(0x222222ff);  /* fill color shown where the image does not cover the monitor */
static const int wallpaper_fit = 0;  /* mode 0 only: 0 = cover (fill and crop), 1 = contain (fit inside), other = stretch */
static const double wallpaper_zoom_strength = 1.0;  /* mode 1 only: exponent applied to the zoom factor; 1.0 = zooms with the windows, 0 = never zooms */
static const double wallpaper_pan_factor = 0.3;  /* mode 1 only: share of the canvas pan applied to the wallpaper; 1.0 = moves with windows, 0 = fixed, in between = parallax */
static const int wallpaper_edge = 1;
#define wallpaper_overscan 0.0
#define wallpaper_fade 0.6
#define wallpaper_transition 0
#define wallpaper_maxupscale 1.1
#define wallpaper_maxcrop 1.0
#define wallpaper_focus { { NULL, 0.0f, 0.0f } }

/* --- Window borders: each window has an inner and an outer border --- */

/* Inner border width in pixels. */
static const unsigned int innerborderpx = 5;

static const float focused_inner_border_color[]    = COLOR(0x00557700);  /* inner border of the focused window (0xRRGGBBAA; alpha 00 = invisible) */
static const float urgent_inner_border_color[]     = COLOR(0xff000000);  /* inner border of a window requesting attention */
static const float unfocused_inner_border_color[]  = COLOR(0x44444400);  /* inner border of unfocused windows */

/* Outer border width in pixels. */
static const unsigned int outerborderpx = 5;

static const float focused_outer_border_color[]    = COLOR(0x005577ff);  /* outer border of the focused window */
static const float urgent_outer_border_color[]     = COLOR(0xff0000ff);  /* outer border of a window requesting attention */
static const float unfocused_outer_border_color[]  = COLOR(0x444444ff);  /* outer border of unfocused windows */

/* Gap in pixels between windows when they snap to each other while being
 * moved or resized; negative values make neighbouring borders overlap. */
#define WINDOW_GAP 0

/* --- Spawn region: the rectangle drawn while dragging out an area on the
 *     empty canvas to choose where a new window opens --- */

/* Appearance: 0 = invisible, 1 = filled with SPAWNREGION_COLOR,
 * 2 = outlined using the spawnregion_* border settings below. */
#define SPAWNREGION_STYLE 1

/* Fill color for style 1 (0xRRGGBBAA). */
#define SPAWNREGION_COLOR COLOR(0x00557770)

/* Border settings used by style 2: inner border width in pixels. */
static const unsigned int spawnregion_innerborderpx  = 5;
static const unsigned int spawnregion_outerborderpx  = 5;  /* outer border width in pixels */
static const float spawnregion_inner_border_color[]  = COLOR(0x005577ff);  /* inner border color */
static const float spawnregion_outer_border_color[]  = COLOR(0x005577ff);  /* outer border color */

/* Background color (RGBA floats) behind fullscreen windows. */
static const float fullscreen_bg[]         = {0.0f, 0.0f, 0.0f, 1.0f};

#define windowradius 0
#define windowshadow 0
#define windowshadow_blur 20
#define windowshadow_color 0x00000060
#define windowshadow_offset_x 0
#define windowshadow_offset_y 6
#define blur_enable 0
#define blur_windows 1
#define blur_passes 3
#define blur_radius 5
#define blur_optimized 1
#define blur_layer_namespaces { NULL }
