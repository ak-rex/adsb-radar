#define _GNU_SOURCE
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input.h>
#include <linux/kd.h>
#include <linux/vt.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include "display.h"
#include "ui.h"
#include <SDL2/SDL.h>

#define FBCON_ROTATE_PATH "/sys/class/graphics/fbcon/rotate"
#define CURSOR_SIZE 12
#define MAX_MICE 4
#define BITS_LONG (8 * sizeof(long))
#define HAS_BIT(b, n) (((b)[(n) / BITS_LONG] >> ((n) % BITS_LONG)) & 1)

typedef struct {
	int fd;
	char path[300];
	int32_t x;
	int32_t y;
	bool down;
	lv_indev_t *indev;
	lv_obj_t *cursor;
} mouse_t;

static int s_console_fd = -1;
static lv_display_t *s_disp;
static mouse_t s_mice[MAX_MICE];
static float s_wheel;
static int32_t s_wheel_x;
static int32_t s_wheel_y;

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

static lv_obj_t *make_cursor(void)
{
	lv_obj_t *c = lv_obj_create(lv_layer_sys());
	lv_obj_remove_style_all(c);
	lv_obj_set_size(c, CURSOR_SIZE, CURSOR_SIZE);
	lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
	lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
	lv_obj_set_style_bg_color(c, lv_color_hex(0x40e0ff), 0);
	lv_obj_set_style_border_width(c, 2, 0);
	lv_obj_set_style_border_color(c, lv_color_hex(0x050b0d), 0);
	lv_obj_set_style_translate_x(c, -CURSOR_SIZE / 2, 0);
	lv_obj_set_style_translate_y(c, -CURSOR_SIZE / 2, 0);
	return c;
}

static void to_panel(lv_display_t *disp, int32_t x, int32_t y, lv_point_t *p)
{
	int32_t w = lv_display_get_horizontal_resolution(disp);
	int32_t h = lv_display_get_vertical_resolution(disp);
	switch (lv_display_get_rotation(disp)) {
	case LV_DISPLAY_ROTATION_90:
		p->x = y;
		p->y = w - x - 1;
		break;
	case LV_DISPLAY_ROTATION_180:
		p->x = w - x - 1;
		p->y = h - y - 1;
		break;
	case LV_DISPLAY_ROTATION_270:
		p->x = h - y - 1;
		p->y = x;
		break;
	default:
		p->x = x;
		p->y = y;
		break;
	}
}

static void drop_mouse(void *arg)
{
	mouse_t *m = arg;
	if (m->indev)
		lv_indev_delete(m->indev);
	if (m->cursor)
		lv_obj_delete(m->cursor);
	m->indev = NULL;
	m->cursor = NULL;
	m->path[0] = 0;
}

static void mouse_read(lv_indev_t *indev, lv_indev_data_t *data)
{
	mouse_t *m = lv_indev_get_user_data(indev);
	lv_display_t *disp = lv_indev_get_display(indev);
	int32_t w = lv_display_get_horizontal_resolution(disp);
	int32_t h = lv_display_get_vertical_resolution(disp);
	struct input_event ev;
	ssize_t n;
	bool moved = false;
	int wheel = 0;

	while (m->fd >= 0 && (n = read(m->fd, &ev, sizeof(ev))) == (ssize_t)sizeof(ev)) {
		if (ev.type == EV_REL && ev.code == REL_X) {
			m->x += ev.value;
			moved = true;
		} else if (ev.type == EV_REL && ev.code == REL_Y) {
			m->y += ev.value;
			moved = true;
		}
		else if (ev.type == EV_REL && ev.code == REL_WHEEL)
			wheel += ev.value;
		else if (ev.type == EV_KEY && (ev.code == BTN_LEFT || ev.code == BTN_RIGHT))
			m->down = ev.value != 0;
		m->x = LV_CLAMP(0, m->x, w - 1);
		m->y = LV_CLAMP(0, m->y, h - 1);
	}
	if (m->fd >= 0 && n < 0 && errno != EAGAIN) {
		close(m->fd);
		m->fd = -1;
		m->down = false;
		lv_async_call(drop_mouse, m);
	}
	if (moved && m->cursor && lv_obj_is_hidden(m->cursor)) {
		for (int i = 0; i < MAX_MICE; i++)
			if (s_mice[i].cursor && &s_mice[i] != m)
				lv_obj_set_hidden(s_mice[i].cursor, true);
		lv_obj_set_hidden(m->cursor, false);
	}
	if (wheel)
		ui_wheel(wheel, m->x, m->y);
	to_panel(disp, m->x, m->y, &data->point);
	data->state = m->down ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

static bool is_mouse(int fd)
{
	unsigned long ev[(EV_MAX + BITS_LONG) / BITS_LONG] = {0};
	unsigned long rel[(REL_MAX + BITS_LONG) / BITS_LONG] = {0};
	if (ioctl(fd, EVIOCGBIT(0, sizeof(ev)), ev) < 0 || !HAS_BIT(ev, EV_REL))
		return false;
	if (ioctl(fd, EVIOCGBIT(EV_REL, sizeof(rel)), rel) < 0)
		return false;
	return HAS_BIT(rel, REL_X) && HAS_BIT(rel, REL_Y);
}

static void find_mice(lv_timer_t *t)
{
	(void)t;
	DIR *d = opendir("/dev/input");
	if (!d)
		return;
	struct dirent *e;
	while ((e = readdir(d)) != NULL) {
		if (strncmp(e->d_name, "event", 5) != 0)
			continue;
		char path[300];
		snprintf(path, sizeof(path), "/dev/input/%s", e->d_name);
		mouse_t *slot = NULL;
		bool known = false;
		for (int i = 0; i < MAX_MICE; i++) {
			if (s_mice[i].path[0] && strcmp(s_mice[i].path, path) == 0)
				known = true;
			else if (!s_mice[i].path[0] && !slot)
				slot = &s_mice[i];
		}
		if (known || !slot)
			continue;
		int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
		if (fd < 0)
			continue;
		if (!is_mouse(fd)) {
			close(fd);
			continue;
		}
		slot->fd = fd;
		snprintf(slot->path, sizeof(slot->path), "%s", path);
		slot->x = lv_display_get_horizontal_resolution(s_disp) / 2;
		slot->y = lv_display_get_vertical_resolution(s_disp) / 2;
		slot->down = false;
		slot->indev = lv_indev_create();
		lv_indev_set_type(slot->indev, LV_INDEV_TYPE_POINTER);
		lv_indev_set_read_cb(slot->indev, mouse_read);
		lv_indev_set_user_data(slot->indev, slot);
		lv_indev_set_display(slot->indev, s_disp);
		slot->cursor = make_cursor();
		lv_obj_set_hidden(slot->cursor, true);
		lv_indev_set_cursor(slot->indev, slot->cursor);
		printf("adsb-radar: mouse %s\n", path);
	}
	closedir(d);
}

static void drop_indev(void *arg)
{
	lv_indev_delete(arg);
}

static void on_input(lv_indev_t *indev, lv_evdev_type_t type, void *user_data)
{
	(void)user_data;
	if (type == LV_EVDEV_TYPE_REL)
		lv_async_call(drop_indev, indev);
}

static int wheel_watch(void *user, SDL_Event *ev)
{
	(void)user;
	if (ev->type == SDL_MOUSEWHEEL) {
		float y = ev->wheel.preciseY;
		if (ev->wheel.direction == SDL_MOUSEWHEEL_FLIPPED)
			y = -y;
		s_wheel += y;
		s_wheel_x = ev->wheel.mouseX;
		s_wheel_y = ev->wheel.mouseY;
	}
	return 1;
}

static void wheel_timer(lv_timer_t *t)
{
	(void)t;
	int steps = (int)s_wheel;
	if (!steps)
		return;
	s_wheel -= (float)steps;
	ui_wheel(steps, s_wheel_x, s_wheel_y);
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
	SDL_AddEventWatch(wheel_watch, NULL);
	lv_timer_create(wheel_timer, 30, NULL);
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
	s_disp = disp;
	for (int i = 0; i < MAX_MICE; i++)
		s_mice[i].fd = -1;
	if (lv_evdev_discovery_start(on_input, NULL) != LV_RESULT_OK)
		fprintf(stderr, "adsb-radar: no touch or mouse input (is your user in the input group?)\n");
	find_mice(NULL);
	lv_timer_create(find_mice, 2000, NULL);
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
