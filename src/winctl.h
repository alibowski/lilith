/*
 * Window controls and minimise.
 *
 * Window controls: a small pill with three round buttons (minimise,
 * maximise, close) at the top-right corner of a window. It is hidden until
 * the pointer comes near the window's top edge, then fades in; it moves and
 * scales with the window (canvas pan, zoom, animations) and is never shown
 * on fullscreen windows. Only windows lilith decorates get one (server-side
 * decorations, X11): client-decorated windows already draw their own
 * buttons. Left click: minimise / maximise into the free space (as
 * togglefillmax) / close; Shift+click or right click on the middle button
 * toggles fullscreen.
 *
 * The pill is one small buffer per look (hovered button x maximised), drawn
 * once in software and shared by every window: scene buffers only point at
 * it. They are redrawn when the live palette changes.
 *
 * Minimise: a minimised window is hidden, unfocusable and left out of focus
 * glides, fill-maximise and overview (VISIBLEON is false for it), but keeps
 * moving with the canvas so it comes back where it was. It shrinks and
 * fades into the top centre of its monitor, and grows back out of it when
 * restored.
 */

enum { WinctlMin, WinctlMax, WinctlClose, WinctlNum };
enum { WinctlNone = -1, WinctlPill = -2 };

/* pill layout at zoom 1, in px */
#define WINCTL_D      14  /* button diameter */
#define WINCTL_GAP     6  /* between buttons */
#define WINCTL_PAD     5  /* pill edge to first/last button */
#define WINCTL_MARGIN  8  /* window edge to pill */
#define WINCTL_H      (WINCTL_D + 2 * WINCTL_PAD)
#define WINCTL_W      (WINCTL_NUM_W)
#define WINCTL_NUM_W  (2 * WINCTL_PAD + WinctlNum * WINCTL_D + (WinctlNum - 1) * WINCTL_GAP)

static struct wlr_buffer *winctl_bufs[2][WinctlNum + 1]; /* [maximised][hovered + 1] */
static Client *winctl_hover;   /* window whose pill is (fading) in */
static int winctl_fades;       /* pills currently fading */
static int winctl_grab;        /* a press on a pill: swallow its release */
static uint64_t winctl_minseq;

static void winctl_minimize(Client *c);
static void winctl_restore(Client *c);

/* --- drawing --------------------------------------------------------- */

static float
winctl_cov(float d)
{
	/* signed distance (px, negative inside) to pixel coverage */
	return d <= -0.5f ? 1.0f : d >= 0.5f ? 0.0f : 0.5f - d;
}

static float
winctl_seg(float px, float py, float ax, float ay, float bx, float by)
{
	float vx = bx - ax, vy = by - ay, wx = px - ax, wy = py - ay;
	float t = (wx * vx + wy * vy) / (vx * vx + vy * vy);

	t = t < 0.0f ? 0.0f : t > 1.0f ? 1.0f : t;
	wx -= vx * t;
	wy -= vy * t;
	return sqrtf(wx * wx + wy * wy);
}

/* signed distance to a box of half size (hx, hy) with corner radius r */
static float
winctl_rbox(float px, float py, float hx, float hy, float r)
{
	float qx = fabsf(px) - hx + r, qy = fabsf(py) - hy + r;
	float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;

	return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - r;
}

/* premultiplied "over" of colour col (straight alpha a) at coverage cov */
static void
winctl_over(float dst[4], const float col[4], float a, float cov)
{
	float k = a * cov;
	int i;

	for (i = 0; i < 3; i++)
		dst[i] = col[i] * k + dst[i] * (1.0f - k);
	dst[3] = k + dst[3] * (1.0f - k);
}

static float
winctl_glyph(int b, int maxed, float x, float y)
{
	const float t = 0.75f; /* half stroke */
	float h;

	switch (b) {
	case WinctlMin:
		return winctl_seg(x, y, -3.5f, 0.0f, 3.5f, 0.0f) - t;
	case WinctlMax:
		/* a square; a smaller one while maximised (click to restore) */
		h = maxed ? 2.3f : 3.3f;
		return fabsf(winctl_rbox(x, y, h, h, 0.8f)) - 0.6f;
	default:
		return fminf(winctl_seg(x, y, -3.0f, -3.0f, 3.0f, 3.0f),
				winctl_seg(x, y, -3.0f, 3.0f, 3.0f, -3.0f)) - t;
	}
}

static struct wlr_buffer *
winctl_draw(int maxed, int hot)
{
	BarBuffer *bb = bar_newbuf(WINCTL_W, WINCTL_H, 0);
	const float *bg = wincontrols_bg, *fg = wincontrols_fg, *cl = wincontrols_close;
	float pill[3], px[4], d;
	uint32_t *data;
	int stride, x, y, b, i;

	if (!bb)
		return NULL;
	data = pixman_image_get_data(bb->image);
	stride = pixman_image_get_stride(bb->image) / 4;
	for (i = 0; i < 3; i++)
		pill[i] = bg[i] + (fg[i] - bg[i]) * 0.07f;

	for (y = 0; y < WINCTL_H; y++) {
		for (x = 0; x < WINCTL_W; x++) {
			float fx = x + 0.5f, fy = y + 0.5f;

			memset(px, 0, sizeof(px));
			/* the pill, with a faint light rim */
			d = winctl_rbox(fx - WINCTL_W / 2.0f, fy - WINCTL_H / 2.0f,
					WINCTL_W / 2.0f, WINCTL_H / 2.0f, WINCTL_H / 2.0f);
			winctl_over(px, pill, 0.9f, winctl_cov(d));
			winctl_over(px, fg, 0.14f, winctl_cov(d) - winctl_cov(d + 1.0f));

			for (b = 0; b < WinctlNum; b++) {
				float cx = WINCTL_PAD + WINCTL_D / 2.0f + b * (WINCTL_D + WINCTL_GAP);
				float bx = fx - cx, by = fy - WINCTL_H / 2.0f;
				float c = winctl_cov(sqrtf(bx * bx + by * by) - WINCTL_D / 2.0f);
				float g;

				if (c <= 0.0f)
					continue;
				g = winctl_cov(winctl_glyph(b, maxed, bx, by)) * c;
				if (b == WinctlClose) {
					/* the cross only shows clearly on hover */
					winctl_over(px, cl, hot == b ? 1.0f : 0.8f, c);
					if (hot == b)
						winctl_over(px, fg, 0.3f, c);
					winctl_over(px, bg, hot == b ? 1.0f : 0.45f, g);
				} else if (hot == b) {
					winctl_over(px, fg, 0.9f, c);
					winctl_over(px, bg, 1.0f, g);
				} else {
					winctl_over(px, fg, 0.16f, c);
					winctl_over(px, fg, 0.9f, g);
				}
			}
			data[y * stride + x] =
				(uint32_t)lroundf(px[3] * 255.0f) << 24
				| (uint32_t)lroundf(px[0] * 255.0f) << 16
				| (uint32_t)lroundf(px[1] * 255.0f) << 8
				| (uint32_t)lroundf(px[2] * 255.0f);
		}
	}
	return &bb->base;
}

static struct wlr_buffer *
winctl_buf(int maxed, int hot)
{
	struct wlr_buffer **b = &winctl_bufs[!!maxed][hot + 1];

	if (!*b)
		*b = winctl_draw(!!maxed, hot);
	return *b;
}

/* --- placement and hover --------------------------------------------- */

static bool
winctl_no_input(struct wlr_scene_buffer *buf, double *sx, double *sy)
{
	(void)buf; (void)sx; (void)sy;
	return false;
}

static int
winctl_eligible(Client *c)
{
	if (!wincontrols || locked || !c || !c->mon || !c->scene || c->isfullscreen
			|| c->minimized || c->opening || client_is_unmanaged(c)
			|| !client_surface(c)->mapped || !c->scene->node.enabled
			|| c->vis.width <= 0)
		return 0;
#ifdef XWAYLAND
	if (client_is_x11(c))
		return 1;
#endif
	return c->decoration && c->decoration->current.mode
			== WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
}

/* The pill's box in layout coordinates; 0 if the window is too small. */
static int
winctl_box(Client *c, struct wlr_box *b)
{
	double s = c->mon ? c->mon->zoom_scale : 1.0;
	int margin;

	s = MAX(s, 0.6);
	b->width = (int)lround(WINCTL_W * s);
	b->height = (int)lround(WINCTL_H * s);
	margin = (int)lround(WINCTL_MARGIN * s) + c->ga_bwp;
	b->x = c->vis.x + c->vis.width - margin - b->width;
	b->y = c->vis.y + margin;
	return c->vis.width >= b->width + 2 * margin
			&& c->vis.height >= b->height + 2 * margin;
}

/* Which part of c's pill is at (x, y): a button, WinctlPill or WinctlNone. */
static int
winctl_hit(Client *c, double x, double y)
{
	struct wlr_box b;
	double u, k;
	int i;

	if (!c || !c->ctl || !c->ctl_on || c->isfullscreen || !winctl_box(c, &b)
			|| x < b.x || y < b.y || x >= b.x + b.width || y >= b.y + b.height)
		return WinctlNone;
	k = (double)WINCTL_W / b.width;
	u = (x - b.x) * k - (WINCTL_PAD - WINCTL_GAP / 2.0);
	i = (int)floor(u / (WINCTL_D + WINCTL_GAP));
	return i >= 0 && i < WinctlNum ? i : WinctlPill;
}

static void
winctl_look(Client *c, int hot)
{
	int v = (fillmax_active(c) ? 1 : 0) * 8 + hot + 1;

	if (c->ctl && v != c->ctl_variant) {
		c->ctl_variant = v;
		wlr_scene_buffer_set_buffer(c->ctl, winctl_buf(v >= 8, hot));
	}
}

/* Position c's pill for its current on-screen box (zoom_update_scene_client). */
static void
winctl_place(Client *c)
{
	struct wlr_box b;
	int ok;

	if (!c->ctl)
		return;
	ok = !c->isfullscreen && winctl_box(c, &b);
	if (!ok && c->isfullscreen) {
		c->ctl_on = 0;
		c->ctl_a = 0.0;
		if (winctl_hover == c)
			winctl_hover = NULL;
	}
	wlr_scene_node_set_enabled(&c->ctl->node, ok && c->ctl_a > 0.0);
	if (!ok)
		return;
	wlr_scene_node_set_position(&c->ctl->node, b.x - c->vis.x, b.y - c->vis.y);
	wlr_scene_buffer_set_dest_size(c->ctl, b.width, b.height);
	wlr_scene_node_raise_to_top(&c->ctl->node);
}

static void
winctl_fade(Client *c, int on)
{
	if (on && !c->ctl) {
		c->ctl = wlr_scene_buffer_create(c->scene, winctl_buf(0, WinctlNone));
		if (!c->ctl)
			return;
		c->ctl->point_accepts_input = winctl_no_input;
		c->ctl_variant = 0;
		wlr_scene_buffer_set_opacity(c->ctl, 0.0f);
		wlr_scene_node_set_enabled(&c->ctl->node, 0);
		winctl_place(c);
	}
	if (!c->ctl || c->ctl_on == on)
		return;
	c->ctl_on = on;
	c->ctl_a0 = c->ctl_a;
	c->ctl_ms = lilith_monotonic_ms();
	if (!c->ctl_fading) {
		c->ctl_fading = 1;
		winctl_fades++;
	}
	if (c->mon)
		wlr_output_schedule_frame(c->mon->wlr_output);
}

/* Hide c's pill at once (minimise, unmap). */
static void
winctl_hide(Client *c)
{
	if (winctl_hover == c)
		winctl_hover = NULL;
	if (c->ctl_fading) {
		c->ctl_fading = 0;
		winctl_fades--;
	}
	c->ctl_on = 0;
	c->ctl_a = 0.0;
	if (c->ctl) {
		wlr_scene_buffer_set_opacity(c->ctl, 0.0f);
		wlr_scene_node_set_enabled(&c->ctl->node, 0);
	}
}

static void
winctl_step(Monitor *m)
{
	Client *c;
	uint64_t now;
	int busy = 0;

	if (!winctl_fades)
		return;
	now = lilith_monotonic_ms();
	wl_list_for_each(c, &clients, link) {
		double t, e;

		if (!c->ctl_fading || c->mon != m)
			continue;
		t = (double)(now - c->ctl_ms)
			/ ((c->ctl_on ? wincontrols_fadein : wincontrols_fadeout) * 1000.0);
		if (t >= 1.0) {
			c->ctl_fading = 0;
			winctl_fades--;
			c->ctl_a = c->ctl_on;
		} else {
			e = bezier_ease(".2,0,0,1", t < 0.0 ? 0.0 : t);
			c->ctl_a = c->ctl_a0 + (c->ctl_on - c->ctl_a0) * e;
			busy = 1;
		}
		wlr_scene_buffer_set_opacity(c->ctl, (float)c->ctl_a);
		winctl_place(c);
	}
	if (busy)
		wlr_output_schedule_frame(m->wlr_output);
}

/*
 * Pointer moved to (x, y) over window c (NULL: none). Shows the pill of a
 * window whose top edge the pointer is near, highlights the hovered button.
 * Returns 1 if the pointer is on a pill (the window then gets no pointer
 * focus there).
 */
static int
winctl_motion(Client *c, double x, double y)
{
	Client *want = NULL;
	struct wlr_box b;
	int hit = WinctlNone;
	double s;

	if (winctl_eligible(c) && winctl_box(c, &b)) {
		s = MAX(c->mon->zoom_scale, 0.6);
		if (x >= c->vis.x && x < c->vis.x + c->vis.width && y >= c->vis.y
				&& y < c->vis.y + MAX(wincontrols_zone * s,
					b.y + b.height + WINCTL_MARGIN * s - c->vis.y))
			want = c;
	}
	if (want != winctl_hover) {
		if (winctl_hover)
			winctl_fade(winctl_hover, 0);
		winctl_hover = want;
		if (want)
			winctl_fade(want, 1);
	}
	if (!want)
		return 0;
	hit = winctl_hit(want, x, y);
	winctl_look(want, hit >= 0 ? hit : WinctlNone);
	return hit != WinctlNone;
}

/* A button press at the cursor: act on a pill button. Returns 1 if the press
 * landed on a pill (and must not reach the window). */
static int
winctl_press(uint32_t button, uint32_t mods)
{
	Client *c = winctl_hover;
	int hit = winctl_hit(c, cursor->x, cursor->y);

	if (hit == WinctlNone)
		return 0;
	winctl_grab = 1;
	if (button != BTN_LEFT && !(hit == WinctlMax && button == BTN_RIGHT))
		return 1;
	switch (hit) {
	case WinctlMin:
		winctl_minimize(c);
		break;
	case WinctlMax:
		focusclient(c, 1);
		if (button == BTN_RIGHT || (mods & WLR_MODIFIER_SHIFT))
			setfullscreen(c, !c->isfullscreen);
		else
			fillmax_toggle(c);
		if (winctl_hover == c)
			winctl_look(c, WinctlMax);
		break;
	case WinctlClose:
		client_send_close(c);
		break;
	default:
		focusclient(c, 1);
		break;
	}
	return 1;
}

/* Live palette changed: redraw the pill looks. */
static void
winctl_recolor(void)
{
	Client *c;
	int i, j;

	for (i = 0; i < 2; i++) {
		for (j = 0; j <= WinctlNum; j++) {
			if (winctl_bufs[i][j])
				wlr_buffer_drop(winctl_bufs[i][j]);
			winctl_bufs[i][j] = NULL;
		}
	}
	wl_list_for_each(c, &clients, link) {
		if (c->ctl) {
			int v = c->ctl_variant;
			c->ctl_variant = -1;
			winctl_look(c, v % 8 - 1);
		}
	}
}

static void
winctl_cleanup(void)
{
	int i, j;

	for (i = 0; i < 2; i++)
		for (j = 0; j <= WinctlNum; j++)
			if (winctl_bufs[i][j])
				wlr_buffer_drop(winctl_bufs[i][j]);
}

/* c is going away: forget its pill (destroyed with its scene). */
static void
winctl_unmap(Client *c)
{
	winctl_hide(c);
	c->ctl = NULL;
}

/* --- minimise -------------------------------------------------------- */

/* Offset from c's centre to the top centre of its monitor (screen px). */
static void
winctl_bar_offset(Client *c, int *dx, int *dy)
{
	Monitor *m = c->mon;

	*dx = m->m.x + m->m.width / 2 - (c->vis.x + c->vis.width / 2);
	*dy = m->m.y - (c->vis.y + c->vis.height / 2);
}

static void
winctl_minimize(Client *c)
{
	Monitor *m;
	CloseAnim *a;
	int was_focused;

	if (!c || !(m = c->mon) || c->minimized || client_is_unmanaged(c)
			|| !client_surface(c)->mapped)
		return;
	if (c == grabc) {
		cursor_mode = CurNormal;
		grabc = NULL;
	}
	c->inertia = 0;
	if (c->isfullscreen)
		setfullscreen(c, 0);
	openanim_abort(c);
	geoanim_end(c);
	was_focused = c == focustop(m);

	if ((a = closeanim_spawn(c, 3, 0)))
		winctl_bar_offset(c, &a->mx, &a->my);
	winctl_hide(c);
	c->minimized = 1;
	c->min_seq = ++winctl_minseq;
	arrange(m);
	if (was_focused)
		focusclient(focustop(selmon), 1);
	printstatus();
}

static void
winctl_restore(Client *c)
{
	Monitor *m;
	Arg arg;
	int dx, dy;

	if (!c || !(m = c->mon) || !c->minimized)
		return;
	c->minimized = 0;
	if (!ONVIEW(c, m) && (c->tags & TAGMASK)) {
		selmon = m;
		arg.ui = c->tags & TAGMASK & -(c->tags & TAGMASK); /* lowest tag */
		view(&arg);
	}
	arrange(m);
	focusclient(c, 1);
	winctl_bar_offset(c, &dx, &dy);
	openanim_spawn_ex(c, minimizeduration, restorebezier, minimizescale, 0.0, dx, dy);
	printstatus();
}

/* Glide the canvas to c if it is not entirely on screen. */
static void
winctl_reveal(Client *c)
{
	Monitor *m = c->mon;

	if (m && (c->vis.x < m->w.x || c->vis.y < m->w.y
			|| c->vis.x + c->vis.width > m->w.x + m->w.width
			|| c->vis.y + c->vis.height > m->w.y + m->w.height))
		pantoclient(c);
}

/* Super+Shift+M: bring back the most recently minimised window (preferring
 * the focused monitor), gliding the canvas to it if it is off screen. */
void
restoreminimized(const Arg *arg)
{
	Client *c, *best = NULL;

	wl_list_for_each(c, &clients, link) {
		if (!c->minimized || !c->mon)
			continue;
		if (!best || (c->mon == selmon) > (best->mon == selmon)
				|| ((c->mon == selmon) == (best->mon == selmon)
					&& c->min_seq > best->min_seq))
			best = c;
	}
	if (!best)
		return;
	winctl_restore(best);
	winctl_reveal(best);
}

void
minimizeclient(const Arg *arg)
{
	winctl_minimize(focustop(selmon));
}

/* xdg_toplevel.set_minimized / X11 iconify (e.g. a client-side titlebar). */
static void
minimizenotify(struct wl_listener *listener, void *data)
{
	Client *c = wl_container_of(listener, c, minimize);

#ifdef XWAYLAND
	if (client_is_x11(c)) {
		struct wlr_xwayland_minimize_event *e = data;
		if (e->minimize)
			winctl_minimize(c);
		else
			winctl_restore(c);
		return;
	}
#endif
	winctl_minimize(c);
}
