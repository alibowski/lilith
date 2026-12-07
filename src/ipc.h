#ifndef LILITH_IPC
#define LILITH_IPC 1
#endif

#if LILITH_IPC
#include <limits.h>
#include <sys/stat.h>

static char ipc_dir[4096];
static int ipc_fd = -1;
static struct wl_event_source *ipc_src;
static char ipc_buf[512];
static size_t ipc_len;
static char *ipc_state;
static size_t ipc_statelen;

static int ipc_event(int fd, uint32_t mask, void *data);

static void
ipc_open(void)
{
	char path[4200];

	snprintf(path, sizeof(path), "%s/cmd", ipc_dir);
	ipc_len = 0;
	if ((ipc_fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC)) < 0)
		return;
	ipc_src = wl_event_loop_add_fd(event_loop, ipc_fd, WL_EVENT_READABLE,
			ipc_event, NULL);
}

static void
ipc_close(void)
{
	if (ipc_src)
		wl_event_source_remove(ipc_src);
	if (ipc_fd >= 0)
		close(ipc_fd);
	ipc_src = NULL;
	ipc_fd = -1;
}

static Client *
ipc_client(unsigned long id)
{
	Client *c;

	wl_list_for_each(c, &clients, link)
		if (c->id == id && c->mon)
			return c;
	return NULL;
}

static void
ipc_focus(unsigned long id)
{
	Client *c;
	Arg arg;

	wl_list_for_each(c, &clients, link) {
		if (c->id != id || !c->mon)
			continue;
		selmon = c->mon;
		if (c->minimized) {
			winctl_restore(c);
			pantoclient(c);
			return;
		}
		if (!VISIBLEON(c, c->mon) && (c->tags & TAGMASK)) {
			arg.ui = c->tags & TAGMASK & -(c->tags & TAGMASK);
			view(&arg);
		}
		focusclient(c, 1);
		pantoclient(c);
		printstatus();
		return;
	}
}

static void
ipc_run(char *line)
{
	static const struct {
		const char *name;
		void (*func)(const Arg *);
		int tagarg;
	} cmds[] = {
		{ "view",             view,             1 },
		{ "toggleview",       toggleview,       1 },
		{ "tag",              tag,              1 },
		{ "killclient",       killclient,       0 },
		{ "zoomfit",          zoomfit,          0 },
		{ "homecanvas",       homecanvas,       0 },
		{ "togglebar",        togglebar,        0 },
		{ "togglefullscreen", togglefullscreen, 0 },
		{ "togglemaximize", togglemaximize, 0 },
	};
	char *cmd, *num, *end, *save = NULL;
	Arg arg = {0};
	long n = 0;
	size_t i;

	if (!(cmd = strtok_r(line, " \t\r", &save)))
		return;
	num = strtok_r(NULL, " \t\r", &save);
	if (!strcmp(cmd, "focus")) {
		unsigned long id;
		if (!num || !(id = strtoul(num, &end, 10)) || *end || id > UINT_MAX)
			return;
		ipc_focus(id);
		return;
	}
	if (!strcmp(cmd, "appearance")) {
		int radius = live_radius, outerpx = (int)live_outerpx;
		double shadow = (live_shadow & 0xff) / 255.0, v;
		char *key = num, *val;
		for (; key && (val = strtok_r(NULL, " \t\r", &save));
				key = strtok_r(NULL, " \t\r", &save)) {
			v = strtod(val, &end);
			if (*end || v < 0 || v > 1000)
				return;
			if (!strcmp(key, "radius"))
				radius = (int)lround(v);
			else if (!strcmp(key, "border"))
				outerpx = (int)lround(v);
			else if (!strcmp(key, "shadow"))
				shadow = v;
			else
				return;
		}
		fx_set_appearance(radius, outerpx, shadow);
		return;
	}
	if (!strcmp(cmd, "place")) {
		char *xs = strtok_r(NULL, " \t\r", &save), *ys = strtok_r(NULL, " \t\r", &save);
		unsigned long id;
		Client *c;
		struct wlr_box geo;
		if (!num || !xs || !ys || !(id = strtoul(num, &end, 10)) || *end || !(c = ipc_client(id)))
			return;
		geo = c->geom;
		geo.x = (int)strtol(xs, &end, 10);
		if (*end)
			return;
		geo.y = (int)strtol(ys, &end, 10);
		if (*end)
			return;
		c->isfloating = 1;
		resize(c, geo, 0);
		return;
	}
	if (!strcmp(cmd, "zoom")) {
		if (!num || !(arg.f = strtof(num, &end)) || *end)
			return;
		zoom(&arg);
		return;
	}
	if (!strcmp(cmd, "minimize") || !strcmp(cmd, "restore")) {
		unsigned long id = 0;
		Client *c = NULL;
		if (num && (!(id = strtoul(num, &end, 10)) || *end || !(c = ipc_client(id))))
			return;
		if (cmd[0] == 'm') {
			if (!c && selmon)
				c = focustop(selmon);
			winctl_minimize(c);
		} else if (c) {
			winctl_restore(c);
			winctl_reveal(c);
		} else {
			restoreminimized(&arg);
		}
		return;
	}
	for (i = 0; i < LENGTH(cmds); i++) {
		if (strcmp(cmd, cmds[i].name))
			continue;
		if (cmds[i].tagarg) {
			if (!num)
				return;
			n = strtol(num, &end, 10);
			if (*end || n < 1 || n > TAGCOUNT)
				return;
			arg.ui = 1u << (n - 1);
		}
		if (!selmon)
			return;
		cmds[i].func(&arg);
		return;
	}
}

static int
ipc_event(int fd, uint32_t mask, void *data)
{
	ssize_t n;
	char *nl;

	while ((n = read(fd, ipc_buf + ipc_len, sizeof(ipc_buf) - 1 - ipc_len)) > 0) {
		ipc_len += n;
		ipc_buf[ipc_len] = '\0';
		while ((nl = strchr(ipc_buf, '\n'))) {
			*nl = '\0';
			ipc_run(ipc_buf);
			ipc_len -= nl + 1 - ipc_buf;
			memmove(ipc_buf, nl + 1, ipc_len + 1);
		}
		if (ipc_len == sizeof(ipc_buf) - 1)
			ipc_len = 0;
	}
	if (n == 0 || (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR))) {
		ipc_close();
		ipc_open();
	}
	return 0;
}

static void
ipc_init(void)
{
	const char *dir = getenv("LILITH_IPC_DIR"), *rt = getenv("XDG_RUNTIME_DIR");
	char path[4200];
	struct stat st;

	if (dir && *dir)
		snprintf(ipc_dir, sizeof(ipc_dir), "%s", dir);
	else if (rt && *rt)
		snprintf(ipc_dir, sizeof(ipc_dir), "%s/lilith", rt);
	else
		return;
	if (mkdir(ipc_dir, 0700) < 0 && errno != EEXIST) {
		ipc_dir[0] = '\0';
		return;
	}
	snprintf(path, sizeof(path), "%s/cmd", ipc_dir);
	if (stat(path, &st) == 0 && !S_ISFIFO(st.st_mode))
		unlink(path);
	if (mkfifo(path, 0600) < 0 && errno != EEXIST)
		return;
	ipc_open();
}

static void
ipc_cleanup(void)
{
	char path[4200];

	ipc_close();
	free(ipc_state);
	ipc_state = NULL;
	ipc_statelen = 0;
	if (!ipc_dir[0])
		return;
	snprintf(path, sizeof(path), "%s/state.json", ipc_dir);
	unlink(path);
}

static void
ipc_jsonstr(FILE *f, const char *s)
{
	fputc('"', f);
	for (; s && *s; s++) {
		unsigned char ch = *s;
		if (ch == '"' || ch == '\\')
			fprintf(f, "\\%c", ch);
		else if (ch == '\n')
			fputs("\\n", f);
		else if (ch == '\t')
			fputs("\\t", f);
		else if (ch < 0x20)
			fprintf(f, "\\u%04x", ch);
		else
			fputc(ch, f);
	}
	fputc('"', f);
}

static void
ipc_writestate(void)
{
	char tmp[4200], path[4200], *buf = NULL;
	size_t len = 0, off;
	ssize_t n;
	uint32_t occ = 0, urg = 0, ts;
	Client *c, *sel;
	Monitor *m = selmon;
	FILE *f;
	int i, fd;

	if (!ipc_dir[0] || !m)
		return;
	if (!(f = open_memstream(&buf, &len)))
		return;

	wl_list_for_each(c, &clients, link) {
		if (c->mon != m)
			continue;
		occ |= c->tags;
		if (c->isurgent)
			urg |= c->tags;
	}
	ts = m->tagset[m->seltags];
	sel = focustop(m);

	fputs("{\"monitor\":", f);
	ipc_jsonstr(f, m->wlr_output->name);
	fputs(",\"tags\":[", f);
	for (i = 0; i < TAGCOUNT; i++)
		fprintf(f, "%s{\"id\":%d,\"selected\":%s,\"occupied\":%s,\"urgent\":%s}",
			i ? "," : "", i + 1,
			ts & (1u << i) ? "true" : "false",
			occ & (1u << i) ? "true" : "false",
			urg & (1u << i) ? "true" : "false");
	fputs("],\"title\":", f);
	ipc_jsonstr(f, sel ? client_get_title(sel) : "");
	fputs(",\"appid\":", f);
	ipc_jsonstr(f, sel ? client_get_appid(sel) : "");
	fprintf(f, ",\"fullscreen\":%s,\"zoom\":%.3f,\"clients\":[",
		sel && sel->isfullscreen ? "true" : "false", m->zoom_target);
	i = 0;
	wl_list_for_each(c, &clients, link) {
		if (c->mon != m || !c->id)
			continue;
		fprintf(f, "%s{\"id\":%u,\"appid\":", i++ ? "," : "", c->id);
		ipc_jsonstr(f, client_get_appid(c));
		fputs(",\"title\":", f);
		ipc_jsonstr(f, client_get_title(c));
		fprintf(f, ",\"focused\":%s,\"minimized\":%s,\"tags\":%"PRIu32"}",
			c == sel ? "true" : "false", c->minimized ? "true" : "false", c->tags);
	}
	fputs("]}\n", f);
	if (fclose(f) != 0) {
		free(buf);
		return;
	}

	if (ipc_state && len == ipc_statelen && !memcmp(buf, ipc_state, len)) {
		free(buf);
		return;
	}

	snprintf(path, sizeof(path), "%s/state.json", ipc_dir);
	snprintf(tmp, sizeof(tmp), "%s/.state.json.tmp", ipc_dir);
	if ((fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600)) < 0) {
		free(buf);
		return;
	}
	for (off = 0; off < len; off += (size_t)n)
		if ((n = write(fd, buf + off, len - off)) <= 0)
			break;
	if (close(fd) == 0 && off == len && rename(tmp, path) == 0) {
		free(ipc_state);
		ipc_state = buf;
		ipc_statelen = len;
	} else {
		unlink(tmp);
		free(buf);
	}
}
#else
static void ipc_init(void) {}
static void ipc_cleanup(void) {}
static void ipc_writestate(void) {}
#endif
