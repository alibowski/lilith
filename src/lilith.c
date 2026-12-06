#include <getopt.h>
#include <libinput.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <string.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/wait.h>
#include <sys/inotify.h>
#include <time.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <drm_fourcc.h>
#include <scenefx/render/fx_renderer/fx_renderer.h>
#include <scenefx/types/wlr_scene.h>
#include <wlr/backend.h>
#include <wlr/backend/libinput.h>
#include <wlr/render/allocator.h>
#include <wlr/render/swapchain.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/types/wlr_alpha_modifier_v1.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_cursor_shape_v1.h>
#include <wlr/types/wlr_data_control_v1.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_drm.h>
#include <wlr/types/wlr_export_dmabuf_v1.h>
#include <wlr/types/wlr_ext_data_control_v1.h>
#include <wlr/types/wlr_fractional_scale_v1.h>
#include <wlr/types/wlr_gamma_control_v1.h>
#include <wlr/types/wlr_idle_inhibit_v1.h>
#include <wlr/types/wlr_idle_notify_v1.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_keyboard_group.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_linux_dmabuf_v1.h>
#include <wlr/types/wlr_linux_drm_syncobj_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_output_management_v1.h>
#include <wlr/types/wlr_output_power_management_v1.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_pointer_constraints_v1.h>
#include <wlr/types/wlr_pointer_gestures_v1.h>
#include <wlr/types/wlr_presentation_time.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_relative_pointer_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_ext_image_capture_source_v1.h>
#include <wlr/types/wlr_ext_image_copy_capture_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_server_decoration.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/types/wlr_single_pixel_buffer_v1.h>
#include <wlr/types/wlr_subcompositor.h>
#include <wlr/types/wlr_viewporter.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_xdg_activation_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/util/log.h>
#include <wlr/util/region.h>
#include <xkbcommon/xkbcommon.h>
#ifdef XWAYLAND
#include <wlr/xwayland.h>
#include <xcb/xcb.h>
#include <xcb/xcb_icccm.h>
#endif
#include <wlr/types/wlr_tablet_pad.h>
#include <wlr/types/wlr_tablet_tool.h>
#include <wlr/types/wlr_tablet_v2.h>

#include "util.h"

#define MAX(A, B)               ((A) > (B) ? (A) : (B))
#define MIN(A, B)               ((A) < (B) ? (A) : (B))
#define CLEANMASK(mask)         (mask & ~WLR_MODIFIER_CAPS)
/* ONVIEW: on a tag shown on M (it moves with the canvas); VISIBLEON: also
 * not minimised, i.e. actually shown, focusable and laid out */
#define ONVIEW(C, M)            ((M) && (C)->mon == (M) && ((C)->tags & (M)->tagset[(M)->seltags]))
#define VISIBLEON(C, M)         (ONVIEW(C, M) && !(C)->minimized)
#define LENGTH(X)               (sizeof X / sizeof X[0])
#define END(A)                  ((A) + LENGTH(A))
#define TAGMASK                 ((1u << TAGCOUNT) - 1)
#define LISTEN(E, L, H)         wl_signal_add((E), ((L)->notify = (H), (L)))
#define LISTEN_STATIC(E, H)     do { struct wl_listener *_l = ecalloc(1, sizeof(*_l)); _l->notify = (H); wl_signal_add((E), _l); } while (0)

enum { CurNormal, CurPressed, CurMove, CurResize, CurSpawnRegion };
enum { SnapLeft, SnapRight, SnapTop, SnapBottom,
	SnapTopLeft, SnapTopRight, SnapBottomLeft, SnapBottomRight };
enum { XDGShell, LayerShell, X11 };
enum { LyrBg, LyrBottom, LyrTile, LyrFloat, LyrTop, LyrFS, LyrOverlay, LyrBlock, NUM_LAYERS };
enum { ClkClient, ClkLayerShell, ClkRoot, ClkTagBar, ClkTitle, ClkStatus };
enum { SchemeNorm, SchemeSel, SchemeUrg };
typedef union {
	int i;
	uint32_t ui;
	float f;
	const void *v;
} Arg;

typedef struct {
	unsigned int click;
	unsigned int mod;
	unsigned int button;
	void (*func)(const Arg *);
	const Arg arg;
} Button;

typedef struct Monitor Monitor;
typedef struct {
	unsigned int type;

	Monitor *mon;
	struct wlr_scene_tree *scene;

	struct wlr_scene_rect *inner_border[4];
	struct wlr_scene_rect *outer_border[4];
	struct wlr_scene_shadow *shadow; /* fx.h, NULL unless windowshadow */
	struct wlr_scene_buffer *rim[4];

	struct wlr_scene_tree *scene_surface;
	struct wl_list link;
	struct wl_list flink;
	struct wlr_box geom;
	struct wlr_box prev;
	struct wlr_box bounds;
	union {
		struct wlr_xdg_surface *xdg;
		struct wlr_xwayland_surface *xwayland;
	} surface;
	struct wlr_xdg_toplevel_decoration_v1 *decoration;
	struct wl_listener commit;
	struct wl_listener map;
	struct wl_listener maximize;
	struct wl_listener unmap;
	struct wl_listener destroy;
	struct wl_listener set_title;
	struct wl_listener fullscreen;
	struct wl_listener set_decoration_mode;
	struct wl_listener destroy_decoration;
#ifdef XWAYLAND
	struct wl_listener activate;
	struct wl_listener associate;
	struct wl_listener dissociate;
	struct wl_listener configure;
	struct wl_listener set_hints;
#endif
	unsigned int bw;
	unsigned int ibw;
	unsigned int obw;
	uint32_t tags;
	int isfloating, isurgent, isfullscreen, isfakefullscreen;
	int iscentered; /* a rule asked to open it centred, without a spawn region */
	uint32_t resize;
	int saved_cx, saved_cy;
	int saved_cw, saved_ch;
	int was_on_canvas;
	int home_cx, home_cy;
	int inertia;
	double ivx, ivy;
	double irx, iry;
	uint64_t inertia_ms;
	int opening;
	int was_vis;
	struct wlr_scene_tree *open_tree;
	/* togglefillmax: geometry before filling and the filled geometry,
	 * both relative to the tag's canvas offset so panning keeps them valid */
	int fillmax;
	struct wlr_box fill_prev, fill_geom;
	unsigned int id; /* stable, for IPC */
	/* geometry animation: vis is the on-screen box last shown (layout
	 * coordinates, borders included); while geoanim is set the window is
	 * drawn between ga_from and its real place, see geoanim_begin() */
	int geoanim;
	int ga_bwp;
	uint64_t ga_start;
	struct wlr_box vis, ga_from;
	/* minimise (winctl.h): hidden, unfocusable, left out of layout */
	int minimized;
	uint64_t min_seq; /* order of minimising, newest restored first */
	struct wl_listener minimize;
	/* window controls pill (winctl.h), created on first hover */
	struct wlr_scene_buffer *ctl;
	double ctl_a, ctl_a0; /* opacity now, at the start of the fade */
	int ctl_on, ctl_fading, ctl_variant;
	uint64_t ctl_ms;
} Client;

typedef struct {
	int cx, cy;
	int saved_cx, saved_cy;
} CanvasOffset;

typedef struct {
	uint32_t mod;
	xkb_keysym_t keysym;
	void (*func)(const Arg *);
	const Arg arg;
} Key;

typedef struct {
	struct wlr_keyboard_group *wlr_group;

	int nsyms;
	const xkb_keysym_t *keysyms;
	xkb_keysym_t symbuf[16];
	uint32_t mods;
	struct wl_event_source *key_repeat_source;

	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
} KeyboardGroup;

typedef struct {
	unsigned int type;

	Monitor *mon;
	struct wlr_scene_tree *scene;
	struct wlr_scene_tree *popups;
	struct wlr_scene_layer_surface_v1 *scene_layer;
	struct wl_list link;
	int mapped;
	int fxblur; /* namespace is in blur_layer_namespaces (fx.h) */
	struct wlr_layer_surface_v1 *layer_surface;

	struct wl_listener destroy;
	struct wl_listener unmap;
	struct wl_listener surface_commit;
} LayerSurface;

typedef struct {
	struct wl_list link;
	char name[64];
	unsigned int seltags;
	uint32_t tagset[2];
	CanvasOffset *canvas;
	double zoom_scale;
	double zoom_target;
	double zoom_pan_x;
	double zoom_pan_y;
} MonitorState;

struct Monitor {
	struct wl_list link;
	struct wlr_output *wlr_output;
	struct wlr_scene_output *scene_output;
	struct wlr_scene_rect *fullscreen_bg;
	struct wl_listener frame;
	struct wl_listener destroy;
	struct wl_listener request_state;
	struct wl_listener destroy_lock_surface;
	struct wlr_session_lock_surface_v1 *lock_surface;
	struct wlr_box m;
	struct wlr_box w;
	struct wl_list layers[4];
	unsigned int seltags;
	uint32_t tagset[2];
	int gamma_lut_changed;
	int asleep;
	CanvasOffset *canvas;
	double zoom_scale;
	double zoom_target;
	double zoom_pan_x, zoom_pan_y;
	double zoom_anchor_fx, zoom_anchor_fy;
	double zoom_anchor_lx, zoom_anchor_ly;
	double zoom_anim_t;
	double zoom_start_scale;
	double zoom_start_pan_x, zoom_start_pan_y;
	int zoom_popups_dirty;
	/* zoomfit toggle: view to return to on the next zoomfit */
	int fit_active, fit_tag;
	double fit_scale, fit_prev_scale, fit_prev_pan_x, fit_prev_pan_y;
	int fit_dx, fit_dy, fit_cx, fit_cy;
	double zoom_client_scale; /* zoom factor clients were last asked to render at */
	double zoom_settle_pending; /* zoom factor the settle timer was armed for, 0 = idle */
	struct wl_event_source *zoom_settle;
	double pan_off_x, pan_off_y;
	double pan_from_x, pan_from_y;
	uint64_t pan_start_ms;
	int pan_anim;
	double pan_dur;
	const char *pan_bez;
	double tag_off_x, tag_from_x;
	uint64_t tag_start_ms;
	int tag_anim;
	struct wlr_scene_rect *wp_bg;
	struct wlr_scene_buffer *wp_img, *wp_old, *wp_blur, *wp_old_blur;
	struct wlr_scene_tree *wp_wipe;
	struct wlr_scene_buffer **wp_pieces;
	int wp_npieces;
	struct wlr_box wp_gbox[2];   /* old backdrop and image as placed: monitor-local dest */
	struct wlr_fbox wp_gsrc[2];  /* and source box, for the wipe pieces */
	int wp_valid, wp_warned;
	double wp_zoom, wp_scale, wp_tx, wp_ty;
	struct wlr_box wp_box;
	double wp_k, wp_ox, wp_oy;
	struct wlr_scene_optimized_blur *blur_node; /* fx.h: cached wallpaper blur */
	int blur_stale;
	struct wlr_scene_buffer *bar_scene;
	struct wlr_box bar_area;
	int showbar;
	int bar_vis;
	int bar_pos;
	int bar_float;
	int bar_above;
	int bar_tagx[32];
	int bar_tagw[32];
	int bar_statusx;
	int bar_statusw;
	struct wlr_buffer *bar_bufs[3];
	int bar_buf_w, bar_buf_h;
	void *bar_scratch;
	int bar_scratch_w, bar_scratch_h;
	uint32_t bar_prevtags;
	int bar_prevtags_ok;
	int bar_anim_on;
	uint64_t bar_anim_ms;
	double bar_pill_x, bar_pill_l;
	double bar_pill_fx, bar_pill_fl;
	double bar_prog;
	double bar_hanim_from;
	int bar_hanim_to;
	int bar_hanim_on;
	uint64_t bar_hanim_ms;
	int bar_pill_ok;
	float bar_w[32], bar_wfrom[32];
};

typedef struct {
	const char *name;
	float scale;
	enum wl_output_transform rr;
	int x, y;
	int resx;
	int resy;
	float rate;
	int mode;
	int adaptive;
} MonitorRule;

typedef struct {
	struct wlr_pointer_constraint_v1 *constraint;
	struct wl_listener destroy;
} PointerConstraint;

typedef struct {
	const char *id;
	const char *title;
	uint32_t tags;
	int isfloating;
	int monitor;
	int center; /* 1 = open floating at its own size, centred on screen */
} Rule;

typedef struct {
	struct wlr_scene_tree *scene;

	struct wlr_session_lock_v1 *lock;
	struct wl_listener new_surface;
	struct wl_listener unlock;
	struct wl_listener destroy;
} SessionLock;

typedef struct {
	uint32_t button;
	uint32_t state;
	void (*func)(const Arg *);
	const Arg arg;
} TabletPadButton;

typedef struct {
	uint32_t button;
	uint32_t state;
	void (*func)(const Arg *);
	const Arg arg;
} TabletButton;

static void applybounds(Client *c, struct wlr_box *bbox);
static void applyrules(Client *c);
static void placecentered(Client *c);
static int placefree(Client *c, Monitor *m, struct wlr_box *geo, double s);
static void zoom_set_at(Monitor *m, double s, double fx, double fy);
static void arrange(Monitor *m);
static void arrangelayer(Monitor *m, struct wl_list *list,
		struct wlr_box *usable_area, int exclusive);
static void arrangelayers(Monitor *m);
static void axisnotify(struct wl_listener *listener, void *data);
static void buttonpress(struct wl_listener *listener, void *data);
static void chvt(const Arg *arg);
static void checkidleinhibitor(struct wlr_surface *exclude);
static void cleanup(void);
static void cleanupmon(struct wl_listener *listener, void *data);
static void cleanuplisteners(void);
static void closemon(Monitor *m);
static void commitlayersurfacenotify(struct wl_listener *listener, void *data);
static void commitnotify(struct wl_listener *listener, void *data);
static void commitpopup(struct wl_listener *listener, void *data);
static void createdecoration(struct wl_listener *listener, void *data);
static void createidleinhibitor(struct wl_listener *listener, void *data);
static void createkeyboard(struct wlr_keyboard *keyboard);
static KeyboardGroup *createkeyboardgroup(void);
static void createlayersurface(struct wl_listener *listener, void *data);
static void createlocksurface(struct wl_listener *listener, void *data);
static void createmon(struct wl_listener *listener, void *data);
static void createnotify(struct wl_listener *listener, void *data);
static void createpointer(struct wlr_pointer *pointer);
static void createpointerconstraint(struct wl_listener *listener, void *data);
static void createpopup(struct wl_listener *listener, void *data);
static void cursorconstrain(struct wlr_pointer_constraint_v1 *constraint);
static void cursorframe(struct wl_listener *listener, void *data);
static void cursorwarptohint(void);
static void destroydecoration(struct wl_listener *listener, void *data);
static void destroydragicon(struct wl_listener *listener, void *data);
static void destroyidleinhibitor(struct wl_listener *listener, void *data);
static void destroylayersurfacenotify(struct wl_listener *listener, void *data);
static void destroylock(SessionLock *lock, int unlocked);
static void destroylocksurface(struct wl_listener *listener, void *data);
static void destroynotify(struct wl_listener *listener, void *data);
static void destroypointerconstraint(struct wl_listener *listener, void *data);
static void destroysessionlock(struct wl_listener *listener, void *data);
static void destroykeyboardgroup(struct wl_listener *listener, void *data);
static Monitor *dirtomon(enum wlr_direction dir);
static void focusclient(Client *c, int lift);
static void focusmon(const Arg *arg);
static void focusstack(const Arg *arg);
static void focusstackcenter(const Arg *arg);
static void pantoclient(Client *c);
static void focusdir(const Arg *arg);
static Client *focustop(Monitor *m);
static void fullscreennotify(struct wl_listener *listener, void *data);
static void gpureset(struct wl_listener *listener, void *data);
static void handlesig(int signo);
static void inputdevice(struct wl_listener *listener, void *data);
static void updatecapabilities(void);
static int keybinding(uint32_t mods, xkb_keysym_t sym);
static void keypress(struct wl_listener *listener, void *data);
static void keypressmod(struct wl_listener *listener, void *data);
static int keyrepeat(void *data);
static void killclient(const Arg *arg);
static void minimizeclient(const Arg *arg);
static void restoreminimized(const Arg *arg);
static void minimizenotify(struct wl_listener *listener, void *data);
static int winctl_press(uint32_t button, uint32_t mods);
static void winctl_restore(Client *c);
static void winctl_minimize(Client *c);
static void winctl_cleanup(void);
static void winctl_reveal(Client *c);
static int winctl_grab;
static void locksession(struct wl_listener *listener, void *data);
static void mapnotify(struct wl_listener *listener, void *data);
static void maximizenotify(struct wl_listener *listener, void *data);
static void motionabsolute(struct wl_listener *listener, void *data);
static void motionnotify(uint32_t time, struct wlr_input_device *device, double sx,
		double sy, double sx_unaccel, double sy_unaccel);
static void motionrelative(struct wl_listener *listener, void *data);
static void moveresize(const Arg *arg);
static void outputmgrapply(struct wl_listener *listener, void *data);
static void outputmgrapplyortest(struct wlr_output_configuration_v1 *config, int test);
static void outputmgrtest(struct wl_listener *listener, void *data);
static void pointerfocus(Client *c, struct wlr_surface *surface,
		double sx, double sy, uint32_t time);
static void printstatus(void);
static void powermgrsetmode(struct wl_listener *listener, void *data);
static void quit(const Arg *arg);
static void rendermon(struct wl_listener *listener, void *data);
static void requestdecorationmode(struct wl_listener *listener, void *data);
static void requeststartdrag(struct wl_listener *listener, void *data);
static void requestmonstate(struct wl_listener *listener, void *data);
static void resize(Client *c, struct wlr_box geo, int interact);
static void run(char *startup_cmd);
static void setcursor(struct wl_listener *listener, void *data);
static void setcursorshape(struct wl_listener *listener, void *data);
static void setfloating(Client *c, int floating);
static void setfullscreen(Client *c, int fullscreen);
static void setmon(Client *c, Monitor *m, uint32_t newtags);
static void setpsel(struct wl_listener *listener, void *data);
static void setsel(struct wl_listener *listener, void *data);
static void setup(void);
static void spawn(const Arg *arg);
static void startdrag(struct wl_listener *listener, void *data);
static void tag(const Arg *arg);
static void tagmon(const Arg *arg);
static void togglefullscreen(const Arg *arg);
static void togglefillmax(const Arg *arg);
static void fillmax_toggle(Client *c);
static int fillmax_active(Client *c);
static void fillmax_clear(Client *c);
static void togglefakefullscreen(const Arg *arg);
static void snaptoposition(const Arg *arg);
static void toggletag(const Arg *arg);
static void togglebar(const Arg *arg);
static void barsetpos(const Arg *arg);
static void barcyclepos(const Arg *arg);
static void togglebarfloat(const Arg *arg);
static void togglebarlayer(const Arg *arg);
static void barspawn(const Arg *arg);
static void toggleview(const Arg *arg);
static void unlocksession(struct wl_listener *listener, void *data);
static void unmaplayersurfacenotify(struct wl_listener *listener, void *data);
static void unmapnotify(struct wl_listener *listener, void *data);
static void updatemons(struct wl_listener *listener, void *data);
static void updatetitle(struct wl_listener *listener, void *data);
static void urgent(struct wl_listener *listener, void *data);
static void view(const Arg *arg);
static void virtualkeyboard(struct wl_listener *listener, void *data);
static void destroyvirtualkeyboard(struct wl_listener *listener, void *data);
static void virtualpointer(struct wl_listener *listener, void *data);
static Monitor *xytomon(double x, double y);
static void xytonode(double x, double y, struct wlr_surface **psurface,
		Client **pc, LayerSurface **pl, double *nx, double *ny);
static int getcurrenttag(Monitor *m);
static void canvas_move_window(Client *c, int x, int y);
static void snap_edges(Client *c, Monitor *m, int *nx, int *ny);
static void resize_magnetically(Client *c, Monitor *m, struct wlr_box *geo);
static void homecanvas(const Arg *arg);
static void movecanvas(const Arg *arg);
static void movewinbykeys(const Arg *arg);
static void resizewinbykeys(const Arg *arg);
static void movecanvasmouse(const Arg *arg);
static void centerwindow(const Arg *arg);
static void bringintoview(Client *c);
static void save_canvas_positions(Monitor *m);
static void restore_canvas_positions(Monitor *m);
static void zoom(const Arg *arg);
static void zoomreset(const Arg *arg);
static void zoomfit(const Arg *arg);
static void zoom_apply(Monitor *m);
static void zoom_update_scene_client(Client *c);
static void zoom_notify_client(Client *c);
static int zoom_settle_cb(void *data);
static void zoom_scale_buffers(struct wlr_scene_buffer *buf, int sx, int sy, void *data);
static void zoom_frame(Monitor *m);
static double bezier_ease(const char *spec, double t);
static void canvas_shift(Monitor *m, int dx, int dy, int animate);
static void canvas_glide(Monitor *m, int dx, int dy, double dur, const char *bez);
static void glidetoclient(Monitor *m, Client *c);
static uint64_t lilith_monotonic_ms(void);
static void pan_anim_cancel(Monitor *m);
static void pan_anim_step(Monitor *m);
static void closeanim_start(Client *c);
static void geoanim_begin(Client *c);
static void geoanim_end(Client *c);
static void geoanim_step(Monitor *m);
static void closeanim_step(Monitor *m);
static void closeanim_flush(Monitor *m);
static void openanim_reveal(Client *c);
static void openanim_start(Client *c);
static void spawnregion_reveal(const struct wlr_box *geo);
static void openanim_abort(Client *c);
static void tagopen_start(Monitor *m);
static void tagslide_capture(Monitor *m, int dir, uint32_t newtags);
static void tagslide_start(Monitor *m, int dir);
static void tagslide_step(Monitor *m);
static void inertia_grab_begin(Client *c);
static void inertia_sample(int x, int y);
static void inertia_release(Client *c);
static void inertia_step(Monitor *m);
static void canvas_inertia_grab_begin(void);
static void canvas_inertia_release(Monitor *m);
static void canvas_inertia_step(Monitor *m);
static void popup_zoom_commit(struct wl_listener *listener, void *data);
static void popup_zoom_destroy(struct wl_listener *listener, void *data);
static void spawnregion(const Arg *arg);
static void spawnregion_update_rect(void);
static void spawnregion_finish(void);
static void createtablet(struct wlr_input_device *device);
static void destroytablet(struct wl_listener *listener, void *data);
static void destroytabletpad(struct wl_listener *listener, void *data);
static void destroytabletsurfacenotify(struct wl_listener *listener, void *data);
static void destroytablettool(struct wl_listener *listener, void *data);
static void tablettoolmotion(struct wlr_tablet_v2_tablet_tool *tool, bool change_x, bool change_y, double x, double y, double dx, double dy);
static void tablettoolproximity(struct wl_listener *listener, void *data);
static void tabletpadbutton(struct wl_listener *listener, void *data);
static void tablettoolaxis(struct wl_listener *listener, void *data);
static void tablettoolbutton(struct wl_listener *listener, void *data);
static void tablettooltip(struct wl_listener *listener, void *data);

static pid_t child_pid = -1;
static int locked;
static void *exclusive_focus;
static struct wl_display *dpy;
static struct wl_event_loop *event_loop;
static struct wlr_backend *backend;
static struct wlr_scene *scene;
static struct wlr_scene_tree *layers[NUM_LAYERS];
static struct wlr_scene_tree *drag_icon;
static const int layermap[] = { LyrBg, LyrBottom, LyrTop, LyrOverlay };
static struct wlr_renderer *drw;
static struct wlr_allocator *alloc;
static struct wlr_compositor *compositor;
static struct wlr_session *session;

static struct wlr_tablet_manager_v2 *tablet_mgr;
static struct wlr_tablet_v2_tablet *tablet = NULL;
static struct wlr_tablet_v2_tablet_tool *tablet_tool = NULL;
static struct wlr_tablet_v2_tablet_pad *tablet_pad = NULL;
static struct wlr_surface *tablet_curr_surface = NULL;
static struct wl_listener destroy_tablet_surface_listener = {.notify = destroytabletsurfacenotify};

static struct wl_listener tablet_device_destroy = {.notify = destroytablet};
static struct wl_listener tablet_pad_destroy = {.notify = destroytabletpad};
static struct wl_listener tablet_pad_button = {.notify = tabletpadbutton};
static struct wl_listener tablet_tool_axis = {.notify = tablettoolaxis};
static struct wl_listener tablet_tool_button = {.notify = tablettoolbutton};
static struct wl_listener tablet_tool_destroy = {.notify = destroytablettool};
static struct wl_listener tablet_tool_proximity = {.notify = tablettoolproximity};
static struct wl_listener tablet_tool_tip = {.notify = tablettooltip};

static struct wlr_xdg_shell *xdg_shell;
static struct wlr_xdg_activation_v1 *activation;
static struct wlr_xdg_decoration_manager_v1 *xdg_decoration_mgr;
static struct wl_list clients;
static struct wl_list fstack;
static struct wlr_idle_notifier_v1 *idle_notifier;
static struct wlr_idle_inhibit_manager_v1 *idle_inhibit_mgr;
static struct wlr_layer_shell_v1 *layer_shell;
static struct wlr_output_manager_v1 *output_mgr;
static struct wlr_virtual_keyboard_manager_v1 *virtual_keyboard_mgr;
static struct wlr_virtual_pointer_manager_v1 *virtual_pointer_mgr;
static struct wlr_cursor_shape_manager_v1 *cursor_shape_mgr;
static struct wlr_output_power_manager_v1 *power_mgr;

static struct wlr_pointer_constraints_v1 *pointer_constraints;
static struct wlr_pointer_gestures_v1 *pointer_gestures;
static struct wlr_relative_pointer_manager_v1 *relative_pointer_mgr;
static struct wlr_pointer_constraint_v1 *active_constraint;

static struct wlr_cursor *cursor;
static struct wlr_xcursor_manager *cursor_mgr;

static struct wlr_scene_rect *root_bg;
static struct wlr_session_lock_manager_v1 *session_lock_mgr;
static struct wlr_scene_rect *locked_bg;
static struct wlr_session_lock_v1 *cur_lock;

static struct wlr_seat *seat;
static KeyboardGroup *kb_group;
static unsigned int nvirtkeyboards;
static unsigned int cursor_mode;
static Client *grabc;
static int grabcx, grabcy;
static double resize_grab_world_x = 0.0;
static double resize_grab_world_y = 0.0;
static int resize_snap_x_target = 0;
static int resize_snap_y_target = 0;
typedef struct {
	struct wl_list link;
	struct wl_listener commit;
	struct wl_listener destroy;
	Client *client;
	struct wlr_xdg_popup *popup;
	struct wlr_scene_node *node;
} PopupZoomData;
static struct wl_list popup_zoom_list;

static int canvas_panning = 0;
static double canvas_pan_last_x = 0, canvas_pan_last_y = 0;
static float canvas_pan_multiplier = 1.0f;
static float canvas_pan_accum_x = 0.0f, canvas_pan_accum_y = 0.0f;
static int spawnregion_active = 0;
static double spawnregion_x1 = 0, spawnregion_y1 = 0;
static double spawnregion_x2 = 0, spawnregion_y2 = 0;
static struct wlr_scene_rect *spawnregion_rect = NULL;
static struct wlr_box pending_spawn_geo = {0};
static int has_pending_spawn_geo = 0;
Client *waiting_geo_client = NULL;

static struct wlr_output_layout *output_layout;
static struct wlr_box sgeom;
static struct wl_list mons;
static Monitor *selmon;
static struct wl_list savedstates;

static struct wl_listener cursor_axis = {.notify = axisnotify};
static struct wl_listener cursor_button = {.notify = buttonpress};
static struct wl_listener cursor_frame = {.notify = cursorframe};
static struct wl_listener cursor_motion = {.notify = motionrelative};
static struct wl_listener cursor_motion_absolute = {.notify = motionabsolute};
static struct wl_listener gpu_reset = {.notify = gpureset};
static struct wl_listener layout_change = {.notify = updatemons};
static struct wl_listener new_idle_inhibitor = {.notify = createidleinhibitor};
static struct wl_listener new_input_device = {.notify = inputdevice};
static struct wl_listener new_virtual_keyboard = {.notify = virtualkeyboard};
static struct wl_listener new_virtual_pointer = {.notify = virtualpointer};
static struct wl_listener new_pointer_constraint = {.notify = createpointerconstraint};
static struct wl_listener new_output = {.notify = createmon};
static struct wl_listener new_xdg_toplevel = {.notify = createnotify};
static struct wl_listener new_xdg_popup = {.notify = createpopup};
static struct wl_listener new_xdg_decoration = {.notify = createdecoration};
static struct wl_listener new_layer_surface = {.notify = createlayersurface};
static struct wl_listener output_mgr_apply = {.notify = outputmgrapply};
static struct wl_listener output_mgr_test = {.notify = outputmgrtest};
static struct wl_listener output_power_mgr_set_mode = {.notify = powermgrsetmode};
static struct wl_listener request_activate = {.notify = urgent};
static struct wl_listener request_cursor = {.notify = setcursor};
static struct wl_listener request_set_psel = {.notify = setpsel};
static struct wl_listener request_set_sel = {.notify = setsel};
static struct wl_listener request_set_cursor_shape = {.notify = setcursorshape};
static struct wl_listener request_start_drag = {.notify = requeststartdrag};
static struct wl_listener start_drag = {.notify = startdrag};
static struct wl_listener new_session_lock = {.notify = locksession};

#ifdef XWAYLAND
static void activatex11(struct wl_listener *listener, void *data);
static void associatex11(struct wl_listener *listener, void *data);
static void configurex11(struct wl_listener *listener, void *data);
static void createnotifyx11(struct wl_listener *listener, void *data);
static void dissociatex11(struct wl_listener *listener, void *data);
static void sethints(struct wl_listener *listener, void *data);
static void xwaylandready(struct wl_listener *listener, void *data);
static struct wl_listener new_xwayland_surface = {.notify = createnotifyx11};
static struct wl_listener xwayland_ready = {.notify = xwaylandready};
static struct wlr_xwayland *xwayland;
#endif

#define SCROLL_UP 0x14b
#define SCROLL_DOWN 0x14c

/* Live colours: a config may bind its colour arrays to keys of a plain-text
 * palette file ("key RRGGBB" per line, e.g. rendered by pywal). When
 * LIVECOLORS_FILE is defined, lilith loads the file at startup and reloads it
 * whenever it is rewritten, recolouring borders, background and bar in place. */
typedef struct {
	const char *key;   /* palette key, e.g. "background", "color4" */
	float *f;          /* float[4] RGBA target, or NULL */
	uint32_t *u;       /* 0xRRGGBBAA target, or NULL */
	uint8_t alpha;     /* alpha applied to the loaded colour */
} LiveColor;

/* Window controls pill colours (winctl.h); a config may bind them to the
 * live palette (background, foreground, urgent). */
static float wincontrols_bg[4]    = { 0.12f, 0.12f, 0.14f, 1.0f };
static float wincontrols_fg[4]    = { 0.88f, 0.88f, 0.88f, 1.0f };
static float wincontrols_close[4] = { 0.88f, 0.42f, 0.46f, 1.0f };

#include "config.h"

#if SPAWNREGION_STYLE == 2
static struct wlr_scene_rect *spawnregion_border[8] = {NULL, NULL, NULL, NULL, NULL, NULL, NULL, NULL};
#endif

#ifndef tagslide
#define tagslide 1.0
#endif
#ifndef tagfadeout
#define tagfadeout 1.0
#endif

#ifndef zoomnearest
#define zoomnearest 0
#endif
#ifndef zoomclientscale
#define zoomclientscale 0
#endif
#ifndef zoomclientscalemin
#define zoomclientscalemin 0.25
#endif
#ifndef zoomsettlems
#define zoomsettlems 120
#endif

/* Focus glide (focusdir, focusstackcenter): the canvas pans so the newly
 * focused window ends up centred. Falls back to the canvas pan settings. */
#ifndef focusglide
#define focusglide animatecanvas
#endif

/* Window open: fraction of openduration after which the window is fully
 * opaque (linear ramp); 0 = opacity follows openbezier like the scale. */
#ifndef openalphaend
#define openalphaend 0.0
#endif
#ifndef focusglideduration
#define focusglideduration canvasduration
#endif
#ifndef focusglidebezier
#define focusglidebezier canvasbezier
#endif

/* Move/resize animation for programmatic geometry changes (togglefillmax,
 * fullscreen, keyboard move/resize); interactive drags are never animated. */
#ifndef animatemove
#define animatemove 1
#endif
#ifndef moveduration
#define moveduration 0.3
#endif
#ifndef movebezier
#define movebezier ".05,.9,.2,1"
#endif
#ifndef animatekeymove
#define animatekeymove animatemove
#endif

/* Minimise: the window shrinks and fades into the top centre of its monitor
 * (where the bar/notch is); restoring plays it backwards, decelerating. */
#ifndef minimizeduration
#define minimizeduration 0.2  /* 0 = no animation */
#endif
#ifndef minimizebezier
#define minimizebezier ".3,0,.8,.15"
#endif
#ifndef restorebezier
#define restorebezier ".05,.7,.1,1"
#endif
#ifndef minimizescale
#define minimizescale 0.2
#endif

/* Window controls (winctl.h): a pill of three round buttons (minimise,
 * maximise, close) that fades in at the top-right corner of a window while
 * the pointer is near its top edge. Only for windows lilith decorates
 * (server-side decorations, X11); client-decorated windows keep their own. */
#ifndef wincontrols
#define wincontrols 1
#endif
#ifndef wincontrols_zone
#define wincontrols_zone 44  /* px from the top edge that reveal the pill */
#endif
#ifndef wincontrols_fadein
#define wincontrols_fadein 0.12
#endif
#ifndef wincontrols_fadeout
#define wincontrols_fadeout 0.2
#endif

#include "client.h"
#include "fx.h"
#include "wallpaper.h"
#include "bar.h"
#include "ipc.h"

void
applybounds(Client *c, struct wlr_box *bbox)
{
	c->geom.width = MAX(1 + 2 * (int)c->bw, c->geom.width);
	c->geom.height = MAX(1 + 2 * (int)c->bw, c->geom.height);

	if (c->geom.x >= bbox->x + bbox->width)
		c->geom.x = bbox->x + bbox->width - c->geom.width;
	if (c->geom.y >= bbox->y + bbox->height)
		c->geom.y = bbox->y + bbox->height - c->geom.height;
	if (c->geom.x + c->geom.width <= bbox->x)
		c->geom.x = bbox->x;
	if (c->geom.y + c->geom.height <= bbox->y)
		c->geom.y = bbox->y;
}

void
applyrules(Client *c)
{
	const char *appid, *title;
	uint32_t newtags = 0;
	int i;
	const Rule *r;
	Monitor *mon = selmon, *m;

	appid = client_get_appid(c);
	title = client_get_title(c);

	for (r = rules; r < END(rules); r++) {
		if ((!r->title || strstr(title, r->title))
				&& (!r->id || strstr(appid, r->id))) {
			c->isfloating = r->isfloating;
			c->iscentered |= r->center;
			newtags |= r->tags;
			i = 0;
			wl_list_for_each(m, &mons, link) {
				if (r->monitor == i++)
					mon = m;
			}
		}
	}

	c->isfloating |= client_is_float_type(c);
	setmon(c, mon, newtags);
}

/* Open c floating at its own size, centred on the visible part of its
 * monitor's work area (also when zoomed), instead of waiting for a spawn
 * region to be drawn. */
void
placecentered(Client *c)
{
	Monitor *m = c->mon ? c->mon : selmon;
	struct wlr_box geo = c->geom;
	double s, cx, cy;
	int offscreen;

	if (!m)
		return;
	s = fabs(m->zoom_scale) >= 1e-9 ? m->zoom_scale : 1.0;
	cx = m->w.x + m->w.width / 2.0;
	cy = m->w.y + m->w.height / 2.0;
	if (fabs(s - 1.0) >= 1e-9) {
		cx = (cx - m->zoom_pan_x) / s;
		cy = (cy - m->zoom_pan_y) / s;
	}
	geo.x = (int)lround(cx - geo.width / 2.0);
	/* taller than the work area: keep its top (title, tabs) on screen */
	geo.y = geo.height * s > m->w.height
			? (int)lround(cy - m->w.height / (2.0 * s))
			: (int)lround(cy - geo.height / 2.0);
	offscreen = placefree(c, m, &geo, s);
	c->isfloating = 1;
	resize(c, geo, 0);
	if (offscreen)
		glidetoclient(m, c);
}

static long
boxoverlap(struct wlr_box a, struct wlr_box b)
{
	long w = MIN(a.x + a.width, b.x + b.width) - MAX(a.x, b.x);
	long h = MIN(a.y + a.height, b.y + b.height) - MAX(a.y, b.y);
	return w > 0 && h > 0 ? w * h : 0;
}

static long
spotoverlap(Client *c, Monitor *m, struct wlr_box t, int gap)
{
	Client *o;
	struct wlr_box ob;
	long ov = 0;

	wl_list_for_each(o, &clients, link) {
		if (o == c || o->mon != m || !VISIBLEON(o, m) || o->minimized)
			continue;
		ob = o->geom;
		ob.x -= gap;
		ob.y -= gap;
		ob.width += 2 * gap;
		ob.height += 2 * gap;
		ov += boxoverlap(t, ob);
	}
	return ov;
}

static long
bestspot(Client *c, Monitor *m, struct wlr_box area, struct wlr_box *geo, int gap)
{
	const int step = 24;
	struct wlr_box t = *geo, best = *geo;
	long bestov = -1, ov;
	double bestd = 0, d;
	int x, y;

	for (y = area.y; y + geo->height <= area.y + area.height; y += step) {
		for (x = area.x; x + geo->width <= area.x + area.width; x += step) {
			t.x = x;
			t.y = y;
			ov = spotoverlap(c, m, t, gap);
			d = hypot(x - geo->x, y - geo->y);
			if (bestov < 0 || ov < bestov || (ov == bestov && d < bestd)) {
				best = t;
				bestov = ov;
				bestd = d;
			}
		}
	}
	if (bestov >= 0)
		*geo = best;
	return bestov;
}

int
placefree(Client *c, Monitor *m, struct wlr_box *geo, double s)
{
	const int gap = 12;
	struct wlr_box area, wide, onscreen = *geo, offscreen = *geo;
	long ov;

	area.x = (int)lround((m->w.x - m->zoom_pan_x) / s) + gap;
	area.y = (int)lround((m->w.y - m->zoom_pan_y) / s) + gap;
	area.width = (int)lround(m->w.width / s) - 2 * gap;
	area.height = (int)lround(m->w.height / s) - 2 * gap;
	if (fabs(s - 1.0) < 1e-9) {
		area.x = m->w.x + gap;
		area.y = m->w.y + gap;
	}
	if (geo->width > area.width || geo->height > area.height)
		return 0;
	if (spotoverlap(c, m, *geo, 0) == 0)
		return 0;

	ov = bestspot(c, m, area, &onscreen, gap);
	if (ov == 0) {
		*geo = onscreen;
		return 0;
	}
	wide = area;
	wide.x -= area.width;
	wide.y -= area.height;
	wide.width *= 3;
	wide.height *= 3;
	if (bestspot(c, m, wide, &offscreen, gap) == 0) {
		*geo = offscreen;
		return 1;
	}
	if (ov >= 0 && ov < spotoverlap(c, m, *geo, 0))
		*geo = onscreen;
	return 0;
}

void
arrange(Monitor *m)
{
	Client *c;

	if (!m->wlr_output->enabled)
		return;

	wl_list_for_each(c, &clients, link) {
		if (c->mon == m) {
			wlr_scene_node_set_enabled(&c->scene->node, VISIBLEON(c, m) && c != waiting_geo_client && !c->opening);
			client_set_suspended(c, !VISIBLEON(c, m));
		}
	}

	wlr_scene_node_set_enabled(&m->fullscreen_bg->node,
			(c = focustop(m)) && c->isfullscreen);

	wl_list_for_each(c, &clients, link) {
		if (c->mon != m || c->scene->node.parent == layers[LyrFS])
			continue;

		if (c->isfloating)
			wlr_scene_node_reparent(&c->scene->node, layers[LyrTile]);
	}

	zoom_apply(m);
	motionnotify(0, NULL, 0, 0, 0, 0);
	checkidleinhibitor(NULL);
}

void
arrangelayer(Monitor *m, struct wl_list *list, struct wlr_box *usable_area, int exclusive)
{
	LayerSurface *l;
	struct wlr_box full_area = m->m;

	wl_list_for_each(l, list, link) {
		struct wlr_layer_surface_v1 *layer_surface = l->layer_surface;

		if (!layer_surface->initialized)
			continue;

		if (exclusive != (layer_surface->current.exclusive_zone > 0))
			continue;

		wlr_scene_layer_surface_v1_configure(l->scene_layer, &full_area, usable_area);
		wlr_scene_node_set_position(&l->popups->node, l->scene->node.x, l->scene->node.y);
	}
}

void
arrangelayers(Monitor *m)
{
	int i;
	struct wlr_box usable_area = m->m;
	LayerSurface *l;
	uint32_t layers_above_shell[] = {
		ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY,
		ZWLR_LAYER_SHELL_V1_LAYER_TOP,
	};
	if (!m->wlr_output->enabled)
		return;

	bar_reserve(m, &usable_area);

	for (i = 3; i >= 0; i--)
		arrangelayer(m, &m->layers[i], &usable_area, 1);

	if (!wlr_box_equal(&usable_area, &m->w)) {
		m->w = usable_area;
		arrange(m);
	}

	for (i = 3; i >= 0; i--)
		arrangelayer(m, &m->layers[i], &usable_area, 0);

	/* A layer that held the keyboard exclusively but has since dropped it
	 * while staying mapped (the shell's notch after the launcher closes):
	 * hand the keyboard back, otherwise focusclient() keeps refusing every
	 * window until some layer happens to unmap. */
	for (i = 0; i < 4 && exclusive_focus; i++) {
		wl_list_for_each(l, &m->layers[i], link) {
			if (l != exclusive_focus)
				continue;
			if (!l->layer_surface->current.keyboard_interactive || !l->mapped) {
				exclusive_focus = NULL;
				if (l->layer_surface->surface == seat->keyboard_state.focused_surface)
					focusclient(focustop(selmon), 1);
			}
			break;
		}
	}

	for (i = 0; i < (int)LENGTH(layers_above_shell); i++) {
		wl_list_for_each_reverse(l, &m->layers[layers_above_shell[i]], link) {
			if (locked || !l->layer_surface->current.keyboard_interactive || !l->mapped)
				continue;
			focusclient(NULL, 0);
			exclusive_focus = l;
			client_notify_enter(l->layer_surface->surface, wlr_seat_get_keyboard(seat));
			return;
		}
	}
}

void
axisnotify(struct wl_listener *listener, void *data)
{
	unsigned int click;
	Client *c;
	LayerSurface *l;
	struct wlr_pointer_axis_event *event = data;
	struct wlr_keyboard *keyboard;
	uint32_t mods;
	const Button *b;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

	click = ClkRoot;
	xytonode(cursor->x, cursor->y, NULL, &c, &l, NULL, NULL);
	if (c)
		click = ClkClient;
	else if (l)
		click = ClkLayerShell;

	keyboard = wlr_seat_get_keyboard(seat);
	mods = keyboard ? wlr_keyboard_get_modifiers(keyboard) : 0;

	if (bar_hover && event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL) {
		unsigned int bbtn = (event->delta > 0 || event->delta_discrete > 0)
				? SCROLL_DOWN : SCROLL_UP;
		bar_click(bar_hover, cursor->x, cursor->y, bbtn, mods);
		return;
	}

	/* Touchpad (finger) scrolling sends many small deltas: a zoom step per
	 * event made it jumpy. On empty canvas it pans instead (like dragging
	 * the canvas); with Super it zooms smoothly around the cursor. Mouse
	 * wheels keep the scroll bindings below. */
	if (event->source == WL_POINTER_AXIS_SOURCE_FINGER && !locked) {
		Monitor *m = xytomon(cursor->x, cursor->y);
		if (m && CLEANMASK(mods) == CLEANMASK(MODKEY)) {
			if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL)
				zoom_set_at(m, m->zoom_scale * exp(-event->delta * 0.006),
						cursor->x, cursor->y);
			return;
		}
		if (m && click == ClkRoot && !mods) {
			static double accx, accy;
			double s = m->zoom_scale > 1e-9 ? m->zoom_scale : 1.0;
			int dx, dy;
			if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL)
				accy -= event->delta / s;
			else
				accx -= event->delta / s;
			dx = (int)accx;
			dy = (int)accy;
			accx -= dx;
			accy -= dy;
			if (dx || dy)
				canvas_shift(m, dx, dy, 0);
			return;
		}
	}

	if (event->orientation == WL_POINTER_AXIS_VERTICAL_SCROLL) {
		unsigned int btn = (event->delta > 0 || event->delta_discrete > 0)
				? SCROLL_DOWN : SCROLL_UP;
		for (b = buttons; b < END(buttons); b++) {
			if (CLEANMASK(mods) == CLEANMASK(b->mod)
					&& btn == b->button && click == b->click && b->func) {
				b->func(&b->arg);
				return;
			}
		}
	}

	wlr_seat_pointer_notify_axis(seat,
			event->time_msec, event->orientation, event->delta,
			event->delta_discrete, event->source, event->relative_direction);
}

void
buttonpress(struct wl_listener *listener, void *data)
{
	int inertia_go =0;
	unsigned int click;
	struct wlr_pointer_button_event *event = data;
	struct wlr_keyboard *keyboard;
	uint32_t mods;
	Client *c;
	LayerSurface *l;
	const Button *b;
	Monitor *barmon;

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

	click = ClkRoot;
	xytonode(cursor->x, cursor->y, NULL, &c, &l, NULL, NULL);
	barmon = bar_hover;
	if (c)
		click = ClkClient;
	else if (l)
		click = ClkLayerShell;
	wlr_log(WLR_DEBUG, "buttonpress: c=%p l=%p click=%u (0=Client,1=LayerShell,2=Root)", (void*)c, (void*)l, click);

	switch (event->state) {
	case WL_POINTER_BUTTON_STATE_PRESSED:
		cursor_mode = CurPressed;
		selmon = xytomon(cursor->x, cursor->y);
		if (locked)
			break;

		if (barmon) {
			keyboard = wlr_seat_get_keyboard(seat);
			mods = keyboard ? wlr_keyboard_get_modifiers(keyboard) : 0;
			bar_click(barmon, cursor->x, cursor->y, event->button, mods);
			return;
		}

		if (spawnregion_active && event->button == BTN_LEFT) {
			spawnregion_x1 = cursor->x;
			spawnregion_y1 = cursor->y;
			spawnregion_x2 = cursor->x;
			spawnregion_y2 = cursor->y;
#if SPAWNREGION_STYLE == 2
			{
				int i;
				for (i = 0; i < 4; i++) {
					if (!spawnregion_border[i]) {
						const float *oc = spawnregion_outer_border_color;
						spawnregion_border[i] = wlr_scene_rect_create(layers[LyrBlock],
							1, 1, (float[4]){oc[0], oc[1], oc[2], oc[3]});
					}
				}
				for (i = 4; i < 8; i++) {
					if (!spawnregion_border[i]) {
						const float *ic = spawnregion_inner_border_color;
						spawnregion_border[i] = wlr_scene_rect_create(layers[LyrBlock],
							1, 1, (float[4]){ic[0], ic[1], ic[2], ic[3]});
					}
				}
			}
#else
			if (!spawnregion_rect)
#  if SPAWNREGION_STYLE == 1
				spawnregion_rect = wlr_scene_rect_create(layers[LyrBlock],
					1, 1, (float[4])SPAWNREGION_COLOR);
#  else
				spawnregion_rect = wlr_scene_rect_create(layers[LyrBlock],
					1, 1, (float[4]){0.2f, 0.5f, 1.0f, 0.0f});
#  endif
			wlr_scene_node_set_position(&spawnregion_rect->node,
				(int)spawnregion_x1, (int)spawnregion_y1);
			wlr_scene_rect_set_size(spawnregion_rect, 1, 1);
			wlr_scene_node_set_enabled(&spawnregion_rect->node, 1);
#endif
			cursor_mode = CurSpawnRegion;
			return;
		}

		keyboard = wlr_seat_get_keyboard(seat);
		mods = keyboard ? wlr_keyboard_get_modifiers(keyboard) : 0;

		/* window controls pill (winctl.h) */
		if (winctl_press(event->button, mods))
			return;

		xytonode(cursor->x, cursor->y, NULL, &c, NULL, NULL, NULL);
		if (click == ClkClient && (!client_is_unmanaged(c) || client_wants_focus(c)))
			focusclient(c, 1);
		for (b = buttons; b < END(buttons); b++) {
			if (CLEANMASK(mods) == CLEANMASK(b->mod) &&
					event->button == b->button && click == b->click && b->func) {
				b->func(&b->arg);
				return;
			}
		}
		break;
	case WL_POINTER_BUTTON_STATE_RELEASED:
		if (winctl_grab) {
			/* the press went to a window control */
			winctl_grab = 0;
			cursor_mode = CurNormal;
			return;
		}
		if (!locked && cursor_mode != CurNormal && cursor_mode != CurPressed) {
			if (canvas_panning) {
				canvas_panning = 0;
				wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
				cursor_mode = CurNormal;
				canvas_inertia_release(selmon);
				return;
			}
			if (cursor_mode == CurSpawnRegion) {
				spawnregion_finish();
				return;
			}
			inertia_go = (cursor_mode == CurMove);
			wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
			cursor_mode = CurNormal;
			if (grabc && grabc->mon) {
				int tagidx = getcurrenttag(grabc->mon);
				grabc->home_cx = grabc->mon->canvas[tagidx].cx;
				grabc->home_cy = grabc->mon->canvas[tagidx].cy;
			}
			selmon = xytomon(cursor->x, cursor->y);
			setmon(grabc, selmon, 0);
			if (inertia_go)
				inertia_release(grabc);
			grabc = NULL;
			return;
		}
		cursor_mode = CurNormal;
		break;
	}
	wlr_seat_pointer_notify_button(seat,
			event->time_msec, event->button, event->state);
}

void
chvt(const Arg *arg)
{
	wlr_session_change_vt(session, arg->ui);
}

void
checkidleinhibitor(struct wlr_surface *exclude)
{
	int inhibited = 0, unused_lx, unused_ly;
	struct wlr_idle_inhibitor_v1 *inhibitor;
	wl_list_for_each(inhibitor, &idle_inhibit_mgr->inhibitors, link) {
		struct wlr_surface *surface = wlr_surface_get_root_surface(inhibitor->surface);
		struct wlr_scene_tree *tree = surface->data;
		if (exclude != surface && (bypass_surface_visibility || (!tree
				|| wlr_scene_node_coords(&tree->node, &unused_lx, &unused_ly)))) {
			inhibited = 1;
			break;
		}
	}

	wlr_idle_notifier_v1_set_inhibited(idle_notifier, inhibited);
}

void
cleanup(void)
{
	cleanuplisteners();
	bar_cleanup();
	winctl_cleanup();
	ipc_cleanup();
#ifdef XWAYLAND
	wlr_xwayland_destroy(xwayland);
	xwayland = NULL;
#endif
	wl_display_destroy_clients(dpy);
	if (child_pid > 0) {
		kill(-child_pid, SIGTERM);
		waitpid(child_pid, NULL, 0);
	}
	wlr_xcursor_manager_destroy(cursor_mgr);
	wallpaper_cleanup();

	destroykeyboardgroup(&kb_group->destroy, NULL);

	wlr_backend_destroy(backend);

	wl_display_destroy(dpy);
	wlr_scene_node_destroy(&scene->tree.node);
}

void
cleanupmon(struct wl_listener *listener, void *data)
{
	Monitor *m = wl_container_of(listener, m, destroy);
	LayerSurface *l, *tmp;
	size_t i;

	for (i = 0; i < LENGTH(m->layers); i++) {
		wl_list_for_each_safe(l, tmp, &m->layers[i], link)
			wlr_layer_surface_v1_destroy(l->layer_surface);
	}

	closeanim_flush(m);
	if (m->zoom_settle)
		wl_event_source_remove(m->zoom_settle);
	wl_list_remove(&m->destroy.link);
	wl_list_remove(&m->frame.link);
	wl_list_remove(&m->link);
	wl_list_remove(&m->request_state.link);
	if (m->lock_surface)
		destroylocksurface(&m->destroy_lock_surface, NULL);
	m->wlr_output->data = NULL;
	wlr_output_layout_remove(output_layout, m->wlr_output);
	wlr_scene_output_destroy(m->scene_output);

	closemon(m);
	wlr_scene_node_destroy(&m->fullscreen_bg->node);
	bar_mon_destroy(m);
	wallpaper_mon_destroy(m);
	fx_mon_destroy(m);
	{
		MonitorState *ms, *tmp_ms;
		wl_list_for_each_safe(ms, tmp_ms, &savedstates, link) {
			if (strcmp(ms->name, m->wlr_output->name) == 0) {
				wl_list_remove(&ms->link);
				free(ms->canvas);
				free(ms);
				break;
			}
		}
		ms = ecalloc(1, sizeof(MonitorState));
		strncpy(ms->name, m->wlr_output->name, sizeof(ms->name) - 1);
		ms->seltags = m->seltags;
		ms->tagset[0] = m->tagset[0];
		ms->tagset[1] = m->tagset[1];
		ms->canvas = m->canvas;
		m->canvas = NULL;
		ms->zoom_scale = m->zoom_scale;
		ms->zoom_target = m->zoom_target;
		ms->zoom_pan_x = m->zoom_pan_x;
		ms->zoom_pan_y = m->zoom_pan_y;
		wl_list_insert(&savedstates, &ms->link);
	}
	free(m);
}

void
cleanuplisteners(void)
{
	wl_list_remove(&cursor_axis.link);
	wl_list_remove(&cursor_button.link);
	wl_list_remove(&cursor_frame.link);
	wl_list_remove(&cursor_motion.link);
	wl_list_remove(&cursor_motion_absolute.link);
	wl_list_remove(&gpu_reset.link);
	wl_list_remove(&new_idle_inhibitor.link);
	wl_list_remove(&layout_change.link);
	wl_list_remove(&new_input_device.link);
	wl_list_remove(&new_virtual_keyboard.link);
	wl_list_remove(&new_virtual_pointer.link);
	wl_list_remove(&new_pointer_constraint.link);
	wl_list_remove(&new_output.link);
	wl_list_remove(&new_xdg_toplevel.link);
	wl_list_remove(&new_xdg_decoration.link);
	wl_list_remove(&new_xdg_popup.link);
	wl_list_remove(&new_layer_surface.link);
	wl_list_remove(&output_mgr_apply.link);
	wl_list_remove(&output_mgr_test.link);
	wl_list_remove(&output_power_mgr_set_mode.link);
	wl_list_remove(&request_activate.link);
	wl_list_remove(&request_cursor.link);
	wl_list_remove(&request_set_psel.link);
	wl_list_remove(&request_set_sel.link);
	wl_list_remove(&request_set_cursor_shape.link);
	wl_list_remove(&request_start_drag.link);
	wl_list_remove(&start_drag.link);
	wl_list_remove(&new_session_lock.link);
#ifdef XWAYLAND
	wl_list_remove(&new_xwayland_surface.link);
	wl_list_remove(&xwayland_ready.link);
#endif
}

void
closemon(Monitor *m)
{
	Client *c;
	int i = 0, nmons = wl_list_length(&mons);
	if (!nmons) {
		selmon = NULL;
	} else if (m == selmon) {
		do
			selmon = wl_container_of(mons.next, selmon, link);
		while (!selmon->wlr_output->enabled && i++ < nmons);

		if (!selmon->wlr_output->enabled)
			selmon = NULL;
	}

	wl_list_for_each(c, &clients, link) {
		if (c->isfloating && c->geom.x > m->m.width)
			resize(c, (struct wlr_box){.x = c->geom.x - m->w.width, .y = c->geom.y,
					.width = c->geom.width, .height = c->geom.height}, 0);
		if (c->mon == m)
			setmon(c, selmon, c->tags);
	}
	focusclient(focustop(selmon), 1);
	printstatus();
}

void
commitlayersurfacenotify(struct wl_listener *listener, void *data)
{
	LayerSurface *l = wl_container_of(listener, l, surface_commit);
	struct wlr_layer_surface_v1 *layer_surface = l->layer_surface;
	struct wlr_scene_tree *scene_layer = layers[layermap[layer_surface->current.layer]];
	struct wlr_layer_surface_v1_state old_state;

	if (l->layer_surface->initial_commit) {
		client_set_scale(layer_surface->surface, l->mon->wlr_output->scale);

		old_state = l->layer_surface->current;
		l->layer_surface->current = l->layer_surface->pending;
		arrangelayers(l->mon);
		l->layer_surface->current = old_state;
		return;
	}

	fx_layer_commit(l);

	if (layer_surface->current.committed == 0 && l->mapped == layer_surface->surface->mapped)
		return;
	l->mapped = layer_surface->surface->mapped;

	if (scene_layer != l->scene->node.parent) {
		wlr_scene_node_reparent(&l->scene->node, scene_layer);
		wl_list_remove(&l->link);
		wl_list_insert(&l->mon->layers[layer_surface->current.layer], &l->link);
		wlr_scene_node_reparent(&l->popups->node, (layer_surface->current.layer
				< ZWLR_LAYER_SHELL_V1_LAYER_TOP ? layers[LyrTop] : scene_layer));
	}

	arrangelayers(l->mon);
}

void
commitnotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, commit);

	if (c->surface.xdg->initial_commit) {
		applyrules(c);
		if (c->mon)
			zoom_notify_client(c);
		setmon(c, NULL, 0);

		wlr_xdg_toplevel_set_wm_capabilities(c->surface.xdg->toplevel,
				WLR_XDG_TOPLEVEL_WM_CAPABILITIES_FULLSCREEN
				| WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MAXIMIZE
				| WLR_XDG_TOPLEVEL_WM_CAPABILITIES_MINIMIZE);
		if (c->decoration)
			requestdecorationmode(&c->set_decoration_mode, c->decoration);
		wlr_xdg_toplevel_set_size(c->surface.xdg->toplevel, 0, 0);
		return;
	}

	resize(c, c->geom, (c->isfloating && !c->isfullscreen));

	if (c->resize && c->resize <= c->surface.xdg->current.configure_serial)
		c->resize = 0;

	if (c->mon && fabs(c->mon->zoom_scale - 1.0) >= 1e-9)
		wlr_scene_node_for_each_buffer(&c->scene->node, zoom_scale_buffers, c);
}

void
commitpopup(struct wl_listener *listener, void *data)
{
	struct wlr_surface *surface = data;
	struct wlr_xdg_popup *popup = wlr_xdg_popup_try_from_wlr_surface(surface);
	LayerSurface *l = NULL;
	Client *c = NULL;
	struct wlr_box box;
	int type = -1;

	if (!popup->base->initial_commit)
		return;

	type = toplevel_from_wlr_surface(popup->base->surface, &c, &l);
	if (!popup->parent || type < 0)
		return;
	popup->base->surface->data = wlr_scene_xdg_surface_create(
			popup->parent->data, popup->base);
	if ((l && !l->mon) || (c && !c->mon)) {
		wlr_xdg_popup_destroy(popup);
		return;
	}
	box = type == LayerShell ? l->mon->m : c->mon->w;
	box.x -= (type == LayerShell ? l->scene->node.x : c->geom.x);
	box.y -= (type == LayerShell ? l->scene->node.y : c->geom.y);
	if (type != LayerShell && c->mon && fabs(c->mon->zoom_scale - 1.0) >= 1e-9) {
		Monitor *_m = c->mon;
		double inv_s = 1.0 / _m->zoom_scale;
		box.x      = (int)llround(-_m->zoom_pan_x * inv_s) - c->geom.x;
		box.y      = (int)llround(-_m->zoom_pan_y * inv_s) - c->geom.y;
		box.width  = MAX(1, (int)llround((double)_m->m.width  * inv_s));
		box.height = MAX(1, (int)llround((double)_m->m.height * inv_s));
	}
	wlr_xdg_popup_unconstrain_from_box(popup, &box);
	if (c && c->mon) {
		struct wlr_scene_tree *ptree = popup->parent->data;
		struct wlr_scene_node *pnode;
		PopupZoomData *pzd;
		pnode = wl_container_of(ptree->children.prev, pnode, link);
		pzd = ecalloc(1, sizeof(*pzd));
		pzd->client = c;
		pzd->popup  = popup;
		pzd->node   = pnode;
		pzd->commit.notify  = popup_zoom_commit;
		pzd->destroy.notify = popup_zoom_destroy;
		wl_list_insert(&popup_zoom_list, &pzd->link);
		wl_signal_add(&popup->base->surface->events.commit, &pzd->commit);
		wl_signal_add(&popup->base->events.destroy, &pzd->destroy);
		popup_zoom_commit(&pzd->commit, NULL);
	}
	wl_list_remove(&listener->link);
	free(listener);
}

void
createdecoration(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_toplevel_decoration_v1 *deco = data;
	Client *c = deco->toplevel->base->data;
	c->decoration = deco;

	LISTEN(&deco->events.request_mode, &c->set_decoration_mode, requestdecorationmode);
	LISTEN(&deco->events.destroy, &c->destroy_decoration, destroydecoration);

	requestdecorationmode(&c->set_decoration_mode, deco);
}

void
createidleinhibitor(struct wl_listener *listener, void *data)
{
	struct wlr_idle_inhibitor_v1 *idle_inhibitor = data;
	LISTEN_STATIC(&idle_inhibitor->events.destroy, destroyidleinhibitor);

	checkidleinhibitor(NULL);
}

void
createkeyboard(struct wlr_keyboard *keyboard)
{
	wlr_keyboard_set_keymap(keyboard, kb_group->wlr_group->keyboard.keymap);

	wlr_keyboard_group_add_keyboard(kb_group->wlr_group, keyboard);
}

KeyboardGroup *
createkeyboardgroup(void)
{
	KeyboardGroup *group = ecalloc(1, sizeof(*group));
	struct xkb_context *context;
	struct xkb_keymap *keymap;

	group->wlr_group = wlr_keyboard_group_create();
	group->wlr_group->data = group;

	context = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!(keymap = xkb_keymap_new_from_names(context, &xkb_rules,
				XKB_KEYMAP_COMPILE_NO_FLAGS)))
		die("failed to compile keymap");

	wlr_keyboard_set_keymap(&group->wlr_group->keyboard, keymap);
	xkb_keymap_unref(keymap);
	xkb_context_unref(context);

	wlr_keyboard_set_repeat_info(&group->wlr_group->keyboard, repeat_rate, repeat_delay);

	LISTEN(&group->wlr_group->keyboard.events.key, &group->key, keypress);
	LISTEN(&group->wlr_group->keyboard.events.modifiers, &group->modifiers, keypressmod);

	group->key_repeat_source = wl_event_loop_add_timer(event_loop, keyrepeat, group);

	wlr_seat_set_keyboard(seat, &group->wlr_group->keyboard);
	return group;
}

void
createlayersurface(struct wl_listener *listener, void *data)
{
	struct wlr_layer_surface_v1 *layer_surface = data;
	LayerSurface *l;
	struct wlr_surface *surface = layer_surface->surface;
	struct wlr_scene_tree *scene_layer = layers[layermap[layer_surface->pending.layer]];

	if (!layer_surface->output
			&& !(layer_surface->output = selmon ? selmon->wlr_output : NULL)) {
		wlr_layer_surface_v1_destroy(layer_surface);
		return;
	}

	l = layer_surface->data = ecalloc(1, sizeof(*l));
	l->type = LayerShell;
	LISTEN(&surface->events.commit, &l->surface_commit, commitlayersurfacenotify);
	LISTEN(&surface->events.unmap, &l->unmap, unmaplayersurfacenotify);
	LISTEN(&layer_surface->events.destroy, &l->destroy, destroylayersurfacenotify);

	l->layer_surface = layer_surface;
	l->mon = layer_surface->output->data;
	l->scene_layer = wlr_scene_layer_surface_v1_create(scene_layer, layer_surface);
	l->scene = l->scene_layer->tree;
	l->popups = surface->data = wlr_scene_tree_create(layer_surface->current.layer
			< ZWLR_LAYER_SHELL_V1_LAYER_TOP ? layers[LyrTop] : scene_layer);
	l->scene->node.data = l->popups->node.data = l;
	l->fxblur = fx_namespace_blurred(layer_surface->namespace);

	wl_list_insert(&l->mon->layers[layer_surface->pending.layer],&l->link);
	wlr_surface_send_enter(surface, layer_surface->output);
}

void
createlocksurface(struct wl_listener *listener, void *data)
{
	SessionLock *lock = wl_container_of(listener, lock, new_surface);
	struct wlr_session_lock_surface_v1 *lock_surface = data;
	Monitor *m = lock_surface->output->data;
	struct wlr_scene_tree *scene_tree = lock_surface->surface->data
			= wlr_scene_subsurface_tree_create(lock->scene, lock_surface->surface);
	m->lock_surface = lock_surface;

	wlr_scene_node_set_position(&scene_tree->node, m->m.x, m->m.y);
	wlr_session_lock_surface_v1_configure(lock_surface, m->m.width, m->m.height);

	LISTEN(&lock_surface->events.destroy, &m->destroy_lock_surface, destroylocksurface);

	if (m == selmon)
		client_notify_enter(lock_surface->surface, wlr_seat_get_keyboard(seat));
}

void
createmon(struct wl_listener *listener, void *data)
{
	struct wlr_output *wlr_output = data;
	struct wlr_output_mode *mode = wl_container_of(wlr_output->modes.next, mode, link);
	const MonitorRule *r;
	size_t i;
	struct wlr_output_state state;
	Monitor *m;

	if (!wlr_output_init_render(wlr_output, alloc, drw))
		return;

	m = wlr_output->data = ecalloc(1, sizeof(*m));
	m->wlr_output = wlr_output;

	for (i = 0; i < LENGTH(m->layers); i++)
		wl_list_init(&m->layers[i]);

	wlr_output_state_init(&state);
	m->tagset[0] = m->tagset[1] = 1;
	for (r = monrules; r < END(monrules); r++) {
		if (!r->name || strstr(wlr_output->name, r->name)) {
			m->m.x = r->x;
			m->m.y = r->y;
			wlr_output_state_set_scale(&state, r->scale);
			wlr_output_state_set_transform(&state, r->rr);

			wlr_output_state_set_adaptive_sync_enabled(&state, r->adaptive);

			if(r->mode == -1)
				wlr_output_state_set_custom_mode(&state, r->resx, r->resy,
				(int) (r->rate > 0 ? r->rate * 1000 : 0));
			else if (!wl_list_empty(&wlr_output->modes)) {
				for (int j = 0; j < r->mode; j++) {
					mode = wl_container_of(mode->link.next, mode, link);
				}
				wlr_output_state_set_mode(&state, mode);
			}

			break;
		}
	}

	{
		int restored = 0;
		MonitorState *ms = NULL, *iter;
		unsigned int _i;
		wl_list_for_each(iter, &savedstates, link) {
			if (strcmp(iter->name, wlr_output->name) == 0) {
				ms = iter;
				break;
			}
		}
		if (ms) {
			m->seltags = ms->seltags;
			m->tagset[0] = ms->tagset[0];
			m->tagset[1] = ms->tagset[1];
			m->canvas = ms->canvas;
			ms->canvas = NULL;
			m->zoom_scale = ms->zoom_scale;
			m->zoom_target = ms->zoom_target;
			m->zoom_pan_x = ms->zoom_pan_x;
			m->zoom_pan_y = ms->zoom_pan_y;
			wl_list_remove(&ms->link);
			free(ms);
			restored = 1;
		} else {
			m->canvas = ecalloc(TAGCOUNT, sizeof(CanvasOffset));
			for (_i = 0; _i < (unsigned int)TAGCOUNT; _i++) {
				m->canvas[_i].cx = 0;
				m->canvas[_i].cy = 0;
			}
		}
		if (!restored) {
			m->zoom_scale = 1.0;
			m->zoom_target = 1.0;
			m->zoom_pan_x = 0.0;
			m->zoom_pan_y = 0.0;
		}
		m->zoom_anim_t = 1.0;
		m->zoom_start_scale = 1.0;
		m->zoom_start_pan_x = 0.0;
		m->zoom_start_pan_y = 0.0;
		m->zoom_popups_dirty = 0;
		m->zoom_client_scale = 1.0;
		m->zoom_settle = wl_event_loop_add_timer(event_loop, zoom_settle_cb, m);
	}
	wlr_output_state_set_mode(&state, wlr_output_preferred_mode(wlr_output));

	LISTEN(&wlr_output->events.frame, &m->frame, rendermon);
	LISTEN(&wlr_output->events.destroy, &m->destroy, cleanupmon);
	LISTEN(&wlr_output->events.request_state, &m->request_state, requestmonstate);

	wlr_output_state_set_enabled(&state, 1);
	wlr_output_commit_state(wlr_output, &state);
	wlr_output_state_finish(&state);

	wl_list_insert(&mons, &m->link);
	printstatus();

	m->fullscreen_bg = wlr_scene_rect_create(layers[LyrFS], 0, 0, fullscreen_bg);
	wlr_scene_node_set_enabled(&m->fullscreen_bg->node, 0);

	wallpaper_mon_create(m);
	fx_mon_create(m);
	bar_mon_create(m);
	m->scene_output = wlr_scene_output_create(scene, wlr_output);
	if (m->m.x == -1 && m->m.y == -1)
		wlr_output_layout_add_auto(output_layout, wlr_output);
	else
		wlr_output_layout_add(output_layout, wlr_output, m->m.x, m->m.y);
}

void
createnotify(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_toplevel *toplevel = data;
	Client *c = NULL;

	c = toplevel->base->data = ecalloc(1, sizeof(*c));
	c->surface.xdg = toplevel->base;

	c->ibw = innerborderpx;
	c->obw = outerborderpx;
	c->bw = c->ibw + c->obw;

	LISTEN(&toplevel->base->surface->events.commit, &c->commit, commitnotify);
	LISTEN(&toplevel->base->surface->events.map, &c->map, mapnotify);
	LISTEN(&toplevel->base->surface->events.unmap, &c->unmap, unmapnotify);
	LISTEN(&toplevel->events.destroy, &c->destroy, destroynotify);
	LISTEN(&toplevel->events.request_fullscreen, &c->fullscreen, fullscreennotify);
	LISTEN(&toplevel->events.request_maximize, &c->maximize, maximizenotify);
	LISTEN(&toplevel->events.request_minimize, &c->minimize, minimizenotify);
	LISTEN(&toplevel->events.set_title, &c->set_title, updatetitle);
}

/* Touchpad gestures on the canvas. A pinch that starts over empty canvas
 * (or anywhere with Super held) zooms the canvas continuously around the
 * cursor; over a window it goes to the app (browser zoom etc.). */
static int pinch_canvas;
static Monitor *pinch_mon;
static double pinch_start_scale = 1.0;

static int
pinch_wants_canvas(void)
{
	Client *c = NULL;
	LayerSurface *l = NULL;
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(seat);
	uint32_t mods = kb ? wlr_keyboard_get_modifiers(kb) : 0;

	if (locked)
		return 0;
	if (CLEANMASK(mods) == CLEANMASK(MODKEY))
		return 1;
	xytonode(cursor->x, cursor->y, NULL, &c, &l, NULL, NULL);
	return !c && !l;
}

typedef struct {
	struct wl_listener pinch_begin;
	struct wl_listener pinch_update;
	struct wl_listener pinch_end;
	struct wl_listener destroy;
	struct wlr_pointer *pointer;
} PinchListeners;

static void
pinchbegin(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_pinch_begin_event *event = data;
	(void)listener;
	if (!event)
		return;
	pinch_canvas = pinch_wants_canvas();
	if (pinch_canvas) {
		Monitor *m = xytomon(cursor->x, cursor->y);
		pinch_mon = m ? m : selmon;
		pinch_start_scale = pinch_mon ? pinch_mon->zoom_scale : 1.0;
		return;
	}
	if (!pointer_gestures)
		return;
	wlr_pointer_gestures_v1_send_pinch_begin(pointer_gestures, seat,
		event->time_msec, event->fingers);
}

static void
pinchupdate(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_pinch_update_event *event = data;
	(void)listener;
	if (!event)
		return;
	if (pinch_canvas) {
		if (pinch_mon)
			zoom_set_at(pinch_mon, pinch_start_scale * event->scale,
					cursor->x, cursor->y);
		return;
	}
	if (!pointer_gestures)
		return;
	wlr_pointer_gestures_v1_send_pinch_update(pointer_gestures, seat,
		event->time_msec, event->dx, event->dy,
		event->scale, event->rotation);
}

static void
pinchend(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_pinch_end_event *event = data;
	(void)listener;
	if (!event)
		return;
	if (pinch_canvas) {
		pinch_canvas = 0;
		pinch_mon = NULL;
		return;
	}
	if (!pointer_gestures)
		return;
	wlr_pointer_gestures_v1_send_pinch_end(pointer_gestures, seat,
		event->time_msec, event->cancelled);
}

static void
pinchdestroy(struct wl_listener *listener, void *data)
{
	PinchListeners *pl = wl_container_of(listener, pl, destroy);
	wl_list_remove(&pl->pinch_begin.link);
	wl_list_remove(&pl->pinch_update.link);
	wl_list_remove(&pl->pinch_end.link);
	wl_list_remove(&pl->destroy.link);
	free(pl);
}

void
createpointer(struct wlr_pointer *pointer)
{
	struct libinput_device *device;
	PinchListeners *pl;
	if (wlr_input_device_is_libinput(&pointer->base)
			&& (device = wlr_libinput_get_device_handle(&pointer->base))) {

		if (libinput_device_config_tap_get_finger_count(device)) {
			libinput_device_config_tap_set_enabled(device, tap_to_click);
			libinput_device_config_tap_set_drag_enabled(device, tap_and_drag);
			libinput_device_config_tap_set_drag_lock_enabled(device, drag_lock);
			libinput_device_config_tap_set_button_map(device, button_map);
		}

		if (libinput_device_config_scroll_has_natural_scroll(device))
			libinput_device_config_scroll_set_natural_scroll_enabled(device, natural_scrolling);

		if (libinput_device_config_dwt_is_available(device))
			libinput_device_config_dwt_set_enabled(device, disable_while_typing);

		if (libinput_device_config_left_handed_is_available(device))
			libinput_device_config_left_handed_set(device, left_handed);

		if (libinput_device_config_middle_emulation_is_available(device))
			libinput_device_config_middle_emulation_set_enabled(device, middle_button_emulation);

		if (libinput_device_config_scroll_get_methods(device) != LIBINPUT_CONFIG_SCROLL_NO_SCROLL)
			libinput_device_config_scroll_set_method(device, scroll_method);

		if (libinput_device_config_click_get_methods(device) != LIBINPUT_CONFIG_CLICK_METHOD_NONE)
			libinput_device_config_click_set_method(device, click_method);

		if (libinput_device_config_send_events_get_modes(device))
			libinput_device_config_send_events_set_mode(device, send_events_mode);

		if (libinput_device_config_accel_is_available(device)) {
			libinput_device_config_accel_set_profile(device, accel_profile);
			libinput_device_config_accel_set_speed(device, accel_speed);
		}
	}

	wlr_cursor_attach_input_device(cursor, &pointer->base);

	pl = ecalloc(1, sizeof(*pl));
	pl->pointer = pointer;
	pl->pinch_begin.notify = pinchbegin;
	pl->pinch_update.notify = pinchupdate;
	pl->pinch_end.notify = pinchend;
	pl->destroy.notify = pinchdestroy;
	wl_signal_add(&pointer->events.pinch_begin, &pl->pinch_begin);
	wl_signal_add(&pointer->events.pinch_update, &pl->pinch_update);
	wl_signal_add(&pointer->events.pinch_end, &pl->pinch_end);
	wl_signal_add(&pointer->base.events.destroy, &pl->destroy);
}

void
createpointerconstraint(struct wl_listener *listener, void *data)
{
	PointerConstraint *pointer_constraint = ecalloc(1, sizeof(*pointer_constraint));
	pointer_constraint->constraint = data;
	LISTEN(&pointer_constraint->constraint->events.destroy,
			&pointer_constraint->destroy, destroypointerconstraint);
}

void
createpopup(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_popup *popup = data;
	LISTEN_STATIC(&popup->base->surface->events.commit, commitpopup);
}

void
cursorconstrain(struct wlr_pointer_constraint_v1 *constraint)
{
	if (active_constraint == constraint)
		return;

	if (active_constraint)
		wlr_pointer_constraint_v1_send_deactivated(active_constraint);

	active_constraint = constraint;
	wlr_pointer_constraint_v1_send_activated(constraint);
}

void
cursorframe(struct wl_listener *listener, void *data)
{
	wlr_seat_pointer_notify_frame(seat);
}

void
cursorwarptohint(void)
{
	Client *c = NULL;
	double sx = active_constraint->current.cursor_hint.x;
	double sy = active_constraint->current.cursor_hint.y;

	toplevel_from_wlr_surface(active_constraint->surface, &c, NULL);
	if (c && active_constraint->current.cursor_hint.enabled) {
		wlr_cursor_warp(cursor, NULL, sx + c->geom.x + c->bw, sy + c->geom.y + c->bw);
		wlr_seat_pointer_warp(active_constraint->seat, sx, sy);
	}
}

void
destroydecoration(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, destroy_decoration);

	wl_list_remove(&c->destroy_decoration.link);
	wl_list_remove(&c->set_decoration_mode.link);
}

void
destroydragicon(struct wl_listener *listener, void *data)
{
	focusclient(focustop(selmon), 1);
	motionnotify(0, NULL, 0, 0, 0, 0);
	wl_list_remove(&listener->link);
	free(listener);
}

void
destroyidleinhibitor(struct wl_listener *listener, void *data)
{
	checkidleinhibitor(wlr_surface_get_root_surface(data));
	wl_list_remove(&listener->link);
	free(listener);
}

void
destroylayersurfacenotify(struct wl_listener *listener, void *data)
{
	LayerSurface *l = wl_container_of(listener, l, destroy);

	wl_list_remove(&l->link);
	wl_list_remove(&l->destroy.link);
	wl_list_remove(&l->unmap.link);
	wl_list_remove(&l->surface_commit.link);
	wlr_scene_node_destroy(&l->scene->node);
	wlr_scene_node_destroy(&l->popups->node);
	free(l);
}

void
destroylock(SessionLock *lock, int unlock)
{
	wlr_seat_keyboard_notify_clear_focus(seat);
	if ((locked = !unlock))
		goto destroy;

	wlr_scene_node_set_enabled(&locked_bg->node, 0);

	focusclient(focustop(selmon), 0);
	motionnotify(0, NULL, 0, 0, 0, 0);

destroy:
	wl_list_remove(&lock->new_surface.link);
	wl_list_remove(&lock->unlock.link);
	wl_list_remove(&lock->destroy.link);

	wlr_scene_node_destroy(&lock->scene->node);
	cur_lock = NULL;
	free(lock);
}

void
destroylocksurface(struct wl_listener *listener, void *data)
{
	Monitor *m = wl_container_of(listener, m, destroy_lock_surface);
	struct wlr_session_lock_surface_v1 *surface, *lock_surface = m->lock_surface;

	m->lock_surface = NULL;
	wl_list_remove(&m->destroy_lock_surface.link);

	if (lock_surface->surface != seat->keyboard_state.focused_surface)
		return;

	if (locked && cur_lock && !wl_list_empty(&cur_lock->surfaces)) {
		surface = wl_container_of(cur_lock->surfaces.next, surface, link);
		client_notify_enter(surface->surface, wlr_seat_get_keyboard(seat));
	} else if (!locked) {
		focusclient(focustop(selmon), 1);
	} else {
		wlr_seat_keyboard_clear_focus(seat);
	}
}

void
destroynotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, destroy);
	wl_list_remove(&c->destroy.link);
	wl_list_remove(&c->set_title.link);
	wl_list_remove(&c->fullscreen.link);
#ifdef XWAYLAND
	if (c->type != XDGShell) {
		wl_list_remove(&c->activate.link);
		wl_list_remove(&c->associate.link);
		wl_list_remove(&c->configure.link);
		wl_list_remove(&c->dissociate.link);
		wl_list_remove(&c->set_hints.link);
		wl_list_remove(&c->maximize.link);
		wl_list_remove(&c->minimize.link);
	} else
#endif
	{
		wl_list_remove(&c->commit.link);
		wl_list_remove(&c->map.link);
		wl_list_remove(&c->unmap.link);
		wl_list_remove(&c->maximize.link);
		wl_list_remove(&c->minimize.link);
	}
	free(c);
}

void
destroypointerconstraint(struct wl_listener *listener, void *data)
{
	PointerConstraint *pointer_constraint = wl_container_of(listener, pointer_constraint, destroy);

	if (active_constraint == pointer_constraint->constraint) {
		cursorwarptohint();
		active_constraint = NULL;
	}

	wl_list_remove(&pointer_constraint->destroy.link);
	free(pointer_constraint);
}

void
destroysessionlock(struct wl_listener *listener, void *data)
{
	SessionLock *lock = wl_container_of(listener, lock, destroy);
	destroylock(lock, 0);
}

void
destroykeyboardgroup(struct wl_listener *listener, void *data)
{
	KeyboardGroup *group = wl_container_of(listener, group, destroy);
	wl_event_source_remove(group->key_repeat_source);
	wl_list_remove(&group->key.link);
	wl_list_remove(&group->modifiers.link);
	wl_list_remove(&group->destroy.link);
	wlr_keyboard_group_destroy(group->wlr_group);
	free(group);
}

Monitor *
dirtomon(enum wlr_direction dir)
{
	struct wlr_output *next;
	if (!wlr_output_layout_get(output_layout, selmon->wlr_output))
		return selmon;
	if ((next = wlr_output_layout_adjacent_output(output_layout,
			dir, selmon->wlr_output, selmon->m.x, selmon->m.y)))
		return next->data;
	if ((next = wlr_output_layout_farthest_output(output_layout,
			dir ^ (WLR_DIRECTION_LEFT|WLR_DIRECTION_RIGHT),
			selmon->wlr_output, selmon->m.x, selmon->m.y)))
		return next->data;
	return selmon;
}

void
focusclient(Client *c, int lift)
{
	struct wlr_surface *old = seat->keyboard_state.focused_surface;
	int unused_lx, unused_ly, old_client_type;
	Client *old_c = NULL;
	LayerSurface *old_l = NULL;

	if (locked)
		return;

	if (c && c->minimized) {
		winctl_restore(c); /* clears minimized, then focuses c */
		return;
	}

	if (c && lift)
		wlr_scene_node_raise_to_top(&c->scene->node);

	if (c && client_surface(c) == old)
		return;

	if ((old_client_type = toplevel_from_wlr_surface(old, &old_c, &old_l)) == XDGShell) {
		struct wlr_xdg_popup *popup, *tmp;
		wl_list_for_each_safe(popup, tmp, &old_c->surface.xdg->popups, link)
			wlr_xdg_popup_destroy(popup);
	}

	if (c && !client_is_unmanaged(c)) {
		wl_list_remove(&c->flink);
		wl_list_insert(&fstack, &c->flink);
		selmon = c->mon;
		c->isurgent = 0;

		if (!exclusive_focus && !seat->drag)
			client_set_border_color(c, focused_inner_border_color, focused_outer_border_color);
	}

	if (old && (!c || client_surface(c) != old)) {
		if (old_client_type == LayerShell && wlr_scene_node_coords(
					&old_l->scene->node, &unused_lx, &unused_ly)
				&& old_l->layer_surface->current.layer >= ZWLR_LAYER_SHELL_V1_LAYER_TOP
				&& old_l->layer_surface->current.keyboard_interactive) {
			/* a panel that still wants the keyboard keeps it; one that
			 * dropped it (the notch after the launcher closes) must not
			 * hold it forever just because it stays on screen */
			return;
		} else if (old_c && old_c == exclusive_focus && client_wants_focus(old_c)) {
			return;
		} else if (old_c && !client_is_unmanaged(old_c) && (!c || !client_wants_focus(c))) {
			client_set_border_color(old_c, unfocused_inner_border_color, unfocused_outer_border_color);

			client_activate_surface(old, 0);
		}
	}
	printstatus();

	if (!c) {
		wlr_seat_keyboard_notify_clear_focus(seat);
		return;
	}

	motionnotify(0, NULL, 0, 0, 0, 0);

	client_notify_enter(client_surface(c), wlr_seat_get_keyboard(seat));

	client_activate_surface(client_surface(c), 1);
}

void
focusmon(const Arg *arg)
{
	int i = 0, nmons = wl_list_length(&mons);
	if (nmons) {
		do
			selmon = dirtomon(arg->i);
		while (!selmon->wlr_output->enabled && i++ < nmons);
	}
	focusclient(focustop(selmon), 1);
}

void
focusstack(const Arg *arg)
{
	Client *c, *sel = focustop(selmon);
	if (!sel || (sel->isfullscreen && !client_has_children(sel)))
		return;
	if (arg->i > 0) {
		wl_list_for_each(c, &sel->link, link) {
			if (&c->link == &clients)
				continue;
			if (VISIBLEON(c, selmon))
				break;
		}
	} else {
		wl_list_for_each_reverse(c, &sel->link, link) {
			if (&c->link == &clients)
				continue;
			if (VISIBLEON(c, selmon))
				break;
		}
	}
	focusclient(c, 1);
	if (selmon)
		bringintoview(c);
}

void
focusstackcenter(const Arg *arg)
{
	Client *c;

	focusstack(arg);
	if (selmon && (c = focustop(selmon)))
		glidetoclient(selmon, c);
}

/* glide the canvas so c ends up in the centre of the (zoomed) view
 * (used by the IPC "focus ID" command) */
void
pantoclient(Client *c)
{
	if (!c || !c->mon || c->isfullscreen)
		return;
	glidetoclient(c->mon, c);
}

void
focusdir(const Arg *arg)
{
	Client *c, *sel, *best = NULL;
	double scx, scy, dx, dy, prim, perp, score, bestscore = 0, s;
	Monitor *m = selmon;

	if (!m)
		return;
	sel = focustop(m);
	if (sel && sel->isfullscreen && !client_has_children(sel))
		return;
	if (sel) {
		scx = sel->geom.x + sel->geom.width / 2.0;
		scy = sel->geom.y + sel->geom.height / 2.0;
	} else {
		/* nothing focused: search from the centre of the screen */
		s = fabs(m->zoom_scale) < 1e-9 ? 1.0 : m->zoom_scale;
		scx = ((m->w.x + m->w.width  / 2.0) - m->zoom_pan_x) / s;
		scy = ((m->w.y + m->w.height / 2.0) - m->zoom_pan_y) / s;
	}

	wl_list_for_each(c, &clients, link) {
		if (c == sel || !VISIBLEON(c, m) || client_is_unmanaged(c))
			continue;
		dx = c->geom.x + c->geom.width / 2.0 - scx;
		dy = c->geom.y + c->geom.height / 2.0 - scy;

		switch (arg->ui) {
		case 0: prim = -dy; perp = fabs(dx); break;
		case 1: prim = -dx; perp = fabs(dy); break;
		case 2: prim =  dy; perp = fabs(dx); break;
		case 3: prim =  dx; perp = fabs(dy); break;
		default: return;
		}
		if (prim <= 0)
			continue;

		score = prim + 2 * perp;
		if (!best || score < bestscore) {
			best = c;
			bestscore = score;
		}
	}
	if (!best)
		return;

	focusclient(best, 1);
	if (selmon && (c = focustop(selmon)))
		glidetoclient(selmon, c);
}

/* Pan the canvas (eased, see focusglide*) so that c ends up in the centre of
 * the monitor's usable area, taking the current zoom into account. */
void
glidetoclient(Monitor *m, Client *c)
{
	double s, scr_cx, scr_cy;
	int dx, dy;

	if (!m || !c || c->isfullscreen || c->mon != m)
		return;

	s = fabs(m->zoom_scale) < 1e-9 ? 1.0 : m->zoom_scale;
	scr_cx = ((m->w.x + m->w.width  / 2.0) - m->zoom_pan_x) / s;
	scr_cy = ((m->w.y + m->w.height / 2.0) - m->zoom_pan_y) / s;

	dx = (int)llround(scr_cx - (c->geom.x + c->geom.width  / 2.0));
	dy = (int)llround(scr_cy - (c->geom.y + c->geom.height / 2.0));
	if (dx == 0 && dy == 0)
		return;

	if (focusglide)
		canvas_glide(m, dx, dy, focusglideduration, focusglidebezier);
	else
		canvas_shift(m, dx, dy, 0);
}

Client *
focustop(Monitor *m)
{
	Client *c;
	wl_list_for_each(c, &fstack, flink) {
		if (VISIBLEON(c, m))
			return c;
	}
	return NULL;
}

void
fullscreennotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, fullscreen);
	setfullscreen(c, client_wants_fullscreen(c));
}

void
gpureset(struct wl_listener *listener, void *data)
{
	struct wlr_renderer *old_drw = drw;
	struct wlr_allocator *old_alloc = alloc;
	struct Monitor *m;
	if (!(drw = fx_renderer_create(backend)))
		die("couldn't recreate renderer");

	if (!(alloc = wlr_allocator_autocreate(backend, drw)))
		die("couldn't recreate allocator");

	wl_list_remove(&gpu_reset.link);
	wl_signal_add(&drw->events.lost, &gpu_reset);

	wlr_compositor_set_renderer(compositor, drw);

	wl_list_for_each(m, &mons, link) {
		wlr_output_init_render(m->wlr_output, alloc, drw);
	}

	wlr_allocator_destroy(old_alloc);
	wlr_renderer_destroy(old_drw);
	wallpaper_gpureset();
}

void
handlesig(int signo)
{
	if (signo == SIGCHLD)
		while (waitpid(-1, NULL, WNOHANG) > 0);
	else if (signo == SIGINT || signo == SIGTERM)
		quit(NULL);
}

void
inputdevice(struct wl_listener *listener, void *data)
{
	struct wlr_input_device *device = data;
	struct wlr_tablet_pad *pad = NULL;

	switch (device->type) {
	case WLR_INPUT_DEVICE_KEYBOARD:
		createkeyboard(wlr_keyboard_from_input_device(device));
		break;
	case WLR_INPUT_DEVICE_POINTER:
		createpointer(wlr_pointer_from_input_device(device));
		break;
		case WLR_INPUT_DEVICE_TABLET:
		createtablet(device);
		break;
	case WLR_INPUT_DEVICE_TABLET_PAD:
		pad = wlr_tablet_pad_from_input_device(device);
		tablet_pad = wlr_tablet_pad_create(tablet_mgr, seat, device);
		wl_signal_add(&pad->events.button,  &tablet_pad_button);
		wl_signal_add(&device->events.destroy, &tablet_pad_destroy);
		break;
	default:
		break;
	}

	updatecapabilities();
}

/* We always advertise a pointer (the cursor exists even without a mouse);
 * a keyboard is advertised as soon as a physical keyboard or a virtual one
 * (zwp_virtual_keyboard_v1, e.g. wtype) exists. Virtual devices never pass
 * through inputdevice(), so their handlers call this too: without it a
 * headless session with only virtual input reports capabilities 0 and
 * clients never get a wl_pointer/wl_keyboard. */
void
updatecapabilities(void)
{
	uint32_t caps = WL_SEAT_CAPABILITY_POINTER;

	if (!wl_list_empty(&kb_group->wlr_group->devices) || nvirtkeyboards)
		caps |= WL_SEAT_CAPABILITY_KEYBOARD;
	wlr_seat_set_capabilities(seat, caps);
}

int
keybinding(uint32_t mods, xkb_keysym_t sym)
{
	const Key *k;
	for (k = keys; k < END(keys); k++) {
		if (CLEANMASK(mods) == CLEANMASK(k->mod)
				&& xkb_keysym_to_lower(sym) == xkb_keysym_to_lower(k->keysym)
				&& k->func) {
			k->func(&k->arg);
			return 1;
		}
	}
	return 0;
}

void
keypress(struct wl_listener *listener, void *data)
{
	int i;
	KeyboardGroup *group = wl_container_of(listener, group, key);
	struct wlr_keyboard_key_event *event = data;

	uint32_t keycode = event->keycode + 8;
	const xkb_keysym_t *syms;
	int nsyms = xkb_state_key_get_syms(
			group->wlr_group->keyboard.xkb_state, keycode, &syms);

			{
				struct xkb_keymap *km = group->wlr_group->keyboard.keymap;
				struct xkb_state *st = group->wlr_group->keyboard.xkb_state;
				xkb_layout_index_t nl = xkb_keymap_num_layouts_for_key(km, keycode), l;
				int n = 0, j, k;

				for (j = 0; j < nsyms && n < (int)LENGTH(group->symbuf); j++)
					group->symbuf[n++] = syms[j];
				for (l = 0; l < nl; l++) {
					const xkb_keysym_t *ls;
					xkb_level_index_t lvl = xkb_state_key_get_level(st, keycode, l);
					int nls = xkb_keymap_key_get_syms_by_level(km, keycode, l, lvl, &ls);
					for (j = 0; j < nls; j++) {
						for (k = 0; k < n; k++)
							if (group->symbuf[k] == ls[j])
								break;
						if (k == n && n < (int)LENGTH(group->symbuf))
							group->symbuf[n++] = ls[j];
					}
				}
				syms = group->symbuf;
				nsyms = n;
			}

	int handled = 0;
	uint32_t mods = wlr_keyboard_get_modifiers(&group->wlr_group->keyboard);

	wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

	if (!locked && event->state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		for (i = 0; i < nsyms; i++)
			handled = keybinding(mods, syms[i]) || handled;
	}

	if (handled && group->wlr_group->keyboard.repeat_info.delay > 0) {
		group->mods = mods;
		group->keysyms = syms;
		group->nsyms = nsyms;
		wl_event_source_timer_update(group->key_repeat_source,
				group->wlr_group->keyboard.repeat_info.delay);
	} else {
		group->nsyms = 0;
		wl_event_source_timer_update(group->key_repeat_source, 0);
	}

	if (handled)
		return;

	wlr_seat_set_keyboard(seat, &group->wlr_group->keyboard);
	wlr_seat_keyboard_notify_key(seat, event->time_msec,
			event->keycode, event->state);
}

void
keypressmod(struct wl_listener *listener, void *data)
{
	KeyboardGroup *group = wl_container_of(listener, group, modifiers);

	wlr_seat_set_keyboard(seat, &group->wlr_group->keyboard);
	wlr_seat_keyboard_notify_modifiers(seat,
			&group->wlr_group->keyboard.modifiers);
	bar_layout_update(&group->wlr_group->keyboard);
}

int
keyrepeat(void *data)
{
	KeyboardGroup *group = data;
	int i;
	if (!group->nsyms || group->wlr_group->keyboard.repeat_info.rate <= 0)
		return 0;

	wl_event_source_timer_update(group->key_repeat_source,
			1000 / group->wlr_group->keyboard.repeat_info.rate);

	for (i = 0; i < group->nsyms; i++)
		keybinding(group->mods, group->keysyms[i]);

	return 0;
}

void
killclient(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (sel)
		client_send_close(sel);
}

void
locksession(struct wl_listener *listener, void *data)
{
	struct wlr_session_lock_v1 *session_lock = data;
	SessionLock *lock;
	wlr_scene_node_set_enabled(&locked_bg->node, 1);
	if (cur_lock) {
		wlr_session_lock_v1_destroy(session_lock);
		return;
	}
	lock = session_lock->data = ecalloc(1, sizeof(*lock));
	focusclient(NULL, 0);

	lock->scene = wlr_scene_tree_create(layers[LyrBlock]);
	cur_lock = lock->lock = session_lock;
	locked = 1;

	LISTEN(&session_lock->events.new_surface, &lock->new_surface, createlocksurface);
	LISTEN(&session_lock->events.destroy, &lock->destroy, destroysessionlock);
	LISTEN(&session_lock->events.unlock, &lock->unlock, unlocksession);

	wlr_session_lock_v1_send_locked(session_lock);
}

static uint64_t
lilith_monotonic_ms(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint64_t)ts.tv_sec * 1000ULL + (uint64_t)ts.tv_nsec / 1000000ULL;
}

/* Geometry animation.  A programmatic move/resize (togglefillmax,
 * fullscreen, keyboard move/resize) calls geoanim_begin() before changing
 * c->geom: the window is then drawn on a box interpolated from where it was
 * on screen to where it now belongs, recomputed every frame so canvas pans
 * and zoom changes are followed.  Only the scene is touched (node position,
 * border rects, buffer dest size): the client gets its one configure from
 * resize() and whatever buffer it has is stretched to the animated box. */
static int geoanims;

static int
scene_buffer_natural_size(struct wlr_scene_buffer *buf, int *w, int *h)
{
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(buf);
	const struct wlr_surface_state *st;

	if (!ss)
		return 0;
	st = &ss->surface->current;
	*w = st->width;
	*h = st->height;
	if (!wlr_box_empty(&ss->WLR_PRIVATE.clip)) {
		*w = MIN(ss->WLR_PRIVATE.clip.width, *w - ss->WLR_PRIVATE.clip.x);
		*h = MIN(ss->WLR_PRIVATE.clip.height, *h - ss->WLR_PRIVATE.clip.y);
	}
	return *w > 0 && *h > 0;
}

/* eased progress of c's geometry animation, or 1.0 when there is none */
static double
geoanim_ease(Client *c)
{
	double t;

	if (!c->geoanim)
		return 1.0;
	t = (double)(lilith_monotonic_ms() - c->ga_start) / (moveduration * 1000.0);
	return t >= 1.0 ? 1.0 : bezier_ease(movebezier, t < 0.0 ? 0.0 : t);
}

/* The window's content size the buffers were drawn for: the committed
 * xdg window geometry (the clip is widened to it while animating). */
static void
geoanim_content_size(Client *c, int *w, int *h)
{
	*w = c->geom.width  - 2 * (int)c->bw;
	*h = c->geom.height - 2 * (int)c->bw;
#ifdef XWAYLAND
	if (client_is_x11(c))
		goto out;
#endif
	if (c->surface.xdg->geometry.width > 0 && c->surface.xdg->geometry.height > 0) {
		*w = c->surface.xdg->geometry.width;
		*h = c->surface.xdg->geometry.height;
	}
#ifdef XWAYLAND
out:
#endif
	*w = MAX(1, *w);
	*h = MAX(1, *h);
}

static void
geoanim_scale_buffers(struct wlr_scene_buffer *buf, int sx, int sy, void *data)
{
	Client *c = data;
	struct wlr_scene_surface *ss;
	int iw, ih, cw, ch, lw, lh;

	(void)sx; (void)sy;
	if (!buf->buffer || !(ss = wlr_scene_surface_try_from_buffer(buf)))
		return;
	iw = MAX(1, c->vis.width  - 2 * c->ga_bwp);
	ih = MAX(1, c->vis.height - 2 * c->ga_bwp);
	wlr_scene_buffer_set_filter_mode(buf, WLR_SCALE_FILTER_BILINEAR);
	if (ss->surface == client_surface(c)) {
		wlr_scene_buffer_set_dest_size(buf, iw, ih);
		return;
	}
	if (!scene_buffer_natural_size(buf, &lw, &lh))
		return;
	geoanim_content_size(c, &cw, &ch);
	wlr_scene_buffer_set_dest_size(buf,
			MAX(1, (int)llround((double)lw * iw / cw)),
			MAX(1, (int)llround((double)lh * ih / ch)));
}

static void
geoanim_reset_buffers(struct wlr_scene_buffer *buf, int sx, int sy, void *data)
{
	int w, h;

	(void)sx; (void)sy; (void)data;
	if (buf->buffer && scene_buffer_natural_size(buf, &w, &h))
		wlr_scene_buffer_set_dest_size(buf, w, h);
}

static void
geoanim_set_clip(Client *c)
{
	struct wlr_box clip;

	client_get_clip(c, &clip);
#ifdef XWAYLAND
	if (!client_is_x11(c))
#endif
	if (c->geoanim && c->surface.xdg->geometry.width > 0
			&& c->surface.xdg->geometry.height > 0) {
		/* show the whole committed buffer, stretched, rather than
		 * cropping an old larger buffer to the new size */
		clip.width  = MAX(clip.width,  c->surface.xdg->geometry.width);
		clip.height = MAX(clip.height, c->surface.xdg->geometry.height);
	}
	wlr_scene_subsurface_tree_set_clip(&c->scene_surface->node, &clip);
}

void
geoanim_begin(Client *c)
{
	if (!animatemove || moveduration <= 0.0 || !c->mon || c->mon->asleep
			|| c->opening || !c->scene || !c->scene->node.enabled
			|| c->vis.width <= 0 || c->vis.height <= 0
			|| !client_surface(c)->mapped)
		return;
	if (!c->geoanim)
		geoanims++;
	c->ga_from = c->vis;
	c->ga_start = lilith_monotonic_ms();
	c->geoanim = 1;
	wlr_output_schedule_frame(c->mon->wlr_output);
}

void
geoanim_end(Client *c)
{
	if (!c->geoanim)
		return;
	c->geoanim = 0;
	geoanims--;
	if (!c->mon || !client_surface(c)->mapped)
		return;
	geoanim_set_clip(c);
	wlr_scene_node_for_each_buffer(&c->scene_surface->node, geoanim_reset_buffers, NULL);
	zoom_update_scene_client(c);
}

void
geoanim_step(Monitor *m)
{
	Client *c;
	int busy = 0;

	if (!geoanims)
		return;
	wl_list_for_each(c, &clients, link) {
		if (!c->geoanim || c->mon != m)
			continue;
		if (geoanim_ease(c) >= 1.0) {
			geoanim_end(c);
			continue;
		}
		zoom_update_scene_client(c);
		busy = 1;
	}
	if (busy)
		wlr_output_schedule_frame(m->wlr_output);
}

typedef struct {
	struct wlr_scene_node *node;
	int type;
	int parent;
	int ax, ay;
	int w, h;
	float opacity;
	float color[4];
	int sx, sy;
	/* fx.h effects, scaled along with the node */
	int radius;
	struct clipped_region clip;
	float sigma;
} CloseNode;

typedef struct {
	struct wl_list link;
	struct wl_listener destroy;
	Monitor *mon;
	struct wlr_scene_tree *tree;
	CloseNode *nodes;
	int n, cap;
	int x, y, w, h;
	uint64_t start_ms;
	int slide, dir;
	int dx, dy;
	int mx, my; /* drift of the centre over the animation (minimise) */
	double dur, dist, endalpha, k1;
	const char *bezier;
	int open;
	Client *client;
	double k0, a0;
	double z0, px0, py0, zr;
	int x0, y0;
	int zused;
} CloseAnim;

static struct wl_list closeanims = { &closeanims, &closeanims };

static bool
closeanim_no_input(struct wlr_scene_buffer *buf, double *sx, double *sy)
{
	(void)buf; (void)sx; (void)sy;
	return false;
}

static void
closeanim_destroy_notify(struct wl_listener *listener, void *data)
{
	CloseAnim *a = wl_container_of(listener, a, destroy);
	(void)data;
	if (a->open && a->client) {
		a->client->opening = 0;
		a->client->open_tree = NULL;
	}
	wl_list_remove(&a->destroy.link);
	wl_list_remove(&a->link);
	free(a->nodes);
	free(a);
}

static void
closeanim_buf_size(struct wlr_scene_buffer *b, int *w, int *h)
{
	if (b->dst_width > 0 && b->dst_height > 0) {
		*w = b->dst_width;
		*h = b->dst_height;
		return;
	}
	if (b->src_box.width > 0 && b->src_box.height > 0) {
		*w = (int)llround(b->src_box.width);
		*h = (int)llround(b->src_box.height);
	} else {
		*w = b->buffer->width;
		*h = b->buffer->height;
	}
	if (b->transform & WL_OUTPUT_TRANSFORM_90) {
		int t = *w; *w = *h; *h = t;
	}
}

static CloseNode *
closeanim_push(CloseAnim *a)
{
	if (a->n == a->cap) {
		int nc = a->cap ? a->cap * 2 : 16;
		CloseNode *nn = realloc(a->nodes, (size_t)nc * sizeof(*nn));
		if (!nn)
			return NULL;
		a->nodes = nn;
		a->cap = nc;
	}
	memset(&a->nodes[a->n], 0, sizeof(CloseNode));
	return &a->nodes[a->n++];
}

static int
closeanim_copy(CloseAnim *a, struct wlr_scene_node *src,
		struct wlr_scene_tree *dstparent, int parent, int pax, int pay)
{
	struct wlr_scene_node *dn = NULL;
	CloseNode *cn;
	float opacity = 1.0f, color[4] = {0}, sigma = 0.0f;
	int idx, w = 0, h = 0, ax = pax + src->x, ay = pay + src->y, radius = 0;
	struct clipped_region clip = {0};

	if (!src->enabled)
		return 1;

	switch (src->type) {
	case WLR_SCENE_NODE_TREE: {
		struct wlr_scene_tree *t = wlr_scene_tree_create(dstparent);
		if (!t)
			return 0;
		dn = &t->node;
		break;
	}
	case WLR_SCENE_NODE_RECT: {
		struct wlr_scene_rect *sr = wlr_scene_rect_from_node(src), *dr;
		w = sr->width;
		h = sr->height;
		memcpy(color, sr->color, sizeof(color));
		dr = wlr_scene_rect_create(dstparent, w, h, color);
		if (!dr)
			return 0;
		wlr_scene_rect_set_corner_radius(dr, sr->corner_radius, sr->corners);
		wlr_scene_rect_set_clipped_region(dr, sr->clipped_region);
		radius = sr->corner_radius;
		clip = sr->clipped_region;
		dn = &dr->node;
		break;
	}
	case WLR_SCENE_NODE_SHADOW: {
		struct wlr_scene_shadow *ss = wlr_scene_shadow_from_node(src), *ds;
		w = ss->width;
		h = ss->height;
		memcpy(color, ss->color, sizeof(color));
		ds = wlr_scene_shadow_create(dstparent, w, h, ss->corner_radius,
				ss->blur_sigma, color);
		if (!ds)
			return 0;
		wlr_scene_shadow_set_clipped_region(ds, ss->clipped_region);
		radius = ss->corner_radius;
		clip = ss->clipped_region;
		sigma = ss->blur_sigma;
		dn = &ds->node;
		break;
	}
	case WLR_SCENE_NODE_BUFFER: {
		struct wlr_scene_buffer *sb = wlr_scene_buffer_from_node(src), *db;
		if (!sb->buffer)
			return 1;
		closeanim_buf_size(sb, &w, &h);
		db = wlr_scene_buffer_create(dstparent, sb->buffer);
		if (!db)
			return 0;
		wlr_scene_buffer_set_source_box(db, &sb->src_box);
		wlr_scene_buffer_set_transform(db, sb->transform);
		wlr_scene_buffer_set_filter_mode(db, sb->filter_mode);
		wlr_scene_buffer_set_dest_size(db, w, h);
		wlr_scene_buffer_set_opacity(db, sb->opacity);
		wlr_scene_buffer_set_corner_radius(db, sb->corner_radius, sb->corners);
		wlr_scene_buffer_set_backdrop_blur(db, sb->backdrop_blur);
		wlr_scene_buffer_set_backdrop_blur_optimized(db, sb->backdrop_blur_optimized);
		wlr_scene_buffer_set_backdrop_blur_ignore_transparent(db,
				sb->backdrop_blur_ignore_transparent);
		radius = sb->corner_radius;
		db->point_accepts_input = closeanim_no_input;
		opacity = sb->opacity;
		dn = &db->node;
		break;
	}
	default:
		return 1;
	}

	wlr_scene_node_set_position(dn, src->x, src->y);

	idx = a->n;
	if (!(cn = closeanim_push(a))) {
		wlr_scene_node_destroy(dn);
		return 0;
	}
	cn->node = dn;
	cn->type = src->type;
	cn->parent = parent;
	cn->ax = ax;
	cn->ay = ay;
	cn->w = w;
	cn->h = h;
	cn->opacity = opacity;
	memcpy(cn->color, color, sizeof(color));
	cn->radius = radius;
	cn->clip = clip;
	cn->sigma = sigma;

	if (src->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_node *ch;
		struct wlr_scene_tree *st = wlr_scene_tree_from_node(src);
		struct wlr_scene_tree *dt = wlr_scene_tree_from_node(dn);
		wl_list_for_each(ch, &st->children, link) {
			if (!closeanim_copy(a, ch, dt, idx, ax, ay))
				return 0;
		}
	}
	return 1;
}

static struct clipped_region
closeanim_scale_clip(const struct clipped_region *c, double k)
{
	struct clipped_region r = *c;

	r.area.x = (int)lround(c->area.x * k);
	r.area.y = (int)lround(c->area.y * k);
	r.area.width = (int)lround(c->area.width * k);
	r.area.height = (int)lround(c->area.height * k);
	r.corner_radius = (int)lround(c->corner_radius * k);
	return r;
}

static void
closeanim_apply(CloseAnim *a, double k, double alpha)
{
	int i, j;
	double zr = a->zr > 1e-9 ? a->zr : 1.0;
	double kk = k * zr;

	k = kk;
	for (i = 0; i < a->n; i++) {
		CloseNode *cn = &a->nodes[i];
		CloseNode *p = cn->parent >= 0 ? &a->nodes[cn->parent] : NULL;
		int ex, ey;

		cn->sx = (int)llround((double)cn->ax * k);
		cn->sy = (int)llround((double)cn->ay * k);

		if (!p) {
			wlr_scene_node_set_position(cn->node,
				a->x + a->dx + (int)llround((double)a->w * (zr - k) / 2.0),
				a->y + a->dy + (int)llround((double)a->h * (zr - k) / 2.0));
			continue;
		}
		wlr_scene_node_set_position(cn->node, cn->sx - p->sx, cn->sy - p->sy);

		ex = (int)llround((double)(cn->ax + cn->w) * k);
		ey = (int)llround((double)(cn->ay + cn->h) * k);

		if (cn->type == WLR_SCENE_NODE_RECT) {
			float col[4];
			struct wlr_scene_rect *r = wlr_scene_rect_from_node(cn->node);
			for (j = 0; j < 4; j++)
				col[j] = cn->color[j] * (float)alpha;
			wlr_scene_rect_set_size(r,
				MAX(0, ex - cn->sx), MAX(0, ey - cn->sy));
			wlr_scene_rect_set_color(r, col);
			if (cn->radius || !wlr_box_empty(&cn->clip.area)) {
				wlr_scene_rect_set_corner_radius(r,
					(int)lround(cn->radius * k), r->corners);
				wlr_scene_rect_set_clipped_region(r,
					closeanim_scale_clip(&cn->clip, k));
			}
		} else if (cn->type == WLR_SCENE_NODE_SHADOW) {
			float col[4];
			struct wlr_scene_shadow *sh = wlr_scene_shadow_from_node(cn->node);
			for (j = 0; j < 4; j++)
				col[j] = cn->color[j] * (float)alpha;
			wlr_scene_shadow_set_size(sh,
				MAX(0, ex - cn->sx), MAX(0, ey - cn->sy));
			wlr_scene_shadow_set_color(sh, col);
			wlr_scene_shadow_set_corner_radius(sh, (int)lround(cn->radius * k));
			wlr_scene_shadow_set_blur_sigma(sh, (float)(cn->sigma * k));
			wlr_scene_shadow_set_clipped_region(sh,
				closeanim_scale_clip(&cn->clip, k));
		} else if (cn->type == WLR_SCENE_NODE_BUFFER) {
			struct wlr_scene_buffer *b = wlr_scene_buffer_from_node(cn->node);
			wlr_scene_buffer_set_dest_size(b,
				MAX(1, ex - cn->sx), MAX(1, ey - cn->sy));
			wlr_scene_buffer_set_opacity(b, cn->opacity * (float)alpha);
			if (cn->radius)
				wlr_scene_buffer_set_corner_radius(b,
					MAX(1, (int)lround(cn->radius * k)), b->corners);
		}
	}
}

static void
closeanim_zoom_init(CloseAnim *a, Monitor *m)
{
	a->z0 = fabs(m->zoom_scale) > 1e-9 ? m->zoom_scale : 1.0;
	a->px0 = m->zoom_pan_x;
	a->py0 = m->zoom_pan_y;
	a->x0 = a->x;
	a->y0 = a->y;
	a->zr = 1.0;
	a->zused = 0;
}

static void
closeanim_zoom_sync(CloseAnim *a, Monitor *m)
{
	double r = fabs(m->zoom_scale) > 1e-9 ? m->zoom_scale / a->z0 : 1.0;

	a->zr = r;
	if (fabs(r - 1.0) > 1e-9)
		a->zused = 1;
	if (!a->open) {
		if (a->zused) {
			a->x = (int)llround(((double)a->x0 - a->px0) * r + m->zoom_pan_x);
			a->y = (int)llround(((double)a->y0 - a->py0) * r + m->zoom_pan_y);
		} else {
			a->x = a->x0;
			a->y = a->y0;
		}
	}
}

/* slide: 0 = close, 1 = tag slide/fade, 2 = tag close, 3 = minimise */
static CloseAnim *
closeanim_spawn(Client *c, int slide, int dir)
{
	Monitor *m = c->mon;
	CloseAnim *a;
	double s;

	if (slide == 1 ? (!animatetag || tagduration <= 0.0)
	    : slide == 2 ? (!animatetag || closeduration <= 0.0)
	    : slide == 3 ? minimizeduration <= 0.0
	    : (!animateclose || closeduration <= 0.0))
		return NULL;
	if (!m || m->asleep || client_is_unmanaged(c) || c->isfullscreen
			|| !c->scene || !c->scene->node.parent
			|| !c->scene->node.enabled || !VISIBLEON(c, m))
		return NULL;

	a = calloc(1, sizeof(*a));
	if (!a)
		return NULL;

	s = m->zoom_scale;
	a->mon = m;
	a->x = c->scene->node.x;
	a->y = c->scene->node.y;
	a->w = MAX(1, (int)llround((double)c->geom.width  * s));
	a->h = MAX(1, (int)llround((double)c->geom.height * s));
	a->slide = (slide == 1);
	a->dir = dir;
	closeanim_zoom_init(a, m);
	if (slide == 1) {
		a->dur = tagduration;
		a->bezier = tagbezier;
		if (tagstyle == 1) {
			a->endalpha = 0.0;
			a->dist = 0.0;
		} else {
			a->endalpha = tagfadeout;
			a->dist = (double)m->m.width * tagslide;
		}
	} else if (slide == 3) {
		a->dur = minimizeduration;
		a->bezier = minimizebezier;
		a->endalpha = 0.0;
		a->k1 = minimizescale;
	} else {
		a->dur = closeduration;
		a->bezier = closebezier;
		a->endalpha = closealpha;
		a->k1 = closescale;
	}

	if (fabs(m->zoom_scale - 1.0) >= 1e-9)
		wlr_scene_node_for_each_buffer(&c->scene->node, zoom_scale_buffers, c);

	if (!closeanim_copy(a, &c->scene->node,
			(slide == 1 && tagstyle == 1) ? layers[LyrFloat] : c->scene->node.parent,
			-1, -c->scene->node.x, -c->scene->node.y) || a->n == 0) {
		if (a->n > 0)
			wlr_scene_node_destroy(a->nodes[0].node);
		free(a->nodes);
		free(a);
		return NULL;
	}

	a->tree = wlr_scene_tree_from_node(a->nodes[0].node);
	if (slide == 1 && tagstyle == 1)
		wlr_scene_node_raise_to_top(&a->tree->node);
	else
		wlr_scene_node_place_below(&a->tree->node, &c->scene->node);

	a->destroy.notify = closeanim_destroy_notify;
	wl_signal_add(&a->tree->node.events.destroy, &a->destroy);
	a->start_ms = lilith_monotonic_ms();
	wl_list_insert(&closeanims, &a->link);
	wlr_output_schedule_frame(m->wlr_output);
	return a;
}

void
closeanim_start(Client *c)
{
	closeanim_spawn(c, 0, 0);
}

void
closeanim_step(Monitor *m)
{
	CloseAnim *a, *tmp;
	uint64_t now;
	int busy = 0;

	if (wl_list_empty(&closeanims))
		return;

	now = lilith_monotonic_ms();
	wl_list_for_each_safe(a, tmp, &closeanims, link) {
		double t, e, k, alpha;

		if (a->mon != m)
			continue;
		t = (double)(now - a->start_ms) / (a->dur * 1000.0);
		if (a->open) {
			Client *oc = a->client;

			if (t >= 1.0 || !oc || !oc->scene || oc->mon != m) {
				wlr_scene_node_destroy(&a->tree->node);
				if (oc)
					openanim_reveal(oc);
				continue;
			}
			e = bezier_ease(a->bezier, t);
			k = a->k0 + (1.0 - a->k0) * e;
			if (k < 0.01)
				k = 0.01;
			/* Opacity either follows the easing curve or ramps
			 * linearly to full at openalphaend of the duration. */
			if (openalphaend > 0.0)
				alpha = a->a0 + (1.0 - a->a0) * MIN(1.0, t / openalphaend);
			else
				alpha = a->a0 + (1.0 - a->a0) * e;
			if (alpha < 0.0)
				alpha = 0.0;
			if (alpha > 1.0)
				alpha = 1.0;
			a->x = oc->scene->node.x;
			a->y = oc->scene->node.y;
			a->dx = (int)llround(a->mx * (1.0 - e));
			a->dy = (int)llround(a->my * (1.0 - e));
			closeanim_zoom_sync(a, m);
			wlr_scene_node_set_enabled(&a->tree->node, VISIBLEON(oc, m));
			closeanim_apply(a, k, alpha);
			busy = 1;
			continue;
		}
		if (t >= 1.0) {
			wlr_scene_node_destroy(&a->tree->node);
			continue;
		}
		closeanim_zoom_sync(a, m);
		e = bezier_ease(a->bezier, t);
		alpha = 1.0 - (1.0 - a->endalpha) * e;
		if (alpha < 0.0)
			alpha = 0.0;
		if (alpha > 1.0)
			alpha = 1.0;
		if (a->slide) {
			a->dx = (int)llround(-(double)a->dir * a->dist * e);
			if (a->endalpha >= 1.0 && !a->zused)
				wlr_scene_node_set_position(a->nodes[0].node, a->x + a->dx, a->y);
			else
				closeanim_apply(a, 1.0, alpha);
		} else {
			k = 1.0 + (a->k1 - 1.0) * e;
			if (k < 0.01)
				k = 0.01;
			a->dx = (int)llround(a->mx * e);
			a->dy = (int)llround(a->my * e);
			closeanim_apply(a, k, alpha);
		}
		busy = 1;
	}
	if (busy)
		wlr_output_schedule_frame(m->wlr_output);
}

void
tagslide_capture(Monitor *m, int dir, uint32_t newtags)
{
	Client *c;

	wl_list_for_each(c, &clients, link) {
		if (c->mon != m)
			continue;
		c->was_vis = VISIBLEON(c, m);
		openanim_abort(c);
		if (tagstyle == 2) {
			if (!(c->tags & newtags))
				closeanim_spawn(c, 2, dir);
		} else
			closeanim_spawn(c, 1, dir);
	}
}

void
tagslide_start(Monitor *m, int dir)
{
	if (!animatetag || tagduration <= 0.0 || tagstyle != 0)
		return;
	m->tag_from_x = (double)dir * (double)m->m.width * tagslide;
	m->tag_off_x = m->tag_from_x;
	m->tag_start_ms = lilith_monotonic_ms();
	m->tag_anim = 1;
	wlr_output_schedule_frame(m->wlr_output);
}

void
tagslide_step(Monitor *m)
{
	double t;

	if (!m->tag_anim)
		return;
	t = (double)(lilith_monotonic_ms() - m->tag_start_ms) / (tagduration * 1000.0);
	if (t >= 1.0) {
		m->tag_anim = 0;
		m->tag_off_x = 0.0;
	} else {
		m->tag_off_x = m->tag_from_x * (1.0 - bezier_ease(tagbezier, t));
	}
	zoom_apply(m);
	if (m->tag_anim)
		wlr_output_schedule_frame(m->wlr_output);
}

void
closeanim_flush(Monitor *m)
{
	CloseAnim *a, *tmp;

	wl_list_for_each_safe(a, tmp, &closeanims, link) {
		if (a->mon == m) {
			Client *oc = a->open ? a->client : NULL;
			wlr_scene_node_destroy(&a->tree->node);
			if (oc)
				openanim_reveal(oc);
		}
	}
}

static void
openanim_reveal(Client *c)
{
	if (c->scene && c->mon)
		wlr_scene_node_set_enabled(&c->scene->node,
				VISIBLEON(c, c->mon) && c != waiting_geo_client);
}

/* Grow c in from k0 times its size and opacity a0 over dur seconds, its
 * centre drifting in from (mx, my) px away (restore from minimised). */
static CloseAnim *
openanim_spawn_ex(Client *c, double dur, const char *bez, double k0, double a0,
		int mx, int my)
{
	Monitor *m = c ? c->mon : NULL;
	CloseAnim *a;
	double k, alpha;

	if (dur <= 0.0)
		return NULL;
	if (!m || m->asleep || c->opening || client_is_unmanaged(c) || c->isfullscreen
			|| !client_surface(c)->mapped || !c->scene || !c->scene->node.parent
			|| !c->scene->node.enabled || !VISIBLEON(c, m))
		return NULL;

	a = calloc(1, sizeof(*a));
	if (!a)
		return NULL;

	a->mon = m;
	a->x = c->scene->node.x;
	a->y = c->scene->node.y;
	a->w = MAX(1, (int)llround((double)c->geom.width  * m->zoom_scale));
	a->h = MAX(1, (int)llround((double)c->geom.height * m->zoom_scale));
	a->open = 1;
	a->client = c;
	a->dur = dur;
	a->bezier = bez;
	a->k0 = k0;
	a->a0 = a0;
	a->mx = a->dx = mx;
	a->my = a->dy = my;
	closeanim_zoom_init(a, m);

	/* Copy the window stretched to its box: a window placed with a spawn
	 * region still shows the buffer it drew before it learnt its size,
	 * which would otherwise make the copy too big to visibly grow. */
	wlr_scene_node_for_each_buffer(&c->scene_surface->node, geoanim_scale_buffers, c);
	if (!closeanim_copy(a, &c->scene->node, c->scene->node.parent,
			-1, -c->scene->node.x, -c->scene->node.y) || a->n == 0) {
		if (a->n > 0)
			wlr_scene_node_destroy(a->nodes[0].node);
		free(a->nodes);
		free(a);
		wlr_scene_node_for_each_buffer(&c->scene->node, zoom_scale_buffers, c);
		return NULL;
	}
	wlr_scene_node_for_each_buffer(&c->scene->node, zoom_scale_buffers, c);

	a->tree = wlr_scene_tree_from_node(a->nodes[0].node);
	wlr_scene_node_place_above(&a->tree->node, &c->scene->node);

	k = a->k0 < 0.01 ? 0.01 : a->k0;
	alpha = a->a0 < 0.0 ? 0.0 : (a->a0 > 1.0 ? 1.0 : a->a0);
	closeanim_apply(a, k, alpha);

	a->destroy.notify = closeanim_destroy_notify;
	wl_signal_add(&a->tree->node.events.destroy, &a->destroy);
	a->start_ms = lilith_monotonic_ms();
	wl_list_insert(&closeanims, &a->link);

	c->opening = 1;
	c->open_tree = a->tree;
	wlr_scene_node_set_enabled(&c->scene->node, 0);
	wlr_output_schedule_frame(m->wlr_output);
	return a;
}

static void
openanim_spawn(Client *c)
{
	if (animateopen)
		openanim_spawn_ex(c, openduration, openbezier, openscale, openalpha, 0, 0);
}

void
openanim_start(Client *c)
{
	openanim_spawn(c);
}

void
openanim_abort(Client *c)
{
	if (!c->opening || !c->open_tree)
		return;
	wlr_scene_node_destroy(&c->open_tree->node);
	openanim_reveal(c);
}

void
tagopen_start(Monitor *m)
{
	Client *c;

	if (tagstyle != 2 || !animatetag || tagduration <= 0.0)
		return;
	wl_list_for_each(c, &clients, link) {
		if (c->mon == m && !c->was_vis && VISIBLEON(c, m))
			openanim_spawn(c);
	}
}

#include "winctl.h"

void
mapnotify(struct wl_listener *listener, void *data)
{
	Client *p = NULL;
	Client *w, *c = wl_container_of(listener, c, map);
	Monitor *m;
	int i;
	static unsigned int lastid;

	c->scene = client_surface(c)->data = wlr_scene_tree_create(layers[LyrTile]);
	wlr_scene_node_set_enabled(&c->scene->node, client_is_unmanaged(c));
	c->scene_surface = c->type == XDGShell
			? wlr_scene_xdg_surface_create(c->scene, c->surface.xdg)
			: wlr_scene_subsurface_tree_create(c->scene, client_surface(c));
	c->scene->node.data = c->scene_surface->node.data = c;

	client_get_geometry(c, &c->geom);
	if (!c->id)
		c->id = ++lastid;

	if (client_is_unmanaged(c)) {
		wlr_scene_node_reparent(&c->scene->node, layers[LyrFloat]);
		wlr_scene_node_set_position(&c->scene->node, c->geom.x, c->geom.y);
		client_set_size(c, c->geom.width, c->geom.height);
		if (client_wants_focus(c)) {
			focusclient(c, 1);
			exclusive_focus = c;
		}
		goto unset_fullscreen;
	}

	for (i = 0; i < 4; i++) {
		c->inner_border[i] = wlr_scene_rect_create(c->scene, 0, 0,
			(const float[4]){0});
		c->inner_border[i]->node.data = c;

		c->outer_border[i] = wlr_scene_rect_create(c->scene, 0, 0,
			(const float[4]){0});
		c->outer_border[i]->node.data = c;
	}
	if (c->isurgent)
		client_set_border_color(c, urgent_inner_border_color, urgent_outer_border_color);
	else
		client_set_border_color(c, unfocused_inner_border_color, unfocused_outer_border_color);

	client_set_tiled(c, WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT);

	c->geom.width += 2 * c->bw;
	c->geom.height += 2 * c->bw;

	wl_list_insert(&clients, &c->link);
	wl_list_insert(&fstack, &c->flink);

	if ((p = client_get_parent(c))) {
		c->isfloating = 1;
		setmon(c, p->mon, p->tags);
	} else {
		applyrules(c);
	}
	printstatus();

	if (!client_is_unmanaged(c)) {
		if (c->iscentered && !c->isfullscreen && !has_pending_spawn_geo) {
			placecentered(c);
		} else if (c->isfullscreen || waiting_geo_client) {
			wlr_scene_node_set_enabled(&c->scene->node, 1);
		} else if (has_pending_spawn_geo) {
			has_pending_spawn_geo = 0;
			c->isfloating = 1;
			if (!c->mon)
				c->mon = selmon;
			if (c->mon) {
				struct wlr_box min_hint = {0};
				int bw2 = 2 * (int)c->bw;
				if (pending_spawn_geo.width  < min_hint.width  + bw2 && min_hint.width  > 0)
					pending_spawn_geo.width  = min_hint.width  + bw2;
				if (pending_spawn_geo.height < min_hint.height + bw2 && min_hint.height > 0)
					pending_spawn_geo.height = min_hint.height + bw2;
				c->geom = pending_spawn_geo;
			}
		} else {
			wlr_scene_node_set_enabled(&c->scene->node, 0);
			waiting_geo_client = c;
			spawnregion(NULL);
		}
	}
unset_fullscreen:
	m = c->mon ? c->mon : xytomon(c->geom.x, c->geom.y);
	wl_list_for_each(w, &clients, link) {
		if (w != c && w != p && w->isfullscreen && m == w->mon && (w->tags & c->tags))
			setfullscreen(w, 0);
	}

	if (m) {
		int tagidx = getcurrenttag(m);
		c->home_cx = m->canvas[tagidx].cx;
		c->home_cy = m->canvas[tagidx].cy;
	}
	openanim_start(c);

}

void
maximizenotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, maximize);
	int want;

	/* Maximise means "fill the gaps" here: grow into the free space
	 * around the window without covering its neighbours. */
#ifdef XWAYLAND
	if (client_is_x11(c)) {
		if (c->mon && client_surface(c) && client_surface(c)->mapped
				&& !c->isfullscreen)
			fillmax_toggle(c);
		return;
	}
#endif
	if (!c->surface.xdg->initialized)
		return;
	want = c->surface.xdg->toplevel->requested.maximized;
	if (!c->mon || !client_surface(c)->mapped || c->isfullscreen) {
		wlr_xdg_surface_schedule_configure(c->surface.xdg);
		return;
	}
	if (want != fillmax_active(c))
		fillmax_toggle(c);
	else if (!want && c->fillmax)
		fillmax_clear(c);
	else
		wlr_xdg_surface_schedule_configure(c->surface.xdg);
}

void
motionabsolute(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_motion_absolute_event *event = data;
	double lx, ly, dx, dy;

	if (!event->time_msec)
		wlr_cursor_warp_absolute(cursor, &event->pointer->base, event->x, event->y);

	wlr_cursor_absolute_to_layout_coords(cursor, &event->pointer->base, event->x, event->y, &lx, &ly);
	dx = lx - cursor->x;
	dy = ly - cursor->y;
	motionnotify(event->time_msec, &event->pointer->base, dx, dy, dx, dy);
}

void
motionnotify(uint32_t time, struct wlr_input_device *device, double dx, double dy,
		double dx_unaccel, double dy_unaccel)
{
	double sx = 0, sy = 0, sx_confined, sy_confined;
	Client *c = NULL, *w = NULL;
	LayerSurface *l = NULL;
	struct wlr_surface *surface = NULL;
	struct wlr_pointer_constraint_v1 *constraint;

	if (time) {
		wlr_relative_pointer_manager_v1_send_relative_motion(
				relative_pointer_mgr, seat, (uint64_t)time * 1000,
				dx, dy, dx_unaccel, dy_unaccel);

		wl_list_for_each(constraint, &pointer_constraints->constraints, link)
			cursorconstrain(constraint);

		if (active_constraint && cursor_mode != CurResize && cursor_mode != CurMove) {
			toplevel_from_wlr_surface(active_constraint->surface, &c, NULL);
			if (c && active_constraint->surface == seat->pointer_state.focused_surface) {
				sx = cursor->x - c->geom.x - c->bw;
				sy = cursor->y - c->geom.y - c->bw;
				if (wlr_region_confine(&active_constraint->region, sx, sy,
						sx + dx, sy + dy, &sx_confined, &sy_confined)) {
					dx = sx_confined - sx;
					dy = sy_confined - sy;
				}

				if (active_constraint->type == WLR_POINTER_CONSTRAINT_V1_LOCKED)
					return;
			}
		}

		wlr_cursor_move(cursor, device, dx, dy);
		wlr_idle_notifier_v1_notify_activity(idle_notifier, seat);

		if (sloppyfocus)
			selmon = xytomon(cursor->x, cursor->y);
	}

	wlr_scene_node_set_position(&drag_icon->node, (int)round(cursor->x), (int)round(cursor->y));

	if (cursor_mode == CurSpawnRegion) {
		spawnregion_x2 = cursor->x;
		spawnregion_y2 = cursor->y;
		spawnregion_update_rect();
		return;
	}
	if (cursor_mode == CurMove) {
		if (canvas_panning) {
			int tagidx;
			double raw_dx, raw_dy;
			double pdx_f, pdy_f;
			int pdx, pdy;
			Client *pc;
			if (!selmon) {
				canvas_panning = 0;
				cursor_mode = CurNormal;
				wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
				return;
			}
			tagidx = getcurrenttag(selmon);
			raw_dx = cursor->x - canvas_pan_last_x;
			raw_dy = cursor->y - canvas_pan_last_y;
			canvas_pan_last_x = cursor->x;
			canvas_pan_last_y = cursor->y;
			if (movecanvasmouse_multiplier_is_affected_by_zoom) {
				double s = selmon->zoom_scale;
				if (fabs(s) < 1e-9) s = 1.0;
				pdx_f = raw_dx * canvas_pan_multiplier / s;
				pdy_f = raw_dy * canvas_pan_multiplier / s;
			} else {
				pdx_f = raw_dx * canvas_pan_multiplier;
				pdy_f = raw_dy * canvas_pan_multiplier;
			}
			canvas_pan_accum_x += (float)pdx_f;
			canvas_pan_accum_y += (float)pdy_f;
			pdx = (int)canvas_pan_accum_x;
			pdy = (int)canvas_pan_accum_y;
			canvas_pan_accum_x -= pdx;
			canvas_pan_accum_y -= pdy;
			selmon->canvas[tagidx].cx += pdx;
			selmon->canvas[tagidx].cy += pdy;
			inertia_sample(selmon->canvas[tagidx].cx, selmon->canvas[tagidx].cy);
			wl_list_for_each(pc, &clients, link) {
				if (!ONVIEW(pc, selmon))
					continue;
				pc->geom.x += pdx;
				pc->geom.y += pdy;
			}
			zoom_apply(selmon);
		} else if (grabc) {
			{
				double zmv_s = grabc->mon ? grabc->mon->zoom_scale : 1.0;
				int zmv_nx, zmv_ny;
				if (fabs(zmv_s) < 1e-9) zmv_s = 1.0;
				zmv_nx = (int)llround((cursor->x - grabcx - (grabc->mon ? grabc->mon->zoom_pan_x : 0.0)) / zmv_s);
				zmv_ny = (int)llround((cursor->y - grabcy - (grabc->mon ? grabc->mon->zoom_pan_y : 0.0)) / zmv_s);
				inertia_sample(zmv_nx, zmv_ny);
				if (grabc->mon)
					snap_edges(grabc, grabc->mon, &zmv_nx, &zmv_ny);
				canvas_move_window(grabc, zmv_nx, zmv_ny);
			}
		}
		return;
	} else if (cursor_mode == CurResize) {
		if (grabc && grabc->mon) {
			double rzs = grabc->mon->zoom_scale;
			int rzsx, rzsy, new_w, new_h;
			struct wlr_box geo;
			if (fabs(rzs) < 1e-9) rzs = 1.0;
			rzsx = (int)llround(resize_grab_world_x * rzs + grabc->mon->zoom_pan_x);
			rzsy = (int)llround(resize_grab_world_y * rzs + grabc->mon->zoom_pan_y);
			new_w = (int)llround((cursor->x - rzsx) / rzs);
			new_h = (int)llround((cursor->y - rzsy) / rzs);
			geo = (struct wlr_box){.x = grabc->geom.x, .y = grabc->geom.y,
				.width = new_w, .height = new_h};
			resize_magnetically(grabc, grabc->mon, &geo);
			resize(grabc, geo, 1);
		} else {
			struct wlr_box geo;
			geo = (struct wlr_box){.x = grabc->geom.x, .y = grabc->geom.y,
				.width = (int)round(cursor->x) - grabc->geom.x,
				.height = (int)round(cursor->y) - grabc->geom.y};
			resize_magnetically(grabc, grabc->mon, &geo);
			resize(grabc, geo, 1);
		}
		return;
	}

	/* Find what is under the cursor only now that it has moved, so hover
	 * and sloppy focus follow this event instead of the previous one. */
	xytonode(cursor->x, cursor->y, &surface, &c, &l, &sx, &sy);

	/* window controls: show the pill near a window's top edge; over it,
	 * the window itself gets no pointer events */
	if (winctl_motion(l ? NULL : c, cursor->x, cursor->y)
			&& (cursor_mode != CurPressed || winctl_grab)) {
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");
		pointerfocus(c, NULL, 0, 0, time);
		return;
	}

	if (cursor_mode == CurPressed && !seat->drag
			&& surface != seat->pointer_state.focused_surface
			&& toplevel_from_wlr_surface(seat->pointer_state.focused_surface, &w, &l) >= 0) {
		c = w;
		surface = seat->pointer_state.focused_surface;
		if (l) {
			sx = cursor->x - l->scene->node.x;
			sy = cursor->y - l->scene->node.y;
		} else if (w && w->mon && fabs(w->mon->zoom_scale - 1.0) >= 1e-9) {
			double s = w->mon->zoom_scale;
			int scene_x = (int)llround((double)w->geom.x * s + w->mon->zoom_pan_x);
			int scene_y = (int)llround((double)w->geom.y * s + w->mon->zoom_pan_y);
			int bw_s    = MAX(1, (int)llround((double)w->bw * s));
			int gw_s    = (int)llround((double)w->geom.width  * s);
			int gh_s    = (int)llround((double)w->geom.height * s);
			int inner_w = MAX(1, gw_s - 2 * bw_s);
			int inner_h = MAX(1, gh_s - 2 * bw_s);
			double cw   = (double)MAX(1, w->geom.width  - 2 * w->bw);
			double ch   = (double)MAX(1, w->geom.height - 2 * w->bw);
			sx = (cursor->x - (scene_x + bw_s)) * cw / (double)inner_w;
			sy = (cursor->y - (scene_y + bw_s)) * ch / (double)inner_h;
		} else {
			sx = cursor->x - w->geom.x;
			sy = cursor->y - w->geom.y;
		}
	}

	if (!surface && !seat->drag && !spawnregion_active)
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");

	if (c && !surface && c->mon && fabs(c->mon->zoom_scale - 1.0) >= 1e-9)
		surface = client_surface(c);

	pointerfocus(c, surface, sx, sy, time);
}

void
motionrelative(struct wl_listener *listener, void *data)
{
	struct wlr_pointer_motion_event *event = data;
	motionnotify(event->time_msec, &event->pointer->base, event->delta_x, event->delta_y,
			event->unaccel_dx, event->unaccel_dy);
}

void
moveresize(const Arg *arg)
{
	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;
	xytonode(cursor->x, cursor->y, NULL, &grabc, NULL, NULL, NULL);
	if (!grabc || client_is_unmanaged(grabc) || grabc->isfullscreen)
		return;

	setfloating(grabc, 1);
	geoanim_end(grabc);
	resize_snap_x_target = 0;
	resize_snap_y_target = 0;
	switch (cursor_mode = arg->ui) {
	case CurMove: {
		Monitor *m = grabc->mon;
		double s;
		int mvsx, mvsy;
		s = m ? m->zoom_scale : 1.0;
		if (fabs(s) < 1e-9) s = 1.0;
		mvsx = m ? (int)llround((double)grabc->geom.x * s + m->zoom_pan_x) : grabc->geom.x;
		mvsy = m ? (int)llround((double)grabc->geom.y * s + m->zoom_pan_y) : grabc->geom.y;
		grabcx = (int)round(cursor->x) - mvsx;
		grabcy = (int)round(cursor->y) - mvsy;
		inertia_grab_begin(grabc);
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "all-scroll");
		break;
	}
	case CurResize: {
		Monitor *m = grabc->mon;
		double s;
		int ex, ey;
		s = m ? m->zoom_scale : 1.0;
		if (fabs(s) < 1e-9) s = 1.0;
		resize_grab_world_x = grabc->geom.x;
		resize_grab_world_y = grabc->geom.y;
		ex = m ? (int)llround((double)(grabc->geom.x + grabc->geom.width) * s + m->zoom_pan_x)
		       : grabc->geom.x + grabc->geom.width;
		ey = m ? (int)llround((double)(grabc->geom.y + grabc->geom.height) * s + m->zoom_pan_y)
		       : grabc->geom.y + grabc->geom.height;
		wlr_cursor_warp_closest(cursor, NULL, ex, ey);
		wlr_cursor_set_xcursor(cursor, cursor_mgr, "se-resize");
		break;
	}
	}
}

void
outputmgrapply(struct wl_listener *listener, void *data)
{
	struct wlr_output_configuration_v1 *config = data;
	outputmgrapplyortest(config, 0);
}

void
outputmgrapplyortest(struct wlr_output_configuration_v1 *config, int test)
{
	struct wlr_output_configuration_head_v1 *config_head;
	int ok = 1;

	wl_list_for_each(config_head, &config->heads, link) {
		struct wlr_output *wlr_output = config_head->state.output;
		Monitor *m = wlr_output->data;
		struct wlr_output_state state;

		m->asleep = 0;

		wlr_output_state_init(&state);
		wlr_output_state_set_enabled(&state, config_head->state.enabled);
		if (!config_head->state.enabled)
			goto apply_or_test;

		if (config_head->state.mode)
			wlr_output_state_set_mode(&state, config_head->state.mode);
		else
			wlr_output_state_set_custom_mode(&state,
					config_head->state.custom_mode.width,
					config_head->state.custom_mode.height,
					config_head->state.custom_mode.refresh);

		wlr_output_state_set_transform(&state, config_head->state.transform);
		wlr_output_state_set_scale(&state, config_head->state.scale);
		wlr_output_state_set_adaptive_sync_enabled(&state,
				config_head->state.adaptive_sync_enabled);

apply_or_test:
		ok &= test ? wlr_output_test_state(wlr_output, &state)
				: wlr_output_commit_state(wlr_output, &state);

		if (!test && wlr_output->enabled && (m->m.x != config_head->state.x || m->m.y != config_head->state.y))
			wlr_output_layout_add(output_layout, wlr_output,
					config_head->state.x, config_head->state.y);

		wlr_output_state_finish(&state);
	}

	if (ok)
		wlr_output_configuration_v1_send_succeeded(config);
	else
		wlr_output_configuration_v1_send_failed(config);
	wlr_output_configuration_v1_destroy(config);

	updatemons(NULL, NULL);
}

void
outputmgrtest(struct wl_listener *listener, void *data)
{
	struct wlr_output_configuration_v1 *config = data;
	outputmgrapplyortest(config, 1);
}

void
pointerfocus(Client *c, struct wlr_surface *surface, double sx, double sy,
		uint32_t time)
{
	struct timespec now;

	if (surface != seat->pointer_state.focused_surface &&
			sloppyfocus && time && c && !client_is_unmanaged(c))
		focusclient(c, 1);

	if (!surface) {
		wlr_seat_pointer_notify_clear_focus(seat);
		return;
	}

	if (!time) {
		clock_gettime(CLOCK_MONOTONIC, &now);
		time = now.tv_sec * 1000 + now.tv_nsec / 1000000;
	}

	wlr_seat_pointer_notify_enter(seat, surface, sx, sy);
	wlr_seat_pointer_notify_motion(seat, time, sx, sy);
}

void
printstatus(void)
{
	Monitor *m = NULL;
	Client *c;
	uint32_t occ, urg, sel;

	wl_list_for_each(m, &mons, link) {
		occ = urg = 0;
		wl_list_for_each(c, &clients, link) {
			if (c->mon != m)
				continue;
			occ |= c->tags;
			if (c->isurgent)
				urg |= c->tags;
		}
		if ((c = focustop(m))) {
			printf("%s title %s\n", m->wlr_output->name, client_get_title(c));
			printf("%s appid %s\n", m->wlr_output->name, client_get_appid(c));
			printf("%s fullscreen %d\n", m->wlr_output->name, c->isfullscreen);
			printf("%s floating %d\n", m->wlr_output->name, c->isfloating);
			sel = c->tags;
		} else {
			printf("%s title \n", m->wlr_output->name);
			printf("%s appid \n", m->wlr_output->name);
			printf("%s fullscreen \n", m->wlr_output->name);
			printf("%s floating \n", m->wlr_output->name);
			sel = 0;
		}

		printf("%s selmon %u\n", m->wlr_output->name, m == selmon);
		printf("%s tags %"PRIu32" %"PRIu32" %"PRIu32" %"PRIu32"\n",
			m->wlr_output->name, occ, m->tagset[m->seltags], sel, urg);
		printf("%s layout ><>\n", m->wlr_output->name);
	}
	fflush(stdout);
	ipc_writestate();
	bar_draw_all();
}

void
powermgrsetmode(struct wl_listener *listener, void *data)
{
	struct wlr_output_power_v1_set_mode_event *event = data;
	struct wlr_output_state state = {0};
	Monitor *m = event->output->data;

	if (!m)
		return;

	m->gamma_lut_changed = 1;
	wlr_output_state_set_enabled(&state, event->mode);
	wlr_output_commit_state(m->wlr_output, &state);

	m->asleep = !event->mode;
	updatemons(NULL, NULL);
}

void
quit(const Arg *arg)
{
	wl_display_terminate(dpy);
}

void
rendermon(struct wl_listener *listener, void *data)
{
	Monitor *m = wl_container_of(listener, m, frame);
	Client *c;
	struct wlr_output_state pending = {0};
	struct timespec now;

	pan_anim_step(m);
	wallpaper_fade_step(m);

	closeanim_step(m);
	geoanim_step(m);
	winctl_step(m);

	tagslide_step(m);

	bar_anim_step(m);
	bar_hanim_step(m);

	inertia_step(m);
	canvas_inertia_step(m);

	zoom_frame(m);

	wl_list_for_each(c, &clients, link) {
		if (c->resize && !c->isfloating && client_is_rendered_on_mon(c, m) && !client_is_stopped(c))
			goto skip;
	}

	if (fabs(m->zoom_scale - 1.0) > 1e-5)
		zoom_apply(m);

	fx_frame(m);

	if (!wlr_scene_output_build_state(m->scene_output, &pending, NULL))
		goto skip;
	if (!wlr_output_commit_state(m->wlr_output, &pending))
		wlr_log(WLR_ERROR, "Failed to commit rendered frame on %s", m->wlr_output->name);

skip:
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(m->scene_output, &now);
	wlr_output_state_finish(&pending);
}

void
requestdecorationmode(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, set_decoration_mode);
	if (c->surface.xdg->initialized)
		wlr_xdg_toplevel_decoration_v1_set_mode(c->decoration,
				WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE);
}

void
requeststartdrag(struct wl_listener *listener, void *data)
{
	struct wlr_seat_request_start_drag_event *event = data;

	if (wlr_seat_validate_pointer_grab_serial(seat, event->origin,
			event->serial))
		wlr_seat_start_pointer_drag(seat, event->drag, event->serial);
	else
		wlr_data_source_destroy(event->drag->source);
}

void
requestmonstate(struct wl_listener *listener, void *data)
{
	struct wlr_output_event_request_state *event = data;
	wlr_output_commit_state(event->output, event->state);
	updatemons(NULL, NULL);
}

void
resize(Client *c, struct wlr_box geo, int interact)
{
	struct wlr_box *bbox;

	if (!c->mon || !client_surface(c)->mapped)
		return;

	bbox = interact ? &sgeom : &c->mon->w;

	client_set_bounds(c, geo.width, geo.height);
	/* (going fullscreen keeps it: leaving restores the filled box) */
	if (c->fillmax && !c->isfullscreen && (geo.width != c->fill_geom.width
			|| geo.height != c->fill_geom.height))
		fillmax_clear(c);
	c->geom = geo;
	if (c->mon && fabs(c->mon->zoom_scale - 1.0) >= 1e-9) {
		c->geom.width  = MAX(1 + 2 * (int)c->bw, c->geom.width);
		c->geom.height = MAX(1 + 2 * (int)c->bw, c->geom.height);
	} else
	if (!c->isfloating || cursor_mode == CurResize)
		applybounds(c, bbox);

	/* Never hand wlroots a size smaller than the borders: a negative
	 * width/height trips an assertion in wlr_xdg_toplevel_set_size and
	 * aborts the whole compositor. */
	c->geom.width  = MAX(1 + 2 * (int)c->bw, c->geom.width);
	c->geom.height = MAX(1 + 2 * (int)c->bw, c->geom.height);

	zoom_update_scene_client(c);

	c->resize = client_set_size(c, c->geom.width - 2 * c->bw,
			c->geom.height - 2 * c->bw);
	geoanim_set_clip(c);
}

void
run(char *startup_cmd)
{
	const char *socket = wl_display_add_socket_auto(dpy);
	if (!socket)
		die("startup: display_add_socket_auto");
	setenv("WAYLAND_DISPLAY", socket, 1);

	if (!wlr_backend_start(backend))
		die("startup: backend_start");

	if (startup_cmd) {
		int piperw[2];
		if (pipe(piperw) < 0)
			die("startup: pipe:");
		if ((child_pid = fork()) < 0)
			die("startup: fork:");
		if (child_pid == 0) {
			setsid();
			dup2(piperw[0], STDIN_FILENO);
			close(piperw[0]);
			close(piperw[1]);
			execl("/bin/sh", "/bin/sh", "-c", startup_cmd, NULL);
			die("startup: execl:");
		}
		dup2(piperw[1], STDOUT_FILENO);
		close(piperw[1]);
		close(piperw[0]);
	}

	if (fd_set_nonblock(STDOUT_FILENO) < 0)
		close(STDOUT_FILENO);

	printstatus();

	selmon = xytomon(cursor->x, cursor->y);

	wlr_cursor_warp_closest(cursor, NULL, cursor->x, cursor->y);
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");

	wl_display_run(dpy);
}

void
setcursor(struct wl_listener *listener, void *data)
{
	struct wlr_seat_pointer_request_set_cursor_event *event = data;
	if (spawnregion_active)
		return;
	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;
	if (event->seat_client == seat->pointer_state.focused_client)
		wlr_cursor_set_surface(cursor, event->surface,
				event->hotspot_x, event->hotspot_y);
}

void
setcursorshape(struct wl_listener *listener, void *data)
{
	struct wlr_cursor_shape_manager_v1_request_set_shape_event *event = data;

	if (spawnregion_active)
		return;
	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;
	if (event->seat_client == seat->pointer_state.focused_client)
		wlr_cursor_set_xcursor(cursor, cursor_mgr,
				wlr_cursor_shape_v1_name(event->shape));
}

void
setfloating(Client *c, int floating)
{
	c->isfloating = floating;
}

void
setfullscreen(Client *c, int fullscreen)
{
	int was = c->isfullscreen;

	if (c->isfakefullscreen)
		return;
	c->isfullscreen = fullscreen;
	if (!c->mon || !client_surface(c)->mapped)
		return;
	if (!was != !fullscreen)
		geoanim_begin(c);

		c->bw = fullscreen ? 0 : (innerborderpx + outerborderpx);
		c->ibw = fullscreen ? 0 : innerborderpx;
		c->obw = fullscreen ? 0 : outerborderpx;

	client_set_fullscreen(c, fullscreen);
	zoom_notify_client(c);
	wlr_scene_node_reparent(&c->scene->node, layers[c->isfullscreen
			? LyrFS : c->isfloating ? LyrFloat : LyrTile]);

	if (fullscreen) {
		c->prev = c->geom;
		resize(c, c->mon->m, 0);
	} else {
		resize(c, c->prev, 0);
	}
	arrange(c->mon);
	printstatus();
}

void
setmon(Client *c, Monitor *m, uint32_t newtags)
{
	Monitor *oldmon = c->mon;

	if (oldmon == m)
		return;
	c->mon = m;
	c->prev = c->geom;

	if (oldmon)
		arrange(oldmon);
	if (m) {
		resize(c, c->geom, 0);
		c->tags = newtags ? newtags : m->tagset[m->seltags];

#if CENTER_NEW_WINDOWS
c->prev.x = (m->w.width - c->prev.width) / 2 + m->w.x;
		c->prev.y = (m->w.height - c->prev.height) / 2 + m->w.y;
#endif
		setfullscreen(c, c->isfullscreen);
		setfloating(c, c->isfloating);
		{
			int tagidx = getcurrenttag(m);
			c->home_cx = m->canvas[tagidx].cx;
			c->home_cy = m->canvas[tagidx].cy;
		}
	}
	focusclient(focustop(selmon), 1);
}

void
setpsel(struct wl_listener *listener, void *data)
{
	struct wlr_seat_request_set_primary_selection_event *event = data;
	wlr_seat_set_primary_selection(seat, event->source, event->serial);
}

void
setsel(struct wl_listener *listener, void *data)
{
	struct wlr_seat_request_set_selection_event *event = data;
	wlr_seat_set_selection(seat, event->source, event->serial);
}

#ifdef LIVECOLORS_FILE
static int livecolors_wd = -1;
static char livecolors_dir[4096], livecolors_name[256];

static int
livecolors_hex(const char *h, uint32_t *rgb)
{
	char *end;
	unsigned long v;
	if (*h == '#')
		h++;
	v = strtoul(h, &end, 16);
	if (end - h != 6)
		return 0;
	*rgb = (uint32_t)v;
	return 1;
}

static void
livecolors_load(void)
{
	char path[4400], line[4400], key[64], val[64], *p, *e;
	FILE *f;
	Client *c, *sel;
	Monitor *m;
	uint32_t rgb;
	size_t i;
	int changed = 0;

	snprintf(path, sizeof(path), "%s/%s", livecolors_dir, livecolors_name);
	if (!(f = fopen(path, "r")))
		return;
	while (fgets(line, sizeof(line), f)) {
		if (sscanf(line, "%63s %63s", key, val) != 2)
			continue;
		if (!strcmp(key, "wallpaper")) {
			/* "wallpaper /path/to/image": the rest of the line is the path */
			p = line + strspn(line, " \t");
			p += strlen(key);
			p += strspn(p, " \t");
			e = p + strlen(p);
			while (e > p && strchr(" \t\r\n", e[-1]))
				*--e = '\0';
			wallpaper_set(p);
			continue;
		}
		if (!livecolors_hex(val, &rgb))
			continue;
		for (i = 0; i < LENGTH(livecolors); i++) {
			const LiveColor *lc = &livecolors[i];
			if (strcmp(lc->key, key))
				continue;
			if (lc->f) {
				lc->f[0] = ((rgb >> 16) & 0xff) / 255.0f;
				lc->f[1] = ((rgb >> 8) & 0xff) / 255.0f;
				lc->f[2] = (rgb & 0xff) / 255.0f;
				lc->f[3] = lc->alpha / 255.0f;
			}
			if (lc->u)
				*lc->u = (rgb << 8) | lc->alpha;
			changed = 1;
		}
	}
	fclose(f);
	if (!changed || !scene)
		return;

	wlr_scene_rect_set_color(root_bg, rootcolor);
	wl_list_for_each(m, &mons, link) {
		if (m->fullscreen_bg)
			wlr_scene_rect_set_color(m->fullscreen_bg, fullscreen_bg);
		if (m->wp_bg)
			wlr_scene_rect_set_color(m->wp_bg, wallpaper_bgcolor);
		fx_wallpaper_changed(m);
	}
	sel = selmon ? focustop(selmon) : NULL;
	wl_list_for_each(c, &clients, link) {
		if (client_is_unmanaged(c) || !c->inner_border[0])
			continue;
		if (c->isurgent)
			client_set_border_color(c, urgent_inner_border_color, urgent_outer_border_color);
		else if (c == sel)
			client_set_border_color(c, focused_inner_border_color, focused_outer_border_color);
		else
			client_set_border_color(c, unfocused_inner_border_color, unfocused_outer_border_color);
	}
	bar_draw_all();
	winctl_recolor();
}

static int
livecolors_event(int fd, uint32_t mask, void *data)
{
	char buf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
	const struct inotify_event *ev;
	ssize_t n;
	int hit = 0;

	while ((n = read(fd, buf, sizeof(buf))) > 0) {
		for (char *p = buf; p < buf + n; p += sizeof(*ev) + ev->len) {
			ev = (const struct inotify_event *)p;
			if (ev->len && !strcmp(ev->name, livecolors_name))
				hit = 1;
		}
	}
	if (hit)
		livecolors_load();
	return 0;
}

static void
livecolors_init(void)
{
	const char *file = getenv("LILITH_COLORS"), *home = getenv("HOME"), *slash;
	char path[4096];
	int fd;

	if (!file || !*file)
		file = LIVECOLORS_FILE;
	if (file[0] == '~' && file[1] == '/' && home)
		snprintf(path, sizeof(path), "%s%s", home, file + 1);
	else
		snprintf(path, sizeof(path), "%s", file);
	if (!(slash = strrchr(path, '/')))
		return;
	snprintf(livecolors_name, sizeof(livecolors_name), "%s", slash + 1);
	snprintf(livecolors_dir, sizeof(livecolors_dir), "%.*s", (int)(slash - path), path);

	livecolors_load();
	if ((fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC)) < 0)
		return;
	livecolors_wd = inotify_add_watch(fd, livecolors_dir, IN_CLOSE_WRITE | IN_MOVED_TO);
	if (livecolors_wd < 0) {
		close(fd);
		return;
	}
	wl_event_loop_add_fd(event_loop, fd, WL_EVENT_READABLE, livecolors_event, NULL);
}
#endif

void
setup(void)
{
	int drm_fd, i, sig[] = {SIGCHLD, SIGINT, SIGTERM, SIGPIPE};
	struct sigaction sa = {.sa_flags = SA_RESTART, .sa_handler = handlesig};
	sigemptyset(&sa.sa_mask);

	for (i = 0; i < (int)LENGTH(sig); i++)
		sigaction(sig[i], &sa, NULL);

	wlr_log_init(log_level, NULL);

	dpy = wl_display_create();
	event_loop = wl_display_get_event_loop(dpy);

	if (!(backend = wlr_backend_autocreate(event_loop, &session)))
		die("couldn't create backend");

	scene = wlr_scene_create();
	root_bg = wlr_scene_rect_create(&scene->tree, 0, 0, rootcolor);
	wallpaper_layer = wlr_scene_tree_create(&scene->tree);
	fx_blur_layer = wlr_scene_tree_create(&scene->tree);
	fx_init();
	for (i = 0; i < NUM_LAYERS; i++)
		layers[i] = wlr_scene_tree_create(&scene->tree);
	drag_icon = wlr_scene_tree_create(&scene->tree);
	wlr_scene_node_place_below(&drag_icon->node, &layers[LyrBlock]->node);

	/* scenefx draws the scene with its own GLES2 renderer (blur, rounded
	 * corners, shadows); there is no Vulkan or pixman fallback. */
	if (!(drw = fx_renderer_create(backend)))
		die("couldn't create the scenefx (GLES2) renderer");
	wl_signal_add(&drw->events.lost, &gpu_reset);

	wlr_renderer_init_wl_shm(drw, dpy);

	if (wlr_renderer_get_texture_formats(drw, WLR_BUFFER_CAP_DMABUF)) {
		wlr_drm_create(dpy, drw);
		wlr_scene_set_linux_dmabuf_v1(scene,
				wlr_linux_dmabuf_v1_create_with_renderer(dpy, 5, drw));
	}

	if ((drm_fd = wlr_renderer_get_drm_fd(drw)) >= 0 && drw->features.timeline
			&& backend->features.timeline)
		wlr_linux_drm_syncobj_manager_v1_create(dpy, 1, drm_fd);

	if (!(alloc = wlr_allocator_autocreate(backend, drw)))
		die("couldn't create allocator");

	wallpaper_init();

	compositor = wlr_compositor_create(dpy, 6, drw);
	wlr_subcompositor_create(dpy);
	wlr_data_device_manager_create(dpy);
	wlr_export_dmabuf_manager_v1_create(dpy);
	wlr_screencopy_manager_v1_create(dpy);
	/* Newer screen capture (grim, Quickshell's ScreencopyView prefer it) */
	wlr_ext_image_copy_capture_manager_v1_create(dpy, 1);
	wlr_ext_output_image_capture_source_manager_v1_create(dpy, 1);
	wlr_data_control_manager_v1_create(dpy);
	wlr_ext_data_control_manager_v1_create(dpy, 1);
	wlr_primary_selection_v1_device_manager_create(dpy);
	wlr_viewporter_create(dpy);
	wlr_single_pixel_buffer_manager_v1_create(dpy);
	wlr_fractional_scale_manager_v1_create(dpy, 1);
	wlr_presentation_create(dpy, backend, 2);
	wlr_alpha_modifier_v1_create(dpy);

	activation = wlr_xdg_activation_v1_create(dpy);
	wl_signal_add(&activation->events.request_activate, &request_activate);

	wlr_scene_set_gamma_control_manager_v1(scene, wlr_gamma_control_manager_v1_create(dpy));

	power_mgr = wlr_output_power_manager_v1_create(dpy);
	wl_signal_add(&power_mgr->events.set_mode, &output_power_mgr_set_mode);

	output_layout = wlr_output_layout_create(dpy);
	wl_signal_add(&output_layout->events.change, &layout_change);

	wlr_xdg_output_manager_v1_create(dpy, output_layout);

	wl_list_init(&mons);
	wl_list_init(&savedstates);
	wl_signal_add(&backend->events.new_output, &new_output);

	wl_list_init(&clients);
	wl_list_init(&fstack);
	wl_list_init(&popup_zoom_list);

	xdg_shell = wlr_xdg_shell_create(dpy, 6);
	wl_signal_add(&xdg_shell->events.new_toplevel, &new_xdg_toplevel);
	wl_signal_add(&xdg_shell->events.new_popup, &new_xdg_popup);

	layer_shell = wlr_layer_shell_v1_create(dpy, 4);
	wl_signal_add(&layer_shell->events.new_surface, &new_layer_surface);

	idle_notifier = wlr_idle_notifier_v1_create(dpy);

	idle_inhibit_mgr = wlr_idle_inhibit_v1_create(dpy);
	wl_signal_add(&idle_inhibit_mgr->events.new_inhibitor, &new_idle_inhibitor);

	session_lock_mgr = wlr_session_lock_manager_v1_create(dpy);
	wl_signal_add(&session_lock_mgr->events.new_lock, &new_session_lock);
	locked_bg = wlr_scene_rect_create(layers[LyrBlock], sgeom.width, sgeom.height,
			(float [4]){0.1f, 0.1f, 0.1f, 1.0f});
	wlr_scene_node_set_enabled(&locked_bg->node, 0);

	wlr_server_decoration_manager_set_default_mode(
			wlr_server_decoration_manager_create(dpy),
			WLR_SERVER_DECORATION_MANAGER_MODE_SERVER);
	xdg_decoration_mgr = wlr_xdg_decoration_manager_v1_create(dpy);
	wl_signal_add(&xdg_decoration_mgr->events.new_toplevel_decoration, &new_xdg_decoration);

	pointer_constraints = wlr_pointer_constraints_v1_create(dpy);
	pointer_gestures = wlr_pointer_gestures_v1_create(dpy);
	wl_signal_add(&pointer_constraints->events.new_constraint, &new_pointer_constraint);

	relative_pointer_mgr = wlr_relative_pointer_manager_v1_create(dpy);

	tablet_mgr = wlr_tablet_v2_create(dpy);

	cursor = wlr_cursor_create();
	wlr_cursor_attach_output_layout(cursor, output_layout);

	cursor_mgr = wlr_xcursor_manager_create(getenv("XCURSOR_THEME"),
			getenv("XCURSOR_SIZE") ? atoi(getenv("XCURSOR_SIZE")) : 24);
	setenv("XCURSOR_SIZE", getenv("XCURSOR_SIZE") ? getenv("XCURSOR_SIZE") : "24", 1);

	wl_signal_add(&cursor->events.motion, &cursor_motion);
	wl_signal_add(&cursor->events.motion_absolute, &cursor_motion_absolute);
	wl_signal_add(&cursor->events.button, &cursor_button);
	wl_signal_add(&cursor->events.axis, &cursor_axis);
	wl_signal_add(&cursor->events.frame, &cursor_frame);

	wl_signal_add(&cursor->events.tablet_tool_proximity, &tablet_tool_proximity);
	wl_signal_add(&cursor->events.tablet_tool_axis, &tablet_tool_axis);
	wl_signal_add(&cursor->events.tablet_tool_button, &tablet_tool_button);
	wl_signal_add(&cursor->events.tablet_tool_tip, &tablet_tool_tip);

	cursor_shape_mgr = wlr_cursor_shape_manager_v1_create(dpy, 1);
	wl_signal_add(&cursor_shape_mgr->events.request_set_shape, &request_set_cursor_shape);

	wl_signal_add(&backend->events.new_input, &new_input_device);
	virtual_keyboard_mgr = wlr_virtual_keyboard_manager_v1_create(dpy);
	wl_signal_add(&virtual_keyboard_mgr->events.new_virtual_keyboard,
			&new_virtual_keyboard);
	virtual_pointer_mgr = wlr_virtual_pointer_manager_v1_create(dpy);
	wl_signal_add(&virtual_pointer_mgr->events.new_virtual_pointer,
			&new_virtual_pointer);

	seat = wlr_seat_create(dpy, "seat0");
	wl_signal_add(&seat->events.request_set_cursor, &request_cursor);
	wl_signal_add(&seat->events.request_set_selection, &request_set_sel);
	wl_signal_add(&seat->events.request_set_primary_selection, &request_set_psel);
	wl_signal_add(&seat->events.request_start_drag, &request_start_drag);
	wl_signal_add(&seat->events.start_drag, &start_drag);

	kb_group = createkeyboardgroup();
	wl_list_init(&kb_group->destroy.link);

	output_mgr = wlr_output_manager_v1_create(dpy);
	wl_signal_add(&output_mgr->events.apply, &output_mgr_apply);
	wl_signal_add(&output_mgr->events.test, &output_mgr_test);

	unsetenv("DISPLAY");
#ifdef XWAYLAND
	if ((xwayland = wlr_xwayland_create(dpy, compositor, 1))) {
		wl_signal_add(&xwayland->events.ready, &xwayland_ready);
		wl_signal_add(&xwayland->events.new_surface, &new_xwayland_surface);

		setenv("DISPLAY", xwayland->display_name, 1);
	} else {
		fprintf(stderr, "failed to setup XWayland X server, continuing without it\n");
	}
#endif

	bar_init();
	ipc_init();
#ifdef LIVECOLORS_FILE
	livecolors_init();
#endif
}

void
spawn(const Arg *arg)
{
	if (fork() == 0) {
		dup2(STDERR_FILENO, STDOUT_FILENO);
		setsid();
		execvp(((char **)arg->v)[0], (char **)arg->v);
		die("lilith: execvp %s failed:", ((char **)arg->v)[0]);
	}
}

void
startdrag(struct wl_listener *listener, void *data)
{
	struct wlr_drag *drag = data;
	if (!drag->icon)
		return;

	drag->icon->data = &wlr_scene_drag_icon_create(drag_icon, drag->icon)->node;
	LISTEN_STATIC(&drag->icon->events.destroy, destroydragicon);
}

void
tag(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (!sel || (arg->ui & TAGMASK) == 0)
		return;

	sel->tags = arg->ui & TAGMASK;
	if (selmon) {
		int _i;
		for (_i = 0; _i < TAGCOUNT; _i++) {
			if (arg->ui & (1u << _i)) {
#if TAG_KEEP_VIEW
				{
					int _t = getcurrenttag(selmon);
					sel->saved_cx = selmon->canvas[_t].cx + (selmon->w.width  - sel->geom.width)  / 2;
					sel->saved_cy = selmon->canvas[_t].cy + (selmon->w.y - selmon->m.y) + (selmon->w.height - sel->geom.height) / 2;
				}
#else
				sel->saved_cx = selmon->canvas[_i].cx + (selmon->w.width  - sel->geom.width)  / 2;
				sel->saved_cy = selmon->canvas[_i].cy + (selmon->w.y - selmon->m.y) + (selmon->w.height - sel->geom.height) / 2;
#endif
				sel->saved_cw = sel->geom.width;
				sel->saved_ch = sel->geom.height;
				sel->was_on_canvas = 1;
				break;
			}
		}
	}
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	printstatus();
}

void
tagmon(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (sel)
		setmon(sel, dirtomon(arg->i), 0);
}

#ifndef MAGNET_SNAP_DIST
#define MAGNET_SNAP_DIST 12
#endif

#ifndef ALIGN_SNAP_DIST
#define ALIGN_SNAP_DIST 60
#endif

static void
snap_edges(Client *c, Monitor *m, int *nx, int *ny)
{
	Client *o, *xpartner = NULL;
	struct wlr_box cand;
	int best_dx = 0, best_dy = 0, have_dx = 0, have_dy = 0;
	int thresh, align_tol;

	if (!c || !m)
		return;

	thresh = MAGNET_SNAP_DIST;
	if (m->zoom_scale > 1e-9)
		thresh = (int)llround(MAGNET_SNAP_DIST / m->zoom_scale);
	align_tol = ALIGN_SNAP_DIST;
	if (m->zoom_scale > 1e-9)
		align_tol = (int)llround(ALIGN_SNAP_DIST / m->zoom_scale);

	cand.x = *nx;
	cand.y = *ny;
	cand.width = c->geom.width;
	cand.height = c->geom.height;

	{
		struct wlr_box *w = &m->w;
		int d;
		d = abs(cand.x - w->x);
		if (d <= thresh && (!have_dx || d < abs(best_dx))) { best_dx = w->x - cand.x; have_dx = 1; }
		d = abs((cand.x + cand.width) - (w->x + w->width));
		if (d <= thresh && (!have_dx || d < abs(best_dx))) { best_dx = (w->x + w->width) - (cand.x + cand.width); have_dx = 1; }
		d = abs(cand.y - w->y);
		if (d <= thresh && (!have_dy || d < abs(best_dy))) { best_dy = w->y - cand.y; have_dy = 1; }
		d = abs((cand.y + cand.height) - (w->y + w->height));
		if (d <= thresh && (!have_dy || d < abs(best_dy))) { best_dy = (w->y + w->height) - (cand.y + cand.height); have_dy = 1; }
	}

	wl_list_for_each(o, &clients, link) {
		int d;
		if (o == c || !VISIBLEON(o, m))
			continue;

		if (cand.y < o->geom.y + o->geom.height && o->geom.y < cand.y + cand.height) {
			d = abs(cand.x - o->geom.x);
			if (d <= thresh && (!have_dx || d < abs(best_dx))) { best_dx = o->geom.x - cand.x; have_dx = 1; xpartner = o; }
			d = abs(cand.x - (o->geom.x + o->geom.width + WINDOW_GAP));
			if (d <= thresh && (!have_dx || d < abs(best_dx))) { best_dx = (o->geom.x + o->geom.width + WINDOW_GAP) - cand.x; have_dx = 1; xpartner = o; }
			d = abs((cand.x + cand.width) - (o->geom.x + o->geom.width));
			if (d <= thresh && (!have_dx || d < abs(best_dx))) { best_dx = (o->geom.x + o->geom.width) - (cand.x + cand.width); have_dx = 1; xpartner = o; }
			d = abs((cand.x + cand.width + WINDOW_GAP) - o->geom.x);
			if (d <= thresh && (!have_dx || d < abs(best_dx))) { best_dx = o->geom.x - WINDOW_GAP - (cand.x + cand.width); have_dx = 1; xpartner = o; }
		}

		if (cand.x < o->geom.x + o->geom.width && o->geom.x < cand.x + cand.width) {
			d = abs(cand.y - o->geom.y);
			if (d <= thresh && (!have_dy || d < abs(best_dy))) { best_dy = o->geom.y - cand.y; have_dy = 1; }
			d = abs(cand.y - (o->geom.y + o->geom.height + WINDOW_GAP));
			if (d <= thresh && (!have_dy || d < abs(best_dy))) { best_dy = (o->geom.y + o->geom.height + WINDOW_GAP) - cand.y; have_dy = 1; }
			d = abs((cand.y + cand.height) - (o->geom.y + o->geom.height));
			if (d <= thresh && (!have_dy || d < abs(best_dy))) { best_dy = (o->geom.y + o->geom.height) - (cand.y + cand.height); have_dy = 1; }
			d = abs((cand.y + cand.height + WINDOW_GAP) - o->geom.y);
			if (d <= thresh && (!have_dy || d < abs(best_dy))) { best_dy = o->geom.y - WINDOW_GAP - (cand.y + cand.height); have_dy = 1; }
		}
	}

	if (have_dx && xpartner && !have_dy) {
		int top_d = abs(cand.y - xpartner->geom.y);
		int bot_d = abs((cand.y + cand.height) - (xpartner->geom.y + xpartner->geom.height));
		if (top_d <= align_tol || bot_d <= align_tol) {
			if (top_d <= bot_d)
				best_dy = xpartner->geom.y - cand.y;
			else
				best_dy = (xpartner->geom.y + xpartner->geom.height) - (cand.y + cand.height);
			have_dy = 1;
		}
	}

	*nx += best_dx;
	*ny += best_dy;
}

#ifndef RESIZE_MAGNET_SNAP_DIST
#define RESIZE_MAGNET_SNAP_DIST 48
#endif
#ifndef RESIZE_MAGNET_RELEASE_DIST
#define RESIZE_MAGNET_RELEASE_DIST 80
#endif

static void
resize_magnetically(Client *c, Monitor *m, struct wlr_box *geo)
{
	Client *o, *right = NULL, *below = NULL;
	int minw, minh, thresh, release;
	int right_edge, bottom_edge;
	int x_best = 0, y_best = 0;
	int xdist = 0x3fffffff, ydist = 0x3fffffff;
	int cluster_left, cluster_right, cluster_top, cluster_bottom;
	int balance_x, balance_y;
	int proposed_x, proposed_y;

	if (!c || !m || !geo)
		return;

	thresh = RESIZE_MAGNET_SNAP_DIST;
	release = RESIZE_MAGNET_RELEASE_DIST;
	if (m->zoom_scale > 1e-9) {
		thresh = (int)llround((double)RESIZE_MAGNET_SNAP_DIST / m->zoom_scale);
		release = (int)llround((double)RESIZE_MAGNET_RELEASE_DIST / m->zoom_scale);
	}

	minw = 1 + 2 * (int)c->bw;
	minh = 1 + 2 * (int)c->bw;

	wl_list_for_each(o, &clients, link) {
		int gap, overlap;
		if (o == c || o->mon != m || !VISIBLEON(o, m) || o->isfullscreen)
			continue;

		overlap = MIN(c->geom.y + c->geom.height, o->geom.y + o->geom.height)
			- MAX(c->geom.y, o->geom.y);
		if (overlap <= 0)
			continue;

		gap = abs((c->geom.x + c->geom.width + WINDOW_GAP) - o->geom.x);
		if (gap <= MAGNET_SNAP_DIST && o->geom.x >= c->geom.x + minw
				&& gap < xdist) {
			right = o;
			xdist = gap;
		}
	}

	wl_list_for_each(o, &clients, link) {
		int gap, overlap;
		if (o == c || o->mon != m || !VISIBLEON(o, m) || o->isfullscreen)
			continue;

		overlap = MIN(c->geom.x + c->geom.width, o->geom.x + o->geom.width)
			- MAX(c->geom.x, o->geom.x);
		if (overlap <= 0)
			continue;

		gap = abs((c->geom.y + c->geom.height + WINDOW_GAP) - o->geom.y);
		if (gap <= MAGNET_SNAP_DIST && o->geom.y >= c->geom.y + minh
				&& gap < ydist) {
			below = o;
			ydist = gap;
		}
	}

	if (right) {
		right_edge = geo->x + geo->width;
		cluster_left = c->geom.x;
		cluster_right = right->geom.x + right->geom.width;
		balance_x = cluster_left + (cluster_right - cluster_left - WINDOW_GAP) / 2;
		proposed_x = right_edge;

		if (resize_snap_x_target) {
			if (abs(proposed_x - resize_snap_x_target) <= release) {
				proposed_x = resize_snap_x_target;
			} else {
				resize_snap_x_target = 0;
			}
		}

		if (!resize_snap_x_target &&
				abs((proposed_x - cluster_left) - right->geom.width) <= thresh) {
			resize_snap_x_target = balance_x;
			proposed_x = balance_x;
		}

		proposed_x = MAX(cluster_left + minw, proposed_x);
		proposed_x = MIN(cluster_right - WINDOW_GAP - (1 + 2 * (int)right->bw), proposed_x);

		if (resize_snap_x_target)
			resize_snap_x_target = proposed_x;

		geo->width = MAX(minw, proposed_x - c->geom.x);

		{
			struct wlr_box other = right->geom;
			other.x = proposed_x + WINDOW_GAP;
			other.width = cluster_right - proposed_x - WINDOW_GAP;
			if (other.width >= 1 + 2 * (int)right->bw)
				resize(right, other, 1);
		}
	} else {
		resize_snap_x_target = 0;
	}

	if (below) {
		bottom_edge = geo->y + geo->height;
		cluster_top = c->geom.y;
		cluster_bottom = below->geom.y + below->geom.height;
		balance_y = cluster_top + (cluster_bottom - cluster_top - WINDOW_GAP) / 2;
		proposed_y = bottom_edge;

		if (resize_snap_y_target) {
			if (abs(proposed_y - resize_snap_y_target) <= release) {
				proposed_y = resize_snap_y_target;
			} else {
				resize_snap_y_target = 0;
			}
		}

		if (!resize_snap_y_target &&
				abs((proposed_y - cluster_top) - below->geom.height) <= thresh) {
			resize_snap_y_target = balance_y;
			proposed_y = balance_y;
		}

		proposed_y = MAX(cluster_top + minh, proposed_y);
		proposed_y = MIN(cluster_bottom - WINDOW_GAP - (1 + 2 * (int)below->bw), proposed_y);

		if (resize_snap_y_target)
			resize_snap_y_target = proposed_y;

		geo->height = MAX(minh, proposed_y - c->geom.y);

		{
			struct wlr_box other = below->geom;
			other.y = proposed_y + WINDOW_GAP;
			other.height = cluster_bottom - proposed_y - WINDOW_GAP;
			if (other.height >= 1 + 2 * (int)below->bw)
				resize(below, other, 1);
		}
	} else {
		resize_snap_y_target = 0;
	}
}

void
togglefullscreen(const Arg *arg)
{
	Client *sel = focustop(selmon);
	if (sel)
		setfullscreen(sel, !sel->isfullscreen);
}

/* Tell an xdg client whether it is maximised (X11 windows already get the
 * maximised hint from client_set_tiled at map time). */
static void
fillmax_set_state(Client *c, int on)
{
#ifdef XWAYLAND
	if (client_is_x11(c))
		return;
#endif
	if (c->surface.xdg->initialized)
		wlr_xdg_toplevel_set_maximized(c->surface.xdg->toplevel, on);
}

void
fillmax_clear(Client *c)
{
	if (!c->fillmax)
		return;
	c->fillmax = 0;
	fillmax_set_state(c, 0);
}

/* Is c still at the geometry togglefillmax gave it? */
int
fillmax_active(Client *c)
{
	int t;

	if (!c->fillmax || !c->mon)
		return 0;
	t = getcurrenttag(c->mon);
	return c->geom.x - c->mon->canvas[t].cx == c->fill_geom.x
		&& c->geom.y - c->mon->canvas[t].cy == c->fill_geom.y
		&& c->geom.width == c->fill_geom.width
		&& c->geom.height == c->fill_geom.height;
}

/*
 * Largest rectangle that contains the window's rectangle w, lies inside the
 * bounds (bl,bt)-(br,bb) and keeps a gap g from every other visible window.
 * Exact: a maximal rectangle's left edge is a bound, w's own left edge or
 * an obstacle's right edge + g (likewise right), so try every left/right
 * pair and take the tallest top/bottom each pair allows.
 * Obstacles already overlapping w cannot be avoided and are ignored; one
 * closer than g only pins the edge facing it.
 */
static struct wlr_box
fillmax_compute(Client *c, struct wlr_box w, int bl, int bt, int br, int bb, int g,
		const struct wlr_box *extra)
{
	enum { MAXOBS = 256 };
	struct wlr_box obs[MAXOBS];
	int xl[MAXOBS + 2], xr[MAXOBS + 2];
	int n = 0, nl = 0, nr = 0, i, j, k;
	int wl = w.x, wt = w.y, wr = w.x + w.width, wb = w.y + w.height;
	long best = -1;
	struct wlr_box res = w;
	Client *o;

	wl_list_for_each(o, &clients, link) {
		struct wlr_box b = o->geom;
		if (o == c || !VISIBLEON(o, c->mon) || o->isfullscreen
				|| !client_surface(o) || !client_surface(o)->mapped)
			continue;
		if (b.x < wr && b.x + b.width > wl && b.y < wb && b.y + b.height > wt)
			continue; /* already overlapping: unavoidable */
		if (n < MAXOBS - 1)
			obs[n++] = b;
	}
	if (extra && !(extra->x < wr && extra->x + extra->width > wl
			&& extra->y < wb && extra->y + extra->height > wt))
		obs[n++] = *extra; /* MAXOBS leaves room: n <= MAXOBS - 1 here */

	bl = MIN(bl, wl); bt = MIN(bt, wt);
	br = MAX(br, wr); bb = MAX(bb, wb);

	xl[nl++] = bl; xl[nl++] = wl;
	xr[nr++] = br; xr[nr++] = wr;
	for (i = 0; i < n; i++) {
		int e = obs[i].x + obs[i].width + g, s = obs[i].x - g;
		if (e > bl && e < wl) xl[nl++] = e;
		if (s < br && s > wr) xr[nr++] = s;
	}

	for (i = 0; i < nl; i++) {
		for (j = 0; j < nr; j++) {
			int L = xl[i], R = xr[j], T = bt, B = bb, ok = 1;
			long area;
			for (k = 0; k < n && ok; k++) {
				struct wlr_box *b = &obs[k];
				int ol = b->x, ot = b->y;
				int or_ = b->x + b->width, ob = b->y + b->height;
				if (ob <= wt || ot >= wb) {
					/* above or below w: limits T/B if the span reaches it */
					if (ol - g >= R || or_ + g <= L)
						continue;
					if (ob <= wt)
						T = MAX(T, MIN(wt, ob + g));
					else
						B = MIN(B, MAX(wb, ot - g));
				} else if (or_ <= wl) {
					/* left of w: the span must stay clear of it */
					if (L < MIN(wl, or_ + g))
						ok = 0;
				} else {
					/* right of w */
					if (R > MAX(wr, ol - g))
						ok = 0;
				}
			}
			if (!ok)
				continue;
			area = (long)(R - L) * (B - T);
			if (area > best) {
				best = area;
				res = (struct wlr_box){ L, T, R - L, B - T };
			}
		}
	}
	return res;
}

void
fillmax_toggle(Client *c)
{
	Monitor *m = c->mon;
	struct wlr_box geo, bar, *barp = NULL;
	double s, px, py;
	int t, g = WINDOW_GAP, minsz = 1 + 2 * (int)c->bw;

	if (!m || c->isfullscreen || !client_surface(c) || !client_surface(c)->mapped)
		return;
	t = getcurrenttag(m);

	if (fillmax_active(c)) {
		geo = c->fill_prev;
		geo.x += m->canvas[t].cx;
		geo.y += m->canvas[t].cy;
		geo.width  = MAX(minsz, geo.width);
		geo.height = MAX(minsz, geo.height);
		fillmax_clear(c);
		geoanim_begin(c);
		resize(c, geo, 0);
		return;
	}

	/* The visible part of the canvas: the usable area (bar excluded)
	 * mapped back through the current zoom and pan. */
	s = fabs(m->zoom_scale) > 1e-9 ? m->zoom_scale : 1.0;
	px = m->zoom_pan_x;
	py = m->zoom_pan_y;
	/* A bar that floats above the windows reserves nothing, but filling
	 * underneath it would hide the window's top (tabs, title bar), so
	 * treat it as one more neighbour. */
	if (m->bar_vis && m->bar_float && m->bar_above && m->bar_area.width > 0) {
		bar.x = (int)floor((m->bar_area.x - px) / s);
		bar.y = (int)floor((m->bar_area.y - py) / s);
		bar.width  = (int)ceil(m->bar_area.width / s);
		bar.height = (int)ceil(m->bar_area.height / s);
		barp = &bar;
	}
	geo = fillmax_compute(c, c->geom,
			(int)ceil((m->w.x - px) / s) + g,
			(int)ceil((m->w.y - py) / s) + g,
			(int)floor((m->w.x + m->w.width - px) / s) - g,
			(int)floor((m->w.y + m->w.height - py) / s) - g, g, barp);
	geo.width  = MAX(minsz, geo.width);
	geo.height = MAX(minsz, geo.height);

	c->fill_prev = c->geom;
	c->fill_prev.x -= m->canvas[t].cx;
	c->fill_prev.y -= m->canvas[t].cy;
	c->fillmax = 0;
	geoanim_begin(c);
	resize(c, geo, 0);
	c->fill_geom = c->geom;
	c->fill_geom.x -= m->canvas[t].cx;
	c->fill_geom.y -= m->canvas[t].cy;
	c->fillmax = 1;
	fillmax_set_state(c, 1);
}

void
togglefillmax(const Arg *arg)
{
	Client *c = focustop(selmon);
	if (c)
		fillmax_toggle(c);
}

void
togglefakefullscreen(const Arg *arg)
{
	Client *c = focustop(selmon);

	if (!c || !c->mon || c->isfullscreen)
		return;

	if (!c->isfakefullscreen) {
		c->prev = c->geom;
		c->isfakefullscreen = 1;
		if (!c->isfloating)
			setfloating(c, 1);

		c->bw = innerborderpx + outerborderpx;
		c->ibw = innerborderpx;
		c->obw = outerborderpx;
		resize(c, c->mon->m, 0);
	} else {
		c->isfakefullscreen = 0;
		c->bw = innerborderpx + outerborderpx;
		c->ibw = innerborderpx;
		c->obw = outerborderpx;
		resize(c, c->prev, 0);
	}
	arrange(c->mon);
	printstatus();
}

void
snaptoposition(const Arg *arg)
{
	Client *c = focustop(selmon);
	struct wlr_box *w;
	struct wlr_box left, right, top, bottom;
	struct wlr_box tl, tr, bl, br;
	struct wlr_box box, cur;
	int state = -1;
	int halfw, halfh, rightw, bottomh;

	if (!c || !c->mon || c->isfullscreen || c->isfakefullscreen)
		return;
	if (!c->isfloating)
		setfloating(c, 1);

	w = &c->mon->w;

	halfw = w->width / 2;
	halfh = w->height / 2;
	rightw = w->width - halfw;
	bottomh = w->height - halfh;

	left   = (struct wlr_box){w->x, w->y, halfw, w->height};
	right  = (struct wlr_box){w->x + halfw, w->y, rightw, w->height};
	top    = (struct wlr_box){w->x, w->y, w->width, halfh};
	bottom = (struct wlr_box){w->x, w->y + halfh, w->width, bottomh};
	tl     = (struct wlr_box){w->x, w->y, halfw, halfh};
	tr     = (struct wlr_box){w->x + halfw, w->y, rightw, halfh};
	bl     = (struct wlr_box){w->x, w->y + halfh, halfw, bottomh};
	br     = (struct wlr_box){w->x + halfw, w->y + halfh, rightw, bottomh};

	cur = c->geom;

	if (cur.x == tl.x && cur.y == tl.y &&
			cur.width == tl.width &&
			cur.height == tl.height)
		state = 1;
	else if (cur.x == top.x && cur.y == top.y &&
			cur.width == top.width &&
			cur.height == top.height)
		state = 2;
	else if (cur.x == tr.x && cur.y == tr.y &&
			cur.width == tr.width &&
			cur.height == tr.height)
		state = 3;
	else if (cur.x == right.x && cur.y == right.y &&
			cur.width == right.width &&
			cur.height == right.height)
		state = 4;
	else if (cur.x == br.x && cur.y == br.y &&
			cur.width == br.width &&
			cur.height == br.height)
		state = 5;
	else if (cur.x == bottom.x && cur.y == bottom.y &&
			cur.width == bottom.width &&
			cur.height == bottom.height)
		state = 6;
	else if (cur.x == bl.x && cur.y == bl.y &&
			cur.width == bl.width &&
			cur.height == bl.height)
		state = 7;
	else if (cur.x == left.x && cur.y == left.y &&
			cur.width == left.width &&
			cur.height == left.height)
		state = 0;
	else if (cur.x == w->x && cur.y == w->y &&
			cur.width == w->width &&
			cur.height == w->height)
		state = 8;

	if (state < 0) {
		switch (arg->i) {
		case SnapLeft:        box = left; break;
		case SnapRight:       box = right; break;
		case SnapTop:         box = top; break;
		case SnapBottom:      box = bottom; break;
		case SnapTopLeft:     box = tl; break;
		case SnapTopRight:    box = tr; break;
		case SnapBottomLeft:  box = bl; break;
		case SnapBottomRight: box = br; break;
		default: return;
		}
		resize(c, box, 0);
		return;
	}

	switch (arg->i) {
	case SnapLeft:
		switch (state) {
		case 2: box = tl; break;
		case 3: box = top; break;
		case 4: box = *w; break;
		case 5: box = bottom; break;
		case 6: box = bl; break;
		case 7: box = br; break;
		case 8: box = left; break;
		default: return;
		}
		break;

	case SnapRight:
		switch (state) {
		case 0: box = *w; break;
		case 1: box = top; break;
		case 2: box = tr; break;
		case 5: box = bl; break;
		case 6: box = br; break;
		case 7: box = bottom; break;
		case 8: box = right; break;
		default: return;
		}
		break;

	case SnapTop:
		switch (state) {
		case 0: box = tl; break;
		case 1: box = top; break;
		case 3: box = top; break;
		case 4: box = tr; break;
		case 5: box = right; break;
		case 6: box = *w; break;
		case 7: box = left; break;
		case 8: box = top; break;
		default: return;
		}
		break;

	case SnapBottom:
		switch (state) {
		case 0: box = bl; break;
		case 1: box = left; break;
		case 2: box = *w; break;
		case 3: box = right; break;
		case 4: box = br; break;
		case 5: box = right; break;
		case 7: box = bottom; break;
		case 8: box = bottom; break;
		default: return;
		}
		break;

	case SnapTopLeft:     box = tl; break;
	case SnapTopRight:    box = tr; break;
	case SnapBottomLeft:  box = bl; break;
	case SnapBottomRight: box = br; break;
	default: return;
	}

	resize(c, box, 0);
}

void
toggletag(const Arg *arg)
{
	uint32_t newtags;
	Client *sel = focustop(selmon);
	if (!sel || !(newtags = sel->tags ^ (arg->ui & TAGMASK)))
		return;

	sel->tags = newtags;
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	printstatus();
}

void
toggleview(const Arg *arg)
{
	uint32_t newtagset;
	if (!(newtagset = selmon ? selmon->tagset[selmon->seltags] ^ (arg->ui & TAGMASK) : 0))
		return;

	selmon->tagset[selmon->seltags] = newtagset;
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	printstatus();
}

void
unlocksession(struct wl_listener *listener, void *data)
{
	SessionLock *lock = wl_container_of(listener, lock, unlock);
	destroylock(lock, 1);
}

void
unmaplayersurfacenotify(struct wl_listener *listener, void *data)
{
	LayerSurface *l = wl_container_of(listener, l, unmap);

	l->mapped = 0;
	wlr_scene_node_set_enabled(&l->scene->node, 0);
	if (l == exclusive_focus)
		exclusive_focus = NULL;
	if (l->layer_surface->output && (l->mon = l->layer_surface->output->data))
		arrangelayers(l->mon);
	if (l->layer_surface->surface == seat->keyboard_state.focused_surface)
		focusclient(focustop(selmon), 1);
	motionnotify(0, NULL, 0, 0, 0, 0);
}

void
unmapnotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, unmap);
	c->inertia = 0;
	if (c->geoanim) {
		c->geoanim = 0;
		geoanims--;
	}
	c->vis.width = c->vis.height = 0;
	if (c == grabc) {
		cursor_mode = CurNormal;
		grabc = NULL;
	}

	openanim_abort(c);
	closeanim_start(c);

	if (client_is_unmanaged(c)) {
		if (c == exclusive_focus) {
			exclusive_focus = NULL;
			focusclient(focustop(selmon), 1);
		}
	} else {
		wl_list_remove(&c->link);
		setmon(c, NULL, 0);
		wl_list_remove(&c->flink);
	}

	if (c == waiting_geo_client)
		waiting_geo_client = NULL;

	winctl_unmap(c);
	c->minimized = 0;
	wlr_scene_node_destroy(&c->scene->node);
	c->shadow = NULL;
	memset(c->rim, 0, sizeof(c->rim));
	printstatus();
	motionnotify(0, NULL, 0, 0, 0, 0);
}

void
updatemons(struct wl_listener *listener, void *data)
{
	struct wlr_output_configuration_v1 *config
			= wlr_output_configuration_v1_create();
	Client *c;
	struct wlr_output_configuration_head_v1 *config_head;
	Monitor *m;

	wl_list_for_each(m, &mons, link) {
		if (m->wlr_output->enabled || m->asleep)
			continue;
		config_head = wlr_output_configuration_head_v1_create(config, m->wlr_output);
		config_head->state.enabled = 0;
		wlr_output_layout_remove(output_layout, m->wlr_output);
		closemon(m);
		m->m = m->w = (struct wlr_box){0};
		bar_mon_layout(m);
	}
	wl_list_for_each(m, &mons, link) {
		if (m->wlr_output->enabled
				&& !wlr_output_layout_get(output_layout, m->wlr_output))
			wlr_output_layout_add_auto(output_layout, m->wlr_output);
	}

	wlr_output_layout_get_box(output_layout, NULL, &sgeom);

	wlr_scene_node_set_position(&root_bg->node, sgeom.x, sgeom.y);
	wlr_scene_rect_set_size(root_bg, sgeom.width, sgeom.height);

	wlr_scene_node_set_position(&locked_bg->node, sgeom.x, sgeom.y);
	wlr_scene_rect_set_size(locked_bg, sgeom.width, sgeom.height);

	wl_list_for_each(m, &mons, link) {
		if (!m->wlr_output->enabled)
			continue;
		config_head = wlr_output_configuration_head_v1_create(config, m->wlr_output);

		wlr_output_layout_get_box(output_layout, m->wlr_output, &m->m);
		m->w = m->m;
		wlr_scene_output_set_position(m->scene_output, m->m.x, m->m.y);
		bar_mon_layout(m);

		wlr_scene_node_set_position(&m->fullscreen_bg->node, m->m.x, m->m.y);
		wlr_scene_rect_set_size(m->fullscreen_bg, m->m.width, m->m.height);

		if (m->lock_surface) {
			struct wlr_scene_tree *scene_tree = m->lock_surface->surface->data;
			wlr_scene_node_set_position(&scene_tree->node, m->m.x, m->m.y);
			wlr_session_lock_surface_v1_configure(m->lock_surface, m->m.width, m->m.height);
		}

		arrangelayers(m);
		arrange(m);
		if ((c = focustop(m)) && c->isfullscreen)
			resize(c, m->m, 0);

		m->gamma_lut_changed = 1;

		config_head->state.x = m->m.x;
		config_head->state.y = m->m.y;

		if (!selmon) {
			selmon = m;
		}
	}

	if (selmon && selmon->wlr_output->enabled) {
		wl_list_for_each(c, &clients, link) {
			if (!c->mon && client_surface(c)->mapped)
				setmon(c, selmon, c->tags);
		}
		focusclient(focustop(selmon), 1);
		if (selmon->lock_surface) {
			client_notify_enter(selmon->lock_surface->surface,
					wlr_seat_get_keyboard(seat));
			client_activate_surface(selmon->lock_surface->surface, 1);
		}
	}

	wlr_cursor_move(cursor, NULL, 0, 0);

	wlr_output_manager_v1_set_configuration(output_mgr, config);
}

void
updatetitle(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, set_title);
	if (c == focustop(c->mon))
		printstatus();
}

void
urgent(struct wl_listener *listener, void *data)
{
	struct wlr_xdg_activation_v1_request_activate_event *event = data;
	Client *c = NULL;
	toplevel_from_wlr_surface(event->surface, &c, NULL);
	if (!c || c == focustop(selmon))
		return;

	c->isurgent = 1;
	printstatus();

	if (client_surface(c)->mapped)
		client_set_border_color(c, urgent_inner_border_color, urgent_outer_border_color);
}

void
view(const Arg *arg)
{
	int tag_dir = 1;
	int keep_cx = 0, keep_cy = 0;

	if (!selmon || (arg->ui & TAGMASK) == selmon->tagset[selmon->seltags])
		return;

	{
		uint32_t ns = (arg->ui & TAGMASK) ? (arg->ui & TAGMASK)
			: selmon->tagset[selmon->seltags ^ 1];
		int oi = getcurrenttag(selmon), ni = 0;
		while (ni < TAGCOUNT - 1 && !(ns & (1u << ni)))
			ni++;
		tag_dir = ni < oi ? -1 : 1;
		tagslide_capture(selmon, tag_dir, ns);
	}

	save_canvas_positions(selmon);
	{
		int _oldtag = getcurrenttag(selmon);
		keep_cx = selmon->canvas[_oldtag].cx;
		keep_cy = selmon->canvas[_oldtag].cy;
	}

	pan_anim_cancel(selmon);

	selmon->seltags ^= 1;
	if (arg->ui & TAGMASK)
		selmon->tagset[selmon->seltags] = arg->ui & TAGMASK;

	{
		int _newtag = getcurrenttag(selmon);
		Client *_c;
#if TAG_KEEP_VIEW
		selmon->canvas[_newtag].saved_cx = keep_cx;
		selmon->canvas[_newtag].saved_cy = keep_cy;
#endif
		restore_canvas_positions(selmon);
		wl_list_for_each(_c, &clients, link)
			if (ONVIEW(_c, selmon))
				_c->isfloating = 1;
	}

	tagslide_start(selmon, tag_dir);
	focusclient(focustop(selmon), 1);
	arrange(selmon);
	if (selmon->tag_anim)
		zoom_apply(selmon);
	tagopen_start(selmon);
	printstatus();
}

void
virtualkeyboard(struct wl_listener *listener, void *data)
{
	struct wlr_virtual_keyboard_v1 *kb = data;
	KeyboardGroup *group = createkeyboardgroup();
	wlr_keyboard_set_keymap(&kb->keyboard, group->wlr_group->keyboard.keymap);
	LISTEN(&kb->keyboard.base.events.destroy, &group->destroy, destroyvirtualkeyboard);

	wlr_keyboard_group_add_keyboard(group->wlr_group, &kb->keyboard);
	nvirtkeyboards++;
	updatecapabilities();
}

void
destroyvirtualkeyboard(struct wl_listener *listener, void *data)
{
	destroykeyboardgroup(listener, data);
	nvirtkeyboards--;
	updatecapabilities();
}

void
virtualpointer(struct wl_listener *listener, void *data)
{
	struct wlr_virtual_pointer_v1_new_pointer_event *event = data;
	struct wlr_input_device *device = &event->new_pointer->pointer.base;

	wlr_cursor_attach_input_device(cursor, device);
	if (event->suggested_output)
		wlr_cursor_map_input_to_output(cursor, device, event->suggested_output);
	updatecapabilities();
}

Monitor *
xytomon(double x, double y)
{
	struct wlr_output *o = wlr_output_layout_output_at(output_layout, x, y);
	return o ? o->data : NULL;
}

void
xytonode(double x, double y, struct wlr_surface **psurface,
		Client **pc, LayerSurface **pl, double *nx, double *ny)
{
	struct wlr_scene_node *node, *pnode;
	struct wlr_surface *surface = NULL;
	Client *c = NULL;
	LayerSurface *l = NULL;
	int layer;

	bar_hover = NULL;
	for (layer = NUM_LAYERS - 1; !surface && layer >= 0; layer--) {
		if (!(node = wlr_scene_node_at(&layers[layer]->node, x, y, nx, ny)))
			continue;

		if (node->type == WLR_SCENE_NODE_BUFFER) {
			struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(
					wlr_scene_buffer_from_node(node));
			if (!ss) {
				Monitor *bm = locked ? NULL : bar_from_node(node);
				if (bm && bm->bar_hanim_on)
					continue;
				if (bm) {
					bar_hover = bm;
					if (psurface) *psurface = NULL;
					if (pc) *pc = NULL;
					if (pl) *pl = NULL;
					return;
				}
				continue;
			}
			surface = ss->surface;
		}
		for (pnode = node; pnode && !c; pnode = &pnode->parent->node)
			c = pnode->data;
		if (c && c->type == LayerShell) {
			l = (LayerSurface *)c;
			c = NULL;
		}
	}

	if (c && surface && !c->isfullscreen
			&& c->mon && fabs(c->mon->zoom_scale - 1.0) >= 1e-9 && nx && ny) {
		Monitor *m = c->mon;
		double s = m->zoom_scale;
		if (surface == client_surface(c)) {
			int scene_x = (int)llround((double)c->geom.x * s + m->zoom_pan_x);
			int scene_y = (int)llround((double)c->geom.y * s + m->zoom_pan_y);
			int bw_s    = MAX(1, (int)llround((double)c->bw * s));
			int gw_s    = (int)llround((double)c->geom.width  * s);
			int gh_s    = (int)llround((double)c->geom.height * s);
			int inner_w = MAX(1, gw_s - 2 * bw_s);
			int inner_h = MAX(1, gh_s - 2 * bw_s);
			double cw   = (double)MAX(1, c->geom.width  - 2 * c->bw);
			double ch   = (double)MAX(1, c->geom.height - 2 * c->bw);
			double ox   = (double)(scene_x + bw_s);
			double oy   = (double)(scene_y + bw_s);
			*nx = (x - ox) * cw / (double)inner_w;
			*ny = (y - oy) * ch / (double)inner_h;
		} else {
			int abs_nx = 0, abs_ny = 0;
			if (node && wlr_scene_node_coords(node, &abs_nx, &abs_ny)) {
				double cw = (double)MAX(1, c->geom.width  - 2 * c->bw);
				double ch = (double)MAX(1, c->geom.height - 2 * c->bw);
				int gw_s    = (int)llround((double)c->geom.width  * s);
				int gh_s    = (int)llround((double)c->geom.height * s);
				int bw_s    = MAX(1, (int)llround((double)c->bw * s));
				int inner_w = MAX(1, gw_s - 2 * bw_s);
				int inner_h = MAX(1, gh_s - 2 * bw_s);
				*nx = (x - abs_nx) * cw / (double)inner_w;
				*ny = (y - abs_ny) * ch / (double)inner_h;
			}
		}
	}

	if (psurface) *psurface = surface;
	if (pc) *pc = c;
	if (pl) *pl = l;
}

#ifdef XWAYLAND
void
activatex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, activate);

	if (!client_is_unmanaged(c))
		wlr_xwayland_surface_activate(c->surface.xwayland, 1);
}

void
associatex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, associate);

	LISTEN(&client_surface(c)->events.map, &c->map, mapnotify);
	LISTEN(&client_surface(c)->events.unmap, &c->unmap, unmapnotify);
}

void
configurex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, configure);
	struct wlr_xwayland_surface_configure_event *event = data;
	if (!client_surface(c) || !client_surface(c)->mapped) {
		wlr_xwayland_surface_configure(c->surface.xwayland,
				event->x, event->y, event->width, event->height);
		return;
	}
	if (client_is_unmanaged(c)) {
		wlr_scene_node_set_position(&c->scene->node, event->x, event->y);
		wlr_xwayland_surface_configure(c->surface.xwayland,
				event->x, event->y, event->width, event->height);
		return;
	}
	resize(c, (struct wlr_box){.x = event->x - c->bw,
			.y = event->y - c->bw, .width = event->width + c->bw * 2,
			.height = event->height + c->bw * 2}, 0);
}

void
createnotifyx11(struct wl_listener *listener, void *data)
{
	struct wlr_xwayland_surface *xsurface = data;
	Client *c;

	c = xsurface->data = ecalloc(1, sizeof(*c));
	c->surface.xwayland = xsurface;
	c->type = X11;
	c->ibw = client_is_unmanaged(c) ? 0 : innerborderpx;
	c->obw = client_is_unmanaged(c) ? 0 : outerborderpx;
	c->bw = c->ibw + c->obw;

	LISTEN(&xsurface->events.associate, &c->associate, associatex11);
	LISTEN(&xsurface->events.destroy, &c->destroy, destroynotify);
	LISTEN(&xsurface->events.dissociate, &c->dissociate, dissociatex11);
	LISTEN(&xsurface->events.request_activate, &c->activate, activatex11);
	LISTEN(&xsurface->events.request_configure, &c->configure, configurex11);
	LISTEN(&xsurface->events.request_fullscreen, &c->fullscreen, fullscreennotify);
	LISTEN(&xsurface->events.request_maximize, &c->maximize, maximizenotify);
	LISTEN(&xsurface->events.request_minimize, &c->minimize, minimizenotify);
	LISTEN(&xsurface->events.set_hints, &c->set_hints, sethints);
	LISTEN(&xsurface->events.set_title, &c->set_title, updatetitle);
}

void
dissociatex11(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, dissociate);
	wl_list_remove(&c->map.link);
	wl_list_remove(&c->unmap.link);
}

void
sethints(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, set_hints);
	struct wlr_surface *surface = client_surface(c);
	if (c == focustop(selmon) || !c->surface.xwayland->hints)
		return;

	c->isurgent = xcb_icccm_wm_hints_get_urgency(c->surface.xwayland->hints);
	printstatus();

	if (c->isurgent && surface && surface->mapped)
		client_set_border_color(c, urgent_inner_border_color, urgent_outer_border_color);
}

void
xwaylandready(struct wl_listener *listener, void *data)
{
	struct wlr_xcursor *xcursor;

	wlr_xwayland_set_seat(xwayland, seat);

	if ((xcursor = wlr_xcursor_manager_get_xcursor(cursor_mgr, "default", 1)))
		wlr_xwayland_set_cursor(xwayland,
				xcursor->images[0]->buffer, xcursor->images[0]->width * 4,
				xcursor->images[0]->width, xcursor->images[0]->height,
				xcursor->images[0]->hotspot_x, xcursor->images[0]->hotspot_y);
}
#endif

int
getcurrenttag(Monitor *m)
{
	unsigned int i;
	for (i = 0; i < (unsigned int)TAGCOUNT && !(m->tagset[m->seltags] & (1u << i)); i++);
	return i < (unsigned int)TAGCOUNT ? (int)i : 0;
}

void
canvas_move_window(Client *c, int x, int y)
{
	if (!c->mon || !client_surface(c)->mapped)
		return;

	c->geom.x = x;
	c->geom.y = y;

	zoom_update_scene_client(c);
}

void
homecanvas(const Arg *arg)
{
	Client *c;
	int tagidx, cx, cy;
	if (!selmon)
		return;

	tagidx = getcurrenttag(selmon);
	cx = selmon->canvas[tagidx].cx;
	cy = selmon->canvas[tagidx].cy;

	wl_list_for_each(c, &clients, link) {
		if (!(c->tags & (1u << tagidx)) || c->mon != selmon)
			continue;
		c->geom.x -= cx;
		c->geom.y -= cy;
	}

	selmon->canvas[tagidx].cx = 0;
	selmon->canvas[tagidx].cy = 0;

	zoom_apply(selmon);
}

#ifndef MOVE_CANVAS_STEP
#define MOVE_CANVAS_STEP 120
#endif

void
movecanvas(const Arg *arg)
{
	Client *c;
	int tagidx, dx, dy;
	if (!selmon)
		return;

	tagidx = getcurrenttag(selmon);
	dx = 0;
	dy = 0;

	switch (arg->i) {
	case 0: dx = -MOVE_CANVAS_STEP; break;
	case 1: dx =  MOVE_CANVAS_STEP; break;
	case 2: dy = -MOVE_CANVAS_STEP; break;
	case 3: dy =  MOVE_CANVAS_STEP; break;
	}

	selmon->canvas[tagidx].cx -= dx;
	selmon->canvas[tagidx].cy -= dy;

	wl_list_for_each(c, &clients, link) {
		if (!ONVIEW(c, selmon))
			continue;
		c->geom.x -= dx;
		c->geom.y -= dy;
	}
	zoom_apply(selmon);
}

#ifndef WINMOVE_STEP_PX
#define WINMOVE_STEP_PX 5
#endif
#ifndef WINRESIZE_STEP_PX
#define WINRESIZE_STEP_PX 5
#endif

void
movewinbykeys(const Arg *arg)
{
	Client *c = focustop(selmon);
	struct wlr_box geo;

	if (!c || !c->mon || c->isfullscreen || c->isfakefullscreen)
		return;
	if (!c->isfloating)
		setfloating(c, 1);

	geo = c->geom;
	switch (arg->i) {
	case 0: geo.x -= WINMOVE_STEP_PX; break;
	case 1: geo.x += WINMOVE_STEP_PX; break;
	case 2: geo.y -= WINMOVE_STEP_PX; break;
	case 3: geo.y += WINMOVE_STEP_PX; break;
	default: return;
	}
	if (animatekeymove)
		geoanim_begin(c);
	resize(c, geo, 1);
}

void
resizewinbykeys(const Arg *arg)
{
	Client *c = focustop(selmon);
	struct wlr_box geo;
	int minw, minh;

	if (!c || !c->mon || c->isfullscreen || c->isfakefullscreen)
		return;
	if (!c->isfloating)
		setfloating(c, 1);

	minw = 1 + 2 * (int)c->bw;
	minh = 1 + 2 * (int)c->bw;
	geo = c->geom;
	switch (arg->i) {
	case 0: geo.width = MAX(minw, geo.width - WINRESIZE_STEP_PX); break;
	case 1: geo.width += WINRESIZE_STEP_PX; break;
	case 2: geo.height = MAX(minh, geo.height - WINRESIZE_STEP_PX); break;
	case 3: geo.height += WINRESIZE_STEP_PX; break;
	default: return;
	}
	if (animatekeymove)
		geoanim_begin(c);
	resize(c, geo, 1);
}

void
movecanvasmouse(const Arg *arg)
{
	if (!selmon)
		return;
	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;

	canvas_pan_multiplier = arg ? arg->f : 1.0f;
	canvas_pan_accum_x = 0.0f;
	canvas_pan_accum_y = 0.0f;

	wlr_cursor_set_xcursor(cursor, cursor_mgr, "all-scroll");
	cursor_mode = CurMove;
	grabc = NULL;
	canvas_panning = 1;
	canvas_pan_last_x = cursor->x;
	canvas_pan_last_y = cursor->y;
	canvas_inertia_grab_begin();
}

void
save_canvas_positions(Monitor *m)
{
	Client *c;
	int tagidx = getcurrenttag(m);

	m->canvas[tagidx].saved_cx = m->canvas[tagidx].cx;
	m->canvas[tagidx].saved_cy = m->canvas[tagidx].cy;

	wl_list_for_each(c, &clients, link) {
		if (!ONVIEW(c, m))
			continue;
		c->saved_cx = c->geom.x + m->canvas[tagidx].cx;
		c->saved_cy = c->geom.y + m->canvas[tagidx].cy;
		c->saved_cw = c->geom.width;
		c->saved_ch = c->geom.height;
		c->was_on_canvas = 1;
	}
}

void
restore_canvas_positions(Monitor *m)
{
	Client *c;
	int tagidx = getcurrenttag(m);

	m->canvas[tagidx].cx = m->canvas[tagidx].saved_cx;
	m->canvas[tagidx].cy = m->canvas[tagidx].saved_cy;

	wl_list_for_each(c, &clients, link) {
		int tx, ty;

		if (!ONVIEW(c, m) || !c->was_on_canvas)
			continue;
		c->isfloating = 1;

		tx = c->saved_cx - m->canvas[tagidx].cx;
		ty = c->saved_cy - m->canvas[tagidx].cy;

		c->geom.width  = c->saved_cw;
		c->geom.height = c->saved_ch;

		c->geom.x = tx;
		c->geom.y = ty;

		zoom_update_scene_client(c);

		c->resize = client_set_size(c,
			c->geom.width  - 2 * c->bw,
			c->geom.height - 2 * c->bw);
	}
}

void
centerwindow(const Arg *arg)
{
	Client *c = (arg && arg->v) ? (Client *)arg->v : focustop(selmon);

	if (c && c->mon)
		glidetoclient(c->mon, c);
}

double
bezier_ease(const char *spec, double t)
{
	double bx1 = 0, by1 = 0, bx2 = 1, by2 = 1;
	double cx, bx, ax, cy, by, ay, s;
	int i;

	sscanf(spec, "%lf,%lf,%lf,%lf", &bx1, &by1, &bx2, &by2);
	cx = 3.0 * bx1;
	bx = 3.0 * (bx2 - bx1) - cx;
	ax = 1.0 - cx - bx;
	cy = 3.0 * by1;
	by = 3.0 * (by2 - by1) - cy;
	ay = 1.0 - cy - by;

	s = t;
	for (i = 0; i < 8; i++) {
		double xs  = ((ax * s + bx) * s + cx) * s;
		double dxs = (3.0 * ax * s + 2.0 * bx) * s + cx;
		if (fabs(dxs) < 1e-9) break;
		s -= (xs - t) / dxs;
		if (s < 0.0) s = 0.0;
		if (s > 1.0) s = 1.0;
	}
	return ((ay * s + by) * s + cy) * s;
}

void
pan_anim_cancel(Monitor *m)
{
	if (!m->pan_anim && m->pan_off_x == 0.0 && m->pan_off_y == 0.0)
		return;
	m->pan_anim = 0;
	m->pan_off_x = m->pan_off_y = 0.0;
	zoom_apply(m);
}

void
canvas_shift(Monitor *m, int dx, int dy, int animate)
{
	canvas_glide(m, dx, dy, animate ? canvasduration : 0.0, canvasbezier);
}

/* Shift the canvas of m's current tag by (dx, dy). With dur > 0 the move is
 * animated over dur seconds along the cubic-bezier bez; a glide started while
 * another one runs continues from the current on-screen position. */
void
canvas_glide(Monitor *m, int dx, int dy, double dur, const char *bez)
{
	Client *tmp;
	int tagidx = getcurrenttag(m);

	wl_list_for_each(tmp, &clients, link) {
		if (!ONVIEW(tmp, m))
			continue;
		tmp->geom.x += dx;
		tmp->geom.y += dy;
	}
	m->canvas[tagidx].cx += dx;
	m->canvas[tagidx].cy += dy;

	if (dur > 0.0) {
		m->pan_from_x = m->pan_off_x - dx;
		m->pan_from_y = m->pan_off_y - dy;
		m->pan_off_x  = m->pan_from_x;
		m->pan_off_y  = m->pan_from_y;
		m->pan_start_ms = lilith_monotonic_ms();
		m->pan_dur = dur;
		m->pan_bez = bez;
		m->pan_anim = 1;
		wlr_output_schedule_frame(m->wlr_output);
	}

	zoom_apply(m);
}

void
pan_anim_step(Monitor *m)
{
	double t, e;

	if (!m->pan_anim)
		return;

	t = (double)(lilith_monotonic_ms() - m->pan_start_ms) / (m->pan_dur * 1000.0);
	if (t >= 1.0) {
		m->pan_anim = 0;
		m->pan_off_x = m->pan_off_y = 0.0;
	} else {
		e = bezier_ease(m->pan_bez, t);
		m->pan_off_x = m->pan_from_x * (1.0 - e);
		m->pan_off_y = m->pan_from_y * (1.0 - e);
	}
	zoom_apply(m);
	if (m->pan_anim)
		wlr_output_schedule_frame(m->wlr_output);
}

typedef struct { int x, y; uint64_t ms; } InertiaSample;
static InertiaSample inertia_samples[32];
static int inertia_ns = 0;

void
inertia_grab_begin(Client *c)
{
	inertia_ns = 0;
	if (c)
		c->inertia = 0;
}

void
inertia_sample(int x, int y)
{
	int n = inertia_ns;

	if (n > 0 && inertia_samples[n - 1].x == x && inertia_samples[n - 1].y == y)
		return;
	if (n == (int)LENGTH(inertia_samples)) {
		memmove(&inertia_samples[0], &inertia_samples[1],
				sizeof(inertia_samples[0]) * (n - 1));
		n--;
	}
	inertia_samples[n].x = x;
	inertia_samples[n].y = y;
	inertia_samples[n].ms = lilith_monotonic_ms();
	inertia_ns = n + 1;
}

static int
inertia_velocity(double *ovx, double *ovy)
{
	uint64_t now;
	int i, first = -1, last = inertia_ns - 1;
	double dt, vx, vy, sp;

	if (inertia_ns < 2)
		return 0;

	now = lilith_monotonic_ms();
	if (now - inertia_samples[last].ms > inertiastalems)
		return 0;

	for (i = 0; i < last; i++) {
		if (now - inertia_samples[i].ms <= inertiawindowms) {
			first = i;
			break;
		}
	}
	if (first < 0)
		return 0;

	dt = (double)(inertia_samples[last].ms - inertia_samples[first].ms) / 1000.0;
	if (dt < 0.008)
		return 0;
	vx = (inertia_samples[last].x - inertia_samples[first].x) / dt * inertiagain;
	vy = (inertia_samples[last].y - inertia_samples[first].y) / dt * inertiagain;

	sp = hypot(vx, vy);
	if (sp < inertiaminstart)
		return 0;
	if (sp > inertiamaxspeed) {
		vx *= inertiamaxspeed / sp;
		vy *= inertiamaxspeed / sp;
	}
	*ovx = vx;
	*ovy = vy;
	return 1;
}

void
inertia_release(Client *c)
{
	double vx, vy;

	if (!animateinertia || !c || !c->mon || !c->isfloating || c->isfullscreen)
		return;
	if (!inertia_velocity(&vx, &vy))
		return;

	c->ivx = vx;
	c->ivy = vy;
	c->irx = c->iry = 0.0;
	c->inertia_ms = lilith_monotonic_ms();
	c->inertia = 1;
	wlr_output_schedule_frame(c->mon->wlr_output);
}

void
inertia_step(Monitor *m)
{
	Client *c;
	uint64_t now = lilith_monotonic_ms();
	int active = 0;

	wl_list_for_each(c, &clients, link) {
		double dt, decay, dx, dy;
		int mx, my;

		if (!c->inertia || c->mon != m)
			continue;
		if (c == grabc || !c->isfloating || c->isfullscreen || !VISIBLEON(c, m)) {
			c->inertia = 0;
			continue;
		}

		dt = (double)(now - c->inertia_ms) / 1000.0;
		c->inertia_ms = now;
		if (dt > 0.05)
			dt = 0.05;

		decay = exp(-dt / inertiatau);
		dx = c->ivx * inertiatau * (1.0 - decay) + c->irx;
		dy = c->ivy * inertiatau * (1.0 - decay) + c->iry;
		c->ivx *= decay;
		c->ivy *= decay;
		mx = (int)dx;
		my = (int)dy;
		c->irx = dx - mx;
		c->iry = dy - my;

		if (hypot(c->ivx, c->ivy) < inertiaminspeed)
			c->inertia = 0;
		if (mx || my)
			canvas_move_window(c, c->geom.x + mx, c->geom.y + my);
		if (c->inertia)
			active = 1;
	}
	if (active)
		wlr_output_schedule_frame(m->wlr_output);
}

static Monitor *cin_mon = NULL;
static int cin_tag, cin_cx, cin_cy;
static double cin_vx, cin_vy, cin_rx, cin_ry;
static uint64_t cin_ms;

void
canvas_inertia_grab_begin(void)
{
	inertia_ns = 0;
	cin_mon = NULL;
}

void
canvas_inertia_release(Monitor *m)
{
	double vx, vy;
	int tagidx;

	if (!animateinertia || !m)
		return;
	if (!inertia_velocity(&vx, &vy))
		return;

	tagidx = getcurrenttag(m);
	cin_mon = m;
	cin_tag = tagidx;
	cin_cx = m->canvas[tagidx].cx;
	cin_cy = m->canvas[tagidx].cy;
	cin_vx = vx;
	cin_vy = vy;
	cin_rx = cin_ry = 0.0;
	cin_ms = lilith_monotonic_ms();
	wlr_output_schedule_frame(m->wlr_output);
}

void
canvas_inertia_step(Monitor *m)
{
	Client *c;
	double dt, decay, dx, dy;
	int mx, my, tagidx;

	if (cin_mon != m)
		return;
	tagidx = getcurrenttag(m);
	if (tagidx != cin_tag
			|| m->canvas[tagidx].cx != cin_cx || m->canvas[tagidx].cy != cin_cy
			|| canvas_panning) {
		cin_mon = NULL;
		return;
	}

	{
		uint64_t now = lilith_monotonic_ms();
		dt = (double)(now - cin_ms) / 1000.0;
		cin_ms = now;
	}
	if (dt > 0.05)
		dt = 0.05;

	decay = exp(-dt / inertiatau);
	dx = cin_vx * inertiatau * (1.0 - decay) + cin_rx;
	dy = cin_vy * inertiatau * (1.0 - decay) + cin_ry;
	cin_vx *= decay;
	cin_vy *= decay;
	mx = (int)dx;
	my = (int)dy;
	cin_rx = dx - mx;
	cin_ry = dy - my;

	if (mx || my) {
		wl_list_for_each(c, &clients, link) {
			if (!ONVIEW(c, m))
				continue;
			c->geom.x += mx;
			c->geom.y += my;
		}
		m->canvas[tagidx].cx += mx;
		m->canvas[tagidx].cy += my;
		cin_cx = m->canvas[tagidx].cx;
		cin_cy = m->canvas[tagidx].cy;
		zoom_apply(m);
	}

	if (hypot(cin_vx, cin_vy) < inertiaminspeed)
		cin_mon = NULL;
	else
		wlr_output_schedule_frame(m->wlr_output);
}

void
bringintoview(Client *c)
{
	Monitor *m;
	int tagidx, dx, dy;
	struct wlr_box *w, *g;

	if (!c || !c->mon)
		return;

	m = c->mon;
	w = &m->w;
	g = &c->geom;

	if (g->x >= w->x && g->y >= w->y &&
			g->x + g->width <= w->x + w->width &&
			g->y + g->height <= w->y + w->height)
		return;

	tagidx = getcurrenttag(m);

	dx = c->home_cx - m->canvas[tagidx].cx;
	dy = c->home_cy - m->canvas[tagidx].cy;

	if (g->x + dx < w->x || g->y + dy < w->y ||
			g->x + dx + g->width > w->x + w->width ||
			g->y + dy + g->height > w->y + w->height) {
		dx = 0;
		dy = 0;
		if (g->x < w->x)
			dx = w->x - g->x;
		else if (g->x + g->width > w->x + w->width)
			dx = (w->x + w->width) - (g->x + g->width);
		if (g->y < w->y)
			dy = w->y - g->y;
		else if (g->y + g->height > w->y + w->height)
			dy = (w->y + w->height) - (g->y + g->height);
	}

	if (dx == 0 && dy == 0)
		return;

	canvas_shift(m, dx, dy, animatecanvas);
}

void
popup_zoom_destroy(struct wl_listener *listener, void *data)
{
	PopupZoomData *pzd = wl_container_of(listener, pzd, destroy);
	wl_list_remove(&pzd->commit.link);
	wl_list_remove(&pzd->destroy.link);
	wl_list_remove(&pzd->link);
	free(pzd);
}

void
popup_zoom_commit(struct wl_listener *listener, void *data)
{
	double s, px, py;
	Client *c;
	Monitor *m;
	PopupZoomData *pzd = wl_container_of(listener, pzd, commit);

	if (!pzd->client || !pzd->client->mon || !pzd->node)
		return;
	if (!pzd->popup->base || !pzd->popup->base->surface->mapped)
		return;

	c = pzd->client;
	m = c->mon;
	s = m->zoom_scale;
	wlr_xdg_popup_get_position(pzd->popup, &px, &py);

	if (fabs(s - 1.0) < 1e-9) {
		wlr_scene_node_set_position(pzd->node, (int)llround(px), (int)llround(py));
		return;
	}

	wlr_scene_node_set_position(pzd->node,
		(int)llround(px * s),
		(int)llround(py * s));
}

/*
 * Zoom-aware client rendering (zoomclientscale, off by default).
 *
 * Zooming scales each window's buffer in the scene graph.  With
 * zoomclientscale, once a zoom level has settled we instead ask clients
 * to render at output_scale * zoom through wp_fractional_scale_v1 (GTK4,
 * Qt6, Chromium, foot...).  Their logical size on the canvas does not
 * change; they just hand us a buffer that is already the size it is
 * shown at, which the scene then draws 1:1.  Clients without
 * fractional-scale support keep rendering at 1x and keep being scaled.
 * It is off by default because clients that lay out on a pixel grid
 * change their layout with the scale: terminals reflow to a different
 * number of columns and rows each time the zoom settles.
 * Popups are drawn at their logical size, so they keep the output scale.
 */
typedef struct {
	struct wlr_addon addon;
	struct wl_listener outputs_update;
	struct wlr_scene_buffer *buf;
} ZoomBufHook;

static double
zoom_client_factor(Monitor *m)
{
	double z = m->zoom_scale;

	if (!zoomclientscale)
		return 1.0;
	z = MIN(1.0, MAX((double)zoomclientscalemin, z));
	/* wp_fractional_scale_v1 works in 1/120 steps */
	z = round(z * 120.0) / 120.0;
	return fabs(z - 1.0) < 1e-6 ? 1.0 : z;
}

static double
client_render_scale(Client *c)
{
	if (!c->mon)
		return 1.0;
	if (c->isfullscreen || client_is_x11(c))
		return c->mon->wlr_output->scale;
	return c->mon->wlr_output->scale * c->mon->zoom_client_scale;
}

static void
zoom_notify_surface(struct wlr_surface *s, int sx, int sy, void *data)
{
	(void)sx; (void)sy;
	client_set_scale(s, *(float *)data);
}

void
zoom_notify_client(Client *c)
{
	float scale;

	if (!c->mon || client_is_x11(c))
		return;
	scale = (float)client_render_scale(c);
	/* the toplevel and its subsurfaces, not its popups */
	wlr_surface_for_each_surface(client_surface(c), zoom_notify_surface, &scale);
}

int
zoom_settle_cb(void *data)
{
	Monitor *m = data;
	double z;
	Client *c;

	if (m->zoom_anim_t < 1.0) {
		wl_event_source_timer_update(m->zoom_settle, zoomsettlems);
		return 0;
	}
	m->zoom_settle_pending = 0.0;
	z = zoom_client_factor(m);
	if (z == m->zoom_client_scale)
		return 0;
	m->zoom_client_scale = z;
	wl_list_for_each(c, &clients, link) {
		if (c->mon == m)
			zoom_notify_client(c);
	}
	return 0;
}

static void
zoom_schedule_settle(Monitor *m)
{
	/* Re-armed whenever the zoom moves (each step, each animation frame):
	 * fires once it has been still for zoomsettlems, so clients re-render
	 * once per zoom gesture rather than once per frame.  zoom_apply() also
	 * runs for things that leave the zoom alone, which must not keep
	 * pushing the timer back. */
	double z = zoom_client_factor(m);

	if (!m->zoom_settle || (z == m->zoom_client_scale && !m->zoom_settle_pending)
			|| (m->zoom_scale == m->zoom_settle_pending && m->zoom_anim_t >= 1.0))
		return;
	m->zoom_settle_pending = m->zoom_scale;
	wl_event_source_timer_update(m->zoom_settle, zoomsettlems);
}

/* Stand-in for wlr_scene_surface's outputs_update handler, which tells
 * the surface the scale of the output it is on whenever its buffer enters
 * or leaves an output (e.g. a window scrolling into view).  Same thing,
 * times the zoom factor. */
static void
zoom_buf_outputs_update(struct wl_listener *listener, void *data)
{
	ZoomBufHook *hook = wl_container_of(listener, hook, outputs_update);
	struct wlr_scene_buffer *buf = hook->buf;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(buf);
	struct wlr_scene_output *po = buf->primary_output;
	Client *c = NULL;
	double scale;

	if (!ss || !po)
		return;
	scale = po->output->scale;
	if (toplevel_from_wlr_surface(ss->surface, &c, NULL) >= 0 && c && c->mon
			&& !c->isfullscreen && !client_is_x11(c)
			&& wlr_surface_get_root_surface(ss->surface) == client_surface(c))
		scale *= c->mon->zoom_client_scale;
	client_set_scale(ss->surface, (float)scale);
	wlr_surface_set_preferred_buffer_transform(ss->surface, po->output->transform);
}

static void
zoom_buf_hook_destroy(struct wlr_addon *addon)
{
	ZoomBufHook *hook = wl_container_of(addon, hook, addon);
	wl_list_remove(&hook->outputs_update.link);
	wlr_addon_finish(&hook->addon);
	free(hook);
}

static const struct wlr_addon_interface zoom_buf_hook_impl = {
	.name = "lilith_zoom_buf_hook",
	.destroy = zoom_buf_hook_destroy,
};

static void
zoom_buf_hook(struct wlr_scene_buffer *buf)
{
	ZoomBufHook *hook;
	struct wlr_scene_surface *ss;

	if (wlr_addon_find(&buf->node.addons, buf, &zoom_buf_hook_impl))
		return;
	ss = wlr_scene_surface_try_from_buffer(buf);
	hook = ecalloc(1, sizeof(*hook));
	hook->buf = buf;
	wlr_addon_init(&hook->addon, &buf->node.addons, buf, &zoom_buf_hook_impl);
	/* Take over from wlr_scene's own handler instead of running after it:
	 * otherwise the client is told 1x, then the zoomed scale, and may
	 * render twice each time a window comes into view.  Re-initialising
	 * the link keeps wlr_scene's wl_list_remove() on teardown safe. */
	if (ss) {
		wl_list_remove(&ss->WLR_PRIVATE.outputs_update.link);
		wl_list_init(&ss->WLR_PRIVATE.outputs_update.link);
	}
	hook->outputs_update.notify = zoom_buf_outputs_update;
	wl_signal_add(&buf->events.outputs_update, &hook->outputs_update);
	/* wlr_scene may already have sent the plain output scale */
	zoom_buf_outputs_update(&hook->outputs_update, NULL);
}

/* If surf's buffer was rendered for the zoom-aware scale, return in
 * (*w, *h) the scene size that shows it 1:1. */
static int
zoom_native_size(Client *c, struct wlr_surface *surf, int *w, int *h)
{
	double n, oscale = c->mon->wlr_output->scale;
	int bw, bh, lw, lh;

	if (c->mon->zoom_client_scale == 1.0 || c->isfullscreen || client_is_x11(c))
		return 0;
	if (!surf->current.viewport.has_dst || surf->current.viewport.has_src)
		return 0;
	lw = surf->current.viewport.dst_width;
	lh = surf->current.viewport.dst_height;
	bw = surf->current.buffer_width;
	bh = surf->current.buffer_height;
	if (surf->current.transform & WL_OUTPUT_TRANSFORM_90) {
		int t = bw; bw = bh; bh = t;
	}
	n = client_render_scale(c);
	if (lw <= 0 || lh <= 0 || bw <= 0 || bh <= 0
			|| fabs((double)bw - lw * n) > 2.0 || fabs((double)bh - lh * n) > 2.0)
		return 0;
	*w = MAX(1, (int)llround(bw / oscale));
	*h = MAX(1, (int)llround(bh / oscale));
	return 1;
}

/*
 * Downscaled copies of client buffers.
 *
 * A bilinear sample only reads the 2x2 texels around it, so a buffer drawn
 * at less than half its size skips texels: thin strokes such as text come
 * and go, which looks jagged and shimmers while zooming.  Halving with a
 * bilinear sample in the middle of each 2x2 block is an exact box filter,
 * so while a surface is shown below half its buffer size it is halved as
 * often as needed to get back above one half, and the scene shows that
 * copy instead.  The copy is redone when the client commits a new buffer
 * and dropped as soon as the surface is shown at half its size or more.
 */
#define ZOOMLOD_MAX 3

/* exported by wlroots, but only declared in one of its private headers */
const struct wlr_drm_format_set *wlr_renderer_get_render_formats(struct wlr_renderer *renderer);

typedef struct {
	struct wlr_addon addon;
	struct wlr_scene_buffer *buf;
	struct wlr_surface *surface;
	struct wl_listener commit;
	int level; /* number of halvings, >= 1 */
	struct wlr_swapchain *chain[ZOOMLOD_MAX];
	struct wlr_buffer *shown; /* the copy last given to buf */
	struct wlr_fbox src_box; /* the client's source box, set by wlr_scene */
} ZoomLod;

static void zoomlod_destroy(struct wlr_addon *addon);

static const struct wlr_addon_interface zoomlod_impl = {
	.name = "lilith_zoom_lod",
	.destroy = zoomlod_destroy,
};

static ZoomLod *
zoomlod_get(struct wlr_scene_buffer *buf)
{
	struct wlr_addon *a = wlr_addon_find(&buf->node.addons, buf, &zoomlod_impl);
	ZoomLod *lod;
	return a ? wl_container_of(a, lod, addon) : NULL;
}

/* Source box of the buffer the client attached, as wlr_scene set it. */
static struct wlr_fbox
zoom_client_src_box(struct wlr_scene_buffer *buf)
{
	ZoomLod *lod = zoomlod_get(buf);
	return lod && lod->shown && buf->buffer == lod->shown ? lod->src_box : buf->src_box;
}

/* Number of halvings needed for buf's content to be drawn at half its
 * pixel size or more. */
static int
zoomlod_level(struct wlr_scene_buffer *buf, struct wlr_surface *surf, double oscale)
{
	struct wlr_fbox src = zoom_client_src_box(buf);
	double sw, sh, r;
	int level = 0;

	if (!surf->buffer || !surf->buffer->texture || buf->dst_width <= 0 || buf->dst_height <= 0)
		return 0;
	sw = wlr_fbox_empty(&src) ? surf->buffer->texture->width : src.width;
	sh = wlr_fbox_empty(&src) ? surf->buffer->texture->height : src.height;
	if (surf->current.transform & WL_OUTPUT_TRANSFORM_90) {
		double t = sw; sw = sh; sh = t;
	}
	r = MIN(buf->dst_width * oscale / sw, buf->dst_height * oscale / sh);
	/* a hair below one half, bilinear is still a 2x2 box filter, while a
	 * halved copy would get stretched by a fraction of a pixel and blur */
	while (r < 0.49 && level < ZOOMLOD_MAX) {
		r *= 2.0;
		level++;
	}
	return level;
}

/* Halve the client's current buffer lod->level times and show the result. */
static int
zoomlod_render(ZoomLod *lod)
{
	struct wlr_client_buffer *cb = lod->surface->buffer;
	struct wlr_linux_drm_syncobj_surface_v1_state *sync;
	struct wlr_texture *tex;
	struct wlr_buffer *out = NULL;
	struct wlr_render_pass *pass;
	struct wlr_fbox box;
	const struct wlr_drm_format *fmt;
	int i, w, h, ok;

	if (!cb || !(tex = cb->texture) || !alloc
			|| !(fmt = wlr_drm_format_set_get(wlr_renderer_get_render_formats(drw),
				DRM_FORMAT_ARGB8888)))
		return 0;
	sync = wlr_linux_drm_syncobj_v1_get_surface_state(lod->surface);
	for (i = lod->level; i < ZOOMLOD_MAX; i++) {
		wlr_swapchain_destroy(lod->chain[i]);
		lod->chain[i] = NULL;
	}

	for (i = 0; i < lod->level; i++) {
		w = MAX(1, ((int)tex->width + 1) / 2);
		h = MAX(1, ((int)tex->height + 1) / 2);
		if (lod->chain[i] && (lod->chain[i]->width != w || lod->chain[i]->height != h)) {
			wlr_swapchain_destroy(lod->chain[i]);
			lod->chain[i] = NULL;
		}
		if (!lod->chain[i] && !(lod->chain[i] = wlr_swapchain_create(alloc, w, h, fmt)))
			goto fail;

		ok = 0;
		if (out)
			wlr_buffer_unlock(out);
		if ((out = wlr_swapchain_acquire(lod->chain[i]))
				&& (pass = wlr_renderer_begin_buffer_pass(drw, out, NULL))) {
			wlr_render_pass_add_texture(pass, &(struct wlr_render_texture_options){
				.texture = tex,
				.dst_box = { .width = w, .height = h },
				.filter_mode = WLR_SCALE_FILTER_BILINEAR,
				.blend_mode = WLR_RENDER_BLEND_MODE_NONE,
				.wait_timeline = i == 0 && sync ? sync->acquire_timeline : NULL,
				.wait_point = i == 0 && sync ? sync->acquire_point : 0,
			});
			ok = wlr_render_pass_submit(pass);
		}
		if (i > 0)
			wlr_texture_destroy(tex);
		if (!ok)
			goto fail;
		if (i + 1 < lod->level && !(tex = wlr_texture_from_buffer(drw, out)))
			goto fail;
	}

	box = lod->src_box;
	if (!wlr_fbox_empty(&box)) {
		double fx = (double)out->width / cb->texture->width;
		double fy = (double)out->height / cb->texture->height;
		box = (struct wlr_fbox){ box.x * fx, box.y * fy, box.width * fx, box.height * fy };
	}
	wlr_scene_buffer_set_buffer(lod->buf, out);
	wlr_scene_buffer_set_source_box(lod->buf, &box);
	lod->shown = out;
	wlr_buffer_unlock(out);
	return 1;

fail:
	if (out)
		wlr_buffer_unlock(out);
	return 0;
}

/* Give the scene buffer back the client's own buffer. */
static void
zoomlod_drop(ZoomLod *lod)
{
	if (lod->shown && lod->buf->buffer == lod->shown) {
		wlr_scene_buffer_set_buffer(lod->buf,
				lod->surface->buffer ? &lod->surface->buffer->base : NULL);
		wlr_scene_buffer_set_source_box(lod->buf, &lod->src_box);
	}
	zoomlod_destroy(&lod->addon);
}

/* Runs after wlr_scene's own commit handler, which has just put the
 * client's new buffer on the scene buffer. */
static void
zoomlod_commit(struct wl_listener *listener, void *data)
{
	ZoomLod *lod = wl_container_of(listener, lod, commit);

	if (!lod->surface->buffer || lod->buf->buffer != &lod->surface->buffer->base)
		return;
	lod->src_box = lod->buf->src_box;
	lod->shown = NULL;
	if (!zoomlod_render(lod))
		zoomlod_drop(lod);
}

static void
zoomlod_update(struct wlr_scene_buffer *buf, struct wlr_surface *surf, int level)
{
	ZoomLod *lod = zoomlod_get(buf);

	if (!level) {
		if (lod)
			zoomlod_drop(lod);
		return;
	}
	if (lod && lod->level == level)
		return;
	if (!lod) {
		/* only start from the client's buffer, as wlr_scene set it */
		if (!surf->buffer || buf->buffer != &surf->buffer->base)
			return;
		lod = ecalloc(1, sizeof(*lod));
		lod->buf = buf;
		lod->surface = surf;
		lod->src_box = buf->src_box;
		wlr_addon_init(&lod->addon, &buf->node.addons, buf, &zoomlod_impl);
		lod->commit.notify = zoomlod_commit;
		wl_signal_add(&surf->events.commit, &lod->commit);
	}
	lod->level = level;
	if (!zoomlod_render(lod))
		zoomlod_drop(lod);
}

void
zoomlod_destroy(struct wlr_addon *addon)
{
	ZoomLod *lod = wl_container_of(addon, lod, addon);
	int i;

	wl_list_remove(&lod->commit.link);
	wlr_addon_finish(&lod->addon);
	for (i = 0; i < ZOOMLOD_MAX; i++)
		wlr_swapchain_destroy(lod->chain[i]);
	free(lod);
}

void
zoom_scale_buffers(struct wlr_scene_buffer *buf, int sx, int sy, void *data)
{
	Client *c = data;
	Monitor *m;
	struct wlr_scene_surface *ss;
	struct wlr_surface *surf;
	struct wlr_subsurface *sub;
	double s;
	int w, h, bw, fw, fh;

	(void)sx; (void)sy;

	if (!c || !(m = c->mon) || !(ss = wlr_scene_surface_try_from_buffer(buf)))
		return;
	surf = ss->surface;
	s = c->isfullscreen ? 1.0 : m->zoom_scale;

	wlr_scene_buffer_set_filter_mode(buf,
			zoomnearest ? WLR_SCALE_FILTER_NEAREST : WLR_SCALE_FILTER_BILINEAR);

	/* keep subsurfaces at the same place relative to their parent */
	if ((sub = wlr_subsurface_try_from_wlr_surface(surf)) && buf->node.parent)
		wlr_scene_node_set_position(&buf->node.parent->node,
				(int)llround(sub->current.x * s), (int)llround(sub->current.y * s));

	if (!buf->buffer)
		return;

	if (fabs(s - 1.0) < 1e-9) {
		zoomlod_update(buf, surf, 0);
		if (scene_buffer_natural_size(buf, &w, &h))
			wlr_scene_buffer_set_dest_size(buf, w, h);
		return;
	}

	if (surf == client_surface(c)) {
		if (!client_is_x11(c))
			zoom_buf_hook(buf);
		/* rendered for this zoom already: show it 1:1, no resampling */
		if (zoom_native_size(c, surf, &w, &h)) {
			wlr_scene_buffer_set_dest_size(buf, w, h);
			zoomlod_update(buf, surf, 0);
			return;
		}
	} else if (wlr_surface_get_root_surface(surf) == client_surface(c) && !client_is_x11(c)) {
		zoom_buf_hook(buf);
	}
	if (!scene_buffer_natural_size(buf, &w, &h))
		return;
	w = MAX(1, (int)llround(w * s));
	h = MAX(1, (int)llround(h * s));
	if (surf == client_surface(c)) {
		/* where that only differs by rounding, fill the zoomed frame
		 * inside the borders exactly, leaving no gap next to them */
		bw = (int)llround((double)c->bw * s);
		fw = MAX(1, (int)llround((double)c->geom.width * s) - 2 * bw);
		fh = MAX(1, (int)llround((double)c->geom.height * s) - 2 * bw);
		if (abs(w - fw) <= 1)
			w = fw;
		if (abs(h - fh) <= 1)
			h = fh;
	}
	wlr_scene_buffer_set_dest_size(buf, w, h);
	zoomlod_update(buf, surf, zoomlod_level(buf, surf, m->wlr_output->scale));
}

void
zoom_update_scene_client(Client *c)
{
	Monitor *m = c->mon;
	double s, e;
	int x, y, gw, gh, w, h, ib, ob, ib_s, ob_s, bw_pos, nw, nh;

	if (!m || !client_surface(c)->mapped)
		return;

	s  = m->zoom_scale;
	w  = c->geom.width;
	h  = c->geom.height;
	ib = c->ibw;
	ob = c->obw;

	if (c->isfullscreen) {
		/* fullscreen windows ignore the canvas pan and zoom */
		x = c->geom.x;
		y = c->geom.y;
		gw = MAX(1, w);
		gh = MAX(1, h);
		bw_pos = c->bw;
		ib_s = ib;
		ob_s = ob;
	} else {
		gw     = MAX(1, (int)llround((double)w  * s));
		gh     = MAX(1, (int)llround((double)h  * s));
		bw_pos = (int)llround((double)c->bw * s);
		ib_s   = (int)llround((double)ib * s);
		ob_s   = (int)llround((double)ob * s);
		/* A client rendering at the zoom-aware scale may be a pixel or two
		 * off the nominal zoomed size; fit the borders to its buffer rather
		 * than resample the buffer to the borders. */
		if (fabs(s - 1.0) >= 1e-9 && zoom_native_size(c, client_surface(c), &nw, &nh)) {
			gw = nw + 2 * bw_pos;
			gh = nh + 2 * bw_pos;
		}
		x = (int)llround(((double)c->geom.x + m->pan_off_x) * s + m->zoom_pan_x + m->tag_off_x);
		y = (int)llround(((double)c->geom.y + m->pan_off_y) * s + m->zoom_pan_y);
	}

	/* geometry animation: draw between where the window was and here */
	e = geoanim_ease(c);
	if (e < 1.0) {
		x  = c->ga_from.x + (int)llround((x - c->ga_from.x) * e);
		y  = c->ga_from.y + (int)llround((y - c->ga_from.y) * e);
		gw = MAX(1 + 2 * bw_pos, c->ga_from.width  + (int)llround((gw - c->ga_from.width)  * e));
		gh = MAX(1 + 2 * bw_pos, c->ga_from.height + (int)llround((gh - c->ga_from.height) * e));
	}
	c->vis = (struct wlr_box){ x, y, gw, gh };
	c->ga_bwp = bw_pos;

	wlr_scene_node_set_position(&c->scene->node, x, y);
	wlr_scene_node_set_position(&c->scene_surface->node, bw_pos, bw_pos);

	wlr_scene_rect_set_size(c->inner_border[0], MAX(0, gw - 2*ob_s), ib_s);
	wlr_scene_node_set_position(&c->inner_border[0]->node, ob_s, ob_s);
	wlr_scene_rect_set_size(c->inner_border[1], MAX(0, gw - 2*ob_s), ib_s);
	wlr_scene_node_set_position(&c->inner_border[1]->node, ob_s, MAX(0, gh - ob_s - ib_s));
	wlr_scene_rect_set_size(c->inner_border[2], ib_s, MAX(0, gh - 2*ob_s));
	wlr_scene_node_set_position(&c->inner_border[2]->node, ob_s, ob_s);
	wlr_scene_rect_set_size(c->inner_border[3], ib_s, MAX(0, gh - 2*ob_s));
	wlr_scene_node_set_position(&c->inner_border[3]->node, MAX(0, gw - ob_s - ib_s), ob_s);
	wlr_scene_rect_set_size(c->outer_border[0], gw, ob_s);
	wlr_scene_node_set_position(&c->outer_border[0]->node, 0, 0);
	wlr_scene_rect_set_size(c->outer_border[1], gw, ob_s);
	wlr_scene_node_set_position(&c->outer_border[1]->node, 0, MAX(0, gh - ob_s));
	wlr_scene_rect_set_size(c->outer_border[2], ob_s, MAX(0, gh - 2*ob_s));
	wlr_scene_node_set_position(&c->outer_border[2]->node, 0, ob_s);
	wlr_scene_rect_set_size(c->outer_border[3], ob_s, MAX(0, gh - 2*ob_s));
	wlr_scene_node_set_position(&c->outer_border[3]->node, MAX(0, gw - ob_s), ob_s);

	if (e < 1.0)
		wlr_scene_node_for_each_buffer(&c->scene_surface->node, geoanim_scale_buffers, c);
	else
		/* also at zoom 1 and fullscreen, to undo zoomed sizes right
		 * away rather than on the client's next commit */
		wlr_scene_node_for_each_buffer(&c->scene->node, zoom_scale_buffers, c);

	fx_client_update(c, gw, gh, ob_s, ib_s, c->isfullscreen ? 1.0 : s);
	winctl_place(c);
}

void
zoom_apply(Monitor *m)
{
	Client *c;
	PopupZoomData *pzd;

	wallpaper_update(m);
	zoom_schedule_settle(m);

	wl_list_for_each(c, &clients, link) {
		if (c->mon == m && client_surface(c)->mapped)
			zoom_update_scene_client(c);
	}

	wl_list_for_each(pzd, &popup_zoom_list, link) {
		if (pzd->client && pzd->client->mon == m)
			popup_zoom_commit(&pzd->commit, NULL);
	}

	if (m->zoom_popups_dirty && m->zoom_anim_t >= 1.0) {
		double inv_s = 1.0 / m->zoom_scale;
		double vis_x = -m->zoom_pan_x * inv_s;
		double vis_y = -m->zoom_pan_y * inv_s;
		double vis_w = (double)m->m.width  * inv_s;
		double vis_h = (double)m->m.height * inv_s;
		wl_list_for_each(pzd, &popup_zoom_list, link) {
			Client *pc;
			struct wlr_box pbox;
			if (!pzd->client || pzd->client->mon != m)
				continue;
			pc = pzd->client;
			pbox.x      = (int)llround(vis_x) - pc->geom.x;
			pbox.y      = (int)llround(vis_y) - pc->geom.y;
			pbox.width  = MAX(1, (int)llround(vis_w));
			pbox.height = MAX(1, (int)llround(vis_h));
			wlr_xdg_popup_unconstrain_from_box(pzd->popup, &pbox);
		}
		m->zoom_popups_dirty = 0;
	}
}

void
zoom_frame(Monitor *m)
{
	double t, u, target_s, end_pan_x, end_pan_y;

	if (m->zoom_anim_t >= 1.0)
		return;

	target_s  = m->zoom_target;
	end_pan_x = m->zoom_anchor_fx - m->zoom_anchor_lx * target_s;
	end_pan_y = m->zoom_anchor_fy - m->zoom_anchor_ly * target_s;

	/* wlr_output.refresh also covers custom modes, where current_mode is
	 * NULL (headless/nested outputs); fall back to 60 Hz if unknown. */
	m->zoom_anim_t += 1.0 / (zoomduration *
		((m->wlr_output->refresh > 0 ? m->wlr_output->refresh : 60000) / 1000.0));
	if (m->zoom_anim_t > 1.0)
		m->zoom_anim_t = 1.0;

	t = m->zoom_anim_t;

	u = bezier_ease(zoombezier, t);

	if (m->zoom_anim_t >= 1.0) {
		m->zoom_scale = target_s;
		m->zoom_pan_x = end_pan_x;
		m->zoom_pan_y = end_pan_y;
	} else {
		m->zoom_scale = m->zoom_start_scale + (target_s  - m->zoom_start_scale) * u;
		m->zoom_pan_x = m->zoom_start_pan_x + (end_pan_x - m->zoom_start_pan_x) * u;
		m->zoom_pan_y = m->zoom_start_pan_y + (end_pan_y - m->zoom_start_pan_y) * u;
	}

	zoom_apply(m);

	if (m->zoom_anim_t < 1.0)
		wlr_output_schedule_frame(m->wlr_output);
}

void
zoom(const Arg *arg)
{
	double old_s, delta, new_s, fx, fy;
	if (!selmon)
		return;

	old_s = selmon->zoom_scale;
	delta = arg ? arg->f : 0.0;
	new_s = old_s + delta;

	if (new_s < ZOOMMIN) new_s = ZOOMMIN;
	if (new_s > ZOOMMAX) new_s = ZOOMMAX;

	fx = selmon->w.x + selmon->w.width  / 2.0;
	fy = selmon->w.y + selmon->w.height / 2.0;

	selmon->zoom_anchor_fx = fx;
	selmon->zoom_anchor_fy = fy;
	selmon->zoom_anchor_lx = (fx - selmon->zoom_pan_x) / old_s;
	selmon->zoom_anchor_ly = (fy - selmon->zoom_pan_y) / old_s;
	selmon->zoom_target    = new_s;

	if (!animatezoom) {
		selmon->zoom_scale = new_s;
		selmon->zoom_pan_x = fx - selmon->zoom_anchor_lx * new_s;
		selmon->zoom_pan_y = fy - selmon->zoom_anchor_ly * new_s;
		selmon->zoom_anim_t = 1.0;
		selmon->zoom_popups_dirty = 1;
		zoom_apply(selmon);
	} else {
		selmon->zoom_start_scale = old_s;
		selmon->zoom_start_pan_x = selmon->zoom_pan_x;
		selmon->zoom_start_pan_y = selmon->zoom_pan_y;
		selmon->zoom_anim_t = 0.0;
		selmon->zoom_popups_dirty = 1;
		wlr_output_schedule_frame(selmon->wlr_output);
	}
}

/* Set m's zoom to s at once (no animation), keeping the canvas point under
 * screen point (fx, fy) where it is: for continuous input (pinch, touchpad). */
static void
zoom_set_at(Monitor *m, double s, double fx, double fy)
{
	double old_s = m->zoom_scale, lx, ly;

	if (s < ZOOMMIN) s = ZOOMMIN;
	if (s > ZOOMMAX) s = ZOOMMAX;
	if (fabs(s - old_s) < 1e-4)
		return;
	lx = (fx - m->zoom_pan_x) / old_s;
	ly = (fy - m->zoom_pan_y) / old_s;
	m->zoom_scale = m->zoom_target = s;
	m->zoom_pan_x = fx - lx * s;
	m->zoom_pan_y = fy - ly * s;
	m->zoom_anim_t = 1.0;
	m->zoom_popups_dirty = 1;
	zoom_apply(m);
	wlr_output_schedule_frame(m->wlr_output);
}

#ifndef ZOOMFIT_MARGIN
#define ZOOMFIT_MARGIN 0.92
#endif

/* Animate (or jump) m's zoom to scale s, keeping world point (lx, ly) at the
 * centre of the monitor. */
static void
zoom_to(Monitor *m, double s, double lx, double ly)
{
	double fx = m->w.x + m->w.width  / 2.0;
	double fy = m->w.y + m->w.height / 2.0;

	m->zoom_anchor_fx = fx;
	m->zoom_anchor_fy = fy;
	m->zoom_anchor_lx = lx;
	m->zoom_anchor_ly = ly;
	m->zoom_target    = s;
	m->zoom_popups_dirty = 1;

	if (!animatezoom) {
		m->zoom_scale = s;
		m->zoom_pan_x = fx - lx * s;
		m->zoom_pan_y = fy - ly * s;
		m->zoom_anim_t = 1.0;
		zoom_apply(m);
	} else {
		m->zoom_start_scale = m->zoom_scale;
		m->zoom_start_pan_x = m->zoom_pan_x;
		m->zoom_start_pan_y = m->zoom_pan_y;
		m->zoom_anim_t = 0.0;
		wlr_output_schedule_frame(m->wlr_output);
	}
}

/* Zoom out so every window of the current tag fits on the monitor. Pressed
 * again while that overview is still showing (same tag, zoom untouched), it
 * returns to the zoom from before; the canvas position is restored too unless
 * the canvas was moved in between (e.g. a focus glide picked a window). */
void
zoomfit(const Arg *arg)
{
	Client *c;
	Monitor *m = selmon;
	int have = 0, x1 = 0, y1 = 0, x2 = 0, y2 = 0, dx, dy, tagidx;
	double old_s, bw, bh, new_s, fx, fy, lx, ly, end_px, end_py;

	if (!m)
		return;

	tagidx = getcurrenttag(m);
	fx = m->w.x + m->w.width  / 2.0;
	fy = m->w.y + m->w.height / 2.0;

	if (m->fit_active && m->fit_tag == tagidx
			&& fabs(m->zoom_target - m->fit_scale) < 1e-6) {
		m->fit_active = 0;
		if (m->canvas[tagidx].cx == m->fit_cx && m->canvas[tagidx].cy == m->fit_cy) {
			if (m->fit_dx || m->fit_dy)
				canvas_shift(m, -m->fit_dx, -m->fit_dy, animatecanvas);
			lx = (fx - m->fit_prev_pan_x) / m->fit_prev_scale;
			ly = (fy - m->fit_prev_pan_y) / m->fit_prev_scale;
		} else {
			lx = m->zoom_anchor_lx;
			ly = m->zoom_anchor_ly;
		}
		zoom_to(m, m->fit_prev_scale, lx, ly);
		return;
	}

	wl_list_for_each(c, &clients, link) {
		if (!VISIBLEON(c, m) || c->isfullscreen)
			continue;
		if (!have) {
			x1 = c->geom.x;
			y1 = c->geom.y;
			x2 = c->geom.x + c->geom.width;
			y2 = c->geom.y + c->geom.height;
			have = 1;
		} else {
			x1 = MIN(x1, c->geom.x);
			y1 = MIN(y1, c->geom.y);
			x2 = MAX(x2, c->geom.x + c->geom.width);
			y2 = MAX(y2, c->geom.y + c->geom.height);
		}
	}
	if (!have)
		return;

	bw = MAX(1, x2 - x1);
	bh = MAX(1, y2 - y1);
	new_s = MIN((double)m->w.width  * ZOOMFIT_MARGIN / bw,
	            (double)m->w.height * ZOOMFIT_MARGIN / bh);
	if (new_s > 1.0)
		new_s = 1.0;
	if (new_s < ZOOMMIN)
		new_s = ZOOMMIN;
	if (new_s > ZOOMMAX)
		new_s = ZOOMMAX;

	/* The view the overview returns to: the end state of any zoom
	 * animation still running, otherwise the current one. */
	old_s = m->zoom_scale;
	if (fabs(old_s) < 1e-9)
		old_s = 1.0;
	end_px = m->zoom_pan_x;
	end_py = m->zoom_pan_y;
	m->fit_prev_scale = old_s;
	if (m->zoom_anim_t < 1.0 && m->zoom_target > 1e-9) {
		m->fit_prev_scale = m->zoom_target;
		end_px = m->zoom_anchor_fx - m->zoom_anchor_lx * m->zoom_target;
		end_py = m->zoom_anchor_fy - m->zoom_anchor_ly * m->zoom_target;
	}
	m->fit_prev_pan_x = end_px;
	m->fit_prev_pan_y = end_py;

	lx = (fx - m->zoom_pan_x) / old_s;
	ly = (fy - m->zoom_pan_y) / old_s;

	dx = (int)llround(lx - (x1 + x2) / 2.0);
	dy = (int)llround(ly - (y1 + y2) / 2.0);
	if (dx != 0 || dy != 0)
		canvas_shift(m, dx, dy, animatecanvas);

	m->fit_active = 1;
	m->fit_tag = tagidx;
	m->fit_scale = new_s;
	m->fit_dx = dx;
	m->fit_dy = dy;
	m->fit_cx = m->canvas[tagidx].cx;
	m->fit_cy = m->canvas[tagidx].cy;

	zoom_to(m, new_s, lx, ly);
}

void
zoomreset(const Arg *arg)
{
	double old_s, fx, fy;

	if (!selmon)
		return;

	old_s = selmon->zoom_scale;
	fx = selmon->w.x + selmon->w.width  / 2.0;
	fy = selmon->w.y + selmon->w.height / 2.0;

	selmon->zoom_anchor_fx = fx;
	selmon->zoom_anchor_fy = fy;
	selmon->zoom_anchor_lx = fx;
	selmon->zoom_anchor_ly = fy;
	selmon->zoom_target    = 1.0;

	if (!animatezoom) {
		selmon->zoom_scale = 1.0;
		selmon->zoom_pan_x = fx - selmon->zoom_anchor_lx * 1.0;
		selmon->zoom_pan_y = fy - selmon->zoom_anchor_ly * 1.0;
		selmon->zoom_anim_t = 1.0;
		selmon->zoom_popups_dirty = 1;
		zoom_apply(selmon);
	} else {
		selmon->zoom_start_scale = old_s;
		selmon->zoom_start_pan_x = selmon->zoom_pan_x;
		selmon->zoom_start_pan_y = selmon->zoom_pan_y;
		selmon->zoom_anim_t = 0.0;
		selmon->zoom_popups_dirty = 1;
		wlr_output_schedule_frame(selmon->wlr_output);
	}
}

void
spawnregion_update_rect(void)
{
	int x, y, w, h;
	x = (int)MIN(spawnregion_x1, spawnregion_x2);
	y = (int)MIN(spawnregion_y1, spawnregion_y2);
	w = (int)fabs(spawnregion_x2 - spawnregion_x1);
	h = (int)fabs(spawnregion_y2 - spawnregion_y1);
	if (w < 1) w = 1;
	if (h < 1) h = 1;
#if SPAWNREGION_STYLE == 2
	{
		int ob = (int)spawnregion_outerborderpx;
		int ib = (int)spawnregion_innerborderpx;
		int side_h = MAX(0, h - 2 * ib);
		int i;
		if (!spawnregion_border[0]) return;
		for (i = 0; i < 8; i++)
			wlr_scene_node_set_enabled(&spawnregion_border[i]->node, 1);
		wlr_scene_node_set_position(&spawnregion_border[0]->node, x - ob, y - ob);
		wlr_scene_rect_set_size(spawnregion_border[0], w + 2 * ob, ob);
		wlr_scene_node_set_position(&spawnregion_border[1]->node, x - ob, y + h);
		wlr_scene_rect_set_size(spawnregion_border[1], w + 2 * ob, ob);
		wlr_scene_node_set_position(&spawnregion_border[2]->node, x - ob, y);
		wlr_scene_rect_set_size(spawnregion_border[2], ob, h);
		wlr_scene_node_set_position(&spawnregion_border[3]->node, x + w, y);
		wlr_scene_rect_set_size(spawnregion_border[3], ob, h);
		wlr_scene_node_set_position(&spawnregion_border[4]->node, x, y);
		wlr_scene_rect_set_size(spawnregion_border[4], w, ib);
		wlr_scene_node_set_position(&spawnregion_border[5]->node, x, y + h - ib);
		wlr_scene_rect_set_size(spawnregion_border[5], w, ib);
		wlr_scene_node_set_position(&spawnregion_border[6]->node, x, y + ib);
		wlr_scene_rect_set_size(spawnregion_border[6], ib, side_h);
		wlr_scene_node_set_position(&spawnregion_border[7]->node, x + w - ib, y + ib);
		wlr_scene_rect_set_size(spawnregion_border[7], ib, side_h);
	}
#else
	if (!spawnregion_rect)
		return;
	wlr_scene_node_set_position(&spawnregion_rect->node, x, y);
	wlr_scene_rect_set_size(spawnregion_rect, w, h);
#endif
}

void
spawnregion_finish(void)
{
	int x, y, w, h;

	if (spawnregion_rect)
		wlr_scene_node_set_enabled(&spawnregion_rect->node, 0);
#if SPAWNREGION_STYLE == 2
	{
		int i;
		for (i = 0; i < 8; i++)
			if (spawnregion_border[i])
				wlr_scene_node_set_enabled(&spawnregion_border[i]->node, 0);
	}
#endif

	spawnregion_active = 0;
	cursor_mode = CurNormal;
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "default");

	if (selmon) {
		double s = selmon->zoom_scale;
		if (fabs(s) >= 1e-9 && fabs(s - 1.0) >= 1e-9) {
			double lx1 = (spawnregion_x1 - selmon->zoom_pan_x) / s;
			double ly1 = (spawnregion_y1 - selmon->zoom_pan_y) / s;
			double lx2 = (spawnregion_x2 - selmon->zoom_pan_x) / s;
			double ly2 = (spawnregion_y2 - selmon->zoom_pan_y) / s;
			x = (int)MIN(lx1, lx2);
			y = (int)MIN(ly1, ly2);
			w = (int)fabs(lx2 - lx1);
			h = (int)fabs(ly2 - ly1);
			goto coords_done;
		}
	}
	x = (int)MIN(spawnregion_x1, spawnregion_x2);
	y = (int)MIN(spawnregion_y1, spawnregion_y2);
	w = (int)fabs(spawnregion_x2 - spawnregion_x1);
	h = (int)fabs(spawnregion_y2 - spawnregion_y1);
coords_done:

	if (w < 10 || h < 10) {
		/* a click: open the window at its own size, centred on it */
		if (waiting_geo_client) {
			struct wlr_box geo = waiting_geo_client->geom;
			geo.x = x - geo.width / 2;
			geo.y = y - geo.height / 2;
			spawnregion_reveal(&geo);
		}
		return;
	}

	pending_spawn_geo.x      = x;
	pending_spawn_geo.y      = y;
	pending_spawn_geo.width  = w;
	pending_spawn_geo.height = h;
	has_pending_spawn_geo    = 1;

	if (waiting_geo_client) {
		spawnregion_reveal(&pending_spawn_geo);
		has_pending_spawn_geo = 0;
	}
}

/* Show the window that waited for a spawn region, at geo if given, with the
 * open animation (mapnotify could not play it while the window was hidden). */
static void
spawnregion_reveal(const struct wlr_box *geo)
{
	Client *c = waiting_geo_client;

	waiting_geo_client = NULL;
	if (geo) {
		if (selmon)
			c->tags = selmon->tagset[selmon->seltags];
		c->isfloating = 1;
		resize(c, *geo, 0);
	}
	wlr_scene_node_set_enabled(&c->scene->node, 1);
	focusclient(c, 1);
	openanim_start(c);
}

void
spawnregion(const Arg *arg)
{
	if (!selmon)
		return;
	if (cursor_mode != CurNormal && cursor_mode != CurPressed)
		return;
		if (!waiting_geo_client)
			return;

	spawnregion_active = 1;
	has_pending_spawn_geo = 0;
	wlr_cursor_set_xcursor(cursor, cursor_mgr, "crosshair");
}

void
createtablet(struct wlr_input_device *device)
{
	if (!tablet) {
		struct libinput_device *device_handle = NULL;
		if (!wlr_input_device_is_libinput(device) ||
				!(device_handle = wlr_libinput_get_device_handle(device)))
			return;
		tablet = wlr_tablet_create(tablet_mgr, seat, device);
		wl_signal_add(&tablet->wlr_device->events.destroy, &tablet_device_destroy);
		if (libinput_device_config_send_events_get_modes(device_handle)) {
			libinput_device_config_send_events_set_mode(device_handle, send_events_mode);
			wlr_cursor_attach_input_device(cursor, device);
		}
	} else if (device == tablet->wlr_device) {
		wlr_log(WLR_ERROR, "createtablet: duplicate device");
	} else {
		wlr_log(WLR_ERROR, "createtablet: already have one tablet");
	}
}

void
destroytablet(struct wl_listener *listener, void *data)
{
	wl_list_remove(&tablet_device_destroy.link);
	wlr_cursor_detach_input_device(cursor, tablet->wlr_device);
	tablet = NULL;
}

void
destroytabletpad(struct wl_listener *listener, void *data)
{
	wl_list_remove(&tablet_pad_button.link);
	wl_list_remove(&tablet_pad_destroy.link);
	tablet_pad = NULL;
}

void
destroytabletsurfacenotify(struct wl_listener *listener, void *data)
{
	if (tablet_curr_surface)
		wl_list_remove(&destroy_tablet_surface_listener.link);
	tablet_curr_surface = NULL;
}

void
destroytablettool(struct wl_listener *listener, void *data)
{
	destroytabletsurfacenotify(NULL, NULL);
	tablet_tool = NULL;
}

void
tabletapplymap(double x, double y, struct wlr_input_device *dev)
{
	Client *p;
	struct wlr_box geom = {0};
	if (tabletmaptosurface && tablet_curr_surface) {
		toplevel_from_wlr_surface(tablet_curr_surface, &p, NULL);
		if (p) {
			for (; client_get_parent(p); p = client_get_parent(p));
			geom.x = p->geom.x + p->bw;
			geom.y = p->geom.y + p->bw;
			geom.width = p->geom.width - 2 * p->bw;
			geom.height = p->geom.height - 2 * p->bw;
			wlr_cursor_map_input_to_region(cursor, dev, &geom);
		}
	}
	wlr_cursor_map_input_to_output(cursor, dev, selmon->wlr_output);
}

void
tabletpadbutton(struct wl_listener *listener, void *data)
{
	struct wlr_tablet_pad_button_event *event = data;
	const TabletPadButton *pb;

	for (pb = tabletpadbuttons; pb < END(tabletpadbuttons); pb++) {
		if (event->button == pb->button
				&& event->state == pb->state
				&& pb->func) {
			pb->func(&pb->arg);
		}
	}

	if (tablet_pad)
		wlr_tablet_v2_tablet_pad_notify_button(tablet_pad,
			event->button, event->time_msec,
			(enum zwp_tablet_pad_v2_button_state)event->state);
}

void
tablettoolmotion(struct wlr_tablet_v2_tablet_tool *tool, bool change_x, bool change_y,
		double x, double y, double dx, double dy)
{
	struct wlr_surface *surface = NULL;
	double sx, sy;

	if (!change_x && !change_y)
		return;

	tabletapplymap(x, y, tablet->wlr_device);

	x = (MAX(tablet_area[0], MIN(tablet_area[0] + tablet_area[2], x)) - tablet_area[0]) / tablet_area[2];
	y = (MAX(tablet_area[1], MIN(tablet_area[1] + tablet_area[3], y)) - tablet_area[1]) / tablet_area[3];

	switch (tablet_tool->wlr_tool->type) {
	case WLR_TABLET_TOOL_TYPE_LENS:
	case WLR_TABLET_TOOL_TYPE_MOUSE:
		wlr_cursor_move(cursor, tablet->wlr_device, dx, dy);
		break;
	default:
		wlr_cursor_warp_absolute(cursor, tablet->wlr_device, change_x ? x : NAN, change_y ? y : NAN);
		break;
	}

	motionnotify(0, NULL, 0, 0, 0, 0);

	xytonode(cursor->x, cursor->y, &surface, NULL, NULL, &sx, &sy);
	if (surface && !wlr_surface_accepts_tablet_v2(surface, tablet))
		surface = NULL;

	if (surface != tablet_curr_surface) {
		if (tablet_curr_surface) {
			if (tablet_tool)
				wlr_tablet_v2_tablet_tool_notify_proximity_out(tablet_tool);
			if (tablet_pad)
				wlr_tablet_v2_tablet_pad_notify_leave(tablet_pad, tablet_curr_surface);
			wl_list_remove(&destroy_tablet_surface_listener.link);
		}
		if (surface) {
			if (tablet_pad)
				wlr_tablet_v2_tablet_pad_notify_enter(tablet_pad, tablet, surface);
			if (tablet_tool)
				wlr_tablet_v2_tablet_tool_notify_proximity_in(tablet_tool, tablet, surface);
			wl_signal_add(&surface->events.destroy, &destroy_tablet_surface_listener);
		}
		tablet_curr_surface = surface;
	}

	if (surface)
		wlr_tablet_v2_tablet_tool_notify_motion(tablet_tool, sx, sy);
}

void
tablettoolproximity(struct wl_listener *listener, void *data)
{
	struct wlr_tablet_tool_proximity_event *event = data;
	struct wlr_tablet_tool *tool = event->tool;

	if (!tablet_tool) {
		tablet_tool = wlr_tablet_tool_create(tablet_mgr, seat, tool);
		wl_signal_add(&tablet_tool->wlr_tool->events.destroy, &tablet_tool_destroy);
		wl_signal_add(&tablet_tool->events.set_cursor, &request_cursor);
	}

	switch (event->state) {
	case WLR_TABLET_TOOL_PROXIMITY_OUT:
		wlr_tablet_v2_tablet_tool_notify_proximity_out(tablet_tool);
		destroytabletsurfacenotify(NULL, NULL);
		break;
	case WLR_TABLET_TOOL_PROXIMITY_IN:
		tablettoolmotion(tablet_tool, true, true, event->x, event->y, 0, 0);
		break;
	}
}

double tilt_x = 0;
double tilt_y = 0;

void
tablettoolaxis(struct wl_listener *listener, void *data)
{
	struct wlr_tablet_tool_axis_event *event = data;

	tablettoolmotion(tablet_tool,
		event->updated_axes & WLR_TABLET_TOOL_AXIS_X,
		event->updated_axes & WLR_TABLET_TOOL_AXIS_Y,
		event->x, event->y, event->dx, event->dy);

	if (event->updated_axes & WLR_TABLET_TOOL_AXIS_PRESSURE)
		wlr_tablet_v2_tablet_tool_notify_pressure(tablet_tool, event->pressure);
	if (event->updated_axes & WLR_TABLET_TOOL_AXIS_DISTANCE)
		wlr_tablet_v2_tablet_tool_notify_distance(tablet_tool, event->distance);
	if (event->updated_axes & WLR_TABLET_TOOL_AXIS_TILT_X)
		tilt_x = event->tilt_x;
	if (event->updated_axes & WLR_TABLET_TOOL_AXIS_TILT_Y)
		tilt_y = event->tilt_y;
	if (event->updated_axes & (WLR_TABLET_TOOL_AXIS_TILT_X | WLR_TABLET_TOOL_AXIS_TILT_Y))
		wlr_tablet_v2_tablet_tool_notify_tilt(tablet_tool, tilt_x, tilt_y);
	if (event->updated_axes & WLR_TABLET_TOOL_AXIS_ROTATION)
		wlr_tablet_v2_tablet_tool_notify_rotation(tablet_tool, event->rotation);
	if (event->updated_axes & WLR_TABLET_TOOL_AXIS_SLIDER)
		wlr_tablet_v2_tablet_tool_notify_slider(tablet_tool, event->slider);
	if (event->updated_axes & WLR_TABLET_TOOL_AXIS_WHEEL)
		wlr_tablet_v2_tablet_tool_notify_wheel(tablet_tool, event->wheel_delta, 0);
}

void
tablettoolbutton(struct wl_listener *listener, void *data)
{
	struct wlr_tablet_tool_button_event *event = data;
	const TabletButton *tb;

	for (tb = tabletbuttons; tb < END(tabletbuttons); tb++) {
		if (event->button == tb->button
				&& event->state == tb->state
				&& tb->func) {
			tb->func(&tb->arg);
		}
	}

	wlr_tablet_v2_tablet_tool_notify_button(tablet_tool, event->button,
		(enum zwp_tablet_pad_v2_button_state)event->state);
}

void
tablettooltip(struct wl_listener *listener, void *data)
{
	struct wlr_tablet_tool_tip_event *event = data;

	if (!tablet_curr_surface) {
		struct wlr_pointer_button_event fakeptrbtnevent = {
			.button = BTN_LEFT,
			.state = event->state == WLR_TABLET_TOOL_TIP_UP ?
				WL_POINTER_BUTTON_STATE_RELEASED : WL_POINTER_BUTTON_STATE_PRESSED,
			.time_msec = event->time_msec,
		};
		buttonpress(NULL, (void *)&fakeptrbtnevent);
	}

	if (event->state == WLR_TABLET_TOOL_TIP_UP) {
		wlr_tablet_v2_tablet_tool_notify_up(tablet_tool);
		return;
	}

	wlr_tablet_v2_tablet_tool_notify_down(tablet_tool);
	wlr_tablet_tool_v2_start_implicit_grab(tablet_tool);
}

int
main(int argc, char *argv[])
{
	char *startup_cmd = NULL;
	int c;

	while ((c = getopt(argc, argv, "s:hdv")) != -1) {
		if (c == 's')
			startup_cmd = optarg;
		else if (c == 'd')
			log_level = WLR_DEBUG;
		else if (c == 'v')
			die("lilith " VERSION);
		else
			goto usage;
	}
	if (optind < argc)
		goto usage;

	if (!getenv("XDG_RUNTIME_DIR"))
		die("XDG_RUNTIME_DIR must be set");
	setup();
	run(startup_cmd);
	cleanup();
	return EXIT_SUCCESS;

usage:
	die("Usage: %s [-v] [-d] [-s startup command]", argv[0]);
}
