/*
 * Cage: A Wayland kiosk.
 *
 * Copyright (C) 2018-2021 Jente Hidskes
 *
 * See the LICENSE file accompanying this file.
 */

#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wayland-server-core.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_output.h>
#include <wlr/types/wlr_scene.h>

#include "output.h"
#include "seat.h"
#include "server.h"
#include "view.h"
#if CAGE_HAS_XWAYLAND
#include "xwayland.h"
#endif

char *
view_get_title(struct cg_view *view)
{
	const char *title = view->impl->get_title(view);
	if (!title) {
		return NULL;
	}
	return strndup(title, strlen(title));
}

bool
view_is_primary(struct cg_view *view)
{
	return view->impl->is_primary(view);
}

bool
view_is_transient_for(struct cg_view *child, struct cg_view *parent)
{
	return child->impl->is_transient_for(child, parent);
}

void
view_activate(struct cg_view *view, bool activate)
{
	view->impl->activate(view, activate);
	wlr_foreign_toplevel_handle_v1_set_activated(view->foreign_toplevel_handle, activate);
}

static bool
view_extends_output_layout(struct cg_view *view, struct wlr_box *layout_box)
{
	int width, height;
	view->impl->get_geometry(view, &width, &height);

	return (layout_box->height < height || layout_box->width < width);
}

static void
view_maximize(struct cg_view *view, struct wlr_box *layout_box)
{
	view->lx = layout_box->x;
	view->ly = layout_box->y;

	if (view->scene_tree) {
		wlr_scene_node_set_position(&view->scene_tree->node, view->lx, view->ly);
	}

	view->impl->maximize(view, layout_box->width, layout_box->height);
}

static void
view_center(struct cg_view *view, struct wlr_box *layout_box)
{
	int width, height;
	view->impl->get_geometry(view, &width, &height);

	view->lx = (layout_box->width - width) / 2;
	view->ly = (layout_box->height - height) / 2;
	if (view_output(view)) {
		view->lx += layout_box->x;
		view->ly += layout_box->y;
	}

	if (view->scene_tree) {
		wlr_scene_node_set_position(&view->scene_tree->node, view->lx, view->ly);
	}
}

bool
view_on_right(struct cg_view *view)
{
	const struct cg_dual *dual = &view->server->dual;
	if (dual->app_id) {
		const char *id = view->impl->get_app_id(view);
		return id && strcmp(id, dual->app_id) == 0;
	}
	if (dual->count < 2) {
		return false;
	}
	pid_t pid = view->impl->get_pid(view);
	return pid > 0 && getpgid(pid) == dual->routes[1].group;
}

size_t
view_route_index(struct cg_view *view)
{
	if (view->route_known) {
		return view->route_index;
	}
	const struct cg_dual *dual = &view->server->dual;
	pid_t pid = view->impl->get_pid(view);
	pid_t group = pid > 0 ? getpgid(pid) : -1;
	for (size_t i = 0; i < dual->count; i++) {
		if (dual->routes[i].group > 0 && dual->routes[i].group == group) {
			view->route_known = true;
			view->route_index = i;
			return i;
		}
	}
	return 0;
}

struct wlr_output *
view_output(struct cg_view *view)
{
	if (view->server->dual.explicit_routes) {
		return output_by_name(view->server, view->server->dual.routes[view_route_index(view)].output);
	}
	if (view->server->dual.enabled) {
		return output_dual_target(view->server, view_on_right(view));
	}
	if (!view->server->span_outputs && (view->server->terminal_mode || view->server->safe_launch ||
	    view->server->dual.primary)) {
		return output_primary_target(view->server);
	}
	return NULL;
}

void
view_layout_box(struct cg_view *view, struct wlr_box *box)
{
	wlr_output_layout_get_box(view->server->output_layout, view_output(view), box);
}

void
view_position(struct cg_view *view)
{
	if (view->server->dual.explicit_routes && view->scene_tree) {
		bool visible = view_output(view) != NULL;
		wlr_scene_node_set_enabled(&view->scene_tree->node, visible);
		if (!visible) {
			return;
		}
	}
	struct wlr_box layout_box;
	view_layout_box(view, &layout_box);

	if (view_is_primary(view) || view_extends_output_layout(view, &layout_box)) {
		view_maximize(view, &layout_box);
	} else {
		view_center(view, &layout_box);
	}
}

void
view_position_all(struct cg_server *server)
{
	struct cg_view *view;
	wl_list_for_each (view, &server->views, link) {
		view_position(view);
	}
}

void
view_unmap(struct cg_view *view)
{
	struct cg_server *server = view->server;
	struct wlr_output *old_output = view_output(view);
	struct cg_view *focused = seat_get_focus(server->seat);
	if (view->picker_view && focused == view) {
		server->dual.routes[view->route_index].want_focus = true;
	}
	bool recover_focus = server->dual.enabled &&
		(!focused || focused == view);
	wl_list_remove(&view->link);

	wl_list_remove(&view->request_activate.link);
	wl_list_remove(&view->request_close.link);
	wlr_foreign_toplevel_handle_v1_destroy(view->foreign_toplevel_handle);
	view->foreign_toplevel_handle = NULL;

	wlr_scene_node_destroy(&view->scene_tree->node);

	view->wlr_surface->data = NULL;
	view->wlr_surface = NULL;
	dual_view_unmapped(&server->dual, old_output);
	if (recover_focus) {
		if (server->seat->seat->capabilities & WL_SEAT_CAPABILITY_POINTER) {
			wlr_seat_keyboard_notify_clear_focus(server->seat->seat);
			seat_focus_cursor_output(server->seat);
			return;
		}
		struct cg_view *next;
		wl_list_for_each (next, &server->views, link) {
			if (!next->picker_view && next->scene_tree->node.enabled) {
				seat_set_focus(server->seat, next);
				return;
			}
		}
		wlr_seat_keyboard_notify_clear_focus(server->seat->seat);
	}
}

void
handle_surface_request_activate(struct wl_listener *listener, void *data)
{
	struct cg_view *view = wl_container_of(listener, view, request_activate);

	wlr_scene_node_raise_to_top(&view->scene_tree->node);
	seat_set_focus(view->server->seat, view);
}

void
handle_surface_request_close(struct wl_listener *listener, void *data)
{
	struct cg_view *view = wl_container_of(listener, view, request_close);
	view->impl->close(view);
}

void
view_map(struct cg_view *view, struct wlr_surface *surface)
{
	view->scene_tree = wlr_scene_subsurface_tree_create(&view->server->scene->tree, surface);
	if (!view->scene_tree)
		goto fail;
	view->scene_tree->node.data = view;

	view->wlr_surface = surface;
	surface->data = view;

#if CAGE_HAS_XWAYLAND
	/* We shouldn't position override-redirect windows. They set
	   their own (x,y) coordinates in handle_wayland_surface_map. */
	if (view->type != CAGE_XWAYLAND_VIEW || xwayland_view_should_manage(view))
#endif
	{
		view_position(view);
	}

	if (view->server->dual.enabled) {
		struct wlr_output *output = view_output(view);
		const char *id = view->impl->get_app_id(view);
		wlr_log(WLR_DEBUG, "Dual view %s => %s at %d,%d", id ? id : "(unnamed)",
			output ? output->name : "(no output)", view->lx, view->ly);
	} else if (view_output(view)) {
		wlr_log(WLR_DEBUG, "Primary view => %s at %d,%d", view_output(view)->name, view->lx, view->ly);
	}
	wl_list_insert(&view->server->views, &view->link);
	dual_view_mapped(&view->server->dual, view_output(view));

	view->foreign_toplevel_handle = wlr_foreign_toplevel_handle_v1_create(view->server->foreign_toplevel_manager);
	if (!view->foreign_toplevel_handle)
		goto fail;

	view->request_activate.notify = handle_surface_request_activate;
	wl_signal_add(&view->foreign_toplevel_handle->events.request_activate, &view->request_activate);
	view->request_close.notify = handle_surface_request_close;
	wl_signal_add(&view->foreign_toplevel_handle->events.request_close, &view->request_close);

	struct cg_dual *dual = &view->server->dual;
	if (dual->picker_path) {
		size_t index = view_route_index(view);
		struct cg_route *route = &dual->routes[index];
		if (view->route_known && route->replacement) {
			route->replacement = false;
			if (!route->want_focus && seat_get_focus(view->server->seat)) {
				wlr_log(WLR_DEBUG, "Replacement on %s kept existing keyboard focus", route->output);
				return;
			}
			route->want_focus = false;
		}
	}
	if (dual->enabled && (view->server->seat->seat->capabilities & WL_SEAT_CAPABILITY_POINTER)) {
		struct cg_seat *seat = view->server->seat;
		if (view_output(view) != wlr_output_layout_output_at(view->server->output_layout,
			seat->cursor->x, seat->cursor->y)) {
			seat_focus_cursor_output(seat);
			return;
		}
	}
	seat_set_focus(view->server->seat, view);
	return;

fail:
	wl_resource_post_no_memory(surface->resource);
}

void
view_destroy(struct cg_view *view)
{
	struct cg_server *server = view->server;

	if (view->wlr_surface != NULL) {
		view_unmap(view);
	}

	view->impl->destroy(view);

	if (server->dual.enabled) {
		return;
	}

	/* If there is a previous view in the list, focus that. */
	bool empty = wl_list_empty(&server->views);
	if (!empty) {
		struct cg_view *prev = wl_container_of(server->views.next, prev, link);
		seat_set_focus(server->seat, prev);
	}
}

void
view_init(struct cg_view *view, struct cg_server *server, enum cg_view_type type, const struct cg_view_impl *impl)
{
	view->server = server;
	view->type = type;
	view->impl = impl;
}

struct cg_view *
view_from_wlr_surface(struct wlr_surface *surface)
{
	assert(surface);
	return surface->data;
}
