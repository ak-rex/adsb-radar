#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "display.h"
#include <SDL2/SDL.h>

#define FBCON_ROTATE_PATH "/sys/class/graphics/fbcon/rotate"
#define CURSOR_SIZE 12

static int s_console_fd = -1;
static lv_obj_t *s_cursor;

static int fbcon_rotation(void)
{
	FILE *f = fopen(FBCON_ROTATE_PATH, "r");
	if (!f)
		return 0;
	int r = 0;
	if (fscanf(f, "%d", &r) != 1 || r < 0 || r > 3)
		r = 0;
	fclose(f);
	return r * 90;
}

static lv_display_rotation_t rotation_from_cw(int deg)
{
	switch (deg) {
	case 90:
		return LV_DISPLAY_ROTATION_270;
	case 180:
		return LV_DISPLAY_ROTATION_180;
	case 270:
		return LV_DISPLAY_ROTATION_90;
	default:
		return LV_DISPLAY_ROTATION_0;
	}
}

static const char *find_console(void)
{
	static char path[32];
	const char *t = isatty(0) ? ttyname(0) : NULL;
	if (t && !strncmp(t, "/dev/tty", 8) && t[8] >= '1' && t[8] <= '9')
		return t;
	int fd = open("/dev/tty0", O_RDONLY | O_NOCTTY | O_CLOEXEC);
	if (fd < 0)
		return t;
	struct vt_stat st;
	int ok = ioctl(fd, VT_GETSTATE, &st) == 0;
	close(fd);
	if (!ok || st.v_active < 1)
		return t;
	snprintf(path, sizeof(path), "/dev/tty%u", (unsigned)st.v_active);
	return path;
}

static void on_input(lv_indev_t *indev, lv_evdev_type_t type, void *user_data)
{
	(void)user_data;
	if (type != LV_EVDEV_TYPE_REL)
		return;
	if (!s_cursor) {
		s_cursor = lv_obj_create(lv_layer_sys());
		lv_obj_remove_style_all(s_cursor);
		lv_obj_set_size(s_cursor, CURSOR_SIZE, CURSOR_SIZE);
		lv_obj_set_style_radius(s_cursor, LV_RADIUS_CIRCLE, 0);
		lv_obj_set_style_bg_opa(s_cursor, LV_OPA_COVER, 0);
		lv_obj_set_style_bg_color(s_cursor, lv_color_hex(0x40e0ff), 0);
		lv_obj_set_style_border_width(s_cursor, 2, 0);
		lv_obj_set_style_border_color(s_cursor, lv_color_hex(0x050b0d), 0);
		lv_obj_set_style_translate_x(s_cursor, -CURSOR_SIZE / 2, 0);
		lv_obj_set_style_translate_y(s_cursor, -CURSOR_SIZE / 2, 0);
	}
	lv_indev_set_cursor(indev, s_cursor);
}

static lv_display_t *window_start(const display_opts_t *o)
{
	lv_display_t *disp = lv_sdl_window_create(o->win_w, o->win_h);
	if (!disp)
		return NULL;
	lv_sdl_window_set_title(disp, "ADS-B Radar");
	lv_sdl_window_set_resizeable(disp, true);
	SDL_SetWindowMinimumSize(lv_sdl_window_get_window(disp), 640, 400);
	lv_sdl_mouse_create();
	lv_sdl_keyboard_create();
	printf("adsb-radar: %dx%d window\n", o->win_w, o->win_h);
	return disp;
}

static lv_display_t *fullscreen_start(const display_opts_t *o)
{
	lv_display_t *disp = lv_linux_fbdev_create();
	if (!disp || lv_linux_fbdev_set_file(disp, o->fb) != LV_RESULT_OK) {
		fprintf(stderr, "adsb-radar: can't use framebuffer %s (is your user in the video group?)\n", o->fb);
		return NULL;
	}
	int rot = o->rotate >= 0 ? o->rotate : fbcon_rotation();
	lv_display_set_rotation(disp, rotation_from_cw(rot));
	const char *console = find_console();
	if (console) {
		s_console_fd = open(console, O_RDWR | O_NOCTTY | O_CLOEXEC);
		if (s_console_fd >= 0 && ioctl(s_console_fd, KDSETMODE, KD_GRAPHICS) < 0) {
			close(s_console_fd);
			s_console_fd = -1;
		}
	}
	if (lv_evdev_discovery_start(on_input, NULL) != LV_RESULT_OK)
		fprintf(stderr, "adsb-radar: no touch or mouse input (is your user in the input group?)\n");
	printf("adsb-radar: fullscreen on %s, rotated %d\n", o->fb, rot);
	return disp;
}

lv_display_t *display_start(const display_opts_t *o)
{
	int mode = o->mode;
	if (mode == DISPLAY_AUTO)
		mode = getenv("WAYLAND_DISPLAY") || getenv("DISPLAY") ? DISPLAY_WINDOW : DISPLAY_FULLSCREEN;
	if (mode == DISPLAY_WINDOW)
		return window_start(o);
	return fullscreen_start(o);
}

void display_stop(void)
{
	if (s_console_fd >= 0) {
		ioctl(s_console_fd, KDSETMODE, KD_TEXT);
		close(s_console_fd);
		s_console_fd = -1;
	}
}
