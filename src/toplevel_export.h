#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include "hyprland-toplevel-export-v1-protocol.h"
#include "hyprland-toplevel-export-v1-protocol.c"

const struct wl_interface zwlr_foreign_toplevel_handle_v1_interface = {
	"zwlr_foreign_toplevel_handle_v1", 3, 0, NULL, 0, NULL,
};

typedef struct {
	struct wl_resource *resource;
	struct wlr_foreign_toplevel_handle_v1 *handle;
	int width, height;
} ExportFrame;

typedef struct {
	struct wlr_render_pass *pass;
	int x, y;
} ExportDraw;

static struct wlr_foreign_toplevel_manager_v1 *ftl_manager;

const struct wlr_drm_format_set *wlr_renderer_get_render_formats(struct wlr_renderer *renderer);

static void
ftl_update(Client *c)
{
	const char *title, *appid;

	if (!c->ftl)
		return;
	title = client_get_title(c);
	appid = client_get_appid(c);
	wlr_foreign_toplevel_handle_v1_set_title(c->ftl, title ? title : "");
	wlr_foreign_toplevel_handle_v1_set_app_id(c->ftl, appid ? appid : "");
}

static void
ftl_map(Client *c)
{
	if (c->ftl || client_is_unmanaged(c))
		return;
	c->ftl = wlr_foreign_toplevel_handle_v1_create(ftl_manager);
	ftl_update(c);
}

static void
ftl_unmap(Client *c)
{
	if (!c->ftl)
		return;
	wlr_foreign_toplevel_handle_v1_destroy(c->ftl);
	c->ftl = NULL;
}

static Client *
ftl_client(struct wlr_foreign_toplevel_handle_v1 *handle)
{
	Client *c;

	if (!handle)
		return NULL;
	wl_list_for_each(c, &clients, link)
		if (c->ftl == handle)
			return c;
	return NULL;
}

static struct wlr_foreign_toplevel_handle_v1 *
ftl_from_resource(struct wl_resource *resource)
{
	Client *c;
	struct wl_resource *r;

	wl_list_for_each(c, &clients, link) {
		if (!c->ftl)
			continue;
		wl_resource_for_each(r, &c->ftl->resources)
			if (r == resource)
				return c->ftl;
	}
	return NULL;
}

static void
export_draw_surface(struct wlr_surface *surface, int sx, int sy, void *data)
{
	ExportDraw *d = data;
	struct wlr_texture *texture = wlr_surface_get_texture(surface);

	if (!texture)
		return;
	wlr_render_pass_add_texture(d->pass, &(struct wlr_render_texture_options){
		.texture = texture,
		.dst_box = { sx - d->x, sy - d->y, surface->current.width, surface->current.height },
		.transform = surface->current.transform,
		.blend_mode = WLR_RENDER_BLEND_MODE_PREMULTIPLIED,
	});
}

static int
export_render(Client *c, struct wlr_buffer *dst, int width, int height)
{
	const struct wlr_drm_format *format;
	struct wlr_dmabuf_attributes dmabuf;
	struct wlr_buffer *target;
	struct wlr_render_pass *pass;
	struct wlr_texture *texture;
	struct wlr_box geom;
	ExportDraw d;
	void *data;
	uint32_t dst_format;
	size_t stride;
	int ok;

	if (dst->width != width || dst->height != height)
		return 0;
	if (wlr_buffer_get_dmabuf(dst, &dmabuf))
		target = wlr_buffer_lock(dst);
	else if (!(format = wlr_drm_format_set_get(wlr_renderer_get_render_formats(drw), DRM_FORMAT_ARGB8888))
			|| !(target = wlr_allocator_create_buffer(alloc, width, height, format)))
		return 0;
	pass = wlr_renderer_begin_buffer_pass(drw, target, NULL);
	if (!pass) {
		if (target == dst)
			wlr_buffer_unlock(target);
		else
			wlr_buffer_drop(target);
		return 0;
	}
	wlr_render_pass_add_rect(pass, &(struct wlr_render_rect_options){
		.box = { 0, 0, width, height },
		.color = { 0, 0, 0, 0 },
		.blend_mode = WLR_RENDER_BLEND_MODE_NONE,
	});
	client_get_geometry(c, &geom);
	d.pass = pass;
	d.x = geom.x;
	d.y = geom.y;
	wlr_surface_for_each_surface(client_surface(c), export_draw_surface, &d);
	ok = wlr_render_pass_submit(pass);
	if (target == dst) {
		wlr_buffer_unlock(target);
		return ok;
	}
	texture = ok ? wlr_texture_from_buffer(drw, target) : NULL;
	ok = texture && wlr_buffer_begin_data_ptr_access(dst, WLR_BUFFER_DATA_PTR_ACCESS_WRITE,
			&data, &dst_format, &stride);
	if (ok) {
		ok = dst_format == DRM_FORMAT_ARGB8888 && wlr_texture_read_pixels(texture,
				&(struct wlr_texture_read_pixels_options){
					.data = data,
					.format = DRM_FORMAT_ARGB8888,
					.stride = (uint32_t)stride,
					.src_box = { 0, 0, width, height },
				});
		wlr_buffer_end_data_ptr_access(dst);
	}
	if (texture)
		wlr_texture_destroy(texture);
	wlr_buffer_drop(target);
	return ok;
}

static void
export_frame_copy(struct wl_client *client, struct wl_resource *resource,
		struct wl_resource *buffer, int32_t ignore_damage)
{
	ExportFrame *f = wl_resource_get_user_data(resource);
	Client *c = ftl_client(f->handle);
	struct wlr_buffer *dst = wlr_buffer_try_from_resource(buffer);
	struct timespec now;
	int ok = c && client_surface(c) && dst && export_render(c, dst, f->width, f->height);

	if (dst)
		wlr_buffer_unlock(dst);
	if (!ok) {
		hyprland_toplevel_export_frame_v1_send_failed(resource);
		return;
	}
	clock_gettime(CLOCK_MONOTONIC, &now);
	hyprland_toplevel_export_frame_v1_send_flags(resource, 0);
	hyprland_toplevel_export_frame_v1_send_damage(resource, 0, 0, (uint32_t)f->width, (uint32_t)f->height);
	hyprland_toplevel_export_frame_v1_send_ready(resource, (uint32_t)((uint64_t)now.tv_sec >> 32),
			(uint32_t)now.tv_sec, (uint32_t)now.tv_nsec);
}

static void
export_frame_destroy(struct wl_client *client, struct wl_resource *resource)
{
	wl_resource_destroy(resource);
}

static void
export_frame_free(struct wl_resource *resource)
{
	free(wl_resource_get_user_data(resource));
}

static const struct hyprland_toplevel_export_frame_v1_interface export_frame_impl = {
	.copy = export_frame_copy,
	.destroy = export_frame_destroy,
};

static void
export_start(struct wl_client *client, struct wl_resource *manager, uint32_t id,
		struct wlr_foreign_toplevel_handle_v1 *handle)
{
	ExportFrame *f = ecalloc(1, sizeof(*f));
	Client *c = ftl_client(handle);
	struct wlr_box geom;

	f->resource = wl_resource_create(client, &hyprland_toplevel_export_frame_v1_interface,
			wl_resource_get_version(manager), id);
	if (!f->resource) {
		free(f);
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(f->resource, &export_frame_impl, f, export_frame_free);
	if (c && client_surface(c) && client_surface(c)->mapped)
		client_get_geometry(c, &geom);
	else
		geom.width = geom.height = 0;
	if (geom.width <= 0 || geom.height <= 0) {
		hyprland_toplevel_export_frame_v1_send_failed(f->resource);
		return;
	}
	f->handle = handle;
	f->width = geom.width;
	f->height = geom.height;
	hyprland_toplevel_export_frame_v1_send_buffer(f->resource, WL_SHM_FORMAT_ARGB8888,
			(uint32_t)f->width, (uint32_t)f->height, (uint32_t)f->width * 4);
	if (wl_resource_get_version(f->resource) < 2)
		return;
	hyprland_toplevel_export_frame_v1_send_linux_dmabuf(f->resource, DRM_FORMAT_ARGB8888,
			(uint32_t)f->width, (uint32_t)f->height);
	hyprland_toplevel_export_frame_v1_send_buffer_done(f->resource);
}

static void
export_capture(struct wl_client *client, struct wl_resource *manager, uint32_t id,
		int32_t overlay_cursor, uint32_t handle)
{
	export_start(client, manager, id, NULL);
}

static void
export_capture_handle(struct wl_client *client, struct wl_resource *manager, uint32_t id,
		int32_t overlay_cursor, struct wl_resource *handle)
{
	export_start(client, manager, id, ftl_from_resource(handle));
}

static void
export_manager_destroy(struct wl_client *client, struct wl_resource *resource)
{
	wl_resource_destroy(resource);
}

static const struct hyprland_toplevel_export_manager_v1_interface export_manager_impl = {
	.capture_toplevel = export_capture,
	.destroy = export_manager_destroy,
	.capture_toplevel_with_wlr_toplevel_handle = export_capture_handle,
};

static void
export_bind(struct wl_client *client, void *data, uint32_t version, uint32_t id)
{
	struct wl_resource *resource = wl_resource_create(client,
			&hyprland_toplevel_export_manager_v1_interface, (int)version, id);

	if (!resource) {
		wl_client_post_no_memory(client);
		return;
	}
	wl_resource_set_implementation(resource, &export_manager_impl, NULL, NULL);
}

static void
toplevel_export_setup(void)
{
	ftl_manager = wlr_foreign_toplevel_manager_v1_create(dpy);
	wl_global_create(dpy, &hyprland_toplevel_export_manager_v1_interface, 2, NULL, export_bind);
}
