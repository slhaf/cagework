/* SPDX-License-Identifier: MIT */
#include <stdlib.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_scene.h>

#include "seat.h"
#include "text_input.h"

struct cg_text_input {
	struct cg_text_input_relay *relay;
	struct wlr_text_input_v3 *input;
	struct wl_list link;
	struct wl_listener enable, commit, disable, destroy;
};

struct cg_input_popup {
	struct cg_text_input_relay *relay;
	struct wlr_input_popup_surface_v2 *popup;
	struct wlr_scene_tree *tree;
	struct wlr_box last_caret;
	bool has_caret;
	struct wl_list link;
	struct wl_listener commit, destroy;
};

static void
position_popup(struct cg_input_popup *popup)
{
	struct cg_text_input_relay *relay = popup->relay;
	struct cg_view *view = seat_get_focus(relay->server->seat);
	int vx, vy;

	if (!relay->active || !view || !view->scene_tree ||
	    !wlr_scene_node_coords(&view->scene_tree->node, &vx, &vy)) {
		popup->tree->node.data = NULL;
		popup->has_caret = false;
		wlr_scene_node_set_enabled(&popup->tree->node, false);
		return;
	}

	struct wlr_text_input_v3_state *state = &relay->active->current;
	struct wlr_box caret = {0};
	if (state->features & WLR_TEXT_INPUT_V3_FEATURE_CURSOR_RECTANGLE) {
		caret = state->cursor_rectangle;
	}
	int cx = vx + caret.x, cy = vy + caret.y;
	int x = cx, y = cy + caret.height;
	int width = popup->popup->surface->current.width;
	int height = popup->popup->surface->current.height;
	struct wlr_output_layout *layout = relay->server->output_layout;
	struct wlr_output *output = wlr_output_layout_output_at(layout, cx, cy);
	if (output) {
		struct wlr_box box;
		wlr_output_layout_get_box(layout, output, &box);
		if (y + height > box.y + box.height && cy - height >= box.y) {
			y = cy - height;
		}
		if (x + width > box.x + box.width) {
			x = box.x + box.width - width;
		}
		if (x < box.x) {
			x = box.x;
		}
	}
	/* Candidate clicks retain the application view's keyboard focus. */
	popup->tree->node.data = view;
	wlr_scene_node_set_position(&popup->tree->node, x, y);
	wlr_scene_node_raise_to_top(&popup->tree->node);
	wlr_scene_node_set_enabled(&popup->tree->node, true);

	if (state->features & WLR_TEXT_INPUT_V3_FEATURE_CURSOR_RECTANGLE) {
		caret.x = cx - x;
		caret.y = cy - y;
		if (!popup->has_caret || !wlr_box_equal(&popup->last_caret, &caret)) {
			popup->last_caret = caret;
			popup->has_caret = true;
			wlr_input_popup_surface_v2_send_text_input_rectangle(popup->popup, &caret);
		}
	} else {
		popup->has_caret = false;
	}
}

static void
update_popups(struct cg_text_input_relay *relay)
{
	struct cg_input_popup *popup;
	wl_list_for_each (popup, &relay->popups, link) {
		position_popup(popup);
	}
}

static void
set_active(struct cg_text_input_relay *relay, struct wlr_text_input_v3 *input)
{
	if (relay->active != input) {
		if (relay->active && relay->method) {
			wlr_input_method_v2_send_deactivate(relay->method);
			wlr_input_method_v2_send_done(relay->method);
		}
		relay->active = input;
		if (input) {
			wlr_input_method_v2_send_activate(relay->method);
		}
	}
	if (input) {
		struct wlr_text_input_v3_state *state = &input->current;
		if (state->features & WLR_TEXT_INPUT_V3_FEATURE_SURROUNDING_TEXT) {
			wlr_input_method_v2_send_surrounding_text(relay->method, state->surrounding.text,
							 state->surrounding.cursor, state->surrounding.anchor);
		}
		wlr_input_method_v2_send_text_change_cause(relay->method, state->text_change_cause);
		if (state->features & WLR_TEXT_INPUT_V3_FEATURE_CONTENT_TYPE) {
			wlr_input_method_v2_send_content_type(relay->method, state->content_type.hint,
						      state->content_type.purpose);
		}
		wlr_input_method_v2_send_done(relay->method);
	}
	update_popups(relay);
}

static void
sync_focus(struct cg_text_input_relay *relay)
{
	struct wlr_surface *surface = relay->method ?
		relay->server->seat->seat->keyboard_state.focused_surface : NULL;
	if (relay->active && (!surface || relay->active->focused_surface != surface)) {
		set_active(relay, NULL);
	}
	struct cg_text_input *text;
	wl_list_for_each (text, &relay->inputs, link) {
		if (text->input->focused_surface == surface) {
			continue;
		}
		if (text->input->focused_surface) {
			wlr_text_input_v3_send_leave(text->input);
		}
		if (surface && wl_resource_get_client(text->input->resource) ==
				       wl_resource_get_client(surface->resource)) {
			wlr_text_input_v3_send_enter(text->input, surface);
		}
	}
}

static void
on_focus(struct wl_listener *listener, void *data)
{
	struct cg_text_input_relay *relay = wl_container_of(listener, relay, focus);
	sync_focus(relay);
}

static void
on_enable(struct wl_listener *listener, void *data)
{
	struct cg_text_input *text = wl_container_of(listener, text, enable);
	if (text->relay->method && text->input->focused_surface) {
		set_active(text->relay, text->input);
	}
}

static void
on_commit(struct wl_listener *listener, void *data)
{
	struct cg_text_input *text = wl_container_of(listener, text, commit);
	if (text->relay->active == text->input && text->input->current_enabled) {
		set_active(text->relay, text->input);
	}
}

static void
on_disable(struct wl_listener *listener, void *data)
{
	struct cg_text_input *text = wl_container_of(listener, text, disable);
	if (text->relay->active == text->input) {
		set_active(text->relay, NULL);
	}
}

static void
on_text_destroy(struct wl_listener *listener, void *data)
{
	struct cg_text_input *text = wl_container_of(listener, text, destroy);
	if (text->relay->active == text->input) {
		set_active(text->relay, NULL);
	}
	wl_list_remove(&text->enable.link);
	wl_list_remove(&text->commit.link);
	wl_list_remove(&text->disable.link);
	wl_list_remove(&text->destroy.link);
	wl_list_remove(&text->link);
	free(text);
}

static void
on_text(struct wl_listener *listener, void *data)
{
	struct cg_text_input_relay *relay = wl_container_of(listener, relay, new_text);
	struct wlr_text_input_v3 *input = data;
	if (input->seat != relay->server->seat->seat) {
		return;
	}
	struct cg_text_input *text = calloc(1, sizeof(*text));
	if (!text) {
		wl_resource_post_no_memory(input->resource);
		return;
	}
	text->relay = relay;
	text->input = input;
	text->enable.notify = on_enable;
	text->commit.notify = on_commit;
	text->disable.notify = on_disable;
	text->destroy.notify = on_text_destroy;
	wl_signal_add(&input->events.enable, &text->enable);
	wl_signal_add(&input->events.commit, &text->commit);
	wl_signal_add(&input->events.disable, &text->disable);
	wl_signal_add(&input->events.destroy, &text->destroy);
	wl_list_insert(&relay->inputs, &text->link);
	sync_focus(relay);
}

static void
on_im_commit(struct wl_listener *listener, void *data)
{
	struct cg_text_input_relay *relay = wl_container_of(listener, relay, im_commit);
	struct wlr_text_input_v3 *input = relay->active;
	struct wlr_input_method_v2_state *state = &relay->method->current;
	if (!input || !input->focused_surface) {
		return;
	}
	wlr_text_input_v3_send_preedit_string(input, state->preedit.text, state->preedit.cursor_begin,
					     state->preedit.cursor_end);
	if (state->commit_text) {
		wlr_text_input_v3_send_commit_string(input, state->commit_text);
	}
	if (state->delete.before_length || state->delete.after_length) {
		wlr_text_input_v3_send_delete_surrounding_text(input, state->delete.before_length,
							      state->delete.after_length);
	}
	wlr_text_input_v3_send_done(input);
}

static void
on_popup_commit(struct wl_listener *listener, void *data)
{
	struct cg_input_popup *popup = wl_container_of(listener, popup, commit);
	position_popup(popup);
}

static void
on_popup_destroy(struct wl_listener *listener, void *data)
{
	struct cg_input_popup *popup = wl_container_of(listener, popup, destroy);
	wl_list_remove(&popup->commit.link);
	wl_list_remove(&popup->destroy.link);
	wl_list_remove(&popup->link);
	wlr_scene_node_destroy(&popup->tree->node);
	free(popup);
}

static void
on_popup(struct wl_listener *listener, void *data)
{
	struct cg_text_input_relay *relay = wl_container_of(listener, relay, im_popup);
	struct wlr_input_popup_surface_v2 *surface = data;
	struct cg_input_popup *popup = calloc(1, sizeof(*popup));
	if (!popup) {
		return;
	}
	popup->tree = wlr_scene_tree_create(&relay->server->scene->tree);
	if (!popup->tree) {
		free(popup);
		return;
	}
	if (!wlr_scene_subsurface_tree_create(popup->tree, surface->surface)) {
		wlr_scene_node_destroy(&popup->tree->node);
		free(popup);
		return;
	}
	popup->relay = relay;
	popup->popup = surface;
	popup->commit.notify = on_popup_commit;
	popup->destroy.notify = on_popup_destroy;
	wl_signal_add(&surface->surface->events.commit, &popup->commit);
	wl_signal_add(&surface->events.destroy, &popup->destroy);
	wl_list_insert(&relay->popups, &popup->link);
	position_popup(popup);
}

static void
on_im_destroy(struct wl_listener *listener, void *data)
{
	struct cg_text_input_relay *relay = wl_container_of(listener, relay, im_destroy);
	wl_list_remove(&relay->im_commit.link);
	wl_list_remove(&relay->im_popup.link);
	wl_list_remove(&relay->im_destroy.link);
	relay->method = NULL;
	set_active(relay, NULL);
	sync_focus(relay);
}

static void
on_method(struct wl_listener *listener, void *data)
{
	struct cg_text_input_relay *relay = wl_container_of(listener, relay, new_method);
	struct wlr_input_method_v2 *method = data;
	if (relay->method || method->seat != relay->server->seat->seat) {
		wlr_input_method_v2_send_unavailable(method);
		return;
	}
	relay->method = method;
	relay->im_commit.notify = on_im_commit;
	relay->im_popup.notify = on_popup;
	relay->im_destroy.notify = on_im_destroy;
	wl_signal_add(&method->events.commit, &relay->im_commit);
	wl_signal_add(&method->events.new_popup_surface, &relay->im_popup);
	wl_signal_add(&method->events.destroy, &relay->im_destroy);
	sync_focus(relay);
}

bool
text_input_init(struct cg_server *server)
{
	struct cg_text_input_relay *relay = &server->text_input;
	struct wlr_text_input_manager_v3 *text = wlr_text_input_manager_v3_create(server->wl_display);
	struct wlr_input_method_manager_v2 *method = wlr_input_method_manager_v2_create(server->wl_display);
	if (!text || !method) {
		return false;
	}
	relay->server = server;
	wl_list_init(&relay->inputs);
	wl_list_init(&relay->popups);
	relay->focus.notify = on_focus;
	relay->new_text.notify = on_text;
	relay->new_method.notify = on_method;
	wl_signal_add(&server->seat->seat->keyboard_state.events.focus_change, &relay->focus);
	wl_signal_add(&text->events.new_text_input, &relay->new_text);
	wl_signal_add(&method->events.new_input_method, &relay->new_method);
	return true;
}

void
text_input_finish(struct cg_server *server)
{
	struct cg_text_input_relay *relay = &server->text_input;
	if (!relay->server) {
		return;
	}
	wl_list_remove(&relay->focus.link);
	wl_list_remove(&relay->new_text.link);
	wl_list_remove(&relay->new_method.link);
}
