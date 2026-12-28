#include <stdio.h>
#include <string.h>
#include "lvgl.h"
#include "settings_ui.h"

#define COL_BG 0x050b0d
#define COL_PANEL 0x0a1416
#define COL_RING 0x1d6b55
#define COL_TEXT 0x3dff93
#define COL_DIM 0x2a8a5e
#define COL_SEL 0x40e0ff
#define COL_RED 0xd9483f

#define ROW_W 640

extern const lv_image_dsc_t ak_rex_logo;

static settings_hooks_t s_h;
static lv_obj_t *s_root;
static lv_obj_t *s_back;
static lv_obj_t *s_about;
static lv_obj_t *s_feed;
static lv_obj_t *s_feed_note;
static lv_obj_t *s_out_sw;
static lv_obj_t *s_out_note;
static lv_obj_t *s_wifi_label;
static lv_obj_t *s_home_label;
static lv_obj_t *s_kb;
static lv_group_t *s_keys;
static lv_timer_t *s_timer;
static lv_obj_t *s_tab_objs[5];
static bool s_small;
static bool s_about_direct;

void settings_ui_init(const settings_hooks_t *hooks)
{
	s_h = *hooks;
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
	return l;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, int w, lv_event_cb_t cb, lv_obj_t **text_out)
{
	lv_obj_t *b = lv_button_create(parent);
	lv_obj_set_size(b, w, 40);
	lv_obj_set_style_bg_color(b, lv_color_hex(0x10302a), 0);
	lv_obj_set_style_border_color(b, lv_color_hex(COL_RING), 0);
	lv_obj_set_style_border_width(b, 1, 0);
	lv_obj_set_style_shadow_width(b, 0, 0);
	lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, NULL);
	lv_obj_t *l = label(b, &lv_font_montserrat_16, COL_TEXT);
	lv_label_set_text(l, text);
	lv_obj_set_width(l, w - 20);
	lv_label_set_long_mode(l, LV_LABEL_LONG_DOT);
	lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_center(l);
	if (text_out)
		*text_out = l;
	return b;
}

static lv_obj_t *screen(void)
{
	lv_obj_t *s = lv_obj_create(NULL);
	lv_obj_set_style_bg_color(s, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_bg_opa(s, LV_OPA_COVER, 0);
	lv_obj_set_style_border_width(s, 0, 0);
	lv_obj_set_style_radius(s, 0, 0);
	lv_obj_set_style_pad_all(s, 0, 0);
	lv_obj_set_scrollable(s, false);
	return s;
}

static void set_text(lv_obj_t *l, const char *text)
{
	if (l && strcmp(lv_label_get_text(l), text) != 0)
		lv_label_set_text(l, text);
}

static void keys_to(lv_obj_t *ta)
{
	if (!s_keys)
		s_keys = lv_group_create();
	lv_group_remove_all_objs(s_keys);
	if (ta) {
		lv_group_add_obj(s_keys, ta);
		for (int i = 0; i < 5; i++)
			if (s_tab_objs[i])
				lv_group_add_obj(s_keys, s_tab_objs[i]);
		lv_group_focus_obj(ta);
	}
	for (lv_indev_t *i = lv_indev_get_next(NULL); i; i = lv_indev_get_next(i))
		if (lv_indev_get_type(i) == LV_INDEV_TYPE_KEYPAD)
			lv_indev_set_group(i, ta ? s_keys : NULL);
}

static void kb_hide(void)
{
	if (s_kb)
		lv_obj_set_hidden(s_kb, true);
	if (s_feed)
		lv_obj_remove_state(s_feed, LV_STATE_FOCUSED);
}

static void apply_feed(void)
{
	if (s_h.feed_set)
		s_h.feed_set(lv_textarea_get_text(s_feed));
	kb_hide();
}

static void set_cb(lv_event_t *e)
{
	(void)e;
	apply_feed();
}

static void kb_cb(lv_event_t *e)
{
	lv_event_code_t c = lv_event_get_code(e);
	if (c == LV_EVENT_READY)
		apply_feed();
	else if (c == LV_EVENT_CANCEL)
		kb_hide();
}

static void feed_focus_cb(lv_event_t *e)
{
	(void)e;
	if (s_small)
		return;
	lv_obj_set_hidden(s_kb, false);
	lv_keyboard_set_textarea(s_kb, s_feed);
}

static void feed_ready_cb(lv_event_t *e)
{
	(void)e;
	apply_feed();
}

static void out_cb(lv_event_t *e)
{
	(void)e;
	if (s_h.out_set)
		s_h.out_set(lv_obj_has_state(s_out_sw, LV_STATE_CHECKED));
}

static void home_text(void)
{
	if (s_h.home_get)
		set_text(s_home_label, s_h.home_get() ? "Clear home" : s_small ? "Set home" : "Set home to map centre");
}

static void home_cb(lv_event_t *e)
{
	(void)e;
	kb_hide();
	if (s_h.home_set(!s_h.home_get()))
		home_text();
	else
		set_text(s_home_label, "No map yet");
}

static void wifi_cb(lv_event_t *e)
{
	(void)e;
	kb_hide();
	if (s_h.wifi_open)
		s_h.wifi_open();
}

static void close_all(void);

static void about_close_cb(lv_event_t *e)
{
	(void)e;
	if (!s_about)
		return;
	if (s_about_direct) {
		close_all();
		return;
	}
	lv_screen_load(s_root);
	lv_obj_delete_async(s_about);
	s_about = NULL;
	keys_to(s_feed);
}

static void about_cb(lv_event_t *e)
{
	(void)e;
	kb_hide();
	keys_to(NULL);
	int w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int h = lv_display_get_vertical_resolution(lv_display_get_default());
	s_about = screen();
	lv_obj_add_event_cb(s_about, about_close_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_clickable(s_about, true);

	lv_obj_t *col = lv_obj_create(s_about);
	lv_obj_remove_style_all(col);
	lv_obj_set_size(col, w, LV_SIZE_CONTENT);
	lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
	lv_obj_set_flex_align(col, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
	bool small = h < 300 || w < 500;
	lv_obj_set_style_pad_row(col, small ? 3 : 10, 0);
	lv_obj_set_clickable(col, false);
	lv_obj_center(col);

	lv_obj_t *logo = lv_image_create(col);
	lv_image_set_src(logo, &ak_rex_logo);
	int lw = ak_rex_logo.header.w, lh = ak_rex_logo.header.h;
	int room_w = w - 40, room_h = h - (small ? 86 : 200);
	int scale = 256;
	if (lw > room_w)
		scale = 256 * room_w / lw;
	if (lh * scale / 256 > room_h)
		scale = 256 * room_h / lh;
	if (scale < 64)
		scale = 64;
	if (scale != 256) {
		lv_image_set_scale(logo, (uint32_t)scale);
		lv_obj_set_size(logo, lw * scale / 256, lh * scale / 256);
		lv_image_set_inner_align(logo, LV_IMAGE_ALIGN_CENTER);
	}

	const lv_font_t *big = small ? &lv_font_montserrat_14 : &lv_font_montserrat_20;
	const lv_font_t *note = small ? &lv_font_montserrat_12 : &lv_font_montserrat_14;
	lv_obj_t *name = label(col, big, 0xeae6e6);
	lv_label_set_text(name, "AK-Rex");
	lv_obj_t *site = label(col, big, COL_RED);
	lv_label_set_text(site, "ak-rex.com");
	if (s_h.app && s_h.app[0]) {
		lv_obj_t *app = label(col, note, COL_DIM);
		lv_label_set_text(app, s_h.app);
	}
	lv_obj_t *hint = label(col, note, COL_DIM);
	lv_label_set_text(hint, s_h.keys ? "tap or press a key to go back" : "tap anywhere to go back");
	lv_screen_load(s_about);
}

static void close_all(void)
{
	if (s_timer)
		lv_timer_delete(s_timer);
	s_timer = NULL;
	keys_to(NULL);
	lv_screen_load(s_back);
	if (s_about)
		lv_obj_delete_async(s_about);
	s_about = NULL;
	lv_obj_delete_async(s_root);
	s_root = NULL;
	s_feed = s_feed_note = s_out_sw = s_out_note = s_wifi_label = s_home_label = s_kb = NULL;
	memset(s_tab_objs, 0, sizeof(s_tab_objs));
	s_about_direct = false;
}

static void close_cb(lv_event_t *e)
{
	(void)e;
	close_all();
}

static bool s_hooked;
static bool s_reopen;

static void reopen(void *arg)
{
	(void)arg;
	s_reopen = false;
	if (!s_root || lv_screen_active() != (s_about ? s_about : s_root))
		return;
	close_all();
	settings_ui_open();
}

static void resized_cb(lv_event_t *e)
{
	(void)e;
	if (s_reopen || !s_root)
		return;
	s_reopen = true;
	lv_async_call(reopen, NULL);
}

static void update(lv_timer_t *t)
{
	(void)t;
	char buf[160], line[200];
	if (s_h.feed_status) {
		s_h.feed_status(buf, sizeof(buf));
		set_text(s_feed_note, buf);
	}
	if (s_h.out_status) {
		s_h.out_status(buf, sizeof(buf));
		set_text(s_out_note, buf);
	}
	if (s_h.out_get && s_out_sw) {
		bool on = s_h.out_get();
		if (on != lv_obj_has_state(s_out_sw, LV_STATE_CHECKED)) {
			if (on)
				lv_obj_add_state(s_out_sw, LV_STATE_CHECKED);
			else
				lv_obj_remove_state(s_out_sw, LV_STATE_CHECKED);
		}
	}
	if (s_h.wifi_status && s_wifi_label) {
		s_h.wifi_status(buf, sizeof(buf));
		snprintf(line, sizeof(line), LV_SYMBOL_WIFI "  Wi-Fi: %s", buf);
		set_text(s_wifi_label, line);
	}
	home_text();
}

static lv_obj_t *small_button(lv_obj_t *parent, const char *text, int w, int h, lv_event_cb_t cb)
{
	lv_obj_t *l;
	lv_obj_t *b = button(parent, text, w, cb, &l);
	lv_obj_set_height(b, h);
	lv_obj_set_style_pad_all(b, 0, 0);
	lv_obj_set_style_text_font(l, &lv_font_montserrat_12, 0);
	lv_obj_set_width(l, w - 6);
	lv_obj_center(l);
	return b;
}

static void open_small(int w, int h)
{
	int x = 8, rw = w - 16;
	s_back = lv_screen_active();
	s_root = screen();

	lv_obj_t *title = label(s_root, &lv_font_montserrat_14, COL_TEXT);
	lv_label_set_text(title, LV_SYMBOL_SETTINGS "  Settings");
	lv_obj_set_pos(title, x, 8);
	lv_obj_t *close = small_button(s_root, LV_SYMBOL_CLOSE " Close", 64, 24, close_cb);
	lv_obj_set_pos(close, x + rw - 64, 4);
	lv_obj_t *ab = small_button(s_root, "About", 58, 24, about_cb);
	lv_obj_set_pos(ab, x + rw - 64 - 64, 4);
	lv_obj_t *hb = NULL;
	if (s_h.home_get && s_h.home_set) {
		hb = small_button(s_root, "", 76, 24, home_cb);
		lv_obj_set_pos(hb, x + rw - 64 - 64 - 82, 4);
		s_home_label = lv_obj_get_child(hb, 0);
	}

	lv_obj_t *fl = label(s_root, &lv_font_montserrat_12, COL_TEXT);
	lv_label_set_text(fl, "Feed in: IP, host or host:port");
	lv_obj_set_pos(fl, x, 34);
	lv_obj_set_width(fl, rw);
	lv_label_set_long_mode(fl, LV_LABEL_LONG_DOT);
	s_feed = lv_textarea_create(s_root);
	lv_obj_set_pos(s_feed, x, 50);
	lv_obj_set_size(s_feed, rw - 60, 30);
	lv_obj_set_style_pad_ver(s_feed, 5, 0);
	lv_obj_set_style_pad_hor(s_feed, 6, 0);
	lv_textarea_set_one_line(s_feed, true);
	lv_textarea_set_max_length(s_feed, 79);
	lv_textarea_set_placeholder_text(s_feed, "e.g. 192.168.1.50");
	lv_obj_set_style_text_font(s_feed, &lv_font_montserrat_14, 0);
	if (s_h.feed_get) {
		char cur[80];
		s_h.feed_get(cur, sizeof(cur));
		lv_textarea_set_text(s_feed, cur);
	}
	lv_obj_add_event_cb(s_feed, feed_ready_cb, LV_EVENT_READY, NULL);
	lv_obj_t *set = small_button(s_root, LV_SYMBOL_OK " Set", 54, 30, set_cb);
	lv_obj_set_pos(set, x + rw - 54, 50);
	s_feed_note = label(s_root, &lv_font_montserrat_12, COL_SEL);
	lv_obj_set_pos(s_feed_note, x, 84);
	lv_obj_set_width(s_feed_note, rw);
	lv_label_set_long_mode(s_feed_note, LV_LABEL_LONG_DOT);
	lv_label_set_text(s_feed_note, "");

	lv_obj_t *ol = label(s_root, &lv_font_montserrat_12, COL_TEXT);
	lv_label_set_text(ol, "Feed out: share the dongle");
	lv_obj_set_pos(ol, x, 106);
	s_out_sw = lv_switch_create(s_root);
	lv_obj_set_pos(s_out_sw, x + rw - 46, 102);
	lv_obj_set_size(s_out_sw, 46, 22);
	lv_obj_set_style_bg_color(s_out_sw, lv_color_hex(COL_RING), LV_PART_INDICATOR | LV_STATE_CHECKED);
	if (s_h.out_get && s_h.out_get())
		lv_obj_add_state(s_out_sw, LV_STATE_CHECKED);
	lv_obj_add_event_cb(s_out_sw, out_cb, LV_EVENT_VALUE_CHANGED, NULL);
	s_out_note = label(s_root, &lv_font_montserrat_12, COL_SEL);
	lv_obj_set_pos(s_out_note, x, 128);
	lv_obj_set_width(s_out_note, rw);
	lv_label_set_long_mode(s_out_note, LV_LABEL_LONG_DOT);
	lv_label_set_text(s_out_note, "");
	if (s_h.keys) {
		lv_obj_t *hint = label(s_root, &lv_font_montserrat_12, COL_DIM);
		lv_label_set_text(hint, "Tab: next   Enter: set   Esc: close");
		lv_obj_set_pos(hint, x, h - 18);
	}

	s_kb = lv_keyboard_create(s_root);
	lv_keyboard_set_textarea(s_kb, s_feed);
	lv_obj_set_hidden(s_kb, true);
	s_tab_objs[0] = set;
	s_tab_objs[1] = s_out_sw;
	s_tab_objs[2] = ab;
	s_tab_objs[3] = close;
	s_tab_objs[4] = hb;
}

bool settings_ui_about_shown(void)
{
	return s_about && lv_screen_active() == s_about;
}

bool settings_ui_escape(void)
{
	if (s_about) {
		about_close_cb(NULL);
		return true;
	}
	if (s_root) {
		close_all();
		return true;
	}
	return false;
}

void settings_ui_about(void)
{
	if (s_about)
		return;
	if (!s_root) {
		settings_ui_open();
		s_about_direct = true;
	}
	about_cb(NULL);
}

void settings_ui_open(void)
{
	if (s_root)
		return;
	if (!s_hooked) {
		lv_display_add_event_cb(lv_display_get_default(), resized_cb, LV_EVENT_RESOLUTION_CHANGED, NULL);
		s_hooked = true;
	}
	int w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int h = lv_display_get_vertical_resolution(lv_display_get_default());
	s_small = h < 300 || w < 500;
	if (s_small) {
		open_small(w, h);
		keys_to(s_feed);
		update(NULL);
		s_timer = lv_timer_create(update, 500, NULL);
		lv_screen_load(s_root);
		return;
	}
	int rw = w - 48 < ROW_W ? w - 48 : ROW_W;
	int x = (w - rw) / 2;
	int kh = h * 45 / 100;
	if (kh < 200)
		kh = 200;
	int bh = s_h.wifi_open ? 334 : 282;
	int y0 = (h - bh) / 2;
	if (y0 > h - kh - 154)
		y0 = h - kh - 154;
	if (y0 < 10)
		y0 = 10;
	s_back = lv_screen_active();
	s_root = screen();

	lv_obj_t *title = label(s_root, &lv_font_montserrat_20, COL_TEXT);
	lv_label_set_text(title, LV_SYMBOL_SETTINGS "  Settings");
	lv_obj_set_pos(title, x, y0 + 6);
	lv_obj_t *close = button(s_root, LV_SYMBOL_CLOSE "  Close", 130, close_cb, NULL);
	lv_obj_set_pos(close, x + rw - 130, y0);

	int y = y0 + 54;
	lv_obj_t *fl = label(s_root, &lv_font_montserrat_16, COL_TEXT);
	lv_label_set_text(fl, "Feed in: an IP or host (finds the port), or host:port");
	lv_obj_set_pos(fl, x, y);
	lv_obj_set_width(fl, rw);
	lv_label_set_long_mode(fl, LV_LABEL_LONG_DOT);
	s_feed_note = label(s_root, &lv_font_montserrat_14, COL_SEL);
	lv_obj_set_pos(s_feed_note, x, y + 24);
	lv_obj_set_width(s_feed_note, rw);
	lv_label_set_long_mode(s_feed_note, LV_LABEL_LONG_DOT);
	lv_label_set_text(s_feed_note, "");
	s_feed = lv_textarea_create(s_root);
	lv_obj_set_pos(s_feed, x, y + 48);
	lv_obj_set_size(s_feed, rw - 140, 44);
	lv_textarea_set_one_line(s_feed, true);
	lv_textarea_set_max_length(s_feed, 79);
	lv_textarea_set_placeholder_text(s_feed, "e.g. 192.168.1.50 or pi.local:30005");
	lv_obj_set_style_text_font(s_feed, &lv_font_montserrat_16, 0);
	if (s_h.feed_get) {
		char cur[80];
		s_h.feed_get(cur, sizeof(cur));
		lv_textarea_set_text(s_feed, cur);
	}
	lv_obj_add_event_cb(s_feed, feed_focus_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_add_event_cb(s_feed, feed_ready_cb, LV_EVENT_READY, NULL);
	lv_obj_t *set = button(s_root, LV_SYMBOL_OK "  Set", 130, set_cb, NULL);
	lv_obj_set_pos(set, x + rw - 130, y + 50);
	s_tab_objs[0] = set;

	y += 112;
	lv_obj_t *ol = label(s_root, &lv_font_montserrat_16, COL_TEXT);
	lv_label_set_text(ol, "Feed out: share the dongle's messages");
	lv_obj_set_pos(ol, x, y + 6);
	s_out_sw = lv_switch_create(s_root);
	lv_obj_set_pos(s_out_sw, x + rw - 70, y);
	lv_obj_set_size(s_out_sw, 70, 34);
	lv_obj_set_style_bg_color(s_out_sw, lv_color_hex(COL_RING), LV_PART_INDICATOR | LV_STATE_CHECKED);
	if (s_h.out_get && s_h.out_get())
		lv_obj_add_state(s_out_sw, LV_STATE_CHECKED);
	lv_obj_add_event_cb(s_out_sw, out_cb, LV_EVENT_VALUE_CHANGED, NULL);
	s_tab_objs[1] = s_out_sw;
	s_out_note = label(s_root, &lv_font_montserrat_14, COL_SEL);
	lv_obj_set_pos(s_out_note, x, y + 40);
	lv_obj_set_width(s_out_note, rw);
	lv_label_set_long_mode(s_out_note, LV_LABEL_LONG_DOT);
	lv_label_set_text(s_out_note, "");

	y += 76;
	if (s_h.wifi_open) {
		lv_obj_t *wb = button(s_root, LV_SYMBOL_WIFI "  Wi-Fi", rw, wifi_cb, &s_wifi_label);
		lv_obj_set_pos(wb, x, y);
		y += 52;
	}
	int aw = rw;
	if (s_h.home_get && s_h.home_set) {
		aw = (rw - 12) / 2;
		lv_obj_t *hb = button(s_root, "", aw, home_cb, &s_home_label);
		lv_obj_set_pos(hb, x + rw - aw, y);
		s_tab_objs[4] = hb;
	}
	lv_obj_t *ab = button(s_root, LV_SYMBOL_LIST "  About", aw, about_cb, NULL);
	lv_obj_set_pos(ab, x, y);
	s_tab_objs[2] = ab;
	s_tab_objs[3] = close;

	s_kb = lv_keyboard_create(s_root);
	lv_obj_set_size(s_kb, w, kh);
	lv_obj_align(s_kb, LV_ALIGN_TOP_LEFT, 0, h - kh);
	lv_keyboard_set_textarea(s_kb, s_feed);
	lv_obj_add_event_cb(s_kb, kb_cb, LV_EVENT_READY, NULL);
	lv_obj_add_event_cb(s_kb, kb_cb, LV_EVENT_CANCEL, NULL);
	lv_obj_set_hidden(s_kb, true);

	keys_to(s_feed);
	update(NULL);
	s_timer = lv_timer_create(update, 500, NULL);
	lv_screen_load(s_root);
}
