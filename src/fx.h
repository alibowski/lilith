/*
 * Compositor effects through scenefx: rounded window corners, window shadows
 * and frosted-glass backdrop blur behind translucent windows and selected
 * layer-shell surfaces (panels, bars).
 *
 * Blur uses scenefx's "optimized" mode by default: the wallpaper is blurred
 * once per monitor into a cached texture, and every translucent surface
 * samples that texture instead of re-blurring what lies behind it. The cache
 * is only redrawn when the wallpaper moves (zoom, canvas pan, crossfade,
 * live colours), and the blur node is switched off while nothing on the
 * monitor wants blur.
 *
 * All settings are optional; the defaults keep the old (flat) look.
 */

#include <wlr/interfaces/wlr_buffer.h>

#ifndef windowradius
#define windowradius 0  /* corner radius of windows in px (0 = square) */
#endif
#ifndef windowshadow
#define windowshadow 0  /* 1 = drop shadow under floating windows */
#endif
#ifndef windowshadow_blur
#define windowshadow_blur 20  /* shadow softness (gaussian sigma) in px */
#endif
#ifndef windowshadow_color
#define windowshadow_color 0x00000060  /* 0xRRGGBBAA */
#endif
#ifndef windowshadow_offset_x
#define windowshadow_offset_x 0
#endif
#ifndef windowshadow_offset_y
#define windowshadow_offset_y 6
#endif
#ifndef windowrim
#define windowrim 0.0
#endif
#ifndef windowrim_reach
#define windowrim_reach 0.6
#endif
#ifndef windowrim_back
#define windowrim_back 0.5
#endif
#ifndef blur_enable
#define blur_enable 0  /* 1 = frosted glass behind translucent windows and blur_layer_namespaces */
#endif
#ifndef blur_windows
#define blur_windows 1  /* blur behind translucent windows (needs blur_enable) */
#endif
#ifndef blur_passes
#define blur_passes 3  /* dual-kawase passes; strength grows ~2^passes */
#endif
#ifndef blur_radius
#define blur_radius 5  /* sample offset per pass */
#endif
/* Post-blur grading: out = contrast * (in - 0.5) + 0.5 + (brightness - 1),
 * then saturation, then +-noise/2 of dither. Neutral by default: a
 * brightness below 1 shifts every channel down, which clips the darks of a
 * dark wallpaper to black (hard-edged blotches) instead of dimming it. */
#ifndef blur_noise
#define blur_noise 0.02  /* dither amplitude; hides 8-bit banding in smooth gradients */
#endif
#ifndef blur_brightness
#define blur_brightness 1.0
#endif
#ifndef blur_contrast
#define blur_contrast 1.0  /* < 1 pulls towards mid-grey: lifts darks, softens lights */
#endif
#ifndef blur_saturation
#define blur_saturation 1.0
#endif
#ifndef blur_optimized
#define blur_optimized 1  /* 1 = blur only the wallpaper, once (cheap); 0 = blur whatever is behind (windows too) every frame */
#endif
#ifndef blur_layer_namespaces
#define blur_layer_namespaces { NULL }  /* layer-shell namespaces to blur; "prefix*" matches a prefix */
#endif

static const char *const fx_blur_namespaces[] = blur_layer_namespaces;
static struct wlr_scene_tree *fx_blur_layer;

typedef struct {
	struct wlr_buffer base;
	uint32_t px[256];
} FxRimRamp;

static FxRimRamp *fx_rim_ramp;

static bool
fx_rim_begin(struct wlr_buffer *buffer, uint32_t flags, void **data,
		uint32_t *format, size_t *stride)
{
	FxRimRamp *r = wl_container_of(buffer, r, base);

	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;
	*data = r->px;
	*format = DRM_FORMAT_ARGB8888;
	*stride = sizeof(r->px);
	return true;
}

static void
fx_rim_end(struct wlr_buffer *buffer)
{
}

static void
fx_rim_destroy(struct wlr_buffer *buffer)
{
	FxRimRamp *r = wl_container_of(buffer, r, base);

	free(r);
}

static const struct wlr_buffer_impl fx_rim_impl = {
	.destroy = fx_rim_destroy,
	.begin_data_ptr_access = fx_rim_begin,
	.end_data_ptr_access = fx_rim_end,
};

static void
fx_rim_init(void)
{
	int i;

	if (windowrim <= 0)
		return;
	fx_rim_ramp = ecalloc(1, sizeof(*fx_rim_ramp));
	for (i = 0; i < 256; i++) {
		double fade = 1.0 - i / 255.0;
		uint32_t a = (uint32_t)lround(255.0 * MIN(1.0, windowrim) * fade * fade);
		fx_rim_ramp->px[i] = a << 24 | a << 16 | a << 8 | a;
	}
	wlr_buffer_init(&fx_rim_ramp->base, &fx_rim_impl, 256, 1);
}

static bool
fx_rim_no_input(struct wlr_scene_buffer *buf, double *sx, double *sy)
{
	return false;
}

static void
fx_client_rim(Client *c, int gw, int gh, int ob, int ringradius, int on)
{
	static const enum wl_output_transform turn[4] = {
		WL_OUTPUT_TRANSFORM_NORMAL, WL_OUTPUT_TRANSFORM_FLIPPED_90,
		WL_OUTPUT_TRANSFORM_FLIPPED, WL_OUTPUT_TRANSFORM_270,
	};
	int i, inset = ringradius / 2;
	int len[4], x[4], y[4], w[4], h[4];

	if (!fx_rim_ramp)
		return;
	if (!on || ob <= 0) {
		for (i = 0; i < 4; i++)
			if (c->rim[i])
				wlr_scene_node_set_enabled(&c->rim[i]->node, 0);
		return;
	}
	len[0] = len[2] = MAX(1, (int)lround((gw - 2 * inset) * windowrim_reach));
	len[1] = len[3] = MAX(1, (int)lround((gh - 2 * inset) * windowrim_reach));
	x[0] = inset; y[0] = 0; w[0] = len[0]; h[0] = ob;
	x[1] = 0; y[1] = inset; w[1] = ob; h[1] = len[1];
	x[2] = gw - inset - len[2]; y[2] = gh - ob; w[2] = len[2]; h[2] = ob;
	x[3] = gw - ob; y[3] = gh - inset - len[3]; w[3] = ob; h[3] = len[3];
	for (i = 0; i < 4; i++) {
		if (!c->rim[i]) {
			c->rim[i] = wlr_scene_buffer_create(c->scene, &fx_rim_ramp->base);
			if (!c->rim[i])
				return;
			c->rim[i]->node.data = c;
			c->rim[i]->point_accepts_input = fx_rim_no_input;
			wlr_scene_buffer_set_transform(c->rim[i], turn[i]);
			wlr_scene_buffer_set_opacity(c->rim[i], i < 2 ? 1.0f : (float)windowrim_back);
			wlr_scene_node_place_below(&c->rim[i]->node, &c->scene_surface->node);
		}
		wlr_scene_buffer_set_dest_size(c->rim[i], w[i], h[i]);
		wlr_scene_node_set_position(&c->rim[i]->node, x[i], y[i]);
		wlr_scene_node_set_enabled(&c->rim[i]->node, 1);
	}
}

static void
fx_init(void)
{
	fx_rim_init();
	wlr_scene_set_blur_data(scene, blur_passes, blur_radius, (float)blur_noise,
			(float)blur_brightness, (float)blur_contrast, (float)blur_saturation);
}

static int
fx_namespace_blurred(const char *ns)
{
	const char *const *p;
	size_t n;

	if (!blur_enable || !ns)
		return 0;
	for (p = fx_blur_namespaces; *p; p++) {
		n = strlen(*p);
		if (n && (*p)[n - 1] == '*' ? !strncmp(ns, *p, n - 1) : !strcmp(ns, *p))
			return 1;
	}
	return 0;
}

/* --- optimized (cached) wallpaper blur, one node per monitor --- */

static void
fx_mon_create(Monitor *m)
{
	if (!blur_enable || !blur_optimized)
		return;
	m->blur_node = wlr_scene_optimized_blur_create(fx_blur_layer, 0, 0);
	if (m->blur_node)
		wlr_scene_node_set_enabled(&m->blur_node->node, 0);
	m->blur_stale = 1;
}

static void
fx_mon_destroy(Monitor *m)
{
	if (m->blur_node)
		wlr_scene_node_destroy(&m->blur_node->node);
	m->blur_node = NULL;
}

/* The wallpaper under m changed or moved: the cached blur is out of date. */
static void
fx_wallpaper_changed(Monitor *m)
{
	struct wlr_scene_optimized_blur *b = m->blur_node;

	if (!b)
		return;
	if (b->node.x != m->m.x || b->node.y != m->m.y)
		wlr_scene_node_set_position(&b->node, m->m.x, m->m.y);
	if (b->width != m->m.width || b->height != m->m.height) {
		/* set_size marks it dirty itself (when enabled) */
		wlr_scene_optimized_blur_set_size(b, m->m.width, m->m.height);
	} else if (b->node.enabled) {
		wlr_scene_optimized_blur_mark_dirty(b);
	}
	if (!b->node.enabled)
		m->blur_stale = 1;
}

typedef struct {
	struct wlr_box box;
	int found;
} FxProbe;

static void
fx_probe_buffer(struct wlr_scene_buffer *buf, int sx, int sy, void *data)
{
	FxProbe *p = data;
	struct wlr_box b = { sx, sy, 0, 0 };

	if (p->found || !buf->backdrop_blur || !buf->backdrop_blur_optimized
			|| !buf->buffer)
		return;
	b.width = buf->dst_width > 0 ? buf->dst_width : buf->buffer->width;
	b.height = buf->dst_height > 0 ? buf->dst_height : buf->buffer->height;
	if (wlr_box_intersection(&b, &b, &p->box))
		p->found = 1;
}

/* Per frame, before rendering m: keep the blur cache only while something
 * translucent that wants it is visible on m. */
static void
fx_frame(Monitor *m)
{
	struct wlr_scene_optimized_blur *b = m->blur_node;
	FxProbe p = { m->m, 0 };
	int i;

	if (!b)
		return;
	for (i = 0; i < NUM_LAYERS && !p.found; i++)
		wlr_scene_node_for_each_buffer(&layers[i]->node, fx_probe_buffer, &p);
	if (p.found == b->node.enabled)
		return;
	wlr_scene_node_set_enabled(&b->node, p.found);
	if (p.found && m->blur_stale) {
		m->blur_stale = 0;
		if (b->width != m->m.width || b->height != m->m.height)
			wlr_scene_optimized_blur_set_size(b, m->m.width, m->m.height);
		else
			wlr_scene_optimized_blur_mark_dirty(b);
	}
}

/* --- per-surface settings --- */

/* Whether any part of buf may show what is behind it. */
static int
fx_buffer_translucent(struct wlr_scene_buffer *buf)
{
	pixman_box32_t *e;
	int w, h;

	if (!buf->buffer)
		return 0;
	if (buf->opacity < 1.0f)
		return 1;
	if (buf->WLR_PRIVATE.buffer_is_opaque)
		return 0;
	w = buf->buffer->width;
	h = buf->buffer->height;
	if (pixman_region32_n_rects(&buf->opaque_region) != 1)
		return 1;
	e = pixman_region32_extents(&buf->opaque_region);
	return !(e->x1 <= 0 && e->y1 <= 0 && e->x2 >= w && e->y2 >= h);
}

static void
fx_buffer_set_blur(struct wlr_scene_buffer *buf, int on, int ignore_transparent)
{
	on = on && fx_buffer_translucent(buf);
	wlr_scene_buffer_set_backdrop_blur(buf, on);
	if (on) {
		wlr_scene_buffer_set_backdrop_blur_optimized(buf, blur_optimized);
		wlr_scene_buffer_set_backdrop_blur_ignore_transparent(buf, ignore_transparent);
	}
}

static void
fx_layer_buffer(struct wlr_scene_buffer *buf, int sx, int sy, void *data)
{
	LayerSurface *l = data;
	/* panels draw their own shapes on a transparent canvas: only frost
	 * the pixels they actually paint */
	fx_buffer_set_blur(buf, l->fxblur, 1);
}

/* On every commit of a layer surface: its opaque region may have changed. */
static void
fx_layer_commit(LayerSurface *l)
{
	if (!l->fxblur)
		return;
	wlr_scene_node_for_each_buffer(&l->scene->node, fx_layer_buffer, l);
}

typedef struct {
	Client *c;
	int radius;
} FxClientData;

static void
fx_client_buffer(struct wlr_scene_buffer *buf, int sx, int sy, void *data)
{
	FxClientData *d = data;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(buf);

	/* only the window's main surface: subsurfaces and popups keep
	 * their own shape */
	if (!ss || ss->surface != client_surface(d->c))
		return;
	wlr_scene_buffer_set_corner_radius(buf, d->radius,
			d->radius ? CORNER_LOCATION_ALL : CORNER_LOCATION_NONE);
	fx_buffer_set_blur(buf, blur_enable && blur_windows && !d->c->isfullscreen, 0);
}

static void
fx_rect_round(struct wlr_scene_rect *r, int radius, int cx, int cy, int cw,
		int ch, int cradius)
{
	struct clipped_region clip = {
		.area = { cx, cy, MAX(0, cw), MAX(0, ch) },
		.corner_radius = cradius,
		.corners = cradius ? CORNER_LOCATION_ALL : CORNER_LOCATION_NONE,
	};
	wlr_scene_rect_set_corner_radius(r, radius,
			radius ? CORNER_LOCATION_ALL : CORNER_LOCATION_NONE);
	wlr_scene_rect_set_clipped_region(r, clip);
}

/*
 * Lay out the window decorations of c for its on-screen box (gw x gh, layout
 * px, borders included) at zoom s. ob/ib are the scaled outer and inner border
 * widths. Called after zoom_update_scene_client() placed the square borders.
 */
static void
fx_client_update(Client *c, int gw, int gh, int ob, int ib, double s)
{
	FxClientData d = { c, 0 };
	int i, bw = ob + ib, square = c->isfullscreen;

	if (!c->outer_border[0])
		return;

	if (windowradius > 0 && !square)
		d.radius = MAX(1, (int)lround(windowradius * s));

	if (d.radius) {
		/* one rounded ring per border instead of four strips; the
		 * clipped region punches out the inside */
		wlr_scene_rect_set_size(c->outer_border[0], gw, gh);
		wlr_scene_node_set_position(&c->outer_border[0]->node, 0, 0);
		fx_rect_round(c->outer_border[0], d.radius + bw,
				ob, ob, gw - 2 * ob, gh - 2 * ob, d.radius + ib);
		wlr_scene_rect_set_size(c->inner_border[0],
				MAX(0, gw - 2 * ob), MAX(0, gh - 2 * ob));
		wlr_scene_node_set_position(&c->inner_border[0]->node, ob, ob);
		fx_rect_round(c->inner_border[0], d.radius + ib,
				ib, ib, gw - 2 * bw, gh - 2 * bw, d.radius);
		wlr_scene_node_set_enabled(&c->outer_border[0]->node, ob > 0);
		wlr_scene_node_set_enabled(&c->inner_border[0]->node, ib > 0);
		for (i = 1; i < 4; i++) {
			wlr_scene_node_set_enabled(&c->outer_border[i]->node, 0);
			wlr_scene_node_set_enabled(&c->inner_border[i]->node, 0);
		}
	} else if (c->outer_border[0]->corner_radius
			|| !c->outer_border[1]->node.enabled) {
		/* back to square strips (e.g. fullscreen) */
		fx_rect_round(c->outer_border[0], 0, 0, 0, 0, 0, 0);
		fx_rect_round(c->inner_border[0], 0, 0, 0, 0, 0, 0);
		for (i = 0; i < 4; i++) {
			wlr_scene_node_set_enabled(&c->outer_border[i]->node, 1);
			wlr_scene_node_set_enabled(&c->inner_border[i]->node, 1);
		}
	}

	fx_client_rim(c, gw, gh, ob, d.radius ? d.radius + bw : 0, !square);

	if (windowshadow && !square) {
		float sigma = (float)(windowshadow_blur * s);
		int pad = (int)ceilf(sigma);
		int ox = (int)lround(windowshadow_offset_x * s);
		int oy = (int)lround(windowshadow_offset_y * s);
		uint32_t hex = windowshadow_color;
		float a = (float)(hex & 0xff) / 255.0f;
		float col[4] = {
			(float)((hex >> 24) & 0xff) / 255.0f * a,
			(float)((hex >> 16) & 0xff) / 255.0f * a,
			(float)((hex >> 8) & 0xff) / 255.0f * a,
			a,
		};
		struct clipped_region clip = {
			/* don't paint the shadow under the (translucent) window */
			.area = { pad - ox, pad - oy, gw, gh },
			.corner_radius = d.radius ? d.radius + bw : 0,
			.corners = d.radius ? CORNER_LOCATION_ALL : CORNER_LOCATION_NONE,
		};
		if (!c->shadow) {
			c->shadow = wlr_scene_shadow_create(c->scene, 0, 0, 0, sigma, col);
			if (!c->shadow)
				goto buffers;
			c->shadow->node.data = c;
			wlr_scene_node_lower_to_bottom(&c->shadow->node);
		}
		wlr_scene_shadow_set_size(c->shadow, gw + 2 * pad, gh + 2 * pad);
		wlr_scene_shadow_set_blur_sigma(c->shadow, sigma);
		wlr_scene_shadow_set_corner_radius(c->shadow, clip.corner_radius);
		wlr_scene_shadow_set_color(c->shadow, col);
		wlr_scene_shadow_set_clipped_region(c->shadow, clip);
		wlr_scene_node_set_position(&c->shadow->node, ox - pad, oy - pad);
		wlr_scene_node_set_enabled(&c->shadow->node, 1);
	} else if (c->shadow) {
		wlr_scene_node_set_enabled(&c->shadow->node, 0);
	}

buffers:
	wlr_scene_node_for_each_buffer(&c->scene_surface->node, fx_client_buffer, &d);
}
