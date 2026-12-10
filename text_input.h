/* SPDX-License-Identifier: MIT */
#ifndef CG_TEXT_INPUT_H
#define CG_TEXT_INPUT_H

#include <wayland-server-core.h>
#include <wlr/types/wlr_input_method_v2.h>
#include <wlr/types/wlr_text_input_v3.h>

struct cg_server;

struct cg_text_input_relay {
	struct cg_server *server;
	struct wlr_input_method_v2 *method;
	struct wlr_text_input_v3 *active;
	struct wl_list inputs, popups;
	struct wl_listener focus, new_text, new_method;
	struct wl_listener im_commit, im_popup, im_destroy;
};

bool text_input_init(struct cg_server *server);
void text_input_finish(struct cg_server *server);

#endif
