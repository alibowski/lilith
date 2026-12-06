#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <sys/stat.h>
#include <wlr/interfaces/wlr_buffer.h>

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wpedantic"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wshadow"
#pragma GCC diagnostic ignored "-Wunused-macros"
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wfloat-conversion"
#pragma GCC diagnostic ignored "-Wdeclaration-after-statement"
#define STB_IMAGE_IMPLEMENTATION
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#include "stb_image.h"
#pragma GCC diagnostic pop

#define WP_MAXSIDE 8192

/* Optional settings, defaults keep the old behaviour. */
#ifndef wallpaper_overscan
#define wallpaper_overscan 0.0  /* mode 1: >0 = image covers the monitor times this factor at zoom 1 (0 = native pixel size) */
#endif
#ifndef wallpaper_fade
#define wallpaper_fade 0.6  /* crossfade length in seconds when the wallpaper changes at runtime */
#endif
#ifndef wallpaper_fadebezier
#define wallpaper_fadebezier ".4,0,.2,1"
#endif

typedef struct {
	struct wlr_buffer base;
	uint32_t *px;
} WpBuffer;

static struct wlr_scene_tree *wallpaper_layer;
static struct wlr_buffer *wp_image, *wp_old_image;

/* Asynchronous loading: images are decoded and downscaled on a worker thread,
 * one at a time; the main loop is woken through a pipe when one is ready. */
typedef struct {
	char path[4096];
	struct timespec mtime;
	off_t size;
	int tw, th;              /* pixel size the image must cover, 0 = native */
	unsigned char *px;       /* result: ARGB8888 premultiplied, or NULL */
	int w, h;
} WpJob;

static WpJob wp_want;            /* the image that should be shown */
static WpJob *wp_job;            /* job owned by the worker, NULL when idle */
static int wp_have;              /* wp_want is set */
static int wp_pipe[2] = {-1, -1};
static struct wl_event_source *wp_idle, *wp_fade_timer;
static uint64_t wp_fade_start;
static int wp_fading;

static void
wp_buf_destroy(struct wlr_buffer *b)
{
	WpBuffer *w = wl_container_of(b, w, base);
	free(w->px);
	free(w);
}

static bool
wp_buf_begin(struct wlr_buffer *b, uint32_t flags, void **data,
		uint32_t *format, size_t *stride)
{
	WpBuffer *w = wl_container_of(b, w, base);
	if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE)
		return false;
	*data = w->px;
	*format = DRM_FORMAT_ARGB8888;
	*stride = (size_t)b->width * 4;
	return true;
}

static void
wp_buf_end(struct wlr_buffer *b)
{
}

static const struct wlr_buffer_impl wp_buf_impl = {
	.destroy = wp_buf_destroy,
	.begin_data_ptr_access = wp_buf_begin,
	.end_data_ptr_access = wp_buf_end,
};

static unsigned char *
wp_shrink(const unsigned char *src, int sw, int sh, int dw, int dh)
{
	unsigned char *dst = malloc((size_t)dw * (size_t)dh * 4);
	int x, y, i, j, k;

	if (!dst)
		return NULL;
	for (y = 0; y < dh; y++) {
		int y0 = (int)((long long)y * sh / dh);
		int y1 = (int)((long long)(y + 1) * sh / dh);
		if (y1 <= y0)
			y1 = y0 + 1;
		for (x = 0; x < dw; x++) {
			int x0 = (int)((long long)x * sw / dw);
			int x1 = (int)((long long)(x + 1) * sw / dw);
			unsigned long acc[4] = {0, 0, 0, 0};
			unsigned long n;
			if (x1 <= x0)
				x1 = x0 + 1;
			for (j = y0; j < y1; j++)
				for (i = x0; i < x1; i++)
					for (k = 0; k < 4; k++)
						acc[k] += src[((size_t)j * sw + i) * 4 + k];
			n = (unsigned long)(x1 - x0) * (unsigned long)(y1 - y0);
			for (k = 0; k < 4; k++)
				dst[((size_t)y * dw + x) * 4 + k] = (unsigned char)(acc[k] / n);
		}
	}
	return dst;
}

/* Decode path into premultiplied ARGB8888, downscaled so that it still covers
 * tw x th pixels (no downscale when tw/th are 0) and fits WP_MAXSIDE. */
static unsigned char *
wp_decode(const char *path, int tw, int th, int *ow, int *oh)
{
	int w, h, n, nw, nh;
	size_t i, cnt;
	unsigned char *px, *small;
	double k = 1.0;

	if (!(px = stbi_load(path, &w, &h, &n, 4))) {
		fprintf(stderr, "lilith: wallpaper %s: %s\n", path, stbi_failure_reason());
		return NULL;
	}

	cnt = (size_t)w * (size_t)h;
	for (i = 0; i < cnt; i++) {
		unsigned char *p = px + i * 4;
		unsigned int a = p[3];
		if (a == 255)
			continue;
		p[0] = (unsigned char)((p[0] * a + 127) / 255);
		p[1] = (unsigned char)((p[1] * a + 127) / 255);
		p[2] = (unsigned char)((p[2] * a + 127) / 255);
	}

	if (tw > 0 && th > 0)
		k = MIN(1.0, MAX((double)tw / w, (double)th / h));
	if (w * k > WP_MAXSIDE || h * k > WP_MAXSIDE)
		k = (double)WP_MAXSIDE / (double)MAX(w, h);
	nw = w;
	nh = h;
	if (k < 0.999) {
		nw = MAX(1, (int)ceil(w * k));
		nh = MAX(1, (int)ceil(h * k));
		small = wp_shrink(px, w, h, nw, nh);
		free(px);
		if (!(px = small)) {
			fprintf(stderr, "lilith: wallpaper %s: out of memory\n", path);
			return NULL;
		}
	}

	cnt = (size_t)nw * (size_t)nh;
	for (i = 0; i < cnt; i++) {
		unsigned char *p = px + i * 4;
		uint32_t v = (uint32_t)p[3] << 24 | (uint32_t)p[0] << 16
				| (uint32_t)p[1] << 8 | (uint32_t)p[2];
		memcpy(p, &v, 4);
	}
	*ow = nw;
	*oh = nh;
	return px;
}

static struct wlr_buffer *
wp_buffer(unsigned char *px, int w, int h)
{
	WpBuffer *b = ecalloc(1, sizeof(*b));
	b->px = (uint32_t *)px;
	wlr_buffer_init(&b->base, &wp_buf_impl, w, h);
	return &b->base;
}

static void *
wp_worker(void *data)
{
	WpJob *j = data;
	char c = 1;

	j->px = wp_decode(j->path, j->tw, j->th, &j->w, &j->h);
	while (write(wp_pipe[1], &c, 1) < 0 && errno == EINTR)
		;
	return NULL;
}

/* Pixel size the decoded image has to cover on the largest monitor. */
static void
wp_target(int *tw, int *th)
{
	Monitor *m;
	double mw = 0, mh = 0, k;

	*tw = *th = 0;
	if (wallpaper_mode == 1 && wallpaper_overscan <= 0.0)
		return; /* native pixel size: keep full resolution */
	wl_list_for_each(m, &mons, link) {
		mw = MAX(mw, m->m.width * (double)m->wlr_output->scale);
		mh = MAX(mh, m->m.height * (double)m->wlr_output->scale);
	}
	if (mw <= 0 || mh <= 0) {
		mw = 3840;
		mh = 2160;
	}
	k = 1.0;
	if (wallpaper_mode == 1)
		k = wallpaper_overscan * MAX(1.0, pow(ZOOMMAX, wallpaper_zoom_strength));
	*tw = (int)ceil(mw * k);
	*th = (int)ceil(mh * k);
}

static int
wp_same(const WpJob *a, const WpJob *b)
{
	return !strcmp(a->path, b->path) && a->size == b->size
		&& a->mtime.tv_sec == b->mtime.tv_sec
		&& a->mtime.tv_nsec == b->mtime.tv_nsec;
}

static void
wp_start(void *data)
{
	pthread_t th;
	pthread_attr_t attr;

	wp_idle = NULL;
	if (wp_job || !wp_have || wp_pipe[1] < 0)
		return;
	wp_job = ecalloc(1, sizeof(*wp_job));
	*wp_job = wp_want;
	wp_target(&wp_job->tw, &wp_job->th);
	pthread_attr_init(&attr);
	pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
	if (pthread_create(&th, &attr, wp_worker, wp_job)) {
		fprintf(stderr, "lilith: wallpaper: cannot start loader thread\n");
		free(wp_job);
		wp_job = NULL;
	}
	pthread_attr_destroy(&attr);
}

static void
wp_kick(void)
{
	if (!wp_job && !wp_idle && event_loop)
		wp_idle = wl_event_loop_add_idle(event_loop, wp_start, NULL);
}

/* Show the image at path (a leading ~/ is expanded). Decoding happens in the
 * background; the new image crossfades in. Unchanged files are ignored. */
static void
wallpaper_set(const char *path)
{
	const char *home = getenv("HOME");
	WpJob j = {0};
	struct stat st;

	if (!path || !*path)
		return;
	if (path[0] == '~' && path[1] == '/' && home)
		snprintf(j.path, sizeof(j.path), "%s%s", home, path + 1);
	else
		snprintf(j.path, sizeof(j.path), "%s", path);
	if (stat(j.path, &st) || !S_ISREG(st.st_mode)) {
		fprintf(stderr, "lilith: wallpaper %s: not a file\n", j.path);
		return;
	}
	j.mtime = st.st_mtim;
	j.size = st.st_size;
	if (wp_have && wp_same(&j, &wp_want))
		return;
	wp_want = j;
	wp_have = 1;
	wp_kick();
}

static void wallpaper_update(Monitor *m);
static void wp_install(struct wlr_buffer *buf);

static int
wp_loaded(int fd, uint32_t mask, void *data)
{
	char buf[16];
	WpJob *j = wp_job;

	while (read(fd, buf, sizeof(buf)) > 0)
		;
	if (!j)
		return 0;
	wp_job = NULL;
	if (j->px) {
		if (wp_same(j, &wp_want))
			wp_install(wp_buffer(j->px, j->w, j->h));
		else
			free(j->px); /* superseded while decoding */
	}
	if (!wp_same(j, &wp_want))
		wp_kick();
	free(j);
	return 0;
}

static void
wp_fade_finish(void)
{
	Monitor *m;

	if (!wp_fading)
		return;
	wp_fading = 0;
	wl_list_for_each(m, &mons, link) {
		if (m->wp_old)
			wlr_scene_node_destroy(&m->wp_old->node);
		m->wp_old = NULL;
		if (m->wp_img)
			wlr_scene_buffer_set_opacity(m->wp_img, 1.0f);
		fx_wallpaper_changed(m);
	}
	if (wp_old_image) {
		wlr_buffer_drop(wp_old_image);
		wp_old_image = NULL;
	}
}

static int
wp_fade_timeout(void *data)
{
	wp_fade_finish();
	return 0;
}

static struct wlr_scene_buffer *
wp_node(struct wlr_buffer *img)
{
	struct wlr_scene_buffer *b = wlr_scene_buffer_create(wallpaper_layer, img);
	if (b)
		wlr_scene_buffer_set_filter_mode(b, WLR_SCALE_FILTER_BILINEAR);
	return b;
}

static void
wp_install(struct wlr_buffer *buf)
{
	Monitor *m;
	int fade = wallpaper_fade > 0.0;

	wp_fade_finish();
	wp_old_image = wp_image;
	wp_image = buf;
	wl_list_for_each(m, &mons, link) {
		m->wp_old = m->wp_img;
		m->wp_img = wp_node(wp_image);
		m->wp_warned = 0;
		if (m->wp_img && fade)
			wlr_scene_buffer_set_opacity(m->wp_img, 0.0f);
		m->wp_valid = 0;
		wallpaper_update(m);
		wlr_output_schedule_frame(m->wlr_output);
	}
	wp_fading = 1;
	if (!fade) {
		wp_fade_finish();
		return;
	}
	wp_fade_start = lilith_monotonic_ms();
	if (wp_fade_timer)
		wl_event_source_timer_update(wp_fade_timer,
				(int)(wallpaper_fade * 1000.0) + 100);
}

/* Per-frame crossfade step, called from rendermon. */
static void
wallpaper_fade_step(Monitor *m)
{
	double t;

	if (!wp_fading || !m->wp_img)
		return;
	t = (double)(lilith_monotonic_ms() - wp_fade_start) / (wallpaper_fade * 1000.0);
	if (t >= 1.0) {
		wp_fade_finish();
		return;
	}
	wlr_scene_buffer_set_opacity(m->wp_img,
			(float)bezier_ease(wallpaper_fadebezier, MAX(0.0, t)));
	fx_wallpaper_changed(m);
	wlr_output_schedule_frame(m->wlr_output);
}

static void
wallpaper_init(void)
{
	int i;

	if (pipe(wp_pipe) == 0) {
		for (i = 0; i < 2; i++) {
			fcntl(wp_pipe[i], F_SETFD, FD_CLOEXEC);
			fcntl(wp_pipe[i], F_SETFL, O_NONBLOCK);
		}
		wl_event_loop_add_fd(event_loop, wp_pipe[0], WL_EVENT_READABLE, wp_loaded, NULL);
	} else {
		wp_pipe[0] = wp_pipe[1] = -1;
	}
	wp_fade_timer = wl_event_loop_add_timer(event_loop, wp_fade_timeout, NULL);
	if (wallpaper_path && *wallpaper_path && wp_pipe[1] >= 0)
		wallpaper_set(wallpaper_path);
}

static void
wallpaper_mon_create(Monitor *m)
{
	m->wp_bg = wlr_scene_rect_create(wallpaper_layer, 0, 0, wallpaper_bgcolor);
	m->wp_img = wp_image ? wp_node(wp_image) : NULL;
	m->wp_old = NULL;
	m->wp_valid = 0;
}

static void
wallpaper_mon_destroy(Monitor *m)
{
	if (m->wp_img)
		wlr_scene_node_destroy(&m->wp_img->node);
	if (m->wp_old)
		wlr_scene_node_destroy(&m->wp_old->node);
	if (m->wp_bg)
		wlr_scene_node_destroy(&m->wp_bg->node);
	m->wp_img = m->wp_old = NULL;
	m->wp_bg = NULL;
}

static void
wallpaper_cleanup(void)
{
	Monitor *m;

	wl_list_for_each(m, &mons, link)
		wallpaper_mon_destroy(m);
	if (wp_old_image) {
		wlr_buffer_drop(wp_old_image);
		wp_old_image = NULL;
	}
	if (wp_image) {
		wlr_buffer_drop(wp_image);
		wp_image = NULL;
	}
}

static void
wp_warn_small(Monitor *m, struct wlr_buffer *img, double pw, double ph)
{
	if (m->wp_warned || wallpaper_overscan > 0.0
			|| ((double)img->width * ZOOMMIN >= pw
			&& (double)img->height * ZOOMMIN >= ph))
		return;
	m->wp_warned = 1;
	fprintf(stderr, "lilith: wallpaper %dx%d is too small for %s at zoom %.2f, "
			"use at least %dx%d\n", img->width, img->height,
			m->wlr_output->name, (double)ZOOMMIN,
			(int)ceil(pw / ZOOMMIN), (int)ceil(ph / ZOOMMIN));
}

/* Soft limit: ~v near 0, approaches +-h smoothly instead of stopping dead. */
static double
wp_soft(double v, double h)
{
	return h > 0.0 ? h * tanh(v / h) : 0.0;
}

/* Position one wallpaper image node on m for the given zoom and parallax
 * offset (logical px). Returns the image scale and stores its origin in ox, oy. */
static double
wp_place(Monitor *m, struct wlr_scene_buffer *node, struct wlr_buffer *img,
		double zoom, double tx, double ty, double *ox, double *oy)
{
	struct wlr_box *mb = &m->m;
	struct wlr_fbox src;
	double sc, s, pw, ph, iw, ih, kx, ky, wd, hd, x0, y0, cover;
	int dx0, dy0, dx1, dy1;

	sc = (double)m->wlr_output->scale;
	iw = (double)img->width;
	ih = (double)img->height;
	pw = (double)mb->width * sc;
	ph = (double)mb->height * sc;
	cover = MAX(pw / iw, ph / ih);

	if (wallpaper_mode == 1) {
		s = pow(zoom, wallpaper_zoom_strength);
		if (wallpaper_overscan > 0.0)
			s *= cover * wallpaper_overscan;
		if (wallpaper_edge)
			s = MAX(s, cover);
		kx = ky = s;
		wp_warn_small(m, img, pw, ph);
	} else {
		kx = pw / iw;
		ky = ph / ih;
		if (wallpaper_fit == 0)
			kx = ky = MAX(kx, ky);
		else if (wallpaper_fit == 1)
			kx = ky = MIN(kx, ky);
	}

	wd = iw * kx;
	hd = ih * ky;
	if (wallpaper_mode == 1 && wallpaper_edge == 2) {
		x0 = (pw - wd) / 2.0 + wp_soft(tx * sc, (wd - pw) / 2.0);
		y0 = (ph - hd) / 2.0 + wp_soft(ty * sc, (hd - ph) / 2.0);
	} else {
		x0 = (pw - wd) / 2.0 + tx * sc;
		y0 = (ph - hd) / 2.0 + ty * sc;
	}
	if (wallpaper_mode == 1 && wallpaper_edge) {
		x0 = MIN(0.0, MAX(pw - wd, x0));
		y0 = MIN(0.0, MAX(ph - hd, y0));
	}

	*ox = x0 / sc;
	*oy = y0 / sc;

	dx0 = (int)lround(MAX(0.0, x0) / sc);
	dy0 = (int)lround(MAX(0.0, y0) / sc);
	dx1 = (int)lround(MIN(pw, x0 + wd) / sc);
	dy1 = (int)lround(MIN(ph, y0 + hd) / sc);
	if (dx1 <= dx0 || dy1 <= dy0) {
		wlr_scene_node_set_enabled(&node->node, 0);
		return kx;
	}
	src.x = MAX(0.0, ((double)dx0 * sc - x0) / kx);
	src.y = MAX(0.0, ((double)dy0 * sc - y0) / ky);
	src.width  = MIN(iw, ((double)dx1 * sc - x0) / kx) - src.x;
	src.height = MIN(ih, ((double)dy1 * sc - y0) / ky) - src.y;

	wlr_scene_node_set_enabled(&node->node, 1);
	wlr_scene_node_set_position(&node->node, mb->x + dx0, mb->y + dy0);
	wlr_scene_buffer_set_source_box(node, &src);
	wlr_scene_buffer_set_dest_size(node, dx1 - dx0, dy1 - dy0);
	return kx;
}

static void
wallpaper_update(Monitor *m)
{
	struct wlr_box *mb = &m->m;
	double sc, zoom, tx, ty, ox, oy;

	if (!m->wp_bg || mb->width <= 0 || mb->height <= 0)
		return;

	sc = (double)m->wlr_output->scale;
	zoom = 1.0;
	tx = ty = 0.0;
	if (wallpaper_mode == 1) {
		zoom = m->zoom_scale;
		if (m->canvas && wallpaper_pan_factor > 0.0) {
			int ti = getcurrenttag(m);
			double fx = m->w.x + m->w.width / 2.0;
			double fy = m->w.y + m->w.height / 2.0;
			tx = wallpaper_pan_factor * ((m->canvas[ti].cx + m->pan_off_x) * zoom
					+ (m->zoom_pan_x - fx * (1.0 - zoom)));
			ty = wallpaper_pan_factor * ((m->canvas[ti].cy + m->pan_off_y) * zoom
					+ (m->zoom_pan_y - fy * (1.0 - zoom)));
		}
	}
	if (m->wp_valid && fabs(zoom - m->wp_zoom) < 1e-9
			&& fabs(sc - m->wp_scale) < 1e-9
			&& fabs(tx - m->wp_tx) < 1e-3 && fabs(ty - m->wp_ty) < 1e-3
			&& !memcmp(mb, &m->wp_box, sizeof(*mb)))
		return;
	m->wp_valid = 1;
	m->wp_zoom = zoom;
	m->wp_scale = sc;
	m->wp_tx = tx;
	m->wp_ty = ty;
	m->wp_box = *mb;
	fx_wallpaper_changed(m);

	wlr_scene_node_set_position(&m->wp_bg->node, mb->x, mb->y);
	wlr_scene_rect_set_size(m->wp_bg, mb->width, mb->height);
	m->wp_k = 1.0;
	m->wp_ox = m->wp_oy = 0.0;
	if (m->wp_old && wp_old_image)
		wp_place(m, m->wp_old, wp_old_image, zoom, tx, ty, &ox, &oy);
	if (!m->wp_img || !wp_image)
		return;
	m->wp_k = wp_place(m, m->wp_img, wp_image, zoom, tx, ty, &m->wp_ox, &m->wp_oy);
}

static inline void
wallpaper_transform(Monitor *m, float *scale, float *ox, float *oy)
{
	*scale = (float)m->wp_k;
	*ox = (float)m->wp_ox;
	*oy = (float)m->wp_oy;
}
