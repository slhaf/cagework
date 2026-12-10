/* SPDX-License-Identifier: MIT */
#ifndef CAGE_LAUNCHER_H
#define CAGE_LAUNCHER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct cage_launch_plan;

/* Returns 0 with a plan, 1 when the user quits, or -1 with an allocated error. */
int cage_launcher_run(const char *cage_path, const char *launcher_path,
		      struct cage_launch_plan **plan, char **error);
size_t cage_launcher_plan_argc(const struct cage_launch_plan *plan);
const char *cage_launcher_plan_arg(const struct cage_launch_plan *plan, size_t index);
bool cage_launcher_plan_uses_kmscon(const struct cage_launch_plan *plan);
int cage_launcher_plan_complete(const struct cage_launch_plan *plan, bool success);
void cage_launcher_plan_destroy(struct cage_launch_plan *plan);
void cage_launcher_error_destroy(char *error);

struct cage_picker;
struct cage_choice;
struct cage_picker *cage_picker_create(const char *output, const char *hidden, char **error);
void cage_picker_destroy(struct cage_picker *picker);
int cage_picker_key(struct cage_picker *picker, uint32_t key, uint32_t text, bool ctrl);
bool cage_picker_render(const struct cage_picker *picker, uint8_t *data, uint32_t width, uint32_t height, uint32_t stride);
struct cage_choice *cage_picker_choice(const struct cage_picker *picker);
const char *cage_choice_key(const struct cage_choice *choice);
bool cage_choice_terminal(const struct cage_choice *choice);
size_t cage_choice_argc(const struct cage_choice *choice);
const char *cage_choice_arg(const struct cage_choice *choice, size_t i);
void cage_choice_destroy(struct cage_choice *choice);
#endif
