#pragma once

#include <stdbool.h>
#include "lvgl.h"

enum {
	DISPLAY_AUTO,
	DISPLAY_WINDOW,
	DISPLAY_FULLSCREEN,
};

typedef struct {
	int mode;
	int win_w;
	int win_h;
	const char *fb;
	int rotate;
} display_opts_t;

lv_display_t *display_start(const display_opts_t *opts);
void display_stop(void);
