#pragma once

#include <stdbool.h>
#include <stddef.h>

typedef struct {
	const char *app;
	void (*feed_get)(char *text, size_t len);
	void (*feed_set)(const char *target);
	void (*feed_status)(char *text, size_t len);
	bool (*out_get)(void);
	void (*out_set)(bool on);
	void (*out_status)(char *text, size_t len);
	bool (*home_get)(void);
	bool (*home_set)(bool on);
	void (*wifi_open)(void);
	void (*wifi_status)(char *text, size_t len);
	bool keys;
} settings_hooks_t;

void settings_ui_init(const settings_hooks_t *hooks);
void settings_ui_open(void);
void settings_ui_about(void);
bool settings_ui_about_shown(void);
bool settings_ui_escape(void);
