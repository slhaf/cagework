/* SPDX-License-Identifier: MIT */
#ifndef CG_TERMINAL_H
#define CG_TERMINAL_H

#include <stdbool.h>
#include <stddef.h>

struct cg_terminal {
	char *program;
	char **args;
	size_t count;
};

bool terminal_resolve(struct cg_terminal *terminal);
void terminal_exec(const struct cg_terminal *terminal, char *argv[]);
void terminal_start_input_method(void);
void terminal_finish(struct cg_terminal *terminal);

#endif
