/* SPDX-License-Identifier: MIT */
#ifndef CG_DUAL_H
#define CG_DUAL_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>
#include <stdint.h>

struct cg_server;
struct cg_dual;
struct wl_event_source;
struct wlr_output;
struct cage_picker;
struct wlr_scene_buffer;

struct cg_route {
	const char *output;
	char **argv;
	pid_t pid;
	pid_t group;
	bool terminal;
	bool picker;
	bool replacement;
	bool needs_picker;
	bool want_focus;
	bool stopping;
	bool had_window;
	struct cg_dual *owner;
	struct wl_event_source *empty_timer;
	char *owned_output;
	struct cage_picker *menu;
	struct wlr_scene_buffer *menu_node;
	char *app_key;
	char **owned_argv;
};

struct cg_dual {
	struct cg_server *server;
	bool enabled;
	const char *app_id;
	char *left;
	char *right;
	char *primary;
	char **order;
	size_t order_count;
	bool explicit_routes;
	const char *picker_path;
	const char *app_keys;
	struct cg_route *routes;
	size_t count;
	struct cg_route *menu_focus;
	int status;
	struct wl_event_source *child_exit;
};

bool dual_configure(struct cg_dual *dual, const char *outputs);
bool dual_parse_routes(struct cg_server *server, int argc, char *argv[]);
bool dual_setup_outputs(bool list_only);
bool dual_start(struct cg_server *server, char *left[], char *right[]);
bool dual_reopen_output(struct cg_dual *dual, struct wlr_output *output);
bool dual_stop_output(struct cg_dual *dual, struct wlr_output *output);
bool dual_focus_picker(struct cg_dual *dual, struct wlr_output *output);
bool dual_picker_key(struct cg_dual *dual, uint32_t key, uint32_t text, bool ctrl);
void dual_reposition_pickers(struct cg_dual *dual);
void dual_view_mapped(struct cg_dual *dual, struct wlr_output *output);
void dual_view_unmapped(struct cg_dual *dual, struct wlr_output *output);
void dual_finish(struct cg_dual *dual);

#endif
