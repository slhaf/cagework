/* SPDX-License-Identifier: MIT */
#ifndef CG_DUAL_H
#define CG_DUAL_H

#include <stdbool.h>
#include <stddef.h>
#include <sys/types.h>

struct cg_server;
struct wl_event_source;

struct cg_route {
	const char *output;
	char **argv;
	pid_t pid;
	pid_t group;
	bool terminal;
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
	struct cg_route *routes;
	size_t count;
	int status;
	struct wl_event_source *child_exit;
};

bool dual_configure(struct cg_dual *dual, const char *outputs);
bool dual_parse_routes(struct cg_server *server, int argc, char *argv[]);
bool dual_setup_outputs(bool list_only);
bool dual_start(struct cg_server *server, char *left[], char *right[]);
void dual_finish(struct cg_dual *dual);

#endif
