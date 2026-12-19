#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADSB_MAX_AIRCRAFT 128
#define ADSB_MAX_CHUNK 32768
#define ADSB_PREAMBLE_SAMPLES 16
#define ADSB_LONG_BITS 112
#define ADSB_SHORT_BITS 56
#define ADSB_TAIL (ADSB_PREAMBLE_SAMPLES + ADSB_LONG_BITS * 2)
#define ADSB_EXPIRE_MS 60000
#define ADSB_CPR_PAIR_MS 10000
#define ADSB_FULL_SCALE 32768.0

#define ADSB_NAV_AP 0x01
#define ADSB_NAV_VNAV 0x02
#define ADSB_NAV_ALTHOLD 0x04
#define ADSB_NAV_APPROACH 0x08
#define ADSB_NAV_LNAV 0x10
#define ADSB_NAV_TCAS 0x20

typedef struct {
	bool used;
	uint32_t icao;
	char callsign[9];
	bool has_alt;
	int altitude_ft;
	bool has_pos;
	double lat;
	double lon;
	int64_t pos_ms;
	bool has_vel;
	double speed_kt;
	double track_deg;
	int vrate_fpm;
	uint32_t cpr_lat[2];
	uint32_t cpr_lon[2];
	int64_t cpr_ms[2];
	int64_t last_ms;
	uint32_t messages;
	char category[3];
	bool has_gnss_alt;
	int gnss_alt_ft;
	bool has_squawk;
	int squawk;
	int squawk_seen;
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
	double signal;
} adsb_aircraft_t;

typedef struct {
	uint32_t preambles;
	uint32_t crc_ok;
	uint32_t crc_bad;
	uint32_t fixed;
	uint32_t df17;
	uint32_t positions;
	uint32_t modes;
} adsb_stats_t;

typedef void (*adsb_frame_cb_t)(const uint8_t *msg, int bits, void *arg);

typedef struct {
	uint16_t mag[ADSB_TAIL + ADSB_MAX_CHUNK];
	int tail_len;
	adsb_aircraft_t aircraft[ADSB_MAX_AIRCRAFT];
	adsb_stats_t stats;
	adsb_frame_cb_t on_frame;
	void *on_frame_arg;
	double cur_signal;
} adsb_ctx_t;

void adsb_init(adsb_ctx_t *ctx);
void adsb_feed_iq(adsb_ctx_t *ctx, const uint8_t *iq, size_t len, int64_t now_ms);
bool adsb_handle_frame(adsb_ctx_t *ctx, const uint8_t *msg, int bits, int64_t now_ms);
uint32_t adsb_crc24(const uint8_t *msg, int bits);
int adsb_frame_bits(const uint8_t *msg);
void adsb_expire(adsb_ctx_t *ctx, int64_t now_ms);
int adsb_cpr_nl(double lat);
int adsb_ac13_ft(uint32_t ac13);
int adsb_id13_squawk(uint32_t id13);
bool adsb_cpr_global(uint32_t lat_even, uint32_t lon_even, uint32_t lat_odd, uint32_t lon_odd, bool odd_latest, double *lat, double *lon);
