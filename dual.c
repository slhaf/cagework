/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include "dual.h"

#include <errno.h>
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

#include "output.h"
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
		if (WIFEXITED(status) && WEXITSTATUS(status) != 0) {
			dual->status = WEXITSTATUS(status);
		} else if (WIFSIGNALED(status)) {
			dual->status = 128 + WTERMSIG(status);
		}
	}
	if (!active) {
		server_terminate(dual->server);
	}
	return 0;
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
	}
	dual->server = server;
	struct wl_event_loop *loop = wl_display_get_event_loop(server->wl_display);
	dual->child_exit = wl_event_loop_add_signal(loop, SIGCHLD, child_exited, dual);
	if (!dual->child_exit) {
		return false;
	}
	for (size_t i = 0; i < dual->count; i++) {
		struct cg_route *route = &dual->routes[i];
		pid_t pid = fork();
		if (pid == 0) {
			if ((dual->explicit_routes || i == 1) && setpgid(0, 0) < 0) {
				wlr_log_errno(WLR_ERROR, "Unable to create application process group");
				_exit(1);
			}
			sigset_t set;
			sigemptyset(&set);
			sigprocmask(SIG_SETMASK, &set, NULL);
			if (i == 0 && (server->terminal_mode || server->safe_launch || server->right_terminal)) {
				terminal_start_input_method();
			}
			if (route->terminal) {
				terminal_exec(&server->terminal, route->argv);
			} else {
				execvp(route->argv[0], route->argv);
				wlr_log_errno(WLR_ERROR, "Failed to start %s", route->argv[0]);
			}
			_exit(1);
		}
		if (pid < 0) {
			wlr_log_errno(WLR_ERROR, "Unable to fork application");
			return false;
		}
		route->pid = pid;
		route->group = pid;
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
		pid_t pid = dual->routes[i].pid;
		if (pid > 0) {
			kill(pid, SIGKILL);
			while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {
			}
		}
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
