#define _GNU_SOURCE
#include <dirent.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <curl/curl.h>
#include "tiles.h"

#define OSM_URL "https://tile.openstreetmap.org/%d/%d/%d.png"
#define CARTO_URL "https://basemaps.cartocdn.com/rastertiles/%s/%d/%d/%d.png?key=%s"
#define WANT_MAX 64
#define FAIL_MAX 64
#define TILE_MAX (256 * 1024)
#define FAIL_RETRY_S 300
#define DEFAULT_AGE (7 * 24 * 3600)
#define CARTO_MAX_AGE (30 * 24 * 3600)
#define SWEEP_EVERY_S (24 * 3600)

typedef struct {
	char style[24];
	int z;
	int x;
	int y;
} tile_t;

typedef struct {
	tile_t t;
	time_t at;
} fail_t;

typedef struct {
	uint32_t fetched;
	uint32_t expires;
	char etag[96];
} tag_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wake = PTHREAD_COND_INITIALIZER;
static tile_t s_want[WANT_MAX];
static int s_nwant;
static fail_t s_fail[FAIL_MAX];
static int s_nfail;
static volatile unsigned s_landed;
static char s_agent[128];
static char s_dir[512];
static char s_key[128];
static uint8_t *s_body;
static size_t s_len;
static bool s_over;
static char s_etag[96];
static long s_max_age;

static const char *carto_name(const char *style)
{
	if (strcmp(style, "dark-matter") == 0)
		return "dark_all";
	if (strcmp(style, "positron") == 0)
		return "light_all";
	return NULL;
}

bool tiles_carto(const char *style)
{
	return s_key[0] && carto_name(style);
}

bool tiles_source(const char *style)
{
	return strcmp(style, "osm") == 0 || tiles_carto(style);
}

static bool same(const tile_t *a, const tile_t *b)
{
	return a->z == b->z && a->x == b->x && a->y == b->y && strcmp(a->style, b->style) == 0;
}

void tiles_want(const char *style, int z, int x, int y)
{
	if (!tiles_source(style) || strlen(style) >= sizeof(s_want[0].style))
		return;
	tile_t t = {0};
	memcpy(t.style, style, strlen(style) + 1);
	t.z = z;
	t.x = x;
	t.y = y;
	time_t now = time(NULL);
	pthread_mutex_lock(&s_lock);
	for (int i = 0; i < s_nfail; i++) {
		if (same(&s_fail[i].t, &t) && now - s_fail[i].at < FAIL_RETRY_S) {
			pthread_mutex_unlock(&s_lock);
			return;
		}
	}
	for (int i = 0; i < s_nwant; i++) {
		if (same(&s_want[i], &t)) {
			memmove(&s_want[i], &s_want[i + 1], sizeof(tile_t) * (size_t)(s_nwant - i - 1));
			s_nwant--;
			break;
		}
	}
	if (s_nwant == WANT_MAX) {
		memmove(&s_want[0], &s_want[1], sizeof(tile_t) * (WANT_MAX - 1));
		s_nwant--;
	}
	s_want[s_nwant++] = t;
	pthread_cond_signal(&s_wake);
	pthread_mutex_unlock(&s_lock);
}

unsigned tiles_landed(void)
{
	return s_landed;
}

static void failed(const tile_t *t)
{
	pthread_mutex_lock(&s_lock);
	if (s_nfail == FAIL_MAX) {
		memmove(&s_fail[0], &s_fail[1], sizeof(fail_t) * (FAIL_MAX - 1));
		s_nfail--;
	}
	s_fail[s_nfail].t = *t;
	s_fail[s_nfail].at = time(NULL);
	s_nfail++;
	pthread_mutex_unlock(&s_lock);
}

static size_t on_body(char *p, size_t size, size_t n, void *arg)
{
	(void)arg;
	size_t len = size * n;
	if (s_len + len > TILE_MAX) {
		s_over = true;
		return 0;
	}
	memcpy(s_body + s_len, p, len);
	s_len += len;
	return len;
}

static size_t on_header(char *p, size_t size, size_t n, void *arg)
{
	(void)arg;
	size_t len = size * n;
	char line[256];
	size_t k = len < sizeof(line) - 1 ? len : sizeof(line) - 1;
	memcpy(line, p, k);
	line[k] = 0;
	while (k && (line[k - 1] == '\r' || line[k - 1] == '\n'))
		line[--k] = 0;
	if (strncasecmp(line, "etag:", 5) == 0) {
		const char *v = line + 5;
		while (*v == ' ')
			v++;
		snprintf(s_etag, sizeof(s_etag), "%.95s", v);
	} else if (strncasecmp(line, "cache-control:", 14) == 0) {
		const char *m = strstr(line, "max-age=");
		if (m)
			s_max_age = strtol(m + 8, NULL, 10);
	}
	return len;
}

static bool read_tag(const char *path, tag_t *tag)
{
	char p[600];
	snprintf(p, sizeof(p), "%s.tag", path);
	FILE *f = fopen(p, "r");
	if (!f)
		return false;
	unsigned long a = 0, b = 0;
	memset(tag, 0, sizeof(*tag));
	int n = fscanf(f, "%lu %lu %95[^\n]", &a, &b, tag->etag);
	fclose(f);
	tag->fetched = (uint32_t)a;
	tag->expires = (uint32_t)b;
	if (n < 3)
		tag->etag[0] = 0;
	return n >= 2;
}

static void write_tag(const char *path, const tile_t *t, const char *etag)
{
	char p[600];
	uint32_t now = (uint32_t)time(NULL);
	long age = s_max_age > 0 ? s_max_age : DEFAULT_AGE;
	if (tiles_carto(t->style) && age > CARTO_MAX_AGE)
		age = CARTO_MAX_AGE;
	snprintf(p, sizeof(p), "%s.tag", path);
	FILE *f = fopen(p, "w");
	if (!f)
		return;
	fprintf(f, "%lu %lu %s\n", (unsigned long)now, (unsigned long)(now + (uint32_t)age), etag);
	fclose(f);
}

static void make_dirs(const tile_t *t)
{
	char p[600];
	mkdir(s_dir, 0755);
	snprintf(p, sizeof(p), "%s/%s", s_dir, t->style);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/%s/%d", s_dir, t->style, t->z);
	mkdir(p, 0755);
	snprintf(p, sizeof(p), "%s/%s/%d/%d", s_dir, t->style, t->z, t->x);
	mkdir(p, 0755);
}

static bool save(const tile_t *t, const char *path)
{
	char p[620];
	make_dirs(t);
	snprintf(p, sizeof(p), "%s.part", path);
	FILE *f = fopen(p, "wb");
	if (!f)
		return false;
	bool ok = fwrite(s_body, 1, s_len, f) == s_len;
	ok = fclose(f) == 0 && ok;
	if (ok)
		ok = rename(p, path) == 0;
	if (!ok)
		unlink(p);
	return ok;
}

static void sweep_style(const char *style)
{
	char zp[600], xp[700], fp[1000], tp[1010];
	uint32_t now = (uint32_t)time(NULL);
	int gone = 0;
	for (int z = 0; z <= 18; z++) {
		snprintf(zp, sizeof(zp), "%s/%s/%d", s_dir, style, z);
		DIR *dz = opendir(zp);
		if (!dz)
			continue;
		struct dirent *ex;
		while ((ex = readdir(dz)) != NULL) {
			if (ex->d_name[0] == '.')
				continue;
			snprintf(xp, sizeof(xp), "%s/%.32s", zp, ex->d_name);
			DIR *dx = opendir(xp);
			if (!dx)
				continue;
			struct dirent *ey;
			while ((ey = readdir(dx)) != NULL) {
				size_t n = strlen(ey->d_name);
				if (n < 9 || strcmp(ey->d_name + n - 8, ".png.tag") != 0)
					continue;
				snprintf(fp, sizeof(fp), "%s/%.*s", xp, (int)(n - 4), ey->d_name);
				tag_t tag;
				if (read_tag(fp, &tag) && tag.fetched && now - tag.fetched > CARTO_MAX_AGE) {
					unlink(fp);
					snprintf(tp, sizeof(tp), "%s.tag", fp);
					unlink(tp);
					gone++;
				}
			}
			closedir(dx);
		}
		closedir(dz);
	}
	if (gone)
		printf("adsb-radar: %s: removed %d tiles older than 30 days\n", style, gone);
}

static void *tile_thread(void *arg)
{
	(void)arg;
	CURL *c = curl_easy_init();
	char url[400], path[600], cond[140];
	time_t swept = 0;

	if (!c)
		return NULL;
	curl_easy_setopt(c, CURLOPT_USERAGENT, s_agent);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, 20L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
	curl_easy_setopt(c, CURLOPT_HEADERFUNCTION, on_header);
	for (;;) {
		pthread_mutex_lock(&s_lock);
		while (s_nwant == 0) {
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			ts.tv_sec += 60;
			pthread_cond_timedwait(&s_wake, &s_lock, &ts);
			if (s_nwant == 0 && s_key[0] && time(NULL) - swept > SWEEP_EVERY_S)
				break;
		}
		tile_t t = {0};
		bool have = s_nwant > 0;
		if (have)
			t = s_want[--s_nwant];
		pthread_mutex_unlock(&s_lock);
		if (!have) {
			swept = time(NULL);
			sweep_style("dark-matter");
			sweep_style("positron");
			continue;
		}

		snprintf(path, sizeof(path), "%s/%s/%d/%d/%d.png", s_dir, t.style, t.z, t.x, t.y);
		struct stat st;
		tag_t tag;
		bool exists = stat(path, &st) == 0;
		bool tagged = exists && read_tag(path, &tag);
		if (exists && !tagged)
			continue;
		if (tagged && (uint32_t)time(NULL) < tag.expires)
			continue;
		if (tiles_carto(t.style))
			snprintf(url, sizeof(url), CARTO_URL, carto_name(t.style), t.z, t.x, t.y, s_key);
		else
			snprintf(url, sizeof(url), OSM_URL, t.z, t.x, t.y);
		struct curl_slist *hdr = NULL;
		if (tagged && tag.etag[0]) {
			snprintf(cond, sizeof(cond), "If-None-Match: %s", tag.etag);
			hdr = curl_slist_append(NULL, cond);
		}
		curl_easy_setopt(c, CURLOPT_URL, url);
		curl_easy_setopt(c, CURLOPT_HTTPHEADER, hdr);
		s_len = 0;
		s_over = false;
		s_etag[0] = 0;
		s_max_age = 0;
		CURLcode r = curl_easy_perform(c);
		long code = -1;
		if (r == CURLE_OK)
			curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
		curl_easy_setopt(c, CURLOPT_HTTPHEADER, NULL);
		curl_slist_free_all(hdr);
		if (code == 304 && tagged) {
			write_tag(path, &t, s_etag[0] ? s_etag : tag.etag);
			continue;
		}
		bool ok = code == 200 && !s_over && s_len > 8 && memcmp(s_body, "\x89PNG", 4) == 0 && save(&t, path);
		if (ok) {
			write_tag(path, &t, s_etag);
			s_landed++;
			continue;
		}
		fprintf(stderr, "adsb-radar: tile %s %d/%d/%d: %s, HTTP %ld\n", t.style, t.z, t.x, t.y,
			r == CURLE_OK ? "not saved" : curl_easy_strerror(r), code);
		failed(&t);
	}
	return NULL;
}

static void load_key(const char *key_file)
{
	FILE *f = fopen(key_file, "r");
	if (!f)
		return;
	char k[160] = "";
	if (fgets(k, sizeof(k), f)) {
		size_t n = strlen(k);
		while (n && (k[n - 1] == '\n' || k[n - 1] == '\r' || k[n - 1] == ' '))
			k[--n] = 0;
		bool clean = n > 0 && n < sizeof(s_key);
		for (size_t i = 0; i < n; i++)
			if (!(k[i] >= '0' && k[i] <= '9') && !(k[i] >= 'a' && k[i] <= 'z') && !(k[i] >= 'A' && k[i] <= 'Z') && k[i] != '-' && k[i] != '_' && k[i] != '.')
				clean = false;
		if (clean)
			memcpy(s_key, k, n + 1);
		else
			fprintf(stderr, "adsb-radar: %s doesn't look like a key, ignored\n", key_file);
	}
	fclose(f);
	if (s_key[0])
		printf("adsb-radar: CARTO key found, Dark Matter and Positron tiles will download\n");
}

void tiles_start(const char *agent, const char *maps_dir, const char *key_file)
{
	snprintf(s_agent, sizeof(s_agent), "%s", agent);
	snprintf(s_dir, sizeof(s_dir), "%s", maps_dir);
	load_key(key_file);
	s_body = malloc(TILE_MAX);
	if (!s_body)
		return;
	pthread_t th;
	if (pthread_create(&th, NULL, tile_thread, NULL) == 0)
		pthread_detach(th);
}
