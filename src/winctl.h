enum { WinctlMin, WinctlMax, WinctlClose, WinctlNum };
enum { WinctlNone = -1, WinctlPill = -2 };

#define WINCTL_D      14
#define WINCTL_GAP     6
#define WINCTL_PAD     5
#define WINCTL_MARGIN  8
#define WINCTL_H      (WINCTL_D + 2 * WINCTL_PAD)
#define WINCTL_W      (WINCTL_NUM_W)
#define WINCTL_NUM_W  (2 * WINCTL_PAD + WinctlNum * WINCTL_D + (WinctlNum - 1) * WINCTL_GAP)

static struct wlr_buffer *winctl_bufs[2][WinctlNum + 1];
static Client *winctl_hover;
static int winctl_fades;
static int winctl_grab;
static uint64_t winctl_minseq;

static void winctl_minimize(Client *c);
static void winctl_restore(Client *c);

static float
winctl_cov(float d)
{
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

static float
winctl_rbox(float px, float py, float hx, float hy, float r)
{
	float qx = fabsf(px) - hx + r, qy = fabsf(py) - hy + r;
	float ox = qx > 0.0f ? qx : 0.0f, oy = qy > 0.0f ? qy : 0.0f;

	return sqrtf(ox * ox + oy * oy) + fminf(fmaxf(qx, qy), 0.0f) - r;
}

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
	const float t = 0.75f;
	float h;

	switch (b) {
	case WinctlMin:
		return winctl_seg(x, y, -3.5f, 0.0f, 3.5f, 0.0f) - t;
	case WinctlMax:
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

static bool
winctl_no_input(struct wlr_scene_buffer *buf, double *sx, double *sy)
{
	(void)buf; (void)sx; (void)sy;
	return false;
}

static int
winctl_eligible(Client *c)
{
	if (!wincontrols || locked || !c || !c->mon || !c->scene
			|| c->minimized || c->opening || client_is_unmanaged(c)
			|| !client_surface(c)->mapped || !c->scene->node.enabled
			|| c->vis.width <= 0)
		return 0;
	if (c->isfullscreen)
		return 1;
#ifdef XWAYLAND
	if (client_is_x11(c))
		return 1;
#endif
	return c->decoration && c->decoration->current.mode
			== WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
}

static double
winctl_scale(Client *c)
{
	return c->mon && !c->isfullscreen ? MAX(c->mon->zoom_scale, 0.6) : 1.0;
}

static int
winctl_box(Client *c, struct wlr_box *b)
{
	double s = winctl_scale(c);
	int margin;

	b->width = (int)lround(WINCTL_W * s);
	b->height = (int)lround(WINCTL_H * s);
	margin = (int)lround(WINCTL_MARGIN * s) + c->ga_bwp;
	b->x = c->vis.x + c->vis.width - margin - b->width;
	b->y = c->vis.y + margin;
	return c->vis.width >= b->width + 2 * margin
			&& c->vis.height >= b->height + 2 * margin;
}

static int
winctl_hit(Client *c, double x, double y)
{
	struct wlr_box b;
	double u, k;
	int i;

	if (!c || !c->ctl || !c->ctl_on || !winctl_box(c, &b)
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
	int v = (fillmax_active(c) || c->isfullscreen ? 1 : 0) * 8 + hot + 1;

	if (c->ctl && v != c->ctl_variant) {
		c->ctl_variant = v;
		wlr_scene_buffer_set_buffer(c->ctl, winctl_buf(v >= 8, hot));
	}
}

static void
winctl_place(Client *c)
{
	struct wlr_box b;
	int ok;

	if (!c->ctl)
		return;
	ok = winctl_box(c, &b);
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

static int
winctl_motion(Client *c, double x, double y)
{
	Client *want = NULL;
	struct wlr_box b;
	int hit = WinctlNone;
	double s;

	if (winctl_eligible(c) && winctl_box(c, &b)) {
		s = winctl_scale(c);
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
		if (c->isfullscreen || button == BTN_RIGHT || (mods & WLR_MODIFIER_SHIFT))
			setfullscreen(c, !c->isfullscreen);
		else
			maximize_toggle(c);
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

static void
winctl_unmap(Client *c)
{
	winctl_hide(c);
	c->ctl = NULL;
}

static void
winctl_bar_offset(Client *c, int *dx, int *dy)
{
	Monitor *m = c->mon;

	*dx = m->m.x + m->m.width / 2 - (c->vis.x + c->vis.width / 2);
	*dy = (minimizetodock ? m->m.y + m->m.height : m->m.y)
		- (c->vis.y + c->vis.height / 2);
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
		arg.ui = c->tags & TAGMASK & -(c->tags & TAGMASK);
		view(&arg);
	}
	arrange(m);
	focusclient(c, 1);
	winctl_bar_offset(c, &dx, &dy);
	openanim_spawn_ex(c, minimizeduration, restorebezier, minimizescale, 0.0, dx, dy);
	printstatus();
}

static void
winctl_reveal(Client *c)
{
	Monitor *m = c->mon;

	if (m && (c->vis.x < m->w.x || c->vis.y < m->w.y
			|| c->vis.x + c->vis.width > m->w.x + m->w.width
			|| c->vis.y + c->vis.height > m->w.y + m->w.height))
		pantoclient(c);
}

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
