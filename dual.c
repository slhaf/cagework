/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include "dual.h"

#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>
#include <drm_fourcc.h>
#include "launcher.h"

#include "output.h"
#include "seat.h"
#include "server.h"

static bool
output_config_paths(char root[PATH_MAX], char path[PATH_MAX])
{
	const char *xdg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if ((!xdg || xdg[0] != '/') && (!home || !*home)) {
		errno = ENOENT;
		return false;
	}
	int len = xdg && xdg[0] == '/' ? snprintf(root, PATH_MAX, "%s", xdg)
				     : snprintf(root, PATH_MAX, "%s/.config", home);
	if (len < 0 || len >= PATH_MAX ||
	    snprintf(path, PATH_MAX, "%s/cage/outputs.conf", root) >= PATH_MAX) {
		errno = ENAMETOOLONG;
		return false;
	}
	return true;
}

bool
dual_configure(struct cg_dual *dual, const char *outputs)
{
	if (outputs) {
		const char *sep = strchr(outputs, ',');
		if (!sep || sep == outputs || !sep[1] || strchr(sep + 1, ',')) {
			wlr_log(WLR_ERROR, "-O expects LEFT,RIGHT output names");
			return false;
		}
		dual->left = strndup(outputs, sep - outputs);
		dual->right = strdup(sep + 1);
		if (!dual->left || !dual->right) {
			return false;
		}
	} else {
		char root[PATH_MAX], path[PATH_MAX];
		if (!output_config_paths(root, path)) {
			return errno == ENOENT;
		}
		FILE *file = fopen(path, "r");
		if (!file) {
			bool absent = errno == ENOENT;
			if (!absent) {
				wlr_log_errno(WLR_ERROR, "Cannot read %s", path);
			}
			return absent;
		}

		bool ok = true;
		char *line = NULL;
		size_t cap = 0;
		while (getline(&line, &cap, file) >= 0) {
			line[strcspn(line, "\r\n")] = '\0';
			char *key = line + strspn(line, " \t");
			if (!*key || *key == '#') {
				continue;
			}
			if (strncmp(key, "left=", 5) == 0 && key[5] && !dual->left) {
				ok = (dual->left = strdup(key + 5)) != NULL;
			} else if (strncmp(key, "right=", 6) == 0 && key[6] && !dual->right) {
				ok = (dual->right = strdup(key + 6)) != NULL;
			} else if (strncmp(key, "primary=", 8) == 0 && key[8] && !dual->primary) {
				ok = (dual->primary = strdup(key + 8)) != NULL;
			} else if (strncmp(key, "order=", 6) == 0 && key[6] && !dual->order) {
				size_t count = 1;
				for (const char *p = key + 6; *p; p++) {
					count += *p == ',';
				}
				dual->order = calloc(count, sizeof(*dual->order));
				ok = dual->order != NULL;
				char *next = NULL;
				for (char *name = strtok_r(key + 6, ",", &next); ok && name;
				     name = strtok_r(NULL, ",", &next)) {
					for (size_t i = 0; i < dual->order_count; i++) {
						if (strcmp(dual->order[i], name) == 0) {
							ok = false;
						}
					}
					if (ok) {
						char *copy = strdup(name);
						if (copy) {
							dual->order[dual->order_count++] = copy;
						} else {
							ok = false;
						}
					}
				}
				ok = ok && dual->order_count == count;
			} else {
				ok = false;
			}
			if (!ok) {
				wlr_log(WLR_ERROR, "Invalid output setting in %s", path);
				break;
			}
		}
		ok = ok && !ferror(file);
		free(line);
		fclose(file);
		if (!ok) {
			return false;
		}
	}
	if ((!dual->left != !dual->right) || (dual->left && strcmp(dual->left, dual->right) == 0)) {
		wlr_log(WLR_ERROR, "Choose two distinct output names for left and right");
		return false;
	}
	return true;
}

static size_t
choose_output(const char *side, const char **names, size_t count, size_t skip)
{
	char line[32];
	for (;;) {
		printf("Choose %s output (number, or q to cancel): ", side);
		fflush(stdout);
		if (!fgets(line, sizeof(line), stdin) || strcmp(line, "q\n") == 0) {
			return 0;
		}
		char *end;
		unsigned long choice = strtoul(line, &end, 10);
		if (choice && choice <= count && choice != skip &&
		    end[strspn(end, " \t\r\n")] == '\0') {
			printf("%s: %s\n", side, names[choice - 1]);
			return choice;
		}
		puts("Choose one of the listed outputs, different from the other side.");
	}
}

bool
dual_setup_outputs(bool list_only)
{
	glob_t entries = {0};
	int scanned = glob("/sys/class/drm/card*-*/status", 0, NULL, &entries);
	if (scanned != 0) {
		fprintf(stderr, "No DRM connectors available in this TTY.\n");
		globfree(&entries);
		return false;
	}
	const char **names = calloc(entries.gl_pathc, sizeof(*names));
	if (!names) {
		globfree(&entries);
		return false;
	}
	size_t count = 0;
	for (size_t i = 0; i < entries.gl_pathc; i++) {
		char *entry = entries.gl_pathv[i];
		FILE *status = fopen(entry, "r");
		if (!status) {
			continue;
		}
		char state[32];
		bool connected = fgets(state, sizeof(state), status) && strcmp(state, "connected\n") == 0;
		fclose(status);
		if (!connected) {
			continue;
		}
		char *name = strrchr(entry, '/');
		*name = '\0';
		name = strchr(strrchr(entry, '/') + 1, '-') + 1;
		bool duplicate = false;
		for (size_t j = 0; j < count; j++) {
			if (strcmp(names[j], name) == 0) {
				duplicate = true;
				break;
			}
		}
		if (!duplicate) {
			names[count++] = name;
			if (list_only) {
				puts(name);
			} else {
				printf("  %zu. %s\n", count, name);
			}
		}
	}
	bool ok = list_only;
	if (list_only) {
		goto out;
	}
	if (count < 2) {
		fprintf(stderr, "Dual mode needs two distinct connected outputs; found %zu.\n", count);
		goto out;
	}
	size_t left = choose_output("left", names, count, 0);
	size_t right = left ? choose_output("right", names, count, left) : 0;
	if (!right) {
		puts("Cancelled; no configuration changed.");
		ok = true;
		goto out;
	}
	char root[PATH_MAX], path[PATH_MAX];
	if (!output_config_paths(root, path)) {
		perror("Could not find the Cage config directory");
		goto out;
	}
	if (mkdir(root, 0700) < 0 && errno != EEXIST) {
		perror(root);
		goto out;
	}
	char *file_name = strrchr(path, '/');
	*file_name = '\0';
	int created = mkdir(path, 0700);
	*file_name = '/';
	if (created < 0 && errno != EEXIST) {
		perror(path);
		goto out;
	}
	FILE *file = fopen(path, "w");
	if (!file) {
		perror(path);
		goto out;
	}
	ok = fprintf(file, "left=%s\nright=%s\n", names[left - 1], names[right - 1]) >= 0;
	if (fclose(file) != 0 || !ok) {
		perror(path);
		ok = false;
	} else {
		printf("Saved %s\n", path);
	}
out:
	free(names);
	globfree(&entries);
	return ok;
}

bool
dual_parse_routes(struct cg_server *server, int argc, char *argv[])
{
	struct cg_dual *dual = &server->dual;
	dual->routes = calloc((size_t)argc / 3 + 1, sizeof(*dual->routes));
	if (!dual->routes) {
		return false;
	}
	for (int i = 0; i < argc;) {
		int end = i;
		while (end < argc && strcmp(argv[end], "--next") != 0) {
			end++;
		}
		if (end - i < 3 || !*argv[i] || (end < argc && end + 1 == argc) ||
		    (strcmp(argv[i + 1], "gui") != 0 && strcmp(argv[i + 1], "terminal") != 0)) {
			fprintf(stderr, "Each route needs OUTPUT gui|terminal COMMAND [ARG ...]\n");
			return false;
		}
		for (size_t j = 0; j < dual->count; j++) {
			if (strcmp(dual->routes[j].output, argv[i]) == 0) {
				fprintf(stderr, "Output specified twice: %s\n", argv[i]);
				return false;
			}
		}
		struct cg_route *route = &dual->routes[dual->count++];
		route->output = argv[i];
		route->terminal = strcmp(argv[i + 1], "terminal") == 0;
		route->argv = argv + i + 2;
		argv[end] = NULL;
		server->terminal_mode |= route->terminal;
		i = end + 1;
	}
	if (!dual->count) {
		fprintf(stderr, "--route-apps needs at least one output and command\n");
		return false;
	}
	return true;
}

static bool
spawn_route(struct cg_dual *dual, struct cg_route *route, bool attach)
{
    struct cg_server *server = dual->server;
    pid_t pid = fork();
    if (pid == 0) {
        if ((dual->explicit_routes || route != dual->routes) && setpgid(0, 0) < 0) _exit(1);
        sigset_t set;
        sigemptyset(&set);
        sigprocmask(SIG_SETMASK, &set, NULL);
        if (attach) terminal_start_input_method();
        if (route->terminal) {
            terminal_exec(&server->terminal, route->argv);
        } else {
            execvp(route->argv[0], route->argv);
            wlr_log_errno(WLR_ERROR, "Failed to start %s", route->argv[0]);
        }
        _exit(1);
    }
    if (pid < 0) return false;
    route->pid = pid;
    route->group = pid;
    route->had_window = false;
    route->stopping = false;
    if (route->empty_timer) wl_event_source_timer_update(route->empty_timer, 0);
    return true;
}

struct menu_pixels {
    struct wlr_buffer base;
    uint32_t pixels[];
};
static void pixels_destroy(struct wlr_buffer *base) {
    struct menu_pixels *p = wl_container_of(base, p, base);
    free(p);
}
static bool pixels_access(struct wlr_buffer *base, uint32_t flags, void **data, uint32_t *format, size_t *stride) {
    if (flags & WLR_BUFFER_DATA_PTR_ACCESS_WRITE) return false;
    struct menu_pixels *p = wl_container_of(base, p, base);
    *data = p->pixels;
    *format = DRM_FORMAT_ARGB8888;
    *stride = (size_t)base->width * 4;
    return true;
}
static void pixels_end(struct wlr_buffer *base) { (void)base; }
static const struct wlr_buffer_impl pixel_impl = {
    .destroy = pixels_destroy, .begin_data_ptr_access = pixels_access, .end_data_ptr_access = pixels_end,
};

static void close_picker(struct cg_dual *dual, struct cg_route *route) {
    if (dual->menu_focus == route) dual->menu_focus = NULL;
    if (route->menu_node) wlr_scene_node_destroy(&route->menu_node->node);
    if (route->menu) cage_picker_destroy(route->menu);
    route->menu_node = NULL;
    route->menu = NULL;
    route->picker = false;
}

static bool redraw_picker(struct cg_dual *dual, struct cg_route *route) {
    struct wlr_output *output = output_by_name(dual->server, route->output);
    if (!output) {
        if (route->menu_node) wlr_scene_node_set_enabled(&route->menu_node->node, false);
        return false;
    }
    struct wlr_box box;
    wlr_output_layout_get_box(dual->server->output_layout, output, &box);
    int w = box.width < 760 ? box.width : 760;
    int h = box.height < 550 ? box.height : 550;
    if (w < 100 || h < 110) return false;
    struct menu_pixels *pixels = calloc(1, sizeof(*pixels) + (size_t)w * h * 4);
    if (!pixels) return false;
    if (!cage_picker_render(route->menu, (uint8_t *)pixels->pixels, w, h, w * 4)) { free(pixels); return false; }
    wlr_buffer_init(&pixels->base, &pixel_impl, w, h);
    if (route->menu_node) {
        wlr_scene_buffer_set_buffer(route->menu_node, &pixels->base);
    } else {
        route->menu_node = wlr_scene_buffer_create(&dual->server->scene->tree, &pixels->base);
    }
    wlr_buffer_drop(&pixels->base);
    if (!route->menu_node) return false;
    wlr_scene_node_set_position(&route->menu_node->node, box.x + (box.width-w)/2, box.y + (box.height-h)/2);
    wlr_scene_node_set_enabled(&route->menu_node->node, true);
    wlr_scene_node_raise_to_top(&route->menu_node->node);
    return true;
}

void dual_reposition_pickers(struct cg_dual *dual) {
    for (size_t i=0; i<dual->count; i++)
        if (dual->routes[i].menu) redraw_picker(dual, &dual->routes[i]);
}

static bool open_picker(struct cg_dual *dual, struct cg_route *route) {
    if (route->menu || route->pid > 0) return false;
    size_t len=1;
    for (size_t i=0;i<dual->count;i++) {
        struct cg_route *r=&dual->routes[i];
        if(r->pid>0 && r->app_key) len+=strlen(r->app_key)+1;
    }
    char *hidden=calloc(len,1);
    if(!hidden) return false;
    for (size_t i=0;i<dual->count;i++) {
        struct cg_route *r=&dual->routes[i];
        if(r->pid>0 && r->app_key) { strcat(hidden,r->app_key);strcat(hidden,"\n"); }
    }
    char *error=NULL;
    route->menu=cage_picker_create(route->output,hidden,&error);
    free(hidden);
    if (!route->menu || !redraw_picker(dual,route)) {
        wlr_log(WLR_ERROR,"Cannot open internal picker: %s",error?error:"render failure");
        cage_launcher_error_destroy(error);close_picker(dual,route);return false;
    }
    route->picker=true;
    wlr_log(WLR_DEBUG,"Internal picker on %s",route->output);
    if (dual->server->seat->seat->capabilities & WL_SEAT_CAPABILITY_POINTER) {
        seat_focus_cursor_output(dual->server->seat);
    } else if (!seat_get_focus(dual->server->seat)) {
        dual->menu_focus=route;
    }
    return true;
}

static void free_route_args(struct cg_route *route) {
    if (route->owned_argv) {
        for (size_t i=0;route->owned_argv[i];i++) free(route->owned_argv[i]);
        free(route->owned_argv);
        route->owned_argv=NULL;
    }
}

static struct cg_route *
route_at_output(struct cg_dual *dual, struct wlr_output *output)
{
	if (!dual->enabled || !output) {
		return NULL;
	}
	for (size_t i = 0; i < dual->count; i++) {
		struct cg_route *route = &dual->routes[i];
		if (dual->explicit_routes ? (route->output && strcmp(route->output, output->name) == 0)
		                         : output_dual_target(dual->server, i != 0) == output) {
			return route;
		}
	}
	return NULL;
}

static bool
route_has_window(struct cg_dual *dual, struct cg_route *route)
{
	struct wlr_output *output = output_by_name(dual->server, route->output);
	if (!output) return false;
	struct cg_view *view;
	wl_list_for_each (view, &dual->server->views, link) {
		if (view_output(view) == output && view->wlr_surface) return true;
	}
	return false;
}

/* Some GUI applications keep their process alive after the last window is
 * closed. A route is a visible application slot, not a background service.
 * Wait briefly for transient window changes before stopping our own child. */
static int
route_empty_timeout(void *data)
{
	struct cg_route *route = data;
	struct cg_dual *dual = route->owner;
	if (route->pid <= 0 || !route->had_window || route_has_window(dual, route)) return 0;
	pid_t target = route->pid;
	if (route->group > 0 && getpgid(route->pid) == route->group && route->group == route->pid) {
		target = -route->group;
	}
	wlr_log(WLR_DEBUG, "Last window on %s closed; stopping remaining application process", route->output);
	if (kill(target, SIGTERM) == 0) route->stopping = true;
	return 0;
}

void
dual_view_mapped(struct cg_dual *dual, struct wlr_output *output)
{
	if (!dual->picker_path) return;
	struct cg_route *route = route_at_output(dual, output);
	if (!route) return;
	route->had_window = true;
	if (route->empty_timer) wl_event_source_timer_update(route->empty_timer, 0);
}

void
dual_view_unmapped(struct cg_dual *dual, struct wlr_output *output)
{
	if (!dual->picker_path || dual->server->force_exit) return;
	struct cg_route *route = route_at_output(dual, output);
	if (!route || route->pid <= 0 || !route->had_window || route_has_window(dual, route)) return;
	if (!route->empty_timer) {
		struct wl_event_loop *loop = wl_display_get_event_loop(dual->server->wl_display);
		route->empty_timer = wl_event_loop_add_timer(loop, route_empty_timeout, route);
	}
	if (route->empty_timer) wl_event_source_timer_update(route->empty_timer, 500);
}

bool
dual_reopen_output(struct cg_dual *dual, struct wlr_output *output)
{
	struct cg_route *route = route_at_output(dual, output);
	if (!route || !dual->picker_path || route->menu) {
		return false;
	}
	if (route->pid > 0) {
		if (route->had_window && !route_has_window(dual, route)) dual_view_unmapped(dual, output);
		return false;
	}
	route->want_focus = true;
	route->needs_picker = false;
	wlr_log(WLR_DEBUG, "Reopening application picker on %s", output->name);
	return open_picker(dual, route);
}

bool
dual_stop_output(struct cg_dual *dual, struct wlr_output *output)
{
	struct cg_route *route = route_at_output(dual, output);
	if (!route) return false;
	if (route->menu) { close_picker(dual, route); return true; }
	if (route->pid <= 0) return false;
	wlr_log(WLR_DEBUG, "Closing application on %s", output->name);
	/* Close visible client windows normally, allowing save/quit dialogs. */
	bool closed = false;
	struct cg_view *view;
	wl_list_for_each (view, &dual->server->views, link) {
		if (view_output(view) == output && view_is_primary(view)) {
			view->impl->close(view);
			closed = true;
		}
	}
	if (closed) {
		route->stopping = true;
		return true;
	}
	/* A command without a mapped window can still be stopped. */
	pid_t target = dual->explicit_routes || route != dual->routes ? -route->group : route->pid;
	if (target == 0 || kill(target, SIGTERM) < 0) {
		return false;
	}
	route->stopping = true;
	return true;
}

bool dual_focus_picker(struct cg_dual *dual, struct wlr_output *output) {
    struct cg_route *route=route_at_output(dual,output);
    dual->menu_focus=route && route->menu ? route : NULL;
    return dual->menu_focus != NULL;
}

bool dual_picker_key(struct cg_dual *dual, uint32_t key, uint32_t text, bool ctrl) {
    struct cg_route *route=dual->menu_focus;
    if(!route || !route->menu) return false;
    int action=cage_picker_key(route->menu,key,text,ctrl);
    if(action==1) redraw_picker(dual,route);
    else if(action==3) close_picker(dual,route);
    else if(action==2) {
        struct cage_choice *choice=cage_picker_choice(route->menu);
        if(!choice) return true;
        const char *key=cage_choice_key(choice);
        for(size_t i=0;i<dual->count;i++) {
            struct cg_route *r=&dual->routes[i];
            if(r->pid>0 && r->app_key && strcmp(r->app_key,key)==0) {
                cage_choice_destroy(choice);close_picker(dual,route);open_picker(dual,route);return true;
            }
        }
        size_t n=cage_choice_argc(choice);
        char **argv=calloc(n+1,sizeof(*argv));
        char *app_key=strdup(key);
        bool ok=argv && app_key && n>0;
        for(size_t i=0;ok && i<n;i++) { argv[i]=strdup(cage_choice_arg(choice,i));ok=argv[i]!=NULL; }
        bool terminal=cage_choice_terminal(choice);
        cage_choice_destroy(choice);
        if(ok && terminal && !dual->server->terminal.program && !terminal_resolve(&dual->server->terminal)) {
            terminal_finish(&dual->server->terminal);
            dual->server->terminal=(struct cg_terminal){0};ok=false;
        }
        if(!ok) {
            if(argv) {for(size_t i=0;i<n;i++) free(argv[i]);free(argv);}free(app_key);return true;
        }
        close_picker(dual,route);
        free_route_args(route);free(route->app_key);
        route->owned_argv=argv;route->argv=argv;route->app_key=app_key;route->terminal=terminal;
        route->want_focus=true;route->replacement=true;
        if(!spawn_route(dual,route,false)) open_picker(dual,route);
    }
    return true;
}

static int
child_exited(int signal, void *data)
{
	struct cg_dual *dual = data;
	bool active = false;
	for (size_t i = 0; i < dual->count; i++) {
		struct cg_route *route = &dual->routes[i];
		if (route->pid <= 0) {
			continue;
		}
		int status;
		if (waitpid(route->pid, &status, WNOHANG) != route->pid) {
			active = true;
			continue;
		}
		route->pid = 0;
		if (route->empty_timer) wl_event_source_timer_update(route->empty_timer, 0);
		bool stopping = route->stopping;
		route->stopping = false;

		if (!stopping && WIFEXITED(status) && WEXITSTATUS(status) != 0) {
			dual->status = WEXITSTATUS(status);
		} else if (!stopping && WIFSIGNALED(status)) {
			dual->status = 128 + WTERMSIG(status);
		}
		route->needs_picker = dual->picker_path != NULL;
	}
	if (!active) {
		server_terminate(dual->server);
		return 0;
	}
	for (size_t i = 0; i < dual->count; i++) {
		struct cg_route *route = &dual->routes[i];
		if (route->needs_picker) {
			route->needs_picker = false;
			route->want_focus = false;
			if (output_by_name(dual->server, route->output)) {
				wlr_log(WLR_DEBUG, "Opening application picker on %s", route->output);
				open_picker(dual, route);
			}
		}
	}
	return 0;
}

static bool
prepare_refill(struct cg_dual *dual)
{
	const char *keys = dual->app_keys;
	for (size_t i = 0; keys && i < dual->count; i++) {
		const char *end = strchr(keys, '\n');
		if ((end != NULL) != (i + 1 < dual->count) || end == keys || !*keys) {
			wlr_log(WLR_ERROR, "Application identities must match the number of routes");
			return false;
		}
		dual->routes[i].app_key = end ? strndup(keys, end - keys) : strdup(keys);
		if (!dual->routes[i].app_key) {
			return false;
		}
		keys = end ? end + 1 : NULL;
	}
	return true;
}

bool
dual_start(struct cg_server *server, char *left[], char *right[])
{
	struct cg_dual *dual = &server->dual;
	if (dual->explicit_routes) {
		bool available = true;
		for (size_t i = 0; i < dual->count; i++) {
			const char *name = dual->routes[i].output;
			if (!output_by_name(server, name)) {
				wlr_log(WLR_ERROR, "Required output %s is unavailable", name);
				available = false;
			}
		}
		if (!available) {
			wlr_log(WLR_ERROR, "No applications started");
			return false;
		}
	} else {
		struct wlr_output *left_output = output_dual_target(server, false);
		struct wlr_output *right_output = output_dual_target(server, true);
		bool left_ok = left_output && (!dual->left || strcmp(left_output->name, dual->left) == 0);
		bool right_ok = right_output && (!dual->right || strcmp(right_output->name, dual->right) == 0);
		if (!left_ok || !right_ok || left_output == right_output) {
			if (dual->left && !left_ok) {
				wlr_log(WLR_ERROR, "Configured left output %s is unavailable", dual->left);
			}
			if (dual->right && !right_ok) {
				wlr_log(WLR_ERROR, "Configured right output %s is unavailable", dual->right);
			}
			wlr_log(WLR_ERROR, "Dual mode needs two distinct active outputs; neither app was started");
			return false;
		}
		dual->routes = calloc(2, sizeof(*dual->routes));
		if (!dual->routes) {
			return false;
		}
		dual->count = 2;
		dual->routes[0] = (struct cg_route){.argv = left, .terminal = server->terminal_mode};
		dual->routes[1] = (struct cg_route){.argv = right, .terminal = server->right_terminal};
		if (dual->picker_path) {
			dual->routes[0].owned_output = strdup(left_output->name);
			dual->routes[1].owned_output = strdup(right_output->name);
			if (!dual->routes[0].owned_output || !dual->routes[1].owned_output) {
				return false;
			}
			dual->routes[0].output = dual->routes[0].owned_output;
			dual->routes[1].output = dual->routes[1].owned_output;
			dual->explicit_routes = true;
		}
	}
	if (dual->picker_path && !prepare_refill(dual)) {
		return false;
	}
	dual->server = server;
	struct wl_event_loop *loop = wl_display_get_event_loop(server->wl_display);
	dual->child_exit = wl_event_loop_add_signal(loop, SIGCHLD, child_exited, dual);
	if (!dual->child_exit) {
		return false;
	}
	for (size_t i = 0; i < dual->count; i++) {
		bool attach = i == 0 && (server->terminal_mode || server->safe_launch || server->right_terminal);
		dual->routes[i].owner = dual;
		if (!spawn_route(dual, &dual->routes[i], attach)) {
			return false;
		}
	}
	return true;
}

void
dual_finish(struct cg_dual *dual)
{
	if (dual->child_exit) {
		wl_event_source_remove(dual->child_exit);
	}
	for (size_t i = 0; i < dual->count; i++) {
		struct cg_route *route = &dual->routes[i];
		pid_t pid = route->pid;
		if (route->empty_timer) wl_event_source_remove(route->empty_timer);
		if (pid > 0) {
			kill(pid, SIGKILL);
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
			}
		}
		close_picker(dual, route);
		free(route->app_key);
		free(route->owned_output);
		free_route_args(route);
	}
	free(dual->routes);
	for (size_t i = 0; i < dual->order_count; i++) {
		free(dual->order[i]);
	}
	free(dual->order);
	free(dual->primary);
	free(dual->left);
	free(dual->right);
	dual->left = NULL;
	dual->right = NULL;
}
