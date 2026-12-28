#define _GNU_SOURCE
#include <fcntl.h>
#include <getopt.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <rtl-sdr.h>
#include "lvgl.h"
#include "adsb.h"
#include "beast.h"
#include "details.h"
#include "display.h"
#include "settings_ui.h"
#include "tiles.h"
#include "ui.h"

#ifndef VERSION
#define VERSION "dev"
#endif

#define ADSB_FREQ_HZ 1090000000
#define SAMPLE_RATE 2000000
#define BUF_NUM 12
#define BUF_LEN (16 * 16384)
#define DEMO_PLANES 9
#define DEMO_LAT 40.7
#define DEMO_LON -74.0
#define MAPS_SYSTEM "/usr/share/adsb-radar/maps"
#define MAPS_USER ".local/share/adsb-radar/maps"
#define DATA_USER ".local/share/adsb-radar"
#define CONTACT "+https://github.com/ak-rex"
#define NO_GAIN -10000

static rtlsdr_dev_t *s_dev;
static pthread_mutex_t s_dev_lock = PTHREAD_MUTEX_INITIALIZER;
static adsb_ctx_t s_adsb;
static pthread_mutex_t s_adsb_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_source[64];
static volatile bool s_streaming;
static volatile sig_atomic_t s_stop;

static volatile uint64_t s_bytes;
static volatile uint32_t s_blocks;
static volatile uint64_t s_decode_us;

static int s_gains[64];
static volatile int s_gain_count;
static volatile int s_gain_idx = -1;

static ui_config_t s_cfg;
static bool s_demo = true;
static bool s_verbose;
static bool s_online = true;
static int s_dev_index;
static bool s_net_out;
static bool s_net_out_cli;
static char s_feed_in[256];
static bool s_feed_in_cli;
static bool s_range_cli;
static bool s_home_cli;
static char s_saved_feed[256];
static bool s_saved_out;
static int s_saved_range;
static volatile int s_saved_gain = NO_GAIN;
static bool s_saved_home;
static double s_saved_lat;
static double s_saved_lon;
static char s_settings[512];
static bool s_from_net;

static int64_t now_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

static int64_t now_ms(void)
{
	return now_us() / 1000;
}

static uint32_t tick_ms(void)
{
	return (uint32_t)now_ms();
}

static void on_signal(int sig)
{
	s_stop = sig;
}

static void set_source(const char *s)
{
	pthread_mutex_lock(&s_adsb_lock);
	snprintf(s_source, sizeof(s_source), "%s", s);
	pthread_mutex_unlock(&s_adsb_lock);
}

static void nap(int ms)
{
	for (int t = 0; t < ms && !s_stop; t += 100)
		usleep(100000);
}

static void on_samples(unsigned char *buf, uint32_t len, void *ctx)
{
	(void)ctx;
	if (s_stop) {
		rtlsdr_cancel_async(s_dev);
		return;
	}
	int64_t t0 = now_us();
	pthread_mutex_lock(&s_adsb_lock);
	adsb_feed_iq(&s_adsb, buf, len, now_ms());
	pthread_mutex_unlock(&s_adsb_lock);
	s_decode_us += now_us() - t0;
	s_bytes += len;
	s_blocks++;
}

static void save_settings(void);

static void gain_step(int step)
{
	int n = s_gain_count;
	if (n <= 0 || s_gain_idx < 0)
		return;
	int i = s_gain_idx + step;
	if (i < 0)
		i = 0;
	if (i > n - 1)
		i = n - 1;
	if (i == s_gain_idx)
		return;
	s_gain_idx = i;
	pthread_mutex_lock(&s_dev_lock);
	if (s_dev && s_streaming) {
		int r = rtlsdr_set_tuner_gain(s_dev, s_gains[i]);
		printf("adsb-radar: gain %.1f dB -> %d\n", s_gains[i] / 10.0, r);
	}
	pthread_mutex_unlock(&s_dev_lock);
	s_saved_gain = s_gains[i];
	save_settings();
}

static int demo_planes(ui_plane_t *out, int max)
{
	static const char *calls[DEMO_PLANES] = {"DEMO101", "DEMO202", "DEMO303", "DEMO404", "DEMO505", "DEMO606", "DEMO707", "DEMO808", ""};
	double lat0 = s_cfg.home_set ? s_cfg.home_lat : DEMO_LAT;
	double lon0 = s_cfg.home_set ? s_cfg.home_lon : DEMO_LON;
	double t = now_us() / 1e6;
	int n = 0;

	for (int i = 0; i < DEMO_PLANES && n < max; i++) {
		ui_plane_t *p = &out[n++];
		memset(p, 0, sizeof(*p));
		double r = s_cfg.range_nm * (0.15 + 0.1 * i);
		double w = (i % 2 ? 1 : -1) * (0.004 + 0.0015 * i);
		double a = i * 0.7 + w * t;
		double dx = r * sin(a), dy = r * cos(a);
		p->icao = 0xD00000 + i;
		snprintf(p->callsign, sizeof(p->callsign), "%s", calls[i]);
		p->has_pos = true;
		p->lat = lat0 + dy / 60.0;
		p->lon = lon0 + dx / (60.0 * cos(lat0 * M_PI / 180.0));
		p->has_alt = true;
		p->altitude_ft = 4000 + i * 4000;
		p->has_vel = true;
		p->speed_kt = fabs(w) * r * 3600.0;
		double trk = atan2(cos(a), -sin(a)) * 180.0 / M_PI;
		if (w < 0)
			trk += 180.0;
		p->track_deg = fmod(trk + 360.0, 360.0);
	}
	return n;
}

static int snapshot(ui_plane_t *out, int max, ui_status_t *st)
{
	static uint64_t last_bytes;
	static uint64_t last_us;
	static uint32_t last_frames;
	static int64_t last_t;
	int64_t t = now_us();
	double secs = last_t ? (t - last_t) / 1e6 : 1.0;
	int n = 0;

	memset(st, 0, sizeof(*st));
	st->streaming = s_streaming;
	bool feed = beast_in_up();
	if (s_streaming && s_gain_count > 0 && s_gain_idx >= 0) {
		st->has_gain = true;
		st->gain_db = s_gains[s_gain_idx] / 10.0;
	}
	uint64_t b = s_bytes, us = s_decode_us;
	st->msps = (b - last_bytes) / 2.0 / secs / 1e6;
	st->decode_cpu = (int)((us - last_us) / (secs * 1e6) * 100.0);
	last_bytes = b;
	last_us = us;
	last_t = t;

	pthread_mutex_lock(&s_adsb_lock);
	if (feed && s_streaming) {
		snprintf(st->source, sizeof(st->source), "%.36s + Beast feed", s_source);
	} else if (feed) {
		char f[80];
		beast_in_status(f, sizeof(f));
		snprintf(st->source, sizeof(st->source), "Beast feed %.52s", f);
	} else {
		snprintf(st->source, sizeof(st->source), "%s", s_source);
	}
	int64_t now = now_ms();
	adsb_expire(&s_adsb, now);
	for (int i = 0; i < ADSB_MAX_AIRCRAFT && n < max; i++) {
		adsb_aircraft_t *a = &s_adsb.aircraft[i];
		if (!a->used)
			continue;
		ui_plane_t *p = &out[n++];
		p->icao = a->icao;
		memcpy(p->callsign, a->callsign, sizeof(p->callsign));
		p->has_alt = a->has_alt;
		p->altitude_ft = a->altitude_ft;
		p->has_pos = a->has_pos;
		p->lat = a->lat;
		p->lon = a->lon;
		p->has_vel = a->has_vel;
		p->speed_kt = a->speed_kt;
		p->track_deg = a->track_deg;
		p->vrate_fpm = a->vrate_fpm;
		p->age_s = (int)((now - a->last_ms) / 1000);
		p->messages = a->messages;
		memcpy(p->category, a->category, sizeof(p->category));
		p->has_gnss_alt = a->has_gnss_alt;
		p->gnss_alt_ft = a->gnss_alt_ft;
		p->has_squawk = a->has_squawk;
		p->squawk = a->squawk;
		p->emergency = a->emergency;
		p->has_airspeed = a->has_airspeed;
		p->airspeed_kt = a->airspeed_kt;
		p->tas = a->tas;
		p->has_heading = a->has_heading;
		p->heading_deg = a->heading_deg;
		p->has_nav_alt = a->has_nav_alt;
		p->nav_alt_ft = a->nav_alt_ft;
		p->has_nav_hdg = a->has_nav_hdg;
		p->nav_hdg_deg = a->nav_hdg_deg;
		p->has_qnh = a->has_qnh;
		p->qnh_hpa = a->qnh_hpa;
		p->has_nav_modes = a->has_nav_modes;
		p->nav_modes = a->nav_modes;
		p->has_rssi = a->signal > 0;
		p->rssi_db = a->signal > 0 ? 10.0 * log10(a->signal / ADSB_FULL_SCALE) : 0;
	}
	adsb_stats_t as = s_adsb.stats;
	pthread_mutex_unlock(&s_adsb_lock);
	st->frames_total = as.crc_ok;
	st->frames_per_s = (uint32_t)((as.crc_ok - last_frames) / secs);
	last_frames = as.crc_ok;

	if (s_verbose && s_streaming)
		printf("STREAM: %.3f MS/s blocks=%lu decode_cpu=%d%% frames=%lu fixed=%lu positions=%lu aircraft=%d\n",
			st->msps, (unsigned long)s_blocks, st->decode_cpu, (unsigned long)as.crc_ok,
			(unsigned long)as.fixed, (unsigned long)as.positions, n);

	if (!s_streaming && !feed && n == 0 && s_demo) {
		st->demo = true;
		n = demo_planes(out, max);
	}
	return n;
}

static void on_frame(const uint8_t *msg, int bits, void *arg)
{
	const adsb_ctx_t *ctx = arg;
	if (!s_from_net)
		beast_frame(msg, bits, ctx->cur_signal);
}

static void feed_frame(const uint8_t *msg, int bits, uint8_t sig)
{
	double level = sig / 255.0;
	pthread_mutex_lock(&s_adsb_lock);
	s_from_net = true;
	s_adsb.cur_signal = level * level * ADSB_FULL_SCALE;
	adsb_handle_frame(&s_adsb, msg, bits, now_ms());
	s_from_net = false;
	pthread_mutex_unlock(&s_adsb_lock);
}

static void make_path(const char *path)
{
	char p[512];
	snprintf(p, sizeof(p), "%s", path);
	for (char *c = p + 1; *c; c++) {
		if (*c == '/') {
			*c = 0;
			mkdir(p, 0755);
			*c = '/';
		}
	}
	mkdir(p, 0755);
}

static void load_settings(void)
{
	FILE *f = fopen(s_settings, "r");
	char line[320];
	if (!f)
		return;
	while (fgets(line, sizeof(line), f)) {
		size_t n = strlen(line);
		while (n && (line[n - 1] == '\n' || line[n - 1] == '\r' || line[n - 1] == ' '))
			line[--n] = 0;
		double lat, lon;
		if (strncmp(line, "beast-in=", 9) == 0 && strlen(line + 9) < sizeof(s_saved_feed))
			snprintf(s_saved_feed, sizeof(s_saved_feed), "%s", line + 9);
		else if (strncmp(line, "net-out=", 8) == 0)
			s_saved_out = atoi(line + 8) != 0;
		else if (strncmp(line, "range=", 6) == 0 && atoi(line + 6) >= 1 && atoi(line + 6) <= 2000)
			s_saved_range = atoi(line + 6);
		else if (strncmp(line, "gain=", 5) == 0)
			s_saved_gain = atoi(line + 5);
		else if (sscanf(line, "home=%lf,%lf", &lat, &lon) == 2 && fabs(lat) <= 85.0 && fabs(lon) <= 180.0) {
			s_saved_home = true;
			s_saved_lat = lat;
			s_saved_lon = lon;
		}
	}
	fclose(f);
	if (!s_feed_in_cli)
		snprintf(s_feed_in, sizeof(s_feed_in), "%s", s_saved_feed);
	if (!s_net_out_cli)
		s_net_out = s_saved_out;
	if (!s_range_cli && s_saved_range)
		s_cfg.range_nm = s_saved_range;
	if (!s_home_cli && s_saved_home) {
		s_cfg.home_set = true;
		s_cfg.home_lat = s_saved_lat;
		s_cfg.home_lon = s_saved_lon;
	}
}

static void save_settings(void)
{
	char dir[512], tmp[520];
	snprintf(dir, sizeof(dir), "%s", s_settings);
	char *slash = strrchr(dir, '/');
	if (!slash)
		return;
	*slash = 0;
	make_path(dir);
	snprintf(tmp, sizeof(tmp), "%s.part", s_settings);
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	FILE *f = fd >= 0 ? fdopen(fd, "w") : NULL;
	if (!f) {
		if (fd >= 0)
			close(fd);
		fprintf(stderr, "adsb-radar: can't save %s\n", s_settings);
		return;
	}
	fprintf(f, "beast-in=%s\nnet-out=%d\n", s_saved_feed, s_saved_out ? 1 : 0);
	if (s_saved_range)
		fprintf(f, "range=%d\n", s_saved_range);
	if (s_saved_gain != NO_GAIN)
		fprintf(f, "gain=%d\n", s_saved_gain);
	if (s_saved_home)
		fprintf(f, "home=%.5f,%.5f\n", s_saved_lat, s_saved_lon);
	if (fclose(f) != 0 || rename(tmp, s_settings) != 0) {
		unlink(tmp);
		fprintf(stderr, "adsb-radar: can't save %s\n", s_settings);
	}
}

static void feed_set(const char *target)
{
	beast_in_set(target);
	beast_in_get(s_saved_feed, sizeof(s_saved_feed));
	save_settings();
}

static void out_set(bool on)
{
	beast_out_set(on);
	s_saved_out = on;
	save_settings();
}

static bool home_get(void)
{
	return s_cfg.home_set;
}

static bool home_set(bool on)
{
	if (!ui_home_set(on))
		return false;
	s_cfg.home_set = ui_home_get(&s_cfg.home_lat, &s_cfg.home_lon);
	s_saved_home = s_cfg.home_set;
	s_saved_lat = s_cfg.home_lat;
	s_saved_lon = s_cfg.home_lon;
	save_settings();
	return true;
}

static void save_range(void)
{
	int nm = ui_range_nm();
	if (s_range_cli || nm == s_saved_range)
		return;
	s_saved_range = nm;
	save_settings();
}

static void *sdr_thread(void *arg)
{
	char manufact[256], product[256], serial[256], buf[64];
	static const char *tuners[] = {"unknown", "E4000", "FC0012", "FC0013", "FC2580", "R820T", "R828D"};
	bool said = false;

	(void)arg;
	while (!s_stop) {
		set_source("waiting for an RTL-SDR on USB");
		uint32_t count = rtlsdr_get_device_count();
		if (count <= (uint32_t)s_dev_index) {
			if (!said)
				printf("adsb-radar: waiting for an RTL-SDR (device %d)\n", s_dev_index);
			said = true;
			nap(2000);
			continue;
		}
		said = false;
		printf("adsb-radar: found %s\n", rtlsdr_get_device_name(s_dev_index));
		rtlsdr_dev_t *dev = NULL;
		int r = rtlsdr_open(&dev, s_dev_index);
		if (r < 0) {
			const char *why = r == -3 ? "no permission (is your user in the plugdev group?)" :
				r == -6 ? "busy (another program is using it)" : "open failed";
			fprintf(stderr, "adsb-radar: RTL-SDR %s (%d)\n", why, r);
			snprintf(buf, sizeof(buf), "RTL-SDR %.40s", why);
			set_source(buf);
			nap(5000);
			continue;
		}
		pthread_mutex_lock(&s_dev_lock);
		s_dev = dev;
		pthread_mutex_unlock(&s_dev_lock);

		rtlsdr_get_usb_strings(dev, manufact, product, serial);
		int tt = rtlsdr_get_tuner_type(dev);
		printf("adsb-radar: manufacturer='%s' product='%s' serial='%s' tuner=%d\n", manufact, product, serial, tt);
		r = rtlsdr_set_sample_rate(dev, SAMPLE_RATE);
		printf("adsb-radar: sample rate %d -> %d (actual %lu)\n", SAMPLE_RATE, r, (unsigned long)rtlsdr_get_sample_rate(dev));
		r = rtlsdr_set_center_freq(dev, ADSB_FREQ_HZ);
		printf("adsb-radar: frequency %d -> %d (actual %lu)\n", ADSB_FREQ_HZ, r, (unsigned long)rtlsdr_get_center_freq(dev));
		int ng = rtlsdr_get_tuner_gains(dev, NULL);
		if (ng > 64)
			ng = 0;
		if (ng > 0)
			ng = rtlsdr_get_tuner_gains(dev, s_gains);
		if (ng > 0) {
			if (s_gain_idx < 0 && s_saved_gain != NO_GAIN) {
				s_gain_idx = 0;
				for (int i = 1; i < ng; i++)
					if (abs(s_gains[i] - s_saved_gain) < abs(s_gains[s_gain_idx] - s_saved_gain))
						s_gain_idx = i;
			}
			if (s_gain_idx < 0 || s_gain_idx > ng - 1)
				s_gain_idx = ng - 1;
			s_gain_count = ng;
			rtlsdr_set_tuner_gain_mode(dev, 1);
			r = rtlsdr_set_tuner_gain(dev, s_gains[s_gain_idx]);
			printf("adsb-radar: %d gain steps, set %.1f dB -> %d\n", ng, s_gains[s_gain_idx] / 10.0, r);
		} else {
			s_gain_count = 0;
		}
		snprintf(buf, sizeof(buf), "%.24s %s, 1090 MHz", product[0] ? product : "RTL-SDR",
			tt >= 0 && tt < 7 ? tuners[tt] : "?");
		set_source(buf);
		rtlsdr_reset_buffer(dev);
		s_streaming = true;
		r = rtlsdr_read_async(dev, on_samples, NULL, BUF_NUM, BUF_LEN);
		s_streaming = false;
		printf("adsb-radar: stream ended (%d)\n", r);
		pthread_mutex_lock(&s_dev_lock);
		s_dev = NULL;
		rtlsdr_close(dev);
		pthread_mutex_unlock(&s_dev_lock);
		nap(2000);
	}
	return NULL;
}

static void quit(void)
{
	s_stop = SIGTERM;
}

static void usage(FILE *f)
{
	fprintf(f,
		"usage: adsb-radar [options]\n"
		"  -r, --range NM       range shown at start, in nautical miles (default: the last one, else 60)\n"
		"  -H, --home LAT,LON   fix the centre here instead of following the planes\n"
		"  -m, --maps DIR       folder of map styles (default ~/" MAPS_USER ",\n"
		"                       then " MAPS_SYSTEM ")\n"
		"  -s, --style NAME     map style to use (default dark-matter, else the first found)\n"
		"  -d, --device N       which RTL-SDR to use (default 0)\n"
		"  -n, --no-demo        don't show demo traffic when no dongle is connected\n"
		"  -o, --offline        no internet: no photos, database or map downloads\n"
		"  -b, --beast-in HOST[:PORT]  also show traffic from a Beast or raw feed (readsb,\n"
		"                       dump1090, another adsb-radar; tries 30005 then 30002)\n"
		"  -N, --net-out        serve the dongle's messages: Beast on 30005, raw on 30002\n"
		"  -w, --window         open a window (the default when a desktop is running)\n"
		"  -W, --size WxH       window size (default 1024x600)\n"
		"  -f, --fullscreen     draw on the framebuffer (the default with no desktop)\n"
		"  -F, --fb DEV         framebuffer device (default /dev/fb0)\n"
		"  -R, --rotate DEG     0, 90, 180 or 270 (default: same as the console)\n"
		"  -v, --verbose        print receiver stats every second\n"
		"  -V, --version, -h, --help\n"
		"Feed in, feed out and home can also be set under Settings (top right); they're kept in\n"
		"~/.local/share/adsb-radar/settings with the range and gain you last used.\n"
		"-b, -N, -H and -r override them for one run.\n"
		"Keys: Tab/Shift+Tab next/previous plane, Backspace deselect, arrows move the map,\n"
		"Enter re-centre, + - zoom, G/Shift+G gain, P photo (small screens), S Settings,\n"
		"A About, Q or Esc quit.\n");
}

int main(int argc, char **argv)
{
	static const struct option longs[] = {
		{"range", required_argument, NULL, 'r'},
		{"home", required_argument, NULL, 'H'},
		{"maps", required_argument, NULL, 'm'},
		{"style", required_argument, NULL, 's'},
		{"device", required_argument, NULL, 'd'},
		{"no-demo", no_argument, NULL, 'n'},
		{"offline", no_argument, NULL, 'o'},
		{"beast-in", required_argument, NULL, 'b'},
		{"net-out", no_argument, NULL, 'N'},
		{"window", no_argument, NULL, 'w'},
		{"size", required_argument, NULL, 'W'},
		{"fullscreen", no_argument, NULL, 'f'},
		{"fb", required_argument, NULL, 'F'},
		{"rotate", required_argument, NULL, 'R'},
		{"verbose", no_argument, NULL, 'v'},
		{"version", no_argument, NULL, 'V'},
		{"help", no_argument, NULL, 'h'},
		{NULL, 0, NULL, 0},
	};
	display_opts_t dopts = {
		.mode = DISPLAY_AUTO,
		.win_w = 1024,
		.win_h = 600,
		.fb = "/dev/fb0",
		.rotate = -1,
	};
	int c;

	s_cfg.range_nm = 60;
	snprintf(s_cfg.style, sizeof(s_cfg.style), "dark-matter");
	while ((c = getopt_long(argc, argv, "r:H:m:s:d:nob:NwW:fF:R:vVh", longs, NULL)) != -1) {
		switch (c) {
		case 'r':
			s_cfg.range_nm = atoi(optarg);
			if (s_cfg.range_nm < 1 || s_cfg.range_nm > 500) {
				fprintf(stderr, "adsb-radar: range must be 1 to 500 nm\n");
				return 1;
			}
			s_range_cli = true;
			break;
		case 'H':
			if (sscanf(optarg, "%lf,%lf", &s_cfg.home_lat, &s_cfg.home_lon) != 2 ||
				fabs(s_cfg.home_lat) > 85.0 || fabs(s_cfg.home_lon) > 180.0) {
				fprintf(stderr, "adsb-radar: --home wants LAT,LON in degrees, e.g. 51.47,-0.45\n");
				return 1;
			}
			s_cfg.home_set = true;
			s_home_cli = true;
			break;
		case 'm':
			snprintf(s_cfg.maps_dir, sizeof(s_cfg.maps_dir), "%s", optarg);
			break;
		case 's':
			snprintf(s_cfg.style, sizeof(s_cfg.style), "%s", optarg);
			break;
		case 'd':
			s_dev_index = atoi(optarg);
			break;
		case 'n':
			s_demo = false;
			break;
		case 'o':
			s_online = false;
			break;
		case 'b':
			if (!optarg[0] || strlen(optarg) >= sizeof(s_feed_in)) {
				fprintf(stderr, "adsb-radar: --beast-in wants HOST or HOST:PORT\n");
				return 1;
			}
			snprintf(s_feed_in, sizeof(s_feed_in), "%s", optarg);
			s_feed_in_cli = true;
			break;
		case 'N':
			s_net_out = true;
			s_net_out_cli = true;
			break;
		case 'w':
			dopts.mode = DISPLAY_WINDOW;
			break;
		case 'W':
			if (sscanf(optarg, "%dx%d", &dopts.win_w, &dopts.win_h) != 2 || dopts.win_w < 320 || dopts.win_h < 170) {
				fprintf(stderr, "adsb-radar: --size wants WxH, at least 320x170\n");
				return 1;
			}
			break;
		case 'f':
			dopts.mode = DISPLAY_FULLSCREEN;
			break;
		case 'F':
			dopts.fb = optarg;
			break;
		case 'R':
			dopts.rotate = atoi(optarg);
			if (dopts.rotate != 0 && dopts.rotate != 90 && dopts.rotate != 180 && dopts.rotate != 270) {
				fprintf(stderr, "adsb-radar: --rotate wants 0, 90, 180 or 270\n");
				return 1;
			}
			break;
		case 'v':
			s_verbose = true;
			break;
		case 'V':
			printf("adsb-radar %s\n", VERSION);
			return 0;
		case 'h':
			usage(stdout);
			return 0;
		default:
			usage(stderr);
			return 1;
		}
	}
	if (optind < argc) {
		usage(stderr);
		return 1;
	}
	const char *home = getenv("HOME");
	if (home) {
		snprintf(s_settings, sizeof(s_settings), "%s/%s/settings", home, DATA_USER);
		load_settings();
	}
	if (!s_cfg.maps_dir[0]) {
		struct stat sb;
		snprintf(s_cfg.maps_dir, sizeof(s_cfg.maps_dir), "%s/%s", home ? home : "", MAPS_USER);
		if (home && s_online)
			make_path(s_cfg.maps_dir);
		if (!home || stat(s_cfg.maps_dir, &sb) != 0 || !S_ISDIR(sb.st_mode))
			snprintf(s_cfg.maps_dir, sizeof(s_cfg.maps_dir), "%s", MAPS_SYSTEM);
	}

	setvbuf(stdout, NULL, _IOLBF, 0);
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_signal;
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);
	signal(SIGPIPE, SIG_IGN);
	atexit(display_stop);

	adsb_init(&s_adsb);
	s_adsb.on_frame = on_frame;
	s_adsb.on_frame_arg = &s_adsb;
	details_start(s_online, "adsb-radar/" VERSION " (" CONTACT ")");
	if (s_online && access(s_cfg.maps_dir, W_OK) == 0) {
		char key[512];
		snprintf(key, sizeof(key), "%s/%s/carto-key.txt", home ? home : "", DATA_USER);
		tiles_start("adsb-radar/" VERSION " (" CONTACT ")", s_cfg.maps_dir, key);
		s_cfg.tile_source = tiles_source;
		s_cfg.tile_carto = tiles_carto;
		s_cfg.tile_want = tiles_want;
		s_cfg.tile_landed = tiles_landed;
	}
	beast_in_set(s_feed_in);
	beast_out_set(s_net_out);
	beast_start(feed_frame);
	settings_hooks_t hooks = {
		.app = "adsb-radar " VERSION,
		.feed_get = beast_in_get,
		.feed_set = s_settings[0] ? feed_set : beast_in_set,
		.feed_status = beast_in_status,
		.out_get = beast_out_on,
		.out_set = s_settings[0] ? out_set : beast_out_set,
		.out_status = beast_out_status,
		.home_get = home_get,
		.home_set = home_set,
		.keys = true,
	};
	settings_ui_init(&hooks);
	s_cfg.settings_open = settings_ui_open;
	s_cfg.about_open = settings_ui_about;
	s_cfg.quit = quit;
	set_source("waiting for an RTL-SDR on USB");
	lv_init();
	lv_tick_set_cb(tick_ms);
	if (!display_start(&dopts))
		return 1;
	ui_start(&s_cfg, snapshot, gain_step);

	pthread_t sdr;
	if (pthread_create(&sdr, NULL, sdr_thread, NULL) != 0) {
		fprintf(stderr, "adsb-radar: can't start the receiver thread\n");
		return 1;
	}
	while (!s_stop) {
		uint32_t wait = lv_timer_handler();
		if (wait < 5)
			wait = 5;
		if (wait > 33)
			wait = 33;
		usleep(wait * 1000);
	}
	save_range();
	pthread_mutex_lock(&s_dev_lock);
	if (s_dev)
		rtlsdr_cancel_async(s_dev);
	pthread_mutex_unlock(&s_dev_lock);
	pthread_join(sdr, NULL);
	display_stop();
	printf("adsb-radar: stopped\n");
	return 0;
}
