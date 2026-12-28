#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include "lvgl.h"
#include "src/misc/cache/instance/lv_image_cache.h"
#include "details.h"
#include "ui.h"

#define MARKERS 64
#define MAX_ROWS 40
#define ROW_H 28
#define PANEL_MIN_W 360
#define PANEL_MIN_H 260
#define SCOPE_MIN 200
#define PHOTO_MAX (1024 * 768 * 3)
#define CARD_TEXT_H 210
#define KEY_W 38
#define COL_ALERT 0xff5050
#define TILE 256
#define MAX_TILES 49
#define MAX_UNDER 16
#define MAP_MARGIN 128
#define MAX_ZOOM 18
#define EARTH_MPP 156543.03392
#define M_PER_NM 1852.0

#define COL_BG 0x050b0d
#define COL_RING 0x1d6b55
#define COL_TEXT 0x3dff93
#define COL_DIM 0x2a8a5e
#define COL_PLANE 0xffc640
#define COL_STALE 0x8a6d2a
#define COL_DEMO 0xff5050
#define COL_SEL 0x40e0ff
#define ZOOM_MIN 3
#define ZOOM_MAX 12
#define PICK_PX 28
#define DRAG_PX 8
#define SETTLE_PLANES 5
#define SMALL_PANEL_W 150
#define SMALL_TOP 50
#define SMALL_ROW_H 16

typedef struct {
	lv_obj_t *halo;
	lv_obj_t *line;
	lv_obj_t *label;
	lv_point_precise_t pts[4];
	uint32_t col;
	bool shown;
} marker_t;

#define MARK_BOX 30

typedef struct {
	int idx;
	double dist;
} order_t;

static ui_config_t s_cfg;
static int s_scope_size;
static int s_scope_r;
static int s_table_rows;
static ui_snapshot_fn s_snapshot;
static ui_gain_fn s_gain;
static lv_obj_t *s_gain_label;
static lv_obj_t *s_scope;
static lv_obj_t *s_map;
static lv_obj_t *s_tiles[MAX_TILES];
static lv_obj_t *s_under[MAX_UNDER];
static lv_obj_t *s_title;
static lv_obj_t *s_status;
static lv_obj_t *s_table;
static lv_obj_t *s_centre_label;
static lv_obj_t *s_credit;
static lv_obj_t *s_ring_label[3];
static marker_t s_markers[MARKERS];
static ui_plane_t s_planes[UI_MAX_PLANES];
static order_t s_order[UI_MAX_PLANES];
static ui_status_t s_st;
static double s_lat0;
static double s_lon0;
static bool s_centre_set;
static bool s_centre_fixed;
static bool s_recentre_now;
static int s_centre_n;
static bool s_panned;
static bool s_drag_on;
static bool s_drag_moved;
static lv_point_t s_drag_from;
static double s_drag_cwx;
static double s_drag_cwy;
static int s_drag_zoom;
static lv_obj_t *s_recentre;
static lv_point_t s_drag_line[MARKERS];
static lv_point_t s_drag_label[MARKERS];
static char s_style[64];
static int8_t s_zoom_have[MAX_ZOOM + 1];
static int s_zoom;
static double s_cwx;
static double s_cwy;
static double s_nm_per_px;
static int s_laid_zoom = -1;
static unsigned s_tiles_gen;
static double s_laid_lat;
static double s_laid_lon;
static char s_map_note[72];
static int s_zoom_adj = 1;
static int s_title_demo = -1;
static bool s_sel;
static uint32_t s_sel_icao;
static uint32_t s_marker_icao[MARKERS];
static int32_t s_marker_x[MARKERS];
static int32_t s_marker_y[MARKERS];
static int s_markers_used;
static lv_obj_t *s_detail;
static lv_obj_t *s_card;
static lv_obj_t *s_photo;
static lv_obj_t *s_photo_note;
static lv_obj_t *s_info;
static int s_card_w;
static int s_card_h;
static details_t s_det;
static uint8_t *s_det_px;
static lv_image_dsc_t s_det_img;
static uint32_t s_shown_icao;
static bool s_card_on;
static lv_obj_t *s_live_key[2];
static lv_obj_t *s_live_val[2];
static lv_obj_t *s_nav;
static ui_plane_t s_sel_plane;
static bool s_sel_live;
static double s_sel_dist;
static double s_sel_brg;
static int s_live_y;
static bool s_wide;
static int s_info_x;
static int s_info_w;
static lv_obj_t *s_net_btn;
static lv_obj_t *s_net_label;
static bool s_small;
static int s_cols = 4;
static bool s_photo_mode;
static double s_marker_dist[MARKERS];

static void refresh(lv_timer_t *t);
static void update_card(void);
static void card_layout(void);

static void plain(lv_obj_t *o)
{
	lv_obj_set_scrollable(o, false);
	lv_obj_set_clickable(o, false);
}

static void label_text(lv_obj_t *l, const char *t)
{
	if (strcmp(lv_label_get_text(l), t) != 0)
		lv_label_set_text(l, t);
}

static void cell_text(lv_obj_t *t, uint32_t row, uint32_t col, const char *v)
{
	const char *was = lv_table_get_cell_value(t, row, col);
	if (!was || strcmp(was, v) != 0)
		lv_table_set_cell_value(t, row, col, v);
}

static void backing(lv_obj_t *l)
{
	lv_obj_set_style_bg_color(l, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_bg_opa(l, LV_OPA_60, 0);
	lv_obj_set_style_pad_hor(l, 3, 0);
	lv_obj_set_style_pad_ver(l, 1, 0);
	lv_obj_set_style_radius(l, 3, 0);
}

static lv_obj_t *text(lv_obj_t *parent, const lv_font_t *font, uint32_t colour)
{
	lv_obj_t *l = lv_label_create(parent);
	lv_obj_set_style_text_font(l, font, 0);
	lv_obj_set_style_text_color(l, lv_color_hex(colour), 0);
	return l;
}

static bool is_dir(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISDIR(st.st_mode);
}

static bool is_file(const char *path)
{
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

static bool can_fetch(const char *style)
{
	return s_cfg.tile_want && s_cfg.tile_source && style[0] && s_cfg.tile_source(style);
}

static bool make_style(void)
{
	char path[512];
	const char *style = can_fetch(s_cfg.style) ? s_cfg.style : can_fetch("osm") ? "osm" : NULL;
	if (!style)
		return false;
	mkdir(s_cfg.maps_dir, 0755);
	snprintf(path, sizeof(path), "%s/%s", s_cfg.maps_dir, style);
	mkdir(path, 0755);
	if (!is_dir(path))
		return false;
	snprintf(s_style, sizeof(s_style), "%s", style);
	printf("adsb-radar: made %s, map tiles will download as needed\n", path);
	return true;
}

static int scan_zooms(void)
{
	char path[512];
	int top = -1;
	for (int z = 0; z <= MAX_ZOOM; z++) {
		snprintf(path, sizeof(path), "%s/%s/%d", s_cfg.maps_dir, s_style, z);
		s_zoom_have[z] = is_dir(path) ? 1 : 0;
		if (s_zoom_have[z])
			top = z;
	}
	return top;
}

static void find_style(void)
{
	char path[512];

	s_style[0] = 0;
	memset(s_zoom_have, -1, sizeof(s_zoom_have));
	if (!is_dir(s_cfg.maps_dir) && !make_style()) {
		snprintf(s_map_note, sizeof(s_map_note), "no maps folder: no map");
		printf("adsb-radar: no maps folder at %s\n", s_cfg.maps_dir);
		return;
	}
	snprintf(path, sizeof(path), "%s/%s", s_cfg.maps_dir, s_cfg.style);
	if (s_cfg.style[0] && is_dir(path)) {
		snprintf(s_style, sizeof(s_style), "%s", s_cfg.style);
	} else {
		DIR *d = opendir(s_cfg.maps_dir);
		struct dirent *e;
		while (d && (e = readdir(d)) != NULL) {
			if (e->d_name[0] == '.')
				continue;
			if (strlen(e->d_name) >= sizeof(s_style))
				continue;
			snprintf(path, sizeof(path), "%s/%s", s_cfg.maps_dir, e->d_name);
			if (is_dir(path)) {
				snprintf(s_style, sizeof(s_style), "%.63s", e->d_name);
				break;
			}
		}
		if (d)
			closedir(d);
	}
	if (!s_style[0] && !make_style()) {
		snprintf(s_map_note, sizeof(s_map_note), "no map styles: no map");
		printf("adsb-radar: no map styles in %s\n", s_cfg.maps_dir);
		return;
	}
	int top = scan_zooms();
	snprintf(s_map_note, sizeof(s_map_note), "map %.24s z%d max", s_style, top);
	printf("adsb-radar: map style '%s' in %s, deepest zoom %d\n", s_style, s_cfg.maps_dir, top);
}

static const char *credit_for(const char *style)
{
	if (s_cfg.tile_carto && s_cfg.tile_carto(style))
		return "(c) OpenStreetMap contributors, (c) CARTO";
	if (strstr(style, "atlas") || strstr(style, "outdoor"))
		return "Maps (c) Thunderforest, data (c) OpenStreetMap";
	if (strcmp(style, "dark-matter-brown") == 0 || strcmp(style, "positron") == 0)
		return "Maps (c) Geoapify, data (c) OpenStreetMap";
	if (strstr(style, "dark-matter") || strstr(style, "positron"))
		return "Style (c) CARTO, data (c) OpenStreetMap";
	return "Map data (c) OpenStreetMap contributors";
}

static void world_px(double lat, double lon, int z, double *x, double *y)
{
	double n = TILE * pow(2.0, z);
	double r = lat * M_PI / 180.0;
	if (r > 1.4844)
		r = 1.4844;
	if (r < -1.4844)
		r = -1.4844;
	*x = (lon + 180.0) / 360.0 * n;
	*y = (1.0 - asinh(tan(r)) / M_PI) / 2.0 * n;
}

static void world_ll(double x, double y, int z, double *lat, double *lon)
{
	double n = TILE * pow(2.0, z);
	*lon = x / n * 360.0 - 180.0;
	*lat = atan(sinh(M_PI * (1.0 - 2.0 * y / n))) * 180.0 / M_PI;
}

static void net_cb(lv_event_t *e)
{
	(void)e;
	if (s_cfg.settings_open)
		s_cfg.settings_open();
}

static void zoom_cb(lv_event_t *e)
{
	s_zoom_adj += (int)(intptr_t)lv_event_get_user_data(e);
	refresh(NULL);
}

void ui_wheel(int steps, int32_t x, int32_t y)
{
	lv_area_t a;
	if (!steps || !s_scope || s_drag_on || lv_obj_get_screen(s_scope) != lv_screen_active())
		return;
	lv_obj_get_coords(s_scope, &a);
	if (x < a.x1 || x > a.x2 || y < a.y1 || y > a.y2)
		return;
	s_zoom_adj += steps;
	refresh(NULL);
}

static void gain_cb(lv_event_t *e)
{
	if (s_gain)
		s_gain((int)(intptr_t)lv_event_get_user_data(e));
	refresh(NULL);
}

static void scope_point(lv_point_t *p)
{
	lv_area_t a;
	lv_indev_get_point(lv_indev_active(), p);
	lv_obj_get_coords(s_scope, &a);
	p->x -= a.x1;
	p->y -= a.y1;
}

static void pan_to(int32_t dx, int32_t dy)
{
	double lat, lon;
	world_ll(s_drag_cwx - dx, s_drag_cwy - dy, s_drag_zoom, &lat, &lon);
	if (lat > 85.0)
		lat = 85.0;
	if (lat < -85.0)
		lat = -85.0;
	while (lon > 180.0)
		lon -= 360.0;
	while (lon < -180.0)
		lon += 360.0;
	s_lat0 = lat;
	s_lon0 = lon;
	s_centre_fixed = true;
	if (!s_panned) {
		s_panned = true;
		if (s_recentre)
			lv_obj_set_hidden(s_recentre, false);
	}
	refresh(NULL);
}

static void drag_preview(int32_t dx, int32_t dy)
{
	lv_obj_set_pos(s_map, dx - MAP_MARGIN, dy - MAP_MARGIN);
	for (int i = 0; i < MARKERS; i++) {
		if (!s_markers[i].shown)
			continue;
		lv_obj_set_pos(s_markers[i].halo, s_drag_line[i].x + dx, s_drag_line[i].y + dy);
		lv_obj_set_pos(s_markers[i].line, s_drag_line[i].x + dx, s_drag_line[i].y + dy);
		lv_obj_set_pos(s_markers[i].label, s_drag_label[i].x + dx, s_drag_label[i].y + dy);
	}
}

static void scope_drag_cb(lv_event_t *e)
{
	lv_event_code_t code = lv_event_get_code(e);
	lv_point_t p;

	if (code == LV_EVENT_PRESSED) {
		scope_point(&s_drag_from);
		s_drag_on = s_centre_set;
		s_drag_moved = false;
		s_drag_cwx = s_cwx;
		s_drag_cwy = s_cwy;
		s_drag_zoom = s_zoom;
		for (int i = 0; i < MARKERS; i++) {
			s_drag_line[i].x = lv_obj_get_x(s_markers[i].line);
			s_drag_line[i].y = lv_obj_get_y(s_markers[i].line);
			s_drag_label[i].x = lv_obj_get_x(s_markers[i].label);
			s_drag_label[i].y = lv_obj_get_y(s_markers[i].label);
		}
		return;
	}
	if (!s_drag_on)
		return;
	scope_point(&p);
	int32_t dx = p.x - s_drag_from.x, dy = p.y - s_drag_from.y;
	if (code == LV_EVENT_PRESSING) {
		if (!s_drag_moved && dx * dx + dy * dy < DRAG_PX * DRAG_PX)
			return;
		s_drag_moved = true;
		drag_preview(dx, dy);
		return;
	}
	s_drag_on = false;
	if (s_drag_moved) {
		lv_obj_set_pos(s_map, -MAP_MARGIN, -MAP_MARGIN);
		pan_to(dx, dy);
	}
}

static void recentre_cb(lv_event_t *e)
{
	(void)e;
	s_panned = false;
	lv_obj_set_hidden(s_recentre, true);
	if (s_cfg.home_set) {
		s_lat0 = s_cfg.home_lat;
		s_lon0 = s_cfg.home_lon;
		s_centre_fixed = true;
	} else {
		s_centre_fixed = false;
		s_recentre_now = true;
	}
	refresh(NULL);
}

static void scope_click_cb(lv_event_t *e)
{
	(void)e;
	lv_point_t p;
	if (s_drag_moved) {
		s_drag_moved = false;
		return;
	}
	scope_point(&p);
	int best = -1;
	int32_t best_d2 = PICK_PX * PICK_PX;
	for (int i = 0; i < s_markers_used; i++) {
		int32_t dx = s_marker_x[i] - p.x, dy = s_marker_y[i] - p.y;
		int32_t d2 = dx * dx + dy * dy;
		if (d2 <= best_d2) {
			best_d2 = d2;
			best = i;
		}
	}
	if (best >= 0) {
		s_sel = true;
		s_sel_icao = s_marker_icao[best];
	} else {
		s_sel = false;
	}
	refresh(NULL);
}

static void build_scope(lv_obj_t *scr, int x, int y)
{
	s_scope = lv_obj_create(scr);
	lv_obj_set_size(s_scope, s_scope_size, s_scope_size);
	lv_obj_set_pos(s_scope, x, y);
	lv_obj_set_style_bg_color(s_scope, lv_color_hex(COL_BG), 0);
	lv_obj_set_style_border_width(s_scope, 0, 0);
	lv_obj_set_style_radius(s_scope, 0, 0);
	lv_obj_set_style_pad_all(s_scope, 0, 0);
	plain(s_scope);

	s_map = lv_obj_create(s_scope);
	lv_obj_set_size(s_map, s_scope_size + 2 * MAP_MARGIN, s_scope_size + 2 * MAP_MARGIN);
	lv_obj_set_pos(s_map, -MAP_MARGIN, -MAP_MARGIN);
	lv_obj_set_style_bg_opa(s_map, LV_OPA_TRANSP, 0);
	lv_obj_set_style_border_width(s_map, 0, 0);
	lv_obj_set_style_radius(s_map, 0, 0);
	lv_obj_set_style_pad_all(s_map, 0, 0);
	plain(s_map);
	for (int i = 0; i < MAX_UNDER; i++) {
		s_under[i] = lv_image_create(s_map);
		lv_image_set_pivot(s_under[i], 0, 0);
		lv_obj_set_hidden(s_under[i], true);
		plain(s_under[i]);
	}
	for (int i = 0; i < MAX_TILES; i++) {
		s_tiles[i] = lv_image_create(s_map);
		lv_image_set_pivot(s_tiles[i], 0, 0);
		lv_obj_set_hidden(s_tiles[i], true);
		plain(s_tiles[i]);
	}

	for (int i = 0; i < 3; i++) {
		int r = s_scope_r * (i + 1) / 3;
		lv_obj_t *ring = lv_obj_create(s_scope);
		lv_obj_set_size(ring, 2 * r, 2 * r);
		lv_obj_center(ring);
		lv_obj_set_style_bg_opa(ring, LV_OPA_TRANSP, 0);
		lv_obj_set_style_border_width(ring, 1, 0);
		lv_obj_set_style_border_color(ring, lv_color_hex(COL_RING), 0);
		lv_obj_set_style_radius(ring, LV_RADIUS_CIRCLE, 0);
		plain(ring);
		s_ring_label[i] = text(s_scope, &lv_font_montserrat_12, COL_TEXT);
		backing(s_ring_label[i]);
		lv_obj_set_pos(s_ring_label[i], s_scope_size / 2 + (int)(r * 0.707) + 4, s_scope_size / 2 - (int)(r * 0.707) - 14);
	}

	static lv_point_precise_t h[2], v[2];
	int c = s_scope_size / 2;
	h[0].x = c - s_scope_r;
	h[0].y = c;
	h[1].x = c + s_scope_r;
	h[1].y = c;
	v[0].x = c;
	v[0].y = c - s_scope_r;
	v[1].x = c;
	v[1].y = c + s_scope_r;
	lv_point_precise_t *axes[2] = {h, v};
	for (int i = 0; i < 2; i++) {
		lv_obj_t *l = lv_line_create(s_scope);
		lv_line_set_points(l, axes[i], 2);
		lv_obj_set_style_line_color(l, lv_color_hex(COL_RING), 0);
		lv_obj_set_style_line_width(l, 1, 0);
		plain(l);
	}
	lv_obj_t *n = text(s_scope, s_small ? &lv_font_montserrat_12 : &lv_font_montserrat_16, COL_TEXT);
	lv_label_set_text(n, "N");
	backing(n);
	lv_obj_set_pos(n, s_scope_size / 2 - (s_small ? 5 : 8), 0);

	s_centre_label = text(s_scope, &lv_font_montserrat_12, COL_TEXT);
	backing(s_centre_label);
	if (s_small) {
		lv_label_set_text(s_centre_label, "");
		lv_obj_align(s_centre_label, LV_ALIGN_TOP_RIGHT, -4, 4);
		lv_obj_set_hidden(s_centre_label, true);
	} else {
		lv_obj_set_pos(s_centre_label, 3, s_scope_size - 19);
	}
	s_credit = text(s_scope, &lv_font_montserrat_12, COL_TEXT);
	backing(s_credit);
	lv_label_set_text(s_credit, "");
	if (s_small) {
		lv_obj_set_width(s_credit, s_scope_size - 12);
		lv_label_set_long_mode(s_credit, LV_LABEL_LONG_WRAP);
		lv_obj_set_style_text_align(s_credit, LV_TEXT_ALIGN_RIGHT, 0);
		lv_obj_align(s_credit, LV_ALIGN_BOTTOM_RIGHT, -4, -3);
	} else {
		lv_obj_align(s_credit, LV_ALIGN_BOTTOM_RIGHT, -6, -20);
	}

	for (int i = 0; i < MARKERS; i++) {
		marker_t *m = &s_markers[i];
		m->halo = lv_line_create(s_scope);
		lv_obj_set_style_line_width(m->halo, 5, 0);
		lv_obj_set_style_line_color(m->halo, lv_color_hex(COL_BG), 0);
		lv_obj_set_style_line_rounded(m->halo, true, 0);
		plain(m->halo);
		lv_obj_set_hidden(m->halo, true);
		m->line = lv_line_create(s_scope);
		lv_obj_set_style_line_width(m->line, 2, 0);
		lv_obj_set_style_line_rounded(m->line, true, 0);
		lv_obj_set_style_line_color(m->line, lv_color_hex(COL_PLANE), 0);
		plain(m->line);
		lv_obj_set_hidden(m->line, true);
		m->label = text(s_scope, &lv_font_montserrat_12, COL_PLANE);
		backing(m->label);
		lv_obj_set_hidden(m->label, true);
		m->col = COL_PLANE;
		m->shown = false;
	}

	const char *signs[2] = {"+", "-"};
	if (s_small) {
		s_gain_label = NULL;
		for (int i = 0; i < 3; i++) {
			lv_obj_t *b = lv_button_create(s_scope);
			lv_obj_set_size(b, 24, 24);
			lv_obj_set_pos(b, 4, 4 + i * 28);
			lv_obj_set_style_bg_color(b, lv_color_hex(0x0a1416), 0);
			lv_obj_set_style_bg_opa(b, LV_OPA_80, 0);
			lv_obj_set_style_border_width(b, 1, 0);
			lv_obj_set_style_border_color(b, lv_color_hex(COL_RING), 0);
			lv_obj_set_style_shadow_width(b, 0, 0);
			lv_obj_set_style_radius(b, 5, 0);
			lv_obj_set_style_pad_all(b, 0, 0);
			lv_obj_t *l = text(b, i < 2 ? &lv_font_montserrat_14 : &lv_font_montserrat_12, COL_TEXT);
			lv_label_set_text(l, i < 2 ? signs[i] : LV_SYMBOL_GPS);
			lv_obj_center(l);
			if (i < 2) {
				lv_obj_add_event_cb(b, zoom_cb, LV_EVENT_CLICKED, (void *)(intptr_t)(i == 0 ? 1 : -1));
			} else {
				s_recentre = b;
				lv_obj_add_event_cb(b, recentre_cb, LV_EVENT_CLICKED, NULL);
				lv_obj_set_hidden(b, !s_panned);
			}
		}
		lv_obj_set_clickable(s_scope, true);
		lv_obj_add_event_cb(s_scope, scope_click_cb, LV_EVENT_CLICKED, NULL);
		lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_PRESSED, NULL);
		lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_PRESSING, NULL);
		lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_RELEASED, NULL);
		lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_PRESS_LOST, NULL);
		return;
	}
	const char *heads[2] = {"ZOOM", "GAIN"};
	lv_event_cb_t cbs[2] = {zoom_cb, gain_cb};
	for (int c = 0; c < 2; c++) {
		int x = 8 + c * 64;
		lv_obj_t *h = text(s_scope, &lv_font_montserrat_12, COL_TEXT);
		backing(h);
		lv_label_set_text(h, heads[c]);
		lv_obj_set_width(h, 56);
		lv_obj_set_style_text_align(h, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_set_pos(h, x, 6);
		for (int i = 0; i < 2; i++) {
			lv_obj_t *b = lv_button_create(s_scope);
			lv_obj_set_size(b, 56, 56);
			lv_obj_set_pos(b, x, 24 + i * 64);
			lv_obj_set_style_bg_color(b, lv_color_hex(0x0a1416), 0);
			lv_obj_set_style_bg_opa(b, LV_OPA_80, 0);
			lv_obj_set_style_border_width(b, 1, 0);
			lv_obj_set_style_border_color(b, lv_color_hex(COL_RING), 0);
			lv_obj_set_style_shadow_width(b, 0, 0);
			lv_obj_set_style_radius(b, 8, 0);
			lv_obj_t *l = text(b, &lv_font_montserrat_20, COL_TEXT);
			lv_label_set_text(l, signs[i]);
			lv_obj_center(l);
			lv_obj_add_event_cb(b, cbs[c], LV_EVENT_CLICKED, (void *)(intptr_t)(i == 0 ? 1 : -1));
		}
	}
	s_gain_label = text(s_scope, &lv_font_montserrat_12, COL_TEXT);
	backing(s_gain_label);
	lv_label_set_text(s_gain_label, "--");
	lv_obj_set_width(s_gain_label, 56);
	lv_obj_set_style_text_align(s_gain_label, LV_TEXT_ALIGN_CENTER, 0);
	lv_obj_set_pos(s_gain_label, 72, 148);
	s_recentre = lv_button_create(s_scope);
	lv_obj_set_size(s_recentre, 120, 36);
	lv_obj_set_pos(s_recentre, 8, 170);
	lv_obj_set_style_bg_color(s_recentre, lv_color_hex(0x0a1416), 0);
	lv_obj_set_style_bg_opa(s_recentre, LV_OPA_80, 0);
	lv_obj_set_style_border_width(s_recentre, 1, 0);
	lv_obj_set_style_border_color(s_recentre, lv_color_hex(COL_RING), 0);
	lv_obj_set_style_shadow_width(s_recentre, 0, 0);
	lv_obj_set_style_radius(s_recentre, 8, 0);
	lv_obj_t *rl = text(s_recentre, &lv_font_montserrat_12, COL_TEXT);
	lv_label_set_text(rl, LV_SYMBOL_GPS " RE-CENTRE");
	lv_obj_center(rl);
	lv_obj_add_event_cb(s_recentre, recentre_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_set_hidden(s_recentre, !s_panned);
	lv_obj_set_clickable(s_scope, true);
	lv_obj_add_event_cb(s_scope, scope_click_cb, LV_EVENT_CLICKED, NULL);
	lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_PRESSED, NULL);
	lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_PRESSING, NULL);
	lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_RELEASED, NULL);
	lv_obj_add_event_cb(s_scope, scope_drag_cb, LV_EVENT_PRESS_LOST, NULL);
}

static void build_panel(lv_obj_t *scr, int x, int y, int w, int h)
{
	int inner = w - 24;
	s_cols = 4;
	lv_obj_t *panel = lv_obj_create(scr);
	lv_obj_set_size(panel, w, h);
	lv_obj_set_pos(panel, x, y);
	lv_obj_set_style_bg_color(panel, lv_color_hex(0x0a1416), 0);
	lv_obj_set_style_border_width(panel, 0, 0);
	lv_obj_set_style_radius(panel, 0, 0);
	lv_obj_set_style_pad_all(panel, 12, 0);
	plain(panel);

	s_title = text(panel, &lv_font_montserrat_20, COL_TEXT);
	lv_label_set_text(s_title, "ADS-B 1090 MHz");
	lv_obj_set_pos(s_title, 0, 0);

	if (s_cfg.settings_open) {
		s_net_btn = lv_button_create(panel);
		lv_obj_set_size(s_net_btn, 140, 28);
		lv_obj_align(s_net_btn, LV_ALIGN_TOP_RIGHT, 0, -2);
		lv_obj_set_style_bg_color(s_net_btn, lv_color_hex(0x10302a), 0);
		lv_obj_set_style_border_color(s_net_btn, lv_color_hex(COL_RING), 0);
		lv_obj_set_style_border_width(s_net_btn, 1, 0);
		lv_obj_set_style_shadow_width(s_net_btn, 0, 0);
		lv_obj_set_style_pad_all(s_net_btn, 4, 0);
		lv_obj_add_event_cb(s_net_btn, net_cb, LV_EVENT_CLICKED, NULL);
		s_net_label = text(s_net_btn, &lv_font_montserrat_14, COL_DIM);
		lv_obj_set_width(s_net_label, 130);
		lv_obj_set_height(s_net_label, 18);
		lv_label_set_long_mode(s_net_label, LV_LABEL_LONG_DOT);
		lv_obj_set_style_text_align(s_net_label, LV_TEXT_ALIGN_CENTER, 0);
		lv_obj_center(s_net_label);
		lv_label_set_text(s_net_label, LV_SYMBOL_SETTINGS "  Settings");
	}

	s_status = text(panel, &lv_font_montserrat_14, COL_DIM);
	lv_obj_set_pos(s_status, 0, 32);
	lv_obj_set_width(s_status, inner);
	lv_label_set_long_mode(s_status, LV_LABEL_LONG_WRAP);

	s_detail = text(panel, &lv_font_montserrat_14, COL_SEL);
	lv_obj_set_pos(s_detail, 0, 94);
	lv_obj_set_width(s_detail, inner);
	lv_label_set_long_mode(s_detail, LV_LABEL_LONG_DOT);
	lv_label_set_text(s_detail, "tap a plane for details");

	s_table_rows = (h - 142) / ROW_H - 1;
	if (s_table_rows < 1)
		s_table_rows = 1;
	if (s_table_rows > MAX_ROWS)
		s_table_rows = MAX_ROWS;
	s_table = lv_table_create(panel);
	lv_obj_set_pos(s_table, 0, 118);
	lv_obj_set_size(s_table, inner, h - 142);
	lv_table_set_column_count(s_table, 4);
	lv_table_set_row_count(s_table, s_table_rows + 1);
	const int widths[4] = {130, 90, 80, 100};
	const char *heads[4] = {"FLIGHT", "ALT", "KT", "NM"};
	for (int c = 0; c < 4; c++) {
		lv_table_set_column_width(s_table, c, inner * widths[c] / 400);
		lv_table_set_cell_value(s_table, 0, c, heads[c]);
	}
	lv_obj_set_style_bg_color(s_table, lv_color_hex(0x0a1416), 0);
	lv_obj_set_style_border_width(s_table, 0, 0);
	lv_obj_set_style_text_font(s_table, &lv_font_montserrat_14, LV_PART_ITEMS);
	lv_obj_set_style_text_color(s_table, lv_color_hex(COL_TEXT), LV_PART_ITEMS);
	lv_obj_set_style_bg_color(s_table, lv_color_hex(0x0a1416), LV_PART_ITEMS);
	lv_obj_set_style_border_color(s_table, lv_color_hex(COL_RING), LV_PART_ITEMS);
	lv_obj_set_style_border_width(s_table, 1, LV_PART_ITEMS);
	lv_obj_set_style_pad_top(s_table, 4, LV_PART_ITEMS);
	lv_obj_set_style_pad_bottom(s_table, 4, LV_PART_ITEMS);
	lv_obj_set_scrollbar_mode(s_table, LV_SCROLLBAR_MODE_OFF);
	plain(s_table);

	s_card_w = inner;
	s_card_h = h - 142;
	s_wide = s_card_w >= 700;
	s_info_x = s_wide ? s_card_w / 2 + 8 : 0;
	s_info_w = s_card_w - s_info_x;
	s_card = lv_obj_create(panel);
	lv_obj_set_pos(s_card, 0, 118);
	lv_obj_set_size(s_card, s_card_w, s_card_h);
	lv_obj_set_style_bg_color(s_card, lv_color_hex(0x0a1416), 0);
	lv_obj_set_style_border_width(s_card, 0, 0);
	lv_obj_set_style_radius(s_card, 0, 0);
	lv_obj_set_style_pad_all(s_card, 0, 0);
	plain(s_card);
	lv_obj_set_hidden(s_card, true);
	s_photo = lv_image_create(s_card);
	lv_obj_set_pos(s_photo, 0, 0);
	lv_image_set_inner_align(s_photo, LV_IMAGE_ALIGN_STRETCH);
	plain(s_photo);
	lv_obj_set_hidden(s_photo, true);
	s_photo_note = text(s_card, &lv_font_montserrat_12, COL_DIM);
	lv_obj_set_width(s_photo_note, s_wide ? s_info_x - 16 : s_card_w);
	lv_label_set_long_mode(s_photo_note, LV_LABEL_LONG_DOT);
	s_info = text(s_card, &lv_font_montserrat_14, COL_TEXT);
	lv_obj_set_width(s_info, s_info_w);
	lv_label_set_long_mode(s_info, LV_LABEL_LONG_WRAP);
	int left_w = s_info_w * 58 / 100;
	for (int c = 0; c < 2; c++) {
		int x = s_info_x + (c ? left_w : 0);
		int w = c ? s_info_w - left_w : left_w;
		s_live_key[c] = text(s_card, &lv_font_montserrat_12, COL_DIM);
		lv_obj_set_width(s_live_key[c], KEY_W);
		lv_label_set_long_mode(s_live_key[c], LV_LABEL_LONG_CLIP);
		lv_obj_set_style_text_line_space(s_live_key[c], 3 + lv_font_get_line_height(&lv_font_montserrat_14) - lv_font_get_line_height(&lv_font_montserrat_12), 0);
		lv_obj_set_style_pad_top(s_live_key[c], 2, 0);
		lv_obj_set_x(s_live_key[c], x);
		s_live_val[c] = text(s_card, &lv_font_montserrat_14, COL_TEXT);
		lv_obj_set_width(s_live_val[c], w - KEY_W - 4);
		lv_label_set_long_mode(s_live_val[c], LV_LABEL_LONG_CLIP);
		lv_obj_set_style_text_line_space(s_live_val[c], 3, 0);
		lv_label_set_recolor(s_live_val[c], true);
		lv_obj_set_x(s_live_val[c], x + KEY_W);
	}
	lv_label_set_text(s_live_key[0], "ALT\nGPS\nSPD\nSQK\nDIST\nPOS");
	lv_label_set_text(s_live_key[1], "V/S\nTRK\nHDG\nCAT\nRSSI\nSEEN");
	s_nav = text(s_card, &lv_font_montserrat_14, COL_SEL);
	lv_obj_set_width(s_nav, s_info_w);
	lv_obj_set_x(s_nav, s_info_x);
	lv_label_set_long_mode(s_nav, LV_LABEL_LONG_WRAP);
}

static void build_panel_small(lv_obj_t *scr, int x, int y, int w, int h)
{
	int inner = w - 8;
	int ch = h - 8 - SMALL_TOP;
	lv_obj_t *panel = lv_obj_create(scr);
	lv_obj_set_size(panel, w, h);
	lv_obj_set_pos(panel, x, y);
	lv_obj_set_style_bg_color(panel, lv_color_hex(0x0a1416), 0);
	lv_obj_set_style_border_width(panel, 0, 0);
	lv_obj_set_style_radius(panel, 0, 0);
	lv_obj_set_style_pad_all(panel, 4, 0);
	plain(panel);

	s_title = text(panel, &lv_font_montserrat_14, COL_TEXT);
	lv_label_set_text(s_title, "ADS-B");
	lv_obj_set_pos(s_title, 0, 0);
	s_net_label = NULL;
	if (s_cfg.settings_open) {
		s_net_btn = lv_button_create(panel);
		lv_obj_set_size(s_net_btn, 26, 18);
		lv_obj_align(s_net_btn, LV_ALIGN_TOP_RIGHT, 0, -1);
		lv_obj_set_style_bg_color(s_net_btn, lv_color_hex(0x10302a), 0);
		lv_obj_set_style_border_color(s_net_btn, lv_color_hex(COL_RING), 0);
		lv_obj_set_style_border_width(s_net_btn, 1, 0);
		lv_obj_set_style_shadow_width(s_net_btn, 0, 0);
		lv_obj_set_style_pad_all(s_net_btn, 0, 0);
		lv_obj_add_event_cb(s_net_btn, net_cb, LV_EVENT_CLICKED, NULL);
		lv_obj_t *g = text(s_net_btn, &lv_font_montserrat_12, COL_DIM);
		lv_label_set_text(g, LV_SYMBOL_SETTINGS);
		lv_obj_center(g);
	}

	s_status = text(panel, &lv_font_montserrat_12, COL_DIM);
	lv_obj_set_pos(s_status, 0, 18);
	lv_obj_set_size(s_status, inner, 15);
	lv_label_set_long_mode(s_status, LV_LABEL_LONG_DOT);

	s_detail = text(panel, &lv_font_montserrat_12, COL_SEL);
	lv_obj_set_pos(s_detail, 0, 33);
	lv_obj_set_size(s_detail, inner, 15);
	lv_label_set_long_mode(s_detail, LV_LABEL_LONG_DOT);
	lv_label_set_text(s_detail, "");

	s_cols = 3;
	s_table_rows = ch / SMALL_ROW_H - 1;
	if (s_table_rows < 1)
		s_table_rows = 1;
	if (s_table_rows > MAX_ROWS)
		s_table_rows = MAX_ROWS;
	s_table = lv_table_create(panel);
	lv_obj_set_pos(s_table, 0, SMALL_TOP);
	lv_obj_set_size(s_table, inner, ch);
	lv_table_set_column_count(s_table, 3);
	lv_table_set_row_count(s_table, s_table_rows + 1);
	const int widths[3] = {44, 30, 26};
	for (int c = 0; c < 3; c++)
		lv_table_set_column_width(s_table, c, inner * widths[c] / 100);
	lv_obj_set_style_bg_color(s_table, lv_color_hex(0x0a1416), 0);
	lv_obj_set_style_border_width(s_table, 0, 0);
	lv_obj_set_style_pad_all(s_table, 0, 0);
	lv_obj_set_style_text_font(s_table, &lv_font_montserrat_12, LV_PART_ITEMS);
	lv_obj_set_style_text_color(s_table, lv_color_hex(COL_TEXT), LV_PART_ITEMS);
	lv_obj_set_style_bg_color(s_table, lv_color_hex(0x0a1416), LV_PART_ITEMS);
	lv_obj_set_style_border_color(s_table, lv_color_hex(COL_RING), LV_PART_ITEMS);
	lv_obj_set_style_border_width(s_table, 1, LV_PART_ITEMS);
	lv_obj_set_style_border_side(s_table, LV_BORDER_SIDE_BOTTOM, LV_PART_ITEMS);
	lv_obj_set_style_pad_top(s_table, 1, LV_PART_ITEMS);
	lv_obj_set_style_pad_bottom(s_table, 0, LV_PART_ITEMS);
	lv_obj_set_style_pad_left(s_table, 1, LV_PART_ITEMS);
	lv_obj_set_style_pad_right(s_table, 1, LV_PART_ITEMS);
	lv_obj_set_scrollbar_mode(s_table, LV_SCROLLBAR_MODE_OFF);
	plain(s_table);
	const char *heads[3] = {"FLIGHT", "ALT", "NM"};
	for (int c = 0; c < 3; c++)
		lv_table_set_cell_value(s_table, 0, c, heads[c]);

	s_card_w = inner;
	s_card_h = ch;
	s_wide = false;
	s_info_x = 0;
	s_info_w = inner;
	s_card = lv_obj_create(panel);
	lv_obj_set_pos(s_card, 0, SMALL_TOP);
	lv_obj_set_size(s_card, s_card_w, s_card_h);
	lv_obj_set_style_bg_color(s_card, lv_color_hex(0x0a1416), 0);
	lv_obj_set_style_border_width(s_card, 0, 0);
	lv_obj_set_style_radius(s_card, 0, 0);
	lv_obj_set_style_pad_all(s_card, 0, 0);
	plain(s_card);
	lv_obj_set_hidden(s_card, true);
	s_photo = lv_image_create(s_card);
	lv_obj_set_pos(s_photo, 0, 0);
	lv_image_set_inner_align(s_photo, LV_IMAGE_ALIGN_STRETCH);
	plain(s_photo);
	lv_obj_set_hidden(s_photo, true);
	s_photo_note = text(s_card, &lv_font_montserrat_12, COL_DIM);
	lv_obj_set_size(s_photo_note, inner, 15);
	lv_label_set_long_mode(s_photo_note, LV_LABEL_LONG_DOT);
	s_info = text(s_card, &lv_font_montserrat_12, COL_TEXT);
	lv_obj_set_size(s_info, inner, 15);
	lv_label_set_long_mode(s_info, LV_LABEL_LONG_DOT);
	for (int c = 0; c < 2; c++) {
		s_live_key[c] = text(s_card, &lv_font_montserrat_12, COL_DIM);
		lv_obj_set_width(s_live_key[c], 32);
		lv_label_set_long_mode(s_live_key[c], LV_LABEL_LONG_CLIP);
		lv_obj_set_style_text_line_space(s_live_key[c], 1, 0);
		s_live_val[c] = text(s_card, &lv_font_montserrat_12, COL_TEXT);
		lv_obj_set_width(s_live_val[c], inner - 34);
		lv_label_set_long_mode(s_live_val[c], LV_LABEL_LONG_CLIP);
		lv_obj_set_style_text_line_space(s_live_val[c], 1, 0);
		lv_label_set_recolor(s_live_val[c], true);
		lv_obj_set_x(s_live_val[c], 34);
	}
	lv_obj_set_hidden(s_live_key[1], true);
	lv_obj_set_hidden(s_live_val[1], true);
	lv_label_set_text(s_live_key[0], "ALT\nSPD\nV/S\nTRK\nSQK\nDIST");
	s_nav = text(s_card, &lv_font_montserrat_12, COL_SEL);
	lv_obj_set_hidden(s_nav, true);
}

static void commas(char *buf, size_t len, int v)
{
	char raw[16];
	int n = snprintf(raw, sizeof(raw), "%d", v < 0 ? -v : v);
	size_t o = 0;
	if (v < 0 && o + 1 < len)
		buf[o++] = '-';
	for (int i = 0; i < n && o + 1 < len; i++) {
		buf[o++] = raw[i];
		if ((n - i - 1) % 3 == 0 && i < n - 1 && o + 1 < len)
			buf[o++] = ',';
	}
	buf[o] = 0;
}

static const char *compass(double deg)
{
	static const char *names[16] = {"N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
		"S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"};
	int i = (int)floor(fmod(deg + 11.25 + 360.0, 360.0) / 22.5);
	return names[i & 15];
}

static const char *category_name(const char *c)
{
	static const char *a[8] = {NULL, "Light", "Small", "Large", "Large, high vortex", "Heavy", "High performance", "Helicopter"};
	static const char *b[8] = {NULL, "Glider", "Balloon", "Parachutist", "Ultralight", NULL, "Drone", "Spacecraft"};
	static const char *cc[8] = {NULL, "Emergency vehicle", "Service vehicle", "Obstacle", "Obstacle", "Obstacle", "Obstacle", "Obstacle"};
	if (!c[0] || c[1] < '1' || c[1] > '7')
		return NULL;
	int n = c[1] - '0';
	if (c[0] == 'A')
		return a[n];
	if (c[0] == 'B')
		return b[n];
	if (c[0] == 'C')
		return cc[n];
	return NULL;
}

static const char *squawk_alert(const ui_plane_t *p)
{
	if (p->has_squawk && p->squawk == 7500)
		return "HIJACK";
	if (p->has_squawk && p->squawk == 7600)
		return "RADIO FAILURE";
	if (p->has_squawk && p->squawk == 7700)
		return "EMERGENCY";
	switch (p->emergency) {
	case 1:
		return "EMERGENCY";
	case 2:
		return "MEDICAL";
	case 3:
		return "MINIMUM FUEL";
	case 4:
		return "NO COMMS";
	case 5:
		return "UNLAWFUL INTERFERENCE";
	case 6:
		return "DOWNED";
	}
	return NULL;
}

static void update_live_small(void)
{
	const ui_plane_t *p = &s_sel_plane;
	char l[384], t[32];
	int n = 0;

	if (p->has_alt) {
		commas(t, sizeof(t), p->altitude_ft);
		n += snprintf(l + n, sizeof(l) - n, "%s ft\n", t);
	} else {
		n += snprintf(l + n, sizeof(l) - n, "-\n");
	}
	if (p->has_vel) {
		commas(t, sizeof(t), p->vrate_fpm);
		const char *dir = p->vrate_fpm > 64 ? LV_SYMBOL_UP " " : p->vrate_fpm < -64 ? LV_SYMBOL_DOWN " " : "";
		n += snprintf(l + n, sizeof(l) - n, "%.0f kt\n%s%s%s fpm\n%03.0f%s %s\n", p->speed_kt, dir, p->vrate_fpm > 0 ? "+" : "", t,
			p->track_deg, "\xC2\xB0", compass(p->track_deg));
	} else {
		n += snprintf(l + n, sizeof(l) - n, "-\n-\n-\n");
	}
	const char *alert = squawk_alert(p);
	if (p->has_squawk && alert)
		n += snprintf(l + n, sizeof(l) - n, "#%06x %04d %s#\n", COL_ALERT, p->squawk, alert);
	else if (alert)
		n += snprintf(l + n, sizeof(l) - n, "#%06x %s#\n", COL_ALERT, alert);
	else if (p->has_squawk)
		n += snprintf(l + n, sizeof(l) - n, "%04d\n", p->squawk);
	else
		n += snprintf(l + n, sizeof(l) - n, "-\n");
	if (s_sel_dist < 1e8)
		snprintf(l + n, sizeof(l) - n, "%.1f nm  %03.0f%s", s_sel_dist, s_sel_brg, "\xC2\xB0");
	else
		snprintf(l + n, sizeof(l) - n, "-");
	label_text(s_live_val[0], l);
	lv_obj_set_y(s_live_key[0], s_live_y);
	lv_obj_set_y(s_live_val[0], s_live_y);
}

static void update_live(void)
{
	if (!s_card_on || !s_sel_live)
		return;
	if (s_small) {
		update_live_small();
		return;
	}
	const ui_plane_t *p = &s_sel_plane;
	char l[512], r[384], nv[192], t[32], t2[32];
	int n = 0, m = 0;

	if (p->has_alt) {
		commas(t, sizeof(t), p->altitude_ft);
		n += snprintf(l + n, sizeof(l) - n, "%s ft  FL%03d\n", t, p->altitude_ft / 100);
	} else {
		n += snprintf(l + n, sizeof(l) - n, "-\n");
	}
	if (p->has_gnss_alt) {
		commas(t, sizeof(t), p->gnss_alt_ft);
		n += snprintf(l + n, sizeof(l) - n, "%s ft\n", t);
	} else {
		n += snprintf(l + n, sizeof(l) - n, "-\n");
	}
	if (p->has_vel)
		n += snprintf(l + n, sizeof(l) - n, "%.0fkt  %.0fmph  %.0fkm/h\n", p->speed_kt, p->speed_kt * 1.15078, p->speed_kt * 1.852);
	else
		n += snprintf(l + n, sizeof(l) - n, "-\n");
	const char *alert = squawk_alert(p);
	if (p->has_squawk && alert)
		n += snprintf(l + n, sizeof(l) - n, "#%06x %04d %s#\n", COL_ALERT, p->squawk, alert);
	else if (alert)
		n += snprintf(l + n, sizeof(l) - n, "#%06x %s#\n", COL_ALERT, alert);
	else if (p->has_squawk)
		n += snprintf(l + n, sizeof(l) - n, "%04d\n", p->squawk);
	else
		n += snprintf(l + n, sizeof(l) - n, "-\n");
	if (s_sel_dist < 1e8)
		n += snprintf(l + n, sizeof(l) - n, "%.1f nm  %03.0f%s\n", s_sel_dist, s_sel_brg, "\xC2\xB0");
	else
		n += snprintf(l + n, sizeof(l) - n, "-\n");
	if (p->has_pos)
		snprintf(l + n, sizeof(l) - n, "%.4f, %.4f", p->lat, p->lon);
	else
		snprintf(l + n, sizeof(l) - n, "-");

	if (p->has_vel) {
		commas(t, sizeof(t), p->vrate_fpm);
		const char *dir = p->vrate_fpm > 64 ? LV_SYMBOL_UP " " : p->vrate_fpm < -64 ? LV_SYMBOL_DOWN " " : "";
		m += snprintf(r + m, sizeof(r) - m, "%s%s%s fpm\n", dir, p->vrate_fpm > 0 ? "+" : "", t);
		m += snprintf(r + m, sizeof(r) - m, "%03.0f%s %s\n", p->track_deg, "\xC2\xB0", compass(p->track_deg));
	} else {
		m += snprintf(r + m, sizeof(r) - m, "-\n-\n");
	}
	t[0] = t2[0] = 0;
	if (p->has_heading)
		snprintf(t, sizeof(t), "%03.0f%s", p->heading_deg, "\xC2\xB0");
	if (p->has_airspeed)
		snprintf(t2, sizeof(t2), "%s %d kt", p->tas ? "TAS" : "IAS", p->airspeed_kt);
	m += snprintf(r + m, sizeof(r) - m, "%s%s%s\n", t[0] || t2[0] ? t : "-", t[0] && t2[0] ? "  " : "", t2);
	const char *cat = category_name(p->category);
	m += snprintf(r + m, sizeof(r) - m, "%s\n", cat ? cat : "-");
	if (p->has_rssi)
		m += snprintf(r + m, sizeof(r) - m, "%.1f dBFS\n", p->rssi_db);
	else
		m += snprintf(r + m, sizeof(r) - m, "-\n");
	snprintf(r + m, sizeof(r) - m, "%d s ago, %u msg", p->age_s, (unsigned)p->messages);

	int k = 0;
	nv[0] = 0;
	if (p->has_nav_alt) {
		commas(t, sizeof(t), (p->nav_alt_ft + 50) / 100 * 100);
		k += snprintf(nv + k, sizeof(nv) - k, "  %s ft", t);
	}
	if (p->has_nav_hdg)
		k += snprintf(nv + k, sizeof(nv) - k, "  %03.0f%s", p->nav_hdg_deg, "\xC2\xB0");
	if (p->has_qnh)
		k += snprintf(nv + k, sizeof(nv) - k, "  QNH %.1f", p->qnh_hpa);
	if (p->has_nav_modes) {
		static const struct {
			uint8_t bit;
			const char *name;
		} modes[] = {{0x01, "AP"}, {0x02, "VNAV"}, {0x04, "ALT HOLD"}, {0x08, "APPROACH"}, {0x10, "LNAV"}, {0x20, "TCAS"}};
		for (size_t i = 0; i < sizeof(modes) / sizeof(modes[0]); i++)
			if (p->nav_modes & modes[i].bit)
				k += snprintf(nv + k, sizeof(nv) - k, "  %s", modes[i].name);
	}
	label_text(s_live_val[0], l);
	label_text(s_live_val[1], r);
	for (int c = 0; c < 2; c++) {
		lv_obj_set_y(s_live_key[c], s_live_y);
		lv_obj_set_y(s_live_val[c], s_live_y);
	}
	if (nv[0]) {
		char line[220];
		snprintf(line, sizeof(line), "NAV%s", nv);
		label_text(s_nav, line);
		lv_obj_update_layout(s_live_val[0]);
		lv_obj_set_y(s_nav, s_live_y + lv_obj_get_height(s_live_val[0]) + 4);
		lv_obj_set_hidden(s_nav, false);
	} else {
		lv_obj_set_hidden(s_nav, true);
	}
}

static void update_card(void)
{
	bool want = s_sel && !s_st.demo;

	if (want != s_card_on) {
		s_card_on = want;
		lv_obj_set_hidden(s_card, !want);
		lv_obj_set_hidden(s_table, want);
	}
	if (!want)
		return;
	if (s_shown_icao != s_sel_icao) {
		s_shown_icao = s_sel_icao;
		memset(&s_det, 0, sizeof(s_det));
		lv_obj_set_hidden(s_photo, true);
		details_request(s_sel_icao);
	}
	if (!details_get(s_sel_icao, &s_det, s_det_px, s_det_px ? PHOTO_MAX : 0))
		return;
	if (s_det.photo == PHOTO_OK && s_det.w > 0 && s_det.h > 0 && s_det.rgb) {
		lv_image_set_src(s_photo, NULL);
		lv_image_cache_drop(&s_det_img);
		memset(&s_det_img, 0, sizeof(s_det_img));
		s_det_img.header.magic = LV_IMAGE_HEADER_MAGIC;
		s_det_img.header.cf = LV_COLOR_FORMAT_RGB888;
		s_det_img.header.w = (uint32_t)s_det.w;
		s_det_img.header.h = (uint32_t)s_det.h;
		s_det_img.header.stride = (uint32_t)s_det.w * 3;
		s_det_img.data = s_det_px;
		s_det_img.data_size = (uint32_t)s_det.w * s_det.h * 3;
		lv_image_set_src(s_photo, &s_det_img);
	}
	card_layout();
}

static void card_layout(void)
{
	char buf[256];
	int photo_h = 0;
	bool photo_ok = s_det.photo == PHOTO_OK && s_det.w > 0 && s_det.h > 0;
	if (photo_ok && (!s_small || s_photo_mode)) {
		int box_w = s_wide ? s_info_x - 16 : s_card_w;
		int box_h = s_small ? s_card_h - 17 : s_wide ? s_card_h - 24 : s_card_h - CARD_TEXT_H;
		int pw = box_w, ph = s_det.h * box_w / s_det.w;
		if (box_h < 40)
			box_h = 40;
		if (ph > box_h) {
			ph = box_h;
			pw = s_det.w * box_h / s_det.h;
		}
		lv_obj_set_size(s_photo, pw, ph);
		lv_obj_set_hidden(s_photo, false);
		photo_h = ph + (s_small ? 2 : 6);
	} else {
		lv_obj_set_hidden(s_photo, true);
	}
	switch (s_det.photo) {
	case PHOTO_OK:
		if (s_det.photographer[0])
			snprintf(buf, sizeof(buf), "Photo (c) %s / planespotters.net", s_det.photographer);
		else
			snprintf(buf, sizeof(buf), "Photo: planespotters.net");
		break;
	case PHOTO_LOADING:
		snprintf(buf, sizeof(buf), "looking up a photo...");
		break;
	case PHOTO_NONE:
		snprintf(buf, sizeof(buf), "no photo on planespotters.net");
		break;
	case PHOTO_OFF:
		snprintf(buf, sizeof(buf), "%s", s_st.has_net ? "no Wi-Fi: no photos" : "offline: no photos");
		break;
	default:
		snprintf(buf, sizeof(buf), "photo lookup failed");
		break;
	}
	label_text(s_photo_note, buf);
	lv_obj_set_pos(s_photo_note, 0, photo_h);
	if (s_small) {
		lv_obj_set_hidden(s_photo_note, !s_photo_mode);
		lv_obj_set_hidden(s_info, s_photo_mode);
		lv_obj_set_hidden(s_live_key[0], s_photo_mode);
		lv_obj_set_hidden(s_live_val[0], s_photo_mode);
		if (s_det.db_found) {
			int n = snprintf(buf, sizeof(buf), "%s  %s", s_det.reg[0] ? s_det.reg : "-", s_det.type);
			if (s_det.year[0])
				snprintf(buf + n, sizeof(buf) - n, "  (%s)", s_det.year);
		} else if (!s_det.db_ready) {
			snprintf(buf, sizeof(buf), "%s", s_det.db_note[0] ? s_det.db_note : "loading the database...");
		} else {
			snprintf(buf, sizeof(buf), "not in the database");
		}
		label_text(s_info, buf);
		lv_obj_set_pos(s_info, 0, 0);
		s_live_y = 17;
		update_live();
		return;
	}
	if (s_det.db_found) {
		int n = snprintf(buf, sizeof(buf), "%s  %s", s_det.reg[0] ? s_det.reg : "-", s_det.type);
		if (s_det.year[0])
			n += snprintf(buf + n, sizeof(buf) - n, "  (%s)", s_det.year);
		if (s_det.desc[0])
			n += snprintf(buf + n, sizeof(buf) - n, "\n%s", s_det.desc);
		if (s_det.owner[0])
			snprintf(buf + n, sizeof(buf) - n, "\n%s", s_det.owner);
	} else if (!s_det.db_ready) {
		snprintf(buf, sizeof(buf), "%s", s_det.db_note[0] ? s_det.db_note : "loading the aircraft database...");
	} else {
		snprintf(buf, sizeof(buf), "not in the aircraft database");
	}
	label_text(s_info, buf);
	int info_y = s_wide ? 0 : photo_h + 20;
	lv_obj_set_pos(s_info, s_info_x, info_y);
	lv_obj_update_layout(s_info);
	s_live_y = info_y + lv_obj_get_height(s_info) + 8;
	update_live();
}

static void card_timer(lv_timer_t *t)
{
	(void)t;
	if (s_sel)
		update_card();
}

static int sorted_markers(int *idx)
{
	int k = s_markers_used;
	for (int i = 0; i < k; i++)
		idx[i] = i;
	for (int i = 1; i < k; i++) {
		int v = idx[i], j = i - 1;
		while (j >= 0 && (s_marker_dist[idx[j]] > s_marker_dist[v] ||
				(s_marker_dist[idx[j]] == s_marker_dist[v] && s_marker_icao[idx[j]] > s_marker_icao[v]))) {
			idx[j + 1] = idx[j];
			j--;
		}
		idx[j + 1] = v;
	}
	return k;
}

static int marker_rank(uint32_t icao, int *count)
{
	int idx[MARKERS];
	int k = sorted_markers(idx);
	*count = k;
	for (int i = 0; i < k; i++)
		if (s_marker_icao[idx[i]] == icao)
			return i;
	return -1;
}

static void select_step(int dir)
{
	int idx[MARKERS];
	int k = sorted_markers(idx);
	if (!k)
		return;
	int cur = -1;
	for (int i = 0; s_sel && i < k; i++)
		if (s_marker_icao[idx[i]] == s_sel_icao)
			cur = i;
	int next = cur < 0 ? (dir > 0 ? 0 : k - 1) : (cur + dir + k) % k;
	s_sel = true;
	s_sel_icao = s_marker_icao[idx[next]];
	refresh(NULL);
}

static void key_pan(int32_t dx, int32_t dy)
{
	if (!s_centre_set || s_drag_on)
		return;
	s_drag_cwx = s_cwx;
	s_drag_cwy = s_cwy;
	s_drag_zoom = s_zoom;
	pan_to(dx, dy);
}

bool ui_key(int key)
{
	if (!s_scope || lv_obj_get_screen(s_scope) != lv_screen_active())
		return false;
	int32_t third = s_scope_size / 3;
	switch (key) {
	case UI_KEY_TAB:
		select_step(1);
		break;
	case UI_KEY_BACKTAB:
		select_step(-1);
		break;
	case UI_KEY_BACK:
		if (s_sel) {
			s_sel = false;
			refresh(NULL);
		}
		break;
	case UI_KEY_LEFT:
		key_pan(third, 0);
		break;
	case UI_KEY_RIGHT:
		key_pan(-third, 0);
		break;
	case UI_KEY_UP:
		key_pan(0, third);
		break;
	case UI_KEY_DOWN:
		key_pan(0, -third);
		break;
	case UI_KEY_ENTER:
		if (s_panned && s_recentre)
			recentre_cb(NULL);
		break;
	case UI_KEY_ZOOM_IN:
	case UI_KEY_ZOOM_OUT:
		s_zoom_adj += key == UI_KEY_ZOOM_IN ? 1 : -1;
		refresh(NULL);
		break;
	case UI_KEY_GAIN_UP:
	case UI_KEY_GAIN_DOWN:
		if (s_gain)
			s_gain(key == UI_KEY_GAIN_UP ? 1 : -1);
		refresh(NULL);
		break;
	case 'p':
		if (s_small) {
			s_photo_mode = !s_photo_mode;
			if (s_card_on)
				card_layout();
		}
		break;
	case 's':
		if (s_cfg.settings_open)
			s_cfg.settings_open();
		break;
	case 'a':
		if (s_cfg.about_open)
			s_cfg.about_open();
		break;
	case 'q':
	case UI_KEY_ESC:
		if (s_cfg.quit)
			s_cfg.quit();
		break;
	default:
		break;
	}
	return true;
}

static void choose_zoom(void)
{
	double c = cos(s_lat0 * M_PI / 180.0);
	double zf = log2(EARTH_MPP * c * s_scope_r / (s_cfg.range_nm * M_PER_NM));
	int base = (int)lround(zf);
	int z = base + s_zoom_adj;
	if (z < ZOOM_MIN)
		z = ZOOM_MIN;
	if (z > ZOOM_MAX)
		z = ZOOM_MAX;
	s_zoom_adj = z - base;
	s_zoom = z;
	s_nm_per_px = EARTH_MPP * c / pow(2.0, z) / M_PER_NM;
	world_px(s_lat0, s_lon0, z, &s_cwx, &s_cwy);
}

static int place_tiles(lv_obj_t **pool, int pool_n, int zt, int *missing)
{
	char path[512];
	int used = 0;
	double k = pow(2.0, s_zoom - zt);
	int n = 1 << zt;
	double half = (s_scope_size / 2.0 + MAP_MARGIN) / k;
	int tx0 = (int)floor((s_cwx / k - half) / TILE);
	int tx1 = (int)floor((s_cwx / k + half) / TILE);
	int ty0 = (int)floor((s_cwy / k - half) / TILE);
	int ty1 = (int)floor((s_cwy / k + half) / TILE);

	*missing = 0;
	for (int ty = ty0; ty <= ty1; ty++) {
		if (ty < 0 || ty >= n)
			continue;
		for (int tx = tx0; tx <= tx1 && used < pool_n; tx++) {
			int wx = ((tx % n) + n) % n;
			snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.png", s_cfg.maps_dir, s_style, zt, wx, ty);
			if (!is_file(path)) {
				(*missing)++;
				continue;
			}
			lv_obj_t *img = pool[used++];
			snprintf(path, sizeof(path), "S:%s/%s/%d/%d/%d.png", s_cfg.maps_dir, s_style, zt, wx, ty);
			lv_image_set_src(img, path);
			lv_image_set_scale(img, (uint32_t)(LV_SCALE_NONE * k));
			lv_obj_set_pos(img, (int32_t)lround(MAP_MARGIN + s_scope_size / 2.0 + tx * TILE * k - s_cwx),
				(int32_t)lround(MAP_MARGIN + s_scope_size / 2.0 + ty * TILE * k - s_cwy));
			lv_obj_set_hidden(img, false);
		}
	}
	for (int i = used; i < pool_n; i++)
		lv_obj_set_hidden(pool[i], true);
	return used;
}

static int request_view(void)
{
	char path[512];
	int asked = 0;
	if (!can_fetch(s_style))
		return 0;
	int z = s_zoom;
	int n = 1 << z;
	double half = s_scope_size / 2.0 + MAP_MARGIN;
	int tx0 = (int)floor((s_cwx - half) / TILE);
	int tx1 = (int)floor((s_cwx + half) / TILE);
	int ty0 = (int)floor((s_cwy - half) / TILE);
	int ty1 = (int)floor((s_cwy + half) / TILE);
	for (int ty = ty0; ty <= ty1; ty++) {
		if (ty < 0 || ty >= n)
			continue;
		for (int tx = tx0; tx <= tx1; tx++) {
			int wx = ((tx % n) + n) % n;
			snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.png", s_cfg.maps_dir, s_style, z, wx, ty);
			if (!is_file(path))
				asked++;
			s_cfg.tile_want(s_style, z, wx, ty);
		}
	}
	return asked;
}

static const char *fetch_note(void)
{
	return !s_st.has_net || s_st.net_up ? "downloading" : "no Wi-Fi";
}

static void layout_map(void)
{
	bool drawn = false;
	int asked = 0;

	if (s_style[0] && s_centre_set)
		asked = request_view();
	if (s_style[0] && s_centre_set) {
		int zt = s_zoom;
		while (zt > 0 && s_zoom_have[zt] != 1)
			zt--;
		if (s_zoom_have[zt] == 1) {
			int missing = 0;
			int got = place_tiles(s_tiles, MAX_TILES, zt, &missing);
			int zu = zt - 1;
			while (zu >= 0 && s_zoom_have[zu] != 1)
				zu--;
			int under_missing = 0;
			if (missing && zu >= 0 && zt - zu <= 2)
				place_tiles(s_under, MAX_UNDER, zu, &under_missing);
			else
				for (int i = 0; i < MAX_UNDER; i++)
					lv_obj_set_hidden(s_under[i], true);
			const char *cr = credit_for(s_style);
			if (s_small && strncmp(cr, "Map data ", 9) == 0)
				cr += 9;
			label_text(s_credit, cr);
			if (zt != s_zoom && asked)
				snprintf(s_map_note, sizeof(s_map_note), "map z%d stretched, z%d %s", zt, s_zoom, fetch_note());
			else if (zt != s_zoom)
				snprintf(s_map_note, sizeof(s_map_note), "map z%d stretched x%d (z%d missing)", zt, 1 << (s_zoom - zt), s_zoom);
			else if (asked)
				snprintf(s_map_note, sizeof(s_map_note), "map %.16s z%d %d/%d, %s", s_style, zt, got, got + missing, fetch_note());
			else
				snprintf(s_map_note, sizeof(s_map_note), "map %.20s z%d %d/%d", s_style, zt, got, got + missing);
			drawn = true;
		}
	}
	if (!drawn && asked)
		snprintf(s_map_note, sizeof(s_map_note), "map %.16s z%d: %s", s_style, s_zoom, fetch_note());
	if (!drawn) {
		for (int i = 0; i < MAX_TILES; i++)
			lv_obj_set_hidden(s_tiles[i], true);
		for (int i = 0; i < MAX_UNDER; i++)
			lv_obj_set_hidden(s_under[i], true);
	}
	s_laid_zoom = s_zoom;
	s_laid_lat = s_lat0;
	s_laid_lon = s_lon0;
}

static int cmp_double(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return (x > y) - (x < y);
}

static double median(double *v, int k)
{
	qsort(v, (size_t)k, sizeof(*v), cmp_double);
	return k % 2 ? v[k / 2] : (v[k / 2 - 1] + v[k / 2]) / 2.0;
}

static void update_centre(int n)
{
	static double lats[UI_MAX_PLANES], lons[UI_MAX_PLANES];
	if (s_centre_fixed)
		return;
	int k = 0;
	for (int i = 0; i < n && k < UI_MAX_PLANES; i++) {
		if (s_planes[i].has_pos) {
			lats[k] = s_planes[i].lat;
			lons[k] = s_planes[i].lon;
			k++;
		}
	}
	if (!k)
		return;
	double clat = median(lats, k), clon = median(lons, k);
	bool settling = s_centre_n < SETTLE_PLANES && k > s_centre_n;
	if (s_centre_set && !s_recentre_now && !settling) {
		double dx = (clon - s_lon0) * 60.0 * cos(s_lat0 * M_PI / 180.0);
		double dy = (clat - s_lat0) * 60.0;
		double seen = s_nm_per_px > 0 ? s_scope_r * s_nm_per_px : s_cfg.range_nm;
		if (sqrt(dx * dx + dy * dy) < seen * 0.75)
			return;
	}
	s_lat0 = clat;
	s_lon0 = clon;
	s_centre_set = true;
	s_centre_n = k;
	s_recentre_now = false;
}

static int cmp_order(const void *a, const void *b)
{
	double da = ((const order_t *)a)->dist, db = ((const order_t *)b)->dist;
	return da < db ? -1 : da > db ? 1 : 0;
}

static void name_of(const ui_plane_t *p, char *buf, size_t len)
{
	if (p->callsign[0])
		snprintf(buf, len, "%s", p->callsign);
	else
		snprintf(buf, len, "%06lX", (unsigned long)p->icao);
}

static void refresh(lv_timer_t *t)
{
	if (t && s_drag_on && s_drag_moved)
		return;
	int n = s_snapshot(s_planes, UI_MAX_PLANES, &s_st);
	int used = 0;
	char buf[96];

	update_centre(n);
	if (s_cfg.tile_landed && s_style[0]) {
		unsigned g = s_cfg.tile_landed();
		if (g != s_tiles_gen) {
			s_tiles_gen = g;
			scan_zooms();
			s_laid_zoom = -1;
		}
	}
	if (s_centre_set) {
		choose_zoom();
		if (s_zoom != s_laid_zoom || s_lat0 != s_laid_lat || s_lon0 != s_laid_lon)
			layout_map();
	}
	for (int i = 0; i < 3; i++) {
		if (s_centre_set)
			snprintf(buf, sizeof(buf), "%.0f nm", s_scope_r * (i + 1) / 3.0 * s_nm_per_px);
		else
			buf[0] = 0;
		label_text(s_ring_label[i], buf);
	}
	if (s_small) {
		label_text(s_centre_label, s_panned ? "PANNED" : "");
		lv_obj_set_hidden(s_centre_label, !s_panned);
	} else {
		if (s_centre_set)
			snprintf(buf, sizeof(buf), "%s %.3f %.3f   %s", s_panned ? "PANNED" : s_centre_fixed ? "HOME" : "CENTRE", s_lat0, s_lon0, s_map_note);
		else
			snprintf(buf, sizeof(buf), "waiting for positions   %s", s_map_note);
		label_text(s_centre_label, buf);
	}

	for (int i = 0; i < n; i++) {
		s_order[i].idx = i;
		s_order[i].dist = 1e9;
		ui_plane_t *p = &s_planes[i];
		if (!p->has_pos || !s_centre_set)
			continue;
		double ex = (p->lon - s_lon0) * 60.0 * cos(s_lat0 * M_PI / 180.0);
		double ey = (p->lat - s_lat0) * 60.0;
		s_order[i].dist = sqrt(ex * ex + ey * ey);
		double wx, wy;
		world_px(p->lat, p->lon, s_zoom, &wx, &wy);
		double px = s_scope_size / 2.0 + (wx - s_cwx);
		double py = s_scope_size / 2.0 + (wy - s_cwy);
		double r = hypot(px - s_scope_size / 2.0, py - s_scope_size / 2.0);
		if (r > s_scope_r * 1.02 || used >= MARKERS)
			continue;
		marker_t *m = &s_markers[used++];
		double trk = (p->has_vel ? p->track_deg : 0.0) * M_PI / 180.0;
		double a1 = trk + 2.5, a2 = trk - 2.5;
		int32_t bx = (int32_t)px - MARK_BOX / 2, by = (int32_t)py - MARK_BOX / 2;
		double lx = px - bx, ly = py - by;
		m->pts[0].x = (lv_value_precise_t)(lx + sin(trk) * 11);
		m->pts[0].y = (lv_value_precise_t)(ly - cos(trk) * 11);
		m->pts[1].x = (lv_value_precise_t)(lx + sin(a1) * 7);
		m->pts[1].y = (lv_value_precise_t)(ly - cos(a1) * 7);
		m->pts[2].x = (lv_value_precise_t)(lx + sin(a2) * 7);
		m->pts[2].y = (lv_value_precise_t)(ly - cos(a2) * 7);
		m->pts[3] = m->pts[0];
		lv_obj_set_pos(m->halo, bx, by);
		lv_obj_set_size(m->halo, MARK_BOX, MARK_BOX);
		lv_line_set_points(m->halo, m->pts, 4);
		lv_obj_set_pos(m->line, bx, by);
		lv_obj_set_size(m->line, MARK_BOX, MARK_BOX);
		lv_line_set_points(m->line, m->pts, 4);
		s_marker_icao[used - 1] = p->icao;
		s_marker_dist[used - 1] = s_order[i].dist;
		s_marker_x[used - 1] = (int32_t)px;
		s_marker_y[used - 1] = (int32_t)py;
		uint32_t col = p->age_s > 20 ? COL_STALE : COL_PLANE;
		if (s_sel && p->icao == s_sel_icao)
			col = COL_SEL;
		if (m->col != col) {
			lv_obj_set_style_line_color(m->line, lv_color_hex(col), 0);
			lv_obj_set_style_text_color(m->label, lv_color_hex(col), 0);
			m->col = col;
		}
		if (!m->shown) {
			lv_obj_set_hidden(m->halo, false);
			lv_obj_set_hidden(m->line, false);
			lv_obj_set_hidden(m->label, false);
			m->shown = true;
		}
		char nm[12];
		name_of(p, nm, sizeof(nm));
		if (p->has_alt && !s_small)
			snprintf(buf, sizeof(buf), "%s\nFL%03d", nm, p->altitude_ft / 100);
		else
			snprintf(buf, sizeof(buf), "%s", nm);
		label_text(m->label, buf);
		lv_obj_set_pos(m->label, (int32_t)px + 7, (int32_t)py - 9);
	}
	for (int i = used; i < MARKERS; i++) {
		if (!s_markers[i].shown)
			continue;
		lv_obj_set_hidden(s_markers[i].halo, true);
		lv_obj_set_hidden(s_markers[i].line, true);
		lv_obj_set_hidden(s_markers[i].label, true);
		s_markers[i].shown = false;
	}
	s_markers_used = used;

	qsort(s_order, n, sizeof(order_t), cmp_order);
	int sel_row = -1;
	if (s_sel) {
		for (int i = 0; i < n; i++) {
			if (s_planes[s_order[i].idx].icao == s_sel_icao) {
				order_t keep = s_order[i];
				memmove(&s_order[1], &s_order[0], i * sizeof(order_t));
				s_order[0] = keep;
				sel_row = 0;
				break;
			}
		}
		if (sel_row < 0)
			s_sel = false;
	}
	s_sel_live = sel_row == 0;
	if (sel_row == 0) {
		ui_plane_t *p = &s_planes[s_order[0].idx];
		s_sel_plane = *p;
		s_sel_dist = s_order[0].dist;
		s_sel_brg = 0;
		if (p->has_pos && s_centre_set) {
			double ex = (p->lon - s_lon0) * 60.0 * cos(s_lat0 * M_PI / 180.0);
			double ey = (p->lat - s_lat0) * 60.0;
			s_sel_brg = fmod(atan2(ex, ey) * 180.0 / M_PI + 360.0, 360.0);
		}
		char nm[12];
		name_of(p, nm, sizeof(nm));
		char d[160];
		int len = snprintf(d, sizeof(d), "> %s  %06lX", nm, (unsigned long)p->icao);
		const char *cat = category_name(p->category);
		int count = 0, rank = marker_rank(p->icao, &count);
		if (s_small) {
			if (rank >= 0)
				snprintf(d, sizeof(d), "> %s  %d/%d", nm, rank + 1, count);
			else
				snprintf(d, sizeof(d), "> %s", nm);
		} else if (!s_st.demo) {
			if (cat)
				snprintf(d + len, sizeof(d) - len, "  %s", cat);
		} else {
			if (p->has_alt)
				len += snprintf(d + len, sizeof(d) - len, "  FL%03d", p->altitude_ft / 100);
			if (p->has_vel)
				len += snprintf(d + len, sizeof(d) - len, "  %.0fkt %03.0f  %+dfpm", p->speed_kt, p->track_deg, p->vrate_fpm);
			if (s_order[0].dist < 1e8)
				snprintf(d + len, sizeof(d) - len, "  %.1fnm", s_order[0].dist);
		}
		label_text(s_detail, d);
	} else if (s_small) {
		snprintf(buf, sizeof(buf), "%d aircraft  %lu/s", n, (unsigned long)s_st.frames_per_s);
		label_text(s_detail, buf);
	} else {
		label_text(s_detail, "tap a plane for details");
	}
	for (int r = 0; r < s_table_rows; r++) {
		if (r >= n) {
			for (int c = 0; c < s_cols; c++)
				cell_text(s_table, r + 1, c, "");
			continue;
		}
		ui_plane_t *p = &s_planes[s_order[r].idx];
		char nm[12];
		name_of(p, nm, sizeof(nm));
		if (r == sel_row) {
			char tagged[16];
			snprintf(tagged, sizeof(tagged), "> %s", nm);
			cell_text(s_table, r + 1, 0, tagged);
		} else {
			cell_text(s_table, r + 1, 0, nm);
		}
		if (p->has_alt)
			snprintf(buf, sizeof(buf), "%d", p->altitude_ft);
		else
			snprintf(buf, sizeof(buf), "-");
		cell_text(s_table, r + 1, 1, buf);
		if (!s_small) {
			if (p->has_vel)
				snprintf(buf, sizeof(buf), "%.0f", p->speed_kt);
			else
				snprintf(buf, sizeof(buf), "-");
			cell_text(s_table, r + 1, 2, buf);
		}
		if (s_order[r].dist < 1e8)
			snprintf(buf, sizeof(buf), "%.1f", s_order[r].dist);
		else
			snprintf(buf, sizeof(buf), "-");
		cell_text(s_table, r + 1, s_cols - 1, buf);
	}

	if (s_small) {
		if (s_st.demo)
			snprintf(buf, sizeof(buf), "ADS-B  DEMO");
		else if (s_st.has_gain)
			snprintf(buf, sizeof(buf), "ADS-B  %.1f dB", s_st.gain_db);
		else
			snprintf(buf, sizeof(buf), "ADS-B");
		label_text(s_title, buf);
	} else {
		label_text(s_title, s_st.demo ? "ADS-B 1090 MHz   DEMO" : "ADS-B 1090 MHz");
	}
	if (s_title_demo != (int)s_st.demo) {
		lv_obj_set_style_text_color(s_title, lv_color_hex(s_st.demo ? COL_DEMO : COL_TEXT), 0);
		s_title_demo = s_st.demo;
	}
	char status[256];
	if (s_small)
		snprintf(status, sizeof(status), "%s", s_st.source);
	else
		snprintf(status, sizeof(status), "%s\n%d aircraft   %lu msg/s   %lu total\n%.2f MS/s   decoder %d%% cpu", s_st.source, n,
		(unsigned long)s_st.frames_per_s, (unsigned long)s_st.frames_total, s_st.msps, s_st.decode_cpu);
	label_text(s_status, status);
	if (s_gain_label) {
		if (s_st.has_gain)
			snprintf(buf, sizeof(buf), "%.1f dB", s_st.gain_db);
		else
			snprintf(buf, sizeof(buf), "--");
		label_text(s_gain_label, buf);
	}
	if (s_net_label && s_st.has_net) {
		char nb[96];
		snprintf(nb, sizeof(nb), LV_SYMBOL_SETTINGS "  %s", s_st.net);
		label_text(s_net_label, nb);
		static int net_was = -1;
		if (net_was != (int)s_st.net_up) {
			lv_obj_set_style_text_color(s_net_label, lv_color_hex(s_st.net_up ? COL_TEXT : COL_DIM), 0);
			net_was = s_st.net_up;
		}
	}
	update_card();
	update_live();
}

static lv_obj_t *s_main;
static bool s_relayout;

static void layout(void)
{
	int w = lv_display_get_horizontal_resolution(lv_display_get_default());
	int h = lv_display_get_vertical_resolution(lv_display_get_default());
	int sx = 0, sy = 0, px, py, pw, ph;

	s_small = w >= h && (h < 300 || w < 600);
	if (s_small) {
		s_scope_size = w - h < SMALL_PANEL_W ? w - SMALL_PANEL_W : h;
		if (s_scope_size < 100)
			s_scope_size = 100;
		px = s_scope_size;
		py = 0;
		pw = w - s_scope_size;
		ph = h;
	} else if (w >= h) {
		s_scope_size = w - h < PANEL_MIN_W ? w - PANEL_MIN_W : h;
		if (s_scope_size < SCOPE_MIN)
			s_scope_size = SCOPE_MIN;
		px = s_scope_size;
		py = 0;
		pw = w - s_scope_size;
		ph = h;
	} else {
		s_scope_size = h - w < PANEL_MIN_H ? h - PANEL_MIN_H : w;
		if (s_scope_size < SCOPE_MIN)
			s_scope_size = SCOPE_MIN;
		sx = (w - s_scope_size) / 2;
		px = 0;
		py = s_scope_size;
		pw = w;
		ph = h - s_scope_size;
	}
	s_scope_r = s_scope_size / 2 - (s_small ? 6 : 20);
	printf("adsb-radar: screen %dx%d, radar %dx%d%s\n", w, h, s_scope_size, s_scope_size, s_small ? ", small layout" : "");
	build_scope(s_main, sx, sy);
	if (s_small)
		build_panel_small(s_main, px, py, pw, ph);
	else
		build_panel(s_main, px, py, pw, ph);
}

static void relayout(void *arg)
{
	(void)arg;
	s_relayout = false;
	lv_image_cache_drop(&s_det_img);
	lv_obj_clean(s_main);
	s_net_btn = NULL;
	s_net_label = NULL;
	s_recentre = NULL;
	s_drag_on = false;
	s_drag_moved = false;
	s_card_on = false;
	s_shown_icao = 0;
	s_laid_zoom = -1;
	s_title_demo = -1;
	s_markers_used = 0;
	layout();
	refresh(NULL);
}

static void resized_cb(lv_event_t *e)
{
	(void)e;
	if (s_relayout || !s_main)
		return;
	s_relayout = true;
	lv_async_call(relayout, NULL);
}

int ui_range_nm(void)
{
	if (s_nm_per_px <= 0)
		return s_cfg.range_nm;
	int nm = (int)lround(2.0 * s_scope_r * s_nm_per_px);
	return nm < 1 ? 1 : nm > 2000 ? 2000 : nm;
}

bool ui_home_get(double *lat, double *lon)
{
	*lat = s_cfg.home_lat;
	*lon = s_cfg.home_lon;
	return s_cfg.home_set;
}

bool ui_home_set(bool on)
{
	if (on && !s_centre_set)
		return false;
	if (on) {
		s_cfg.home_lat = s_lat0;
		s_cfg.home_lon = s_lon0;
	}
	s_cfg.home_set = on;
	s_centre_fixed = on;
	s_recentre_now = !on;
	s_panned = false;
	if (s_recentre)
		lv_obj_set_hidden(s_recentre, true);
	return true;
}

void ui_start(const ui_config_t *cfg, ui_snapshot_fn snapshot, ui_gain_fn gain)
{
	s_cfg = *cfg;
	s_snapshot = snapshot;
	s_gain = gain;
	if (s_cfg.home_set) {
		s_lat0 = s_cfg.home_lat;
		s_lon0 = s_cfg.home_lon;
		s_centre_set = true;
		s_centre_fixed = true;
	}
	find_style();
	s_main = lv_screen_active();
	lv_obj_set_style_bg_color(s_main, lv_color_hex(COL_BG), 0);
	plain(s_main);
	layout();
	s_det_px = malloc(PHOTO_MAX);
	lv_display_add_event_cb(lv_display_get_default(), resized_cb, LV_EVENT_RESOLUTION_CHANGED, NULL);
	lv_timer_create(refresh, 1000, NULL);
	lv_timer_create(card_timer, 200, NULL);
	refresh(NULL);
}
