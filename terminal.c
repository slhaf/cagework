/* SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L

#include "terminal.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/util/log.h>

static bool
is_executable(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode) && access(path, X_OK) == 0;
}

static char *
find_program(const char *name)
{
	if (strchr(name, '/')) {
		return is_executable(name) ? strdup(name) : NULL;
	}
	const char *path = getenv("PATH");
	if (!path) {
		path = "/bin:/usr/bin";
	}
	size_t namelen = strlen(name);
	for (;;) {
		size_t len = strcspn(path, ":");
		char *candidate = malloc(len + namelen + 2);
		if (!candidate) {
			return NULL;
		}
		if (len) {
			memcpy(candidate, path, len);
			candidate[len] = '/';
		}
		strcpy(candidate + (len ? len + 1 : 0), name);
		if (is_executable(candidate)) {
			return candidate;
		}
		free(candidate);
		if (!path[len]) {
			return NULL;
		}
		path += len + 1;
	}
}

static bool
append_argument(struct cg_terminal *terminal, const char *arg)
{
	char **args = realloc(terminal->args, (terminal->count + 1) * sizeof(*args));
	if (!args) {
		return false;
	}
	terminal->args = args;
	char *copy = strdup(arg);
	if (!copy) {
		return false;
	}
	terminal->args[terminal->count++] = copy;
	return true;
}

static bool
read_config(struct cg_terminal *terminal, char **name)
{
	const char *base = getenv("XDG_CONFIG_HOME");
	const char *suffix = "/cage/terminal.conf";
	if (!base || base[0] != '/') {
		base = getenv("HOME");
		suffix = "/.config/cage/terminal.conf";
	}
	if (!base || !*base) {
		return true;
	}
	char *path = malloc(strlen(base) + strlen(suffix) + 1);
	if (!path) {
		return false;
	}
	strcpy(path, base);
	strcat(path, suffix);
	FILE *file = fopen(path, "r");
	if (!file) {
		bool absent = errno == ENOENT;
		if (!absent) {
			wlr_log_errno(WLR_ERROR, "Cannot read %s", path);
		}
		free(path);
		return absent;
	}

	char *line = NULL;
	size_t cap = 0, lineno = 0;
	bool ok = true;
	while (getline(&line, &cap, file) >= 0) {
		lineno++;
		line[strcspn(line, "\r\n")] = '\0';
		char *key = line + strspn(line, " \t");
		if (!*key || *key == '#') {
			continue;
		}
		if (strncmp(key, "terminal=", 9) == 0 && key[9] && !*name) {
			*name = strdup(key + 9);
			ok = *name != NULL;
		} else {
			ok = strncmp(key, "terminal_arg=", 13) == 0 && append_argument(terminal, key + 13);
		}
		if (!ok) {
			wlr_log(WLR_ERROR, "Invalid terminal setting at %s:%zu", path, lineno);
			break;
		}
	}
	if (ferror(file)) {
		wlr_log_errno(WLR_ERROR, "Cannot read %s", path);
		ok = false;
	}
	if (ok && terminal->count && !*name) {
		wlr_log(WLR_ERROR, "%s: terminal_arg requires terminal", path);
		ok = false;
	}
	free(line);
	fclose(file);
	free(path);
	return ok;
}

bool
terminal_resolve(struct cg_terminal *terminal)
{
	const char *name = getenv("CAGE_TERMINAL");
	const char *source = "CAGE_TERMINAL";
	char *configured = NULL;
	if (!name || !*name) {
		if (!read_config(terminal, &configured)) {
			free(configured);
			return false;
		}
		name = configured;
		source = "terminal.conf";
		if (!name) {
			name = getenv("TERMINAL");
			source = "TERMINAL";
		}
	}
	if (name && *name) {
		terminal->program = find_program(name);
		if (!terminal->program) {
			wlr_log(WLR_ERROR, "%s terminal '%s' is not executable", source, name);
		}
	} else {
		const char *candidates[] = {"kitty", "foot", "alacritty"};
		for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
			terminal->program = find_program(candidates[i]);
			if (terminal->program) {
				break;
			}
		}
		if (!terminal->program) {
			wlr_log(WLR_ERROR, "No terminal found (Kitty, foot or Alacritty); use -R for direct launch");
		}
	}
	free(configured);
	if (!terminal->program) {
		return false;
	}
	if (terminal->count) {
		return true;
	}
	const char *binary = strrchr(terminal->program, '/');
	binary = binary ? binary + 1 : terminal->program;
	if (strcmp(binary, "kitty") == 0) {
		return append_argument(terminal, "-o") && append_argument(terminal, "linux_display_server=wayland") &&
		       append_argument(terminal, "-o") && append_argument(terminal, "wayland_enable_ime=yes") &&
		       append_argument(terminal, "-e");
	}
	if (strcmp(binary, "foot") == 0) {
		return append_argument(terminal, "--");
	}
	if (strcmp(binary, "alacritty") == 0) {
		return append_argument(terminal, "-e");
	}
	wlr_log(WLR_ERROR, "No launch arguments for '%s'; set terminal and terminal_arg in cage/terminal.conf",
		terminal->program);
	return false;
}

void
terminal_start_input_method(void)
{
	/* The parent dispatches Wayland while D-Bus starts or connects Fcitx5. */
	pid_t fcitx = fork();
	if (fcitx == 0) {
		execlp("busctl", "busctl", "--user", "--timeout=3s", "call",
		       "org.fcitx.Fcitx5", "/controller", "org.fcitx.Fcitx.Controller1",
		       "OpenWaylandConnection", "s", getenv("WAYLAND_DISPLAY"), (char *)NULL);
		_exit(1);
	}
	if (fcitx > 0) {
		int status;
		pid_t waited;
		do {
			waited = waitpid(fcitx, &status, 0);
		} while (waited < 0 && errno == EINTR);
		if (waited < 0 || !WIFEXITED(status) || WEXITSTATUS(status) != 0) {
			/* A freshly started Fcitx5 may have already connected to the default socket. */
			wlr_log(WLR_DEBUG, "Fcitx5 did not open an additional Wayland connection");
		}
	}

}

void
terminal_exec(const struct cg_terminal *terminal, char *argv[])
{
	size_t argc = 0;
	while (argv[argc]) {
		argc++;
	}
	char **args = calloc(terminal->count + argc + 2, sizeof(*args));
	if (!args) {
		wlr_log(WLR_ERROR, "Unable to allocate terminal arguments");
		return;
	}
	args[0] = terminal->program;
	memcpy(args + 1, terminal->args, terminal->count * sizeof(*args));
	memcpy(args + 1 + terminal->count, argv, argc * sizeof(*argv));
	execv(terminal->program, args);
	wlr_log_errno(WLR_ERROR, "Unable to start terminal %s", terminal->program);
	free(args);
}

void
terminal_finish(struct cg_terminal *terminal)
{
	free(terminal->program);
	for (size_t i = 0; i < terminal->count; i++) {
		free(terminal->args[i]);
	}
	free(terminal->args);
}
