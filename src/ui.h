#pragma once

#include <stdbool.h>
#include <stdint.h>

#define UI_MAX_PLANES 128

typedef struct {
	uint32_t icao;
	char callsign[9];
	bool has_alt;
	int altitude_ft;
	bool has_pos;
	double lat;
	double lon;
	bool has_vel;
	double speed_kt;
	double track_deg;
	int vrate_fpm;
	int age_s;
	uint32_t messages;
	char category[3];
	bool has_gnss_alt;
	int gnss_alt_ft;
	bool has_squawk;
	int squawk;
	int emergency;
	bool has_airspeed;
	int airspeed_kt;
	bool tas;
	bool has_heading;
	double heading_deg;
	bool has_nav_alt;
	int nav_alt_ft;
	bool has_nav_hdg;
	double nav_hdg_deg;
	bool has_qnh;
	double qnh_hpa;
	bool has_nav_modes;
	uint8_t nav_modes;
	bool has_rssi;
	double rssi_db;
} ui_plane_t;

typedef struct {
	char source[64];
	bool demo;
	bool streaming;
	double msps;
	uint32_t frames_per_s;
	uint32_t frames_total;
	int decode_cpu;
	bool has_gain;
	double gain_db;
	bool has_net;
	bool net_up;
	char net[64];
} ui_status_t;

typedef struct {
	int range_nm;
	bool home_set;
	double home_lat;
	double home_lon;
	char maps_dir[256];
	char style[64];
	void (*settings_open)(void);
	bool (*tile_source)(const char *style);
	bool (*tile_carto)(const char *style);
	void (*tile_want)(const char *style, int z, int x, int y);
	unsigned (*tile_landed)(void);
	void (*about_open)(void);
	void (*quit)(void);
} ui_config_t;

enum {
	UI_KEY_UP = 0x100,
	UI_KEY_DOWN,
	UI_KEY_LEFT,
	UI_KEY_RIGHT,
	UI_KEY_ENTER,
	UI_KEY_ESC,
	UI_KEY_TAB,
	UI_KEY_BACKTAB,
	UI_KEY_BACK,
	UI_KEY_ZOOM_IN,
	UI_KEY_ZOOM_OUT,
	UI_KEY_GAIN_UP,
	UI_KEY_GAIN_DOWN,
	UI_KEY_OTHER,
};

typedef int (*ui_snapshot_fn)(ui_plane_t *out, int max, ui_status_t *status);
typedef void (*ui_gain_fn)(int step);

void ui_start(const ui_config_t *cfg, ui_snapshot_fn snapshot, ui_gain_fn gain);
void ui_wheel(int steps, int32_t x, int32_t y);
bool ui_key(int key);
int ui_range_nm(void);
bool ui_home_get(double *lat, double *lon);
bool ui_home_set(bool on);
