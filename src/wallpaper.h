#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <jpeglib.h>
#include <malloc.h>
#include <pthread.h>
#include <setjmp.h>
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
#define WP_BLUR_DIV 8
#define WP_FOCUS_GRID 48
#define WP_WIPE_BANDS 48
#define WP_WIPE_STRIPS 16

#ifndef wallpaper_overscan
#define wallpaper_overscan 0.0
#endif
#ifndef wallpaper_fade
#define wallpaper_fade 0.6
#endif
#ifndef wallpaper_fadebezier
#define wallpaper_fadebezier ".4,0,.2,1"
#endif
#ifndef wallpaper_transition
#define wallpaper_transition 0
#endif
#ifndef wallpaper_wipebezier
#define wallpaper_wipebezier "0,0,.2,1"
#endif
#ifndef wallpaper_maxupscale
#define wallpaper_maxupscale 1.1
#endif
#ifndef wallpaper_maxcrop
#define wallpaper_maxcrop 1.0
#endif
#ifndef wallpaper_backdrop_dim
#define wallpaper_backdrop_dim 0.55
#endif
#ifndef wallpaper_focus
#define wallpaper_focus { { NULL, 0.0f, 0.0f } }
#endif

typedef struct {
	const char *name;
	float x, y;
} WpFocus;

static const WpFocus wp_focus_rules[] = wallpaper_focus;

typedef struct {
	struct wlr_buffer base;
	uint32_t *px;
} WpBuffer;

typedef struct {
	int w, h;
	int nw, nh;
	int tw, th;
	double over;
	double fx, fy;
	int contain;
	int bw, bh;
} WpInfo;

struct wlr_client_buffer *wlr_client_buffer_create(struct wlr_buffer *buffer,
		struct wlr_renderer *renderer);

static struct wlr_scene_tree *wallpaper_layer;
static WpInfo wp_cur, wp_prev;
static struct wlr_buffer *wp_tex, *wp_tex_blur, *wp_old_tex, *wp_old_tex_blur;
static int wp_shown;

typedef struct {
	char path[4096];
	struct timespec mtime;
	off_t size;
	int tw, th;
	uint32_t *px, *blur;
	WpInfo info;
} WpJob;

static WpJob wp_want;
static WpJob *wp_job;
static int wp_have;
static int wp_pending;
static int wp_pipe[2] = {-1, -1};
static struct wl_event_source *wp_idle, *wp_fade_timer;
static uint64_t wp_fade_start;
static int wp_fading, wp_wiping;
static double wp_progress;

static void
wp_buf_destroy(struct wlr_buffer *b)
{
	WpBuffer *w = wl_container_of(b, w, base);
	wlr_buffer_finish(b);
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

static void
wp_flushrow(uint32_t *dst, const float *acc, const float *wx, float wy, int dw)
{
	int x, k;
	float v[4];

	for (x = 0; x < dw; x++) {
		float d = wx[x] * wy;
		for (k = 0; k < 4; k++)
			v[k] = d > 0.0f ? acc[x * 4 + k] / d : 0.0f;
		dst[x] = (uint32_t)lroundf(MIN(255.0f, v[3])) << 24
			| (uint32_t)lroundf(MIN(255.0f, v[0])) << 16
			| (uint32_t)lroundf(MIN(255.0f, v[1])) << 8
			| (uint32_t)lroundf(MIN(255.0f, v[2]));
	}
}

typedef struct {
	int sw, sh, dw, dh, y;
	double fx, fy;
	float *hrow, *acc0, *acc1, *wx;
	float wy0, wy1;
	uint32_t *dst;
} WpScale;

static void
wp_scale_free(WpScale *r)
{
	free(r->hrow);
	free(r->acc0);
	free(r->acc1);
	free(r->wx);
	r->hrow = r->acc0 = r->acc1 = r->wx = NULL;
}

static int
wp_scale_init(WpScale *r, int sw, int sh, int dw, int dh)
{
	int i;

	memset(r, 0, sizeof(*r));
	r->sw = sw;
	r->sh = sh;
	r->dw = dw;
	r->dh = dh;
	r->fx = (double)dw / sw;
	r->fy = (double)dh / sh;
	r->dst = malloc((size_t)dw * (size_t)dh * 4);
	r->hrow = calloc((size_t)dw * 4, sizeof(float));
	r->acc0 = calloc((size_t)dw * 4, sizeof(float));
	r->acc1 = calloc((size_t)dw * 4, sizeof(float));
	r->wx = calloc((size_t)dw, sizeof(float));
	if (!r->dst || !r->hrow || !r->acc0 || !r->acc1 || !r->wx) {
		free(r->dst);
		r->dst = NULL;
		wp_scale_free(r);
		return 0;
	}
	for (i = 0; i < sw; i++) {
		double a = i * r->fx, b = (i + 1) * r->fx;
		int x = MIN(dw - 1, (int)a);
		r->wx[x] += (float)(MIN(b, x + 1.0) - a);
		if (b > x + 1.0 && x + 1 < dw)
			r->wx[x + 1] += (float)(b - (x + 1.0));
	}
	return 1;
}

static void
wp_scale_row(WpScale *r, int j, const unsigned char *s, int n)
{
	int i, k, dw = r->dw;
	double a = j * r->fy, b = (j + 1) * r->fy, w0, w1;
	float *t;

	if (!r->dst || r->y >= r->dh)
		return;
	memset(r->hrow, 0, (size_t)dw * 4 * sizeof(float));
	for (i = 0; i < r->sw; i++, s += n) {
		double xa = i * r->fx, xb = (i + 1) * r->fx;
		int x = MIN(dw - 1, (int)xa);
		float p[4], al, c0, c1;
		al = n == 2 || n == 4 ? s[n - 1] / 255.0f : 1.0f;
		p[0] = s[0] * al;
		p[1] = (n >= 3 ? s[1] : s[0]) * al;
		p[2] = (n >= 3 ? s[2] : s[0]) * al;
		p[3] = al * 255.0f;
		c0 = (float)(MIN(xb, x + 1.0) - xa);
		c1 = xb > x + 1.0 && x + 1 < dw ? (float)(xb - (x + 1.0)) : 0.0f;
		for (k = 0; k < 4; k++) {
			r->hrow[x * 4 + k] += p[k] * c0;
			if (c1 > 0.0f)
				r->hrow[(x + 1) * 4 + k] += p[k] * c1;
		}
	}

	w0 = MIN(b, r->y + 1.0) - MAX(a, (double)r->y);
	w1 = b > r->y + 1.0 && r->y + 1 < r->dh ? b - (r->y + 1.0) : 0.0;
	for (i = 0; i < dw * 4; i++) {
		r->acc0[i] += r->hrow[i] * (float)w0;
		if (w1 > 0.0)
			r->acc1[i] += r->hrow[i] * (float)w1;
	}
	r->wy0 += (float)w0;
	r->wy1 += (float)w1;
	if (b >= r->y + 1.0 - 1e-9 || j == r->sh - 1) {
		wp_flushrow(r->dst + (size_t)r->y * dw, r->acc0, r->wx, r->wy0, dw);
		r->y++;
		t = r->acc0;
		r->acc0 = r->acc1;
		r->acc1 = t;
		memset(r->acc1, 0, (size_t)dw * 4 * sizeof(float));
		r->wy0 = r->wy1;
		r->wy1 = 0.0f;
	}
}

static uint32_t *
wp_scale_finish(WpScale *r, int ok)
{
	uint32_t *dst = r->dst;

	wp_scale_free(r);
	r->dst = NULL;
	if (!dst || !ok) {
		free(dst);
		return NULL;
	}
	for (; r->y < r->dh; r->y++)
		memcpy(dst + (size_t)r->y * r->dw, dst + (size_t)MAX(0, r->y - 1) * r->dw, (size_t)r->dw * 4);
	return dst;
}

typedef struct {
	struct jpeg_error_mgr pub;
	jmp_buf jb;
} WpJpegErr;

typedef struct {
	int w, h, n, y;
	unsigned char *px;
	FILE *f;
	struct jpeg_decompress_struct jpg;
	WpJpegErr err;
	unsigned char *row;
} WpSrc;

static void
wp_jpeg_fail(j_common_ptr c)
{
	longjmp(((WpJpegErr *)c->err)->jb, 1);
}

static void
wp_jpeg_quiet(j_common_ptr c)
{
}

static void
wp_src_close(WpSrc *s)
{
	if (s->f) {
		jpeg_destroy_decompress(&s->jpg);
		fclose(s->f);
		s->f = NULL;
	}
	free(s->row);
	stbi_image_free(s->px);
	s->row = s->px = NULL;
}

static int
wp_jpeg_open(WpSrc *s, const char *path)
{
	unsigned char magic[3];

	if (!(s->f = fopen(path, "rb")))
		return 0;
	if (fread(magic, 1, 3, s->f) != 3 || magic[0] != 0xff || magic[1] != 0xd8 || magic[2] != 0xff) {
		fclose(s->f);
		s->f = NULL;
		return 0;
	}
	rewind(s->f);
	s->jpg.err = jpeg_std_error(&s->err.pub);
	s->err.pub.error_exit = wp_jpeg_fail;
	s->err.pub.output_message = wp_jpeg_quiet;
	jpeg_create_decompress(&s->jpg);
	if (setjmp(s->err.jb)) {
		wp_src_close(s);
		return 0;
	}
	jpeg_stdio_src(&s->jpg, s->f);
	jpeg_read_header(&s->jpg, TRUE);
	if (s->jpg.jpeg_color_space == JCS_CMYK || s->jpg.jpeg_color_space == JCS_YCCK) {
		wp_src_close(s);
		return 0;
	}
	s->n = s->jpg.num_components == 1 ? 1 : 3;
	s->jpg.out_color_space = s->n == 1 ? JCS_GRAYSCALE : JCS_RGB;
	s->jpg.dct_method = JDCT_ISLOW;
	jpeg_start_decompress(&s->jpg);
	s->w = (int)s->jpg.output_width;
	s->h = (int)s->jpg.output_height;
	if (s->w <= 0 || s->h <= 0 || s->w > (1 << 24) / 4 || s->h > (1 << 24) / 4
			|| !(s->row = malloc((size_t)s->w * (size_t)s->n))) {
		wp_src_close(s);
		return 0;
	}
	return 1;
}

static int
wp_src_open(WpSrc *s, const char *path)
{
	memset(s, 0, sizeof(*s));
	if (wp_jpeg_open(s, path))
		return 1;
	memset(s, 0, sizeof(*s));
	return (s->px = stbi_load(path, &s->w, &s->h, &s->n, 0)) != NULL;
}

static const unsigned char *
wp_src_row(WpSrc *s)
{
	JSAMPROW row = s->row;

	if (s->px)
		return s->y < s->h ? s->px + (size_t)s->y++ * s->w * s->n : NULL;
	if (setjmp(s->err.jb))
		return NULL;
	if (jpeg_read_scanlines(&s->jpg, &row, 1) != 1)
		return NULL;
	s->y++;
	return s->row;
}

static void
wp_boxpass(const uint32_t *src, uint32_t *dst, int w, int h, int r)
{
	int x, y, k, i;

	for (y = 0; y < h; y++) {
		const uint32_t *s = src + (size_t)y * w;
		unsigned int sum[4] = {0, 0, 0, 0};
		for (i = -r - 1; i < r; i++) {
			uint32_t p = s[MIN(w - 1, MAX(0, i))];
			for (k = 0; k < 4; k++)
				sum[k] += (p >> (k * 8)) & 0xff;
		}
		for (x = 0; x < w; x++) {
			uint32_t in = s[MIN(w - 1, x + r)], out = s[MAX(0, x - r - 1)], v = 0;
			for (k = 0; k < 4; k++) {
				sum[k] += ((in >> (k * 8)) & 0xff) - ((out >> (k * 8)) & 0xff);
				v |= (sum[k] / (unsigned int)(2 * r + 1)) << (k * 8);
			}
			dst[(size_t)x * h + y] = v;
		}
	}
}

static void
wp_blur(uint32_t *px, int w, int h)
{
	uint32_t *tmp = malloc((size_t)w * (size_t)h * 4);
	size_t i, cnt = (size_t)w * (size_t)h;
	unsigned int dim = (unsigned int)lround(256.0 * wallpaper_backdrop_dim);
	int pass, r = 4;

	if (tmp) {
		for (pass = 0; pass < 3; pass++) {
			wp_boxpass(px, tmp, w, h, r);
			wp_boxpass(tmp, px, h, w, r);
		}
		free(tmp);
	}
	for (i = 0; i < cnt; i++) {
		uint32_t p = px[i];
		px[i] = (p & 0xff000000u)
			| ((((p >> 16) & 0xff) * dim >> 8) << 16)
			| ((((p >> 8) & 0xff) * dim >> 8) << 8)
			| ((p & 0xff) * dim >> 8);
	}
}

static void
wp_focus(const uint32_t *px, int w, int h, double *fx, double *fy)
{
	int gw = WP_FOCUS_GRID, gh = MAX(3, MIN(4 * WP_FOCUS_GRID, (int)lround((double)gw * h / w)));
	float *lum = calloc((size_t)gw * gh, sizeof(float));
	double sw = 0.0, sx = 0.0, sy = 0.0;
	int x, y;

	*fx = *fy = 0.5;
	if (!lum || w < gw || h < gh) {
		free(lum);
		return;
	}
	for (y = 0; y < h; y++) {
		float *row = lum + (size_t)(y * gh / h) * gw;
		const uint32_t *p = px + (size_t)y * w;
		for (x = 0; x < w; x++)
			row[x * gw / w] += 0.30f * ((p[x] >> 16) & 0xff)
				+ 0.59f * ((p[x] >> 8) & 0xff) + 0.11f * (p[x] & 0xff);
	}
	for (y = 2; y < gh - 2; y++) {
		for (x = 2; x < gw - 2; x++) {
			const float *l = lum + (size_t)y * gw + x;
			double e = fabs(l[1] - l[-1]) + fabs(l[gw] - l[-gw]);
			e *= e;
			sw += e;
			sx += e * (x + 0.5) / gw;
			sy += e * (y + 0.5) / gh;
		}
	}
	free(lum);
	if (sw > 0.0) {
		*fx = 0.5 + 0.7 * (sx / sw - 0.5);
		*fy = 0.5 + 0.7 * (sy / sw - 0.5);
	}
}

static const WpFocus *
wp_focus_rule(const char *path)
{
	const char *base = strrchr(path, '/');
	size_t i;

	base = base ? base + 1 : path;
	for (i = 0; i < LENGTH(wp_focus_rules); i++)
		if (wp_focus_rules[i].name && strstr(base, wp_focus_rules[i].name))
			return &wp_focus_rules[i];
	return NULL;
}

static void
wp_prepare(WpJob *j)
{
	WpInfo *in = &j->info;
	const WpFocus *rule;
	const unsigned char *row;
	WpScale img, blur;
	WpSrc src;
	int w, h, n, y, ok, corrupt = 0;
	double s = 1.0, cover, contain, kb;

	memset(in, 0, sizeof(*in));
	if (!wp_src_open(&src, j->path)) {
		fprintf(stderr, "lilith: wallpaper %s: %s\n", j->path, stbi_failure_reason());
		return;
	}
	w = src.w;
	h = src.h;
	n = src.n;
	in->nw = w;
	in->nh = h;
	in->tw = j->tw;
	in->th = j->th;
	in->fx = in->fy = 0.5;
	if (j->tw > 0 && j->th > 0) {
		cover = MAX((double)j->tw / w, (double)j->th / h);
		contain = MIN((double)j->tw / w, (double)j->th / h);
		if (wallpaper_mode == 1)
			in->contain = 1.0 - contain / cover > wallpaper_maxcrop + 1e-9
				|| (wallpaper_maxcrop < 1.0 && cover > 1.25 * wallpaper_maxupscale);
		else
			in->contain = wallpaper_fit == 1;
		if (in->contain) {
			s = contain;
		} else if (wallpaper_mode == 1) {
			in->over = MAX(1.0, MIN(wallpaper_overscan, wallpaper_maxupscale / cover));
			s = cover * in->over * MAX(1.0, pow(ZOOMMAX, wallpaper_zoom_strength));
		} else {
			s = cover;
		}
	}
	s = MIN(s, 1.0);
	if (w * s > WP_MAXSIDE || h * s > WP_MAXSIDE)
		s = (double)WP_MAXSIDE / MAX(w, h);
	in->w = MAX(1, (int)lround(w * s));
	in->h = MAX(1, (int)lround(h * s));
	if (in->contain) {
		kb = MAX((double)j->tw / w, (double)j->th / h) / WP_BLUR_DIV
			* MAX(1.0, wallpaper_mode == 1 ? wallpaper_overscan : 1.0);
		in->bw = MAX(1, (int)lround(w * MIN(1.0, kb)));
		in->bh = MAX(1, (int)lround(h * MIN(1.0, kb)));
	}

	ok = wp_scale_init(&img, w, h, in->w, in->h);
	if (!ok || (in->contain && !wp_scale_init(&blur, w, h, in->bw, in->bh)))
		in->bw = in->bh = 0;
	for (y = 0; ok && y < h; y++) {
		if (!(row = wp_src_row(&src))) {
			fprintf(stderr, "lilith: wallpaper %s: corrupt image\n", j->path);
			ok = 0;
			corrupt = 1;
			break;
		}
		wp_scale_row(&img, y, row, n);
		if (in->bw > 0)
			wp_scale_row(&blur, y, row, n);
	}
	wp_src_close(&src);
	j->px = wp_scale_finish(&img, ok);
	if (in->bw > 0 && (j->blur = wp_scale_finish(&blur, j->px != NULL)))
		wp_blur(j->blur, in->bw, in->bh);
	else
		in->bw = in->bh = 0;
	if (!j->px) {
		if (!corrupt)
			fprintf(stderr, "lilith: wallpaper %s: out of memory\n", j->path);
		return;
	}

	if ((rule = wp_focus_rule(j->path))) {
		in->fx = MIN(1.0, MAX(0.0, rule->x));
		in->fy = MIN(1.0, MAX(0.0, rule->y));
	} else if (!in->contain) {
		wp_focus(j->px, in->w, in->h, &in->fx, &in->fy);
	}
}

static struct wlr_buffer *
wp_buffer(uint32_t *px, int w, int h)
{
	WpBuffer *b = ecalloc(1, sizeof(*b));
	b->px = px;
	wlr_buffer_init(&b->base, &wp_buf_impl, w, h);
	return &b->base;
}

static void *
wp_worker(void *data)
{
	char c = 1;

	wp_prepare(data);
	while (write(wp_pipe[1], &c, 1) < 0 && errno == EINTR)
		;
	return NULL;
}

static void
wp_target(int *tw, int *th)
{
	Monitor *m;
	double mw = 0, mh = 0;

	*tw = *th = 0;
	if (wallpaper_mode == 1 && wallpaper_overscan <= 0.0)
		return;
	wl_list_for_each(m, &mons, link) {
		mw = MAX(mw, m->m.width * (double)m->wlr_output->scale);
		mh = MAX(mh, m->m.height * (double)m->wlr_output->scale);
	}
	if (mw <= 0 || mh <= 0) {
		mw = 3840;
		mh = 2160;
	}
	*tw = (int)ceil(mw);
	*th = (int)ceil(mh);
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
	if (wp_job || !wp_have || !wp_pending || wp_pipe[1] < 0)
		return;
	wp_pending = 0;
	wp_job = ecalloc(1, sizeof(*wp_job));
	*wp_job = wp_want;
	wp_target(&wp_job->tw, &wp_job->th);
	wp_want.tw = wp_job->tw;
	wp_want.th = wp_job->th;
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
wp_request(void)
{
	wp_pending = 1;
	if (!wp_job && !wp_idle && event_loop)
		wp_idle = wl_event_loop_add_idle(event_loop, wp_start, NULL);
}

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
	wp_request();
}

static void wallpaper_update(Monitor *m);
static void wp_install(WpJob *j);

static void
wp_report(const WpJob *j)
{
	const WpInfo *in = &j->info;
	double cover;

	if (in->tw <= 0 || in->contain)
		return;
	cover = MAX((double)in->tw / in->nw, (double)in->th / in->nh);
	if (cover * MAX(1.0, in->over) <= wallpaper_maxupscale && in->over >= wallpaper_overscan - 1e-6)
		return;
	fprintf(stderr, "lilith: wallpaper %s (%dx%d) is small for %dx%d: enlarged %.2fx, "
			"parallax room %.2f of %.2f; full quality needs at least %dx%d\n",
			j->path, in->nw, in->nh, in->tw, in->th, cover * in->over,
			in->over, (double)wallpaper_overscan,
			(int)ceil(in->nw * cover * wallpaper_overscan),
			(int)ceil(in->nh * cover * wallpaper_overscan));
}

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
	if (j->px && wp_same(j, &wp_want)) {
		wp_report(j);
		wp_install(j);
	} else {
		free(j->px);
		free(j->blur);
		if (!wp_same(j, &wp_want))
			wp_pending = 1;
	}
	free(j);
	if (wp_pending) {
		wp_pending = 0;
		wp_request();
	}
	return 0;
}

static void
wp_set_opacity(Monitor *m, float a)
{
	if (m->wp_img)
		wlr_scene_buffer_set_opacity(m->wp_img, a);
	if (m->wp_blur)
		wlr_scene_buffer_set_opacity(m->wp_blur, a);
}

static void
wp_unref(struct wlr_buffer **b)
{
	if (*b)
		wlr_buffer_unlock(*b);
	*b = NULL;
}

static void
wp_wipe_destroy(Monitor *m)
{
	if (m->wp_wipe)
		wlr_scene_node_destroy(&m->wp_wipe->node);
	m->wp_wipe = NULL;
	free(m->wp_pieces);
	m->wp_pieces = NULL;
	m->wp_npieces = 0;
}

static void
wp_fade_finish(void)
{
	Monitor *m;

	if (!wp_fading)
		return;
	wp_fading = wp_wiping = 0;
	wl_list_for_each(m, &mons, link) {
		wp_wipe_destroy(m);
		if (m->wp_old)
			wlr_scene_node_destroy(&m->wp_old->node);
		if (m->wp_old_blur)
			wlr_scene_node_destroy(&m->wp_old_blur->node);
		m->wp_old = m->wp_old_blur = NULL;
		wp_set_opacity(m, 1.0f);
		fx_wallpaper_changed(m);
	}
	wp_unref(&wp_old_tex);
	wp_unref(&wp_old_tex_blur);
}

static int
wp_fade_timeout(void *data)
{
	wp_fade_finish();
	return 0;
}

static struct wlr_scene_buffer *
wp_node(struct wlr_scene_tree *parent, struct wlr_buffer *img)
{
	struct wlr_scene_buffer *b;

	if (!img)
		return NULL;
	if ((b = wlr_scene_buffer_create(parent, img)))
		wlr_scene_buffer_set_filter_mode(b, WLR_SCALE_FILTER_BILINEAR);
	return b;
}

static struct wlr_buffer *
wp_upload(uint32_t *px, int w, int h)
{
	struct wlr_buffer *src;
	struct wlr_client_buffer *cb;

	if (!px)
		return NULL;
	src = wp_buffer(px, w, h);
	if (drw && (cb = wlr_client_buffer_create(src, drw))) {
		wlr_buffer_drop(src);
		return &cb->base;
	}
	wlr_buffer_lock(src);
	wlr_buffer_drop(src);
	return src;
}

static void
wp_wipe_create(Monitor *m)
{
	struct wlr_buffer *tex[2] = { wp_old_tex_blur, wp_old_tex };
	struct wlr_scene_buffer *old[2] = { m->wp_old_blur, m->wp_old };
	int l, i, n = 0;

	if (!(m->wp_wipe = wlr_scene_tree_create(wallpaper_layer)))
		return;
	m->wp_pieces = ecalloc(2 * WP_WIPE_BANDS * (WP_WIPE_STRIPS + 1), sizeof(*m->wp_pieces));
	for (l = 0; l < 2; l++) {
		if (!old[l] || !tex[l])
			continue;
		for (i = 0; i < WP_WIPE_BANDS * (WP_WIPE_STRIPS + 1); i++)
			m->wp_pieces[n++] = wp_node(m->wp_wipe, tex[l]);
	}
	m->wp_npieces = n;
}

static void
wp_piece(Monitor *m, struct wlr_scene_buffer *pc, int layer,
		int x0, int y0, int x1, int y1, float a)
{
	const struct wlr_box *g = &m->wp_gbox[layer];
	const struct wlr_fbox *gs = &m->wp_gsrc[layer];
	struct wlr_fbox src;

	if (!pc)
		return;
	x0 = MAX(x0, g->x);
	y0 = MAX(y0, g->y);
	x1 = MIN(x1, g->x + g->width);
	y1 = MIN(y1, g->y + g->height);
	if (x1 <= x0 || y1 <= y0 || a <= 0.0f) {
		wlr_scene_node_set_enabled(&pc->node, 0);
		return;
	}
	src.x = gs->x + (x0 - g->x) * gs->width / g->width;
	src.y = gs->y + (y0 - g->y) * gs->height / g->height;
	src.width = (x1 - x0) * gs->width / g->width;
	src.height = (y1 - y0) * gs->height / g->height;
	wlr_scene_node_set_enabled(&pc->node, 1);
	wlr_scene_node_set_position(&pc->node, m->m.x + x0, m->m.y + y0);
	wlr_scene_buffer_set_source_box(pc, &src);
	wlr_scene_buffer_set_dest_size(pc, x1 - x0, y1 - y0);
	wlr_scene_buffer_set_opacity(pc, a);
}

static void
wp_wipe_layout(Monitor *m)
{
	double mw = m->m.width, mh = m->m.height, w = mh / WP_WIPE_BANDS, e, p, front;
	int xs[WP_WIPE_STRIPS + 2], b, k, l, n = 0, y0, y1;

	if (!m->wp_wipe)
		return;
	e = WP_WIPE_STRIPS * w;
	p = -e + wp_progress * (mw + WP_WIPE_BANDS * w + e);
	for (l = 0; l < 2; l++) {
		if (!(l ? m->wp_old : m->wp_old_blur))
			continue;
		for (b = 0; b < WP_WIPE_BANDS; b++) {
			y0 = (int)lround(b * w);
			y1 = (int)lround((b + 1) * w);
			front = p - b * w;
			for (k = 0; k <= WP_WIPE_STRIPS; k++)
				xs[k] = (int)lround(MIN(mw, MAX(0.0, front + k * w)));
			xs[WP_WIPE_STRIPS + 1] = (int)mw;
			for (k = 0; k <= WP_WIPE_STRIPS && n < m->wp_npieces; k++, n++)
				wp_piece(m, m->wp_pieces[n], l, xs[k], y0, xs[k + 1], y1,
						(float)MIN(1.0, (k + 0.5) / WP_WIPE_STRIPS));
		}
	}
}

static void
wp_install(WpJob *j)
{
	Monitor *m;
	int anim = wallpaper_fade > 0.0 && wp_shown;

	wp_fade_finish();
	wp_old_tex = wp_tex;
	wp_old_tex_blur = wp_tex_blur;
	wp_tex = wp_upload(j->px, j->info.w, j->info.h);
	wp_tex_blur = wp_upload(j->blur, j->info.bw, j->info.bh);
	j->px = j->blur = NULL;
	wp_prev = wp_cur;
	wp_cur = j->info;
	wp_shown = 1;
	wp_fading = 1;
	wp_wiping = anim && wallpaper_transition == 1;
	wp_progress = 0.0;
	wl_list_for_each(m, &mons, link) {
		m->wp_old = m->wp_img;
		m->wp_old_blur = m->wp_blur;
		m->wp_blur = wp_node(wallpaper_layer, wp_tex_blur);
		m->wp_img = wp_node(wallpaper_layer, wp_tex);
		if (wp_wiping && (m->wp_old || m->wp_old_blur))
			wp_wipe_create(m);
		else if (anim)
			wp_set_opacity(m, 0.0f);
		m->wp_valid = 0;
		wallpaper_update(m);
		wlr_output_schedule_frame(m->wlr_output);
	}
	if (!anim) {
		wp_fade_finish();
		return;
	}
	wp_fade_start = lilith_monotonic_ms();
	if (wp_fade_timer)
		wl_event_source_timer_update(wp_fade_timer,
				(int)(wallpaper_fade * 1000.0) + 100);
}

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
	t = MAX(0.0, t);
	if (wp_wiping) {
		wp_progress = bezier_ease(wallpaper_wipebezier, t);
		wp_wipe_layout(m);
	} else {
		wp_progress = bezier_ease(wallpaper_fadebezier, t);
		wp_set_opacity(m, (float)wp_progress);
	}
	fx_wallpaper_changed(m);
	wlr_output_schedule_frame(m->wlr_output);
}

static void
wallpaper_init(void)
{
	int i;

	mallopt(M_MMAP_THRESHOLD, 4 << 20);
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
wallpaper_gpureset(void)
{
	if (wp_have)
		wp_request();
}

static void
wallpaper_mon_create(Monitor *m)
{
	m->wp_bg = wlr_scene_rect_create(wallpaper_layer, 0, 0, wallpaper_bgcolor);
	m->wp_blur = wp_node(wallpaper_layer, wp_tex_blur);
	m->wp_img = wp_node(wallpaper_layer, wp_tex);
	m->wp_old = m->wp_old_blur = NULL;
	m->wp_wipe = NULL;
	m->wp_pieces = NULL;
	m->wp_npieces = 0;
	m->wp_valid = 0;
}

static void
wallpaper_mon_destroy(Monitor *m)
{
	struct wlr_scene_buffer **b[] = { &m->wp_img, &m->wp_old, &m->wp_blur, &m->wp_old_blur };
	size_t i;

	wp_wipe_destroy(m);
	for (i = 0; i < LENGTH(b); i++) {
		if (*b[i])
			wlr_scene_node_destroy(&(*b[i])->node);
		*b[i] = NULL;
	}
	if (m->wp_bg)
		wlr_scene_node_destroy(&m->wp_bg->node);
	m->wp_bg = NULL;
}

static void
wallpaper_cleanup(void)
{
	Monitor *m;

	wl_list_for_each(m, &mons, link)
		wallpaper_mon_destroy(m);
	wp_unref(&wp_tex);
	wp_unref(&wp_tex_blur);
	wp_unref(&wp_old_tex);
	wp_unref(&wp_old_tex_blur);
}

static double
wp_soft(double v, double h)
{
	return h > 0.0 ? h * tanh(v / h) : 0.0;
}

static double
wp_axis(double pw, double wd, double f, double t)
{
	double c, lo;

	if (wd <= pw) {
		c = (pw - wd) / 2.0;
		return c + (wallpaper_edge ? wp_soft(t, c * 0.3) : t);
	}
	lo = pw - wd;
	c = MIN(0.0, MAX(lo, pw / 2.0 - f * wd));
	if (wallpaper_edge == 2)
		return c + wp_soft(t, t > 0.0 ? -c : c - lo);
	if (wallpaper_edge)
		return MIN(0.0, MAX(lo, c + t));
	return c + t;
}

static void
wp_place(Monitor *m, struct wlr_scene_buffer *node, double iw, double ih,
		double kx, double ky, double x0, double y0,
		struct wlr_box *gb, struct wlr_fbox *gs)
{
	struct wlr_box *mb = &m->m;
	struct wlr_fbox src;
	double sc = (double)m->wlr_output->scale;
	double pw = mb->width * sc, ph = mb->height * sc, wd = iw * kx, hd = ih * ky;
	int dx0, dy0, dx1, dy1;

	dx0 = (int)lround(MAX(0.0, x0) / sc);
	dy0 = (int)lround(MAX(0.0, y0) / sc);
	dx1 = (int)lround(MIN(pw, x0 + wd) / sc);
	dy1 = (int)lround(MIN(ph, y0 + hd) / sc);
	if (gb)
		*gb = (struct wlr_box){0};
	if (dx1 <= dx0 || dy1 <= dy0) {
		wlr_scene_node_set_enabled(&node->node, 0);
		return;
	}
	src.x = MAX(0.0, ((double)dx0 * sc - x0) / kx);
	src.y = MAX(0.0, ((double)dy0 * sc - y0) / ky);
	src.width  = MIN(iw, ((double)dx1 * sc - x0) / kx) - src.x;
	src.height = MIN(ih, ((double)dy1 * sc - y0) / ky) - src.y;

	wlr_scene_node_set_enabled(&node->node, 1);
	wlr_scene_node_set_position(&node->node, mb->x + dx0, mb->y + dy0);
	wlr_scene_buffer_set_source_box(node, &src);
	wlr_scene_buffer_set_dest_size(node, dx1 - dx0, dy1 - dy0);
	if (gb) {
		*gb = (struct wlr_box){ dx0, dy0, dx1 - dx0, dy1 - dy0 };
		*gs = src;
	}
}

static void
wp_show(Monitor *m, struct wlr_scene_buffer *img, struct wlr_scene_buffer *blur,
		const WpInfo *in, double zs, double tx, double ty, int old)
{
	double sc = (double)m->wlr_output->scale;
	double pw = m->m.width * sc, ph = m->m.height * sc;
	double iw = in->w, ih = in->h, cover, k, kx, ky, x0, y0;

	if (blur && in->bw > 0) {
		cover = MAX(pw / in->bw, ph / in->bh);
		k = cover;
		if (wallpaper_mode == 1)
			k = MAX(cover, cover * MAX(1.0, wallpaper_overscan) * zs);
		wp_place(m, blur, in->bw, in->bh, k, k,
				wp_axis(pw, in->bw * k, 0.5, tx), wp_axis(ph, in->bh * k, 0.5, ty),
				old ? &m->wp_gbox[0] : NULL, old ? &m->wp_gsrc[0] : NULL);
		if (old && m->wp_wipe)
			wlr_scene_node_set_enabled(&blur->node, 0);
	} else if (old) {
		m->wp_gbox[0] = (struct wlr_box){0};
	}
	if (!img) {
		if (old)
			m->wp_gbox[1] = (struct wlr_box){0};
		return;
	}

	cover = MAX(pw / iw, ph / ih);
	if (in->contain)
		k = MIN(pw / iw, ph / ih);
	else if (wallpaper_mode == 0)
		k = cover;
	else if (in->over > 0.0)
		k = cover * in->over * zs;
	else
		k = zs;
	if (wallpaper_mode == 1 && wallpaper_edge && !in->contain)
		k = MAX(k, cover);

	if (wallpaper_mode == 0 && wallpaper_fit != 0 && wallpaper_fit != 1) {
		kx = pw / iw;
		ky = ph / ih;
		x0 = y0 = 0.0;
	} else {
		if (fabs(k - 1.0) < 0.005)
			k = 1.0;
		kx = ky = k;
		x0 = wp_axis(pw, iw * k, in->fx, tx);
		y0 = wp_axis(ph, ih * k, in->fy, ty);
		if (k == 1.0) {
			x0 = round(x0);
			y0 = round(y0);
		}
	}
	if (old) {
		wp_place(m, img, iw, ih, kx, ky, x0, y0, &m->wp_gbox[1], &m->wp_gsrc[1]);
		if (m->wp_wipe)
			wlr_scene_node_set_enabled(&img->node, 0);
		return;
	}
	m->wp_k = kx;
	m->wp_ox = x0 / sc;
	m->wp_oy = y0 / sc;
	wp_place(m, img, iw, ih, kx, ky, x0, y0, NULL, NULL);
}

static void
wallpaper_update(Monitor *m)
{
	struct wlr_box *mb = &m->m;
	double sc, zoom, tx, ty;
	int tw, th;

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
	if (wp_have && (memcmp(mb, &m->wp_box, sizeof(*mb)) || fabs(sc - m->wp_scale) > 1e-9)) {
		wp_target(&tw, &th);
		if (tw != wp_want.tw || th != wp_want.th)
			wp_request();
	}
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
	zoom = wallpaper_mode == 1 ? pow(zoom, wallpaper_zoom_strength) : 1.0;
	if (m->wp_old || m->wp_old_blur)
		wp_show(m, m->wp_old, m->wp_old_blur, &wp_prev, zoom, tx * sc, ty * sc, 1);
	if (m->wp_img)
		wp_show(m, m->wp_img, m->wp_blur, &wp_cur, zoom, tx * sc, ty * sc, 0);
	wp_wipe_layout(m);
}

static inline void
wallpaper_transform(Monitor *m, float *scale, float *ox, float *oy)
{
	*scale = (float)m->wp_k;
	*ox = (float)m->wp_ox;
	*oy = (float)m->wp_oy;
}
