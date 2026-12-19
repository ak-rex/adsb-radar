#define _GNU_SOURCE
#include <errno.h>
#include <pthread.h>
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <curl/curl.h>
#include <jpeglib.h>
#include <zlib.h>
#include "details.h"

#define DB_URL "https://github.com/wiedehopf/tar1090-db/raw/refs/heads/csv/aircraft.csv.gz"
#define DB_NAME "aircraft.csv.gz"
#define DB_USER_DIR ".local/share/adsb-radar"
#define DB_SYSTEM "/usr/share/adsb-radar/" DB_NAME
#define DB_MAX_AGE (30 * 24 * 3600)
#define PHOTO_API "https://api.planespotters.net/pub/photos/hex/%06X"
#define CACHE 32
#define RETRY_S 60
#define MAX_BODY (4 * 1024 * 1024)
#define MAX_DB (64 * 1024 * 1024)
#define MAX_PIXELS (1024 * 768)

typedef struct {
	uint32_t icao;
	uint32_t off;
} db_row_t;

typedef struct {
	details_t d;
	bool used;
	bool pending;
	time_t failed_at;
	uint64_t last_use;
} slot_t;

typedef struct {
	char *data;
	size_t len;
	size_t cap;
} buf_t;

static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_wake = PTHREAD_COND_INITIALIZER;
static slot_t s_slots[CACHE];
static uint64_t s_clock;
static uint32_t s_gen;
static bool s_online;
static char s_agent[128];
static char *s_db;
static db_row_t *s_rows;
static size_t s_nrows;
static volatile bool s_db_ready;

static size_t on_body(char *p, size_t size, size_t n, void *arg)
{
	buf_t *b = arg;
	size_t add = size * n;
	if (b->len + add + 1 > MAX_BODY)
		return 0;
	if (b->len + add + 1 > b->cap) {
		size_t cap = b->cap ? b->cap * 2 : 65536;
		while (cap < b->len + add + 1)
			cap *= 2;
		char *d = realloc(b->data, cap);
		if (!d)
			return 0;
		b->data = d;
		b->cap = cap;
	}
	memcpy(b->data + b->len, p, add);
	b->len += add;
	b->data[b->len] = 0;
	return add;
}

static long http_get(const char *url, buf_t *b, FILE *to)
{
	CURL *c = curl_easy_init();
	long code = 0;

	if (!c)
		return 0;
	curl_easy_setopt(c, CURLOPT_URL, url);
	curl_easy_setopt(c, CURLOPT_USERAGENT, s_agent);
	curl_easy_setopt(c, CURLOPT_FOLLOWLOCATION, 1L);
	curl_easy_setopt(c, CURLOPT_CONNECTTIMEOUT, 10L);
	curl_easy_setopt(c, CURLOPT_TIMEOUT, to ? 300L : 20L);
	curl_easy_setopt(c, CURLOPT_NOSIGNAL, 1L);
	if (to) {
		curl_easy_setopt(c, CURLOPT_WRITEDATA, to);
	} else {
		curl_easy_setopt(c, CURLOPT_WRITEFUNCTION, on_body);
		curl_easy_setopt(c, CURLOPT_WRITEDATA, b);
	}
	CURLcode r = curl_easy_perform(c);
	if (r == CURLE_OK)
		curl_easy_getinfo(c, CURLINFO_RESPONSE_CODE, &code);
	else
		fprintf(stderr, "adsb-radar: %s: %s\n", url, curl_easy_strerror(r));
	curl_easy_cleanup(c);
	return code;
}

static bool file_fresh(const char *path, bool *exists)
{
	struct stat st;
	*exists = stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
	return *exists && time(NULL) - st.st_mtime < DB_MAX_AGE;
}

static void mkdirs(const char *path)
{
	char tmp[512];
	snprintf(tmp, sizeof(tmp), "%s", path);
	for (char *p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
}

static bool download_db(const char *dir, const char *path)
{
	char part[640];
	snprintf(part, sizeof(part), "%s.part", path);
	mkdirs(dir);
	FILE *f = fopen(part, "wb");
	if (!f) {
		fprintf(stderr, "adsb-radar: can't write %s: %s\n", part, strerror(errno));
		return false;
	}
	printf("adsb-radar: downloading the aircraft database to %s\n", path);
	long code = http_get(DB_URL, NULL, f);
	bool ok = fclose(f) == 0 && code == 200;
	if (ok)
		ok = rename(part, path) == 0;
	if (!ok) {
		unlink(part);
		fprintf(stderr, "adsb-radar: aircraft database download failed (HTTP %ld)\n", code);
	}
	return ok;
}

static int cmp_row(const void *a, const void *b)
{
	uint32_t x = ((const db_row_t *)a)->icao, y = ((const db_row_t *)b)->icao;
	return x < y ? -1 : x > y;
}

static bool load_db(const char *path)
{
	gzFile g = gzopen(path, "rb");
	size_t cap = 1 << 24, len = 0;
	char *d = malloc(cap);

	if (!g || !d) {
		if (g)
			gzclose(g);
		free(d);
		return false;
	}
	for (;;) {
		if (len + 65536 + 1 > cap) {
			if (cap * 2 > MAX_DB)
				break;
			char *n = realloc(d, cap * 2);
			if (!n)
				break;
			d = n;
			cap *= 2;
		}
		int r = gzread(g, d + len, 65536);
		if (r <= 0)
			break;
		len += (size_t)r;
	}
	gzclose(g);
	d[len] = 0;

	size_t lines = 0;
	for (size_t i = 0; i < len; i++)
		if (d[i] == '\n')
			lines++;
	db_row_t *rows = malloc((lines + 1) * sizeof(db_row_t));
	if (!rows) {
		free(d);
		return false;
	}
	size_t n = 0;
	char *p = d, *end = d + len;
	while (p < end) {
		char *nl = memchr(p, '\n', (size_t)(end - p));
		if (nl)
			*nl = 0;
		char *semi = strchr(p, ';');
		if (semi && semi - p == 6) {
			char *e;
			unsigned long v = strtoul(p, &e, 16);
			if (e == semi) {
				rows[n].icao = (uint32_t)v;
				rows[n].off = (uint32_t)(p - d);
				n++;
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	qsort(rows, n, sizeof(db_row_t), cmp_row);
	s_db = d;
	s_rows = rows;
	s_nrows = n;
	printf("adsb-radar: aircraft database %s, %zu aircraft\n", path, n);
	return true;
}

static void prepare_db(void)
{
	const char *home = getenv("HOME");
	char dir[512], user[600];
	bool have = false;

	snprintf(dir, sizeof(dir), "%s/%s", home ? home : "", DB_USER_DIR);
	snprintf(user, sizeof(user), "%s/%s", dir, DB_NAME);
	bool fresh = home && file_fresh(user, &have);
	if (home && !fresh && s_online)
		if (download_db(dir, user))
			have = true;
	if (home && have && load_db(user))
		return;
	bool sys;
	file_fresh(DB_SYSTEM, &sys);
	if (sys && load_db(DB_SYSTEM))
		return;
	fprintf(stderr, "adsb-radar: no aircraft database: registration and type won't show\n");
}

static void field(const char *line, int idx, char *out, size_t len)
{
	const char *p = line;
	for (int i = 0; i < idx && p; i++) {
		p = strchr(p, ';');
		if (p)
			p++;
	}
	out[0] = 0;
	if (!p)
		return;
	const char *e = strchr(p, ';');
	size_t n = e ? (size_t)(e - p) : strlen(p);
	if (n >= len)
		n = len - 1;
	memcpy(out, p, n);
	out[n] = 0;
}

static void db_fill(details_t *d)
{
	d->db_ready = s_db_ready;
	d->db_found = false;
	if (!s_db_ready)
		return;
	size_t lo = 0, hi = s_nrows;
	while (lo < hi) {
		size_t mid = (lo + hi) / 2;
		if (s_rows[mid].icao < d->icao)
			lo = mid + 1;
		else
			hi = mid;
	}
	if (lo >= s_nrows || s_rows[lo].icao != d->icao)
		return;
	const char *line = s_db + s_rows[lo].off;
	field(line, 1, d->reg, sizeof(d->reg));
	field(line, 2, d->type, sizeof(d->type));
	field(line, 4, d->desc, sizeof(d->desc));
	field(line, 5, d->year, sizeof(d->year));
	field(line, 6, d->owner, sizeof(d->owner));
	d->db_found = d->reg[0] || d->type[0] || d->desc[0] || d->owner[0];
}

static void put_utf8(char **o, char *end, unsigned cp)
{
	char tmp[4];
	int n;
	if (cp < 0x80) {
		tmp[0] = (char)cp;
		n = 1;
	} else if (cp < 0x800) {
		tmp[0] = (char)(0xC0 | (cp >> 6));
		tmp[1] = (char)(0x80 | (cp & 0x3F));
		n = 2;
	} else {
		tmp[0] = (char)(0xE0 | (cp >> 12));
		tmp[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
		tmp[2] = (char)(0x80 | (cp & 0x3F));
		n = 3;
	}
	if (*o + n >= end)
		return;
	memcpy(*o, tmp, (size_t)n);
	*o += n;
}

static bool json_str(const char *from, const char *key, char *out, size_t len)
{
	char pat[64];
	snprintf(pat, sizeof(pat), "\"%s\"", key);
	const char *p = strstr(from, pat);
	if (!p)
		return false;
	p += strlen(pat);
	while (*p == ' ' || *p == ':')
		p++;
	if (*p != '"')
		return false;
	p++;
	char *o = out, *end = out + len;
	while (*p && *p != '"') {
		if (*p == '\\' && p[1]) {
			p++;
			if (*p == 'u') {
				unsigned cp = 0;
				if (sscanf(p + 1, "%4x", &cp) == 1) {
					put_utf8(&o, end, cp);
					p += 5;
					continue;
				}
			}
			char c = *p == 'n' ? ' ' : *p == 't' ? ' ' : *p;
			if (o + 1 < end)
				*o++ = c;
			p++;
			continue;
		}
		if (o + 1 < end)
			*o++ = *p;
		p++;
	}
	*o = 0;
	return true;
}

typedef struct {
	struct jpeg_error_mgr mgr;
	jmp_buf jump;
} jpeg_err_t;

static void on_jpeg_error(j_common_ptr cinfo)
{
	jpeg_err_t *e = (jpeg_err_t *)cinfo->err;
	longjmp(e->jump, 1);
}

static void on_jpeg_message(j_common_ptr cinfo)
{
	(void)cinfo;
}

static uint8_t *decode_jpeg(const uint8_t *data, size_t len, int *w, int *h)
{
	struct jpeg_decompress_struct cinfo;
	jpeg_err_t jerr;
	uint8_t *volatile rgb = NULL;

	if (len < 4 || data[0] != 0xFF || data[1] != 0xD8)
		return NULL;
	cinfo.err = jpeg_std_error(&jerr.mgr);
	jerr.mgr.error_exit = on_jpeg_error;
	jerr.mgr.output_message = on_jpeg_message;
	if (setjmp(jerr.jump)) {
		jpeg_destroy_decompress(&cinfo);
		free(rgb);
		return NULL;
	}
	jpeg_create_decompress(&cinfo);
	jpeg_mem_src(&cinfo, data, (unsigned long)len);
	if (jpeg_read_header(&cinfo, TRUE) != JPEG_HEADER_OK)
		goto out;
	cinfo.out_color_space = JCS_RGB;
	if ((long)cinfo.image_width * cinfo.image_height > MAX_PIXELS)
		goto out;
	jpeg_start_decompress(&cinfo);
	*w = (int)cinfo.output_width;
	*h = (int)cinfo.output_height;
	rgb = malloc((size_t)*w * *h * 3);
	if (rgb) {
		while (cinfo.output_scanline < cinfo.output_height) {
			uint8_t *row = rgb + (size_t)cinfo.output_scanline * *w * 3;
			jpeg_read_scanlines(&cinfo, &row, 1);
		}
		jpeg_finish_decompress(&cinfo);
	}
out:
	jpeg_destroy_decompress(&cinfo);
	return rgb;
}

static void bgr_from_rgb(uint8_t *px, int n)
{
	for (int i = 0; i < n; i++) {
		uint8_t t = px[3 * i];
		px[3 * i] = px[3 * i + 2];
		px[3 * i + 2] = t;
	}
}

static int fetch_photo(uint32_t icao, char *who, size_t who_len, uint8_t **rgb, int *w, int *h)
{
	char url[256], img[512];
	buf_t b = {0};

	snprintf(url, sizeof(url), PHOTO_API, (unsigned)icao);
	long code = http_get(url, &b, NULL);
	if (code != 200 || !b.data) {
		free(b.data);
		return PHOTO_FAILED;
	}
	const char *p = strstr(b.data, "\"thumbnail_large\"");
	if (!p)
		p = strstr(b.data, "\"thumbnail\"");
	if (!p || !json_str(p, "src", img, sizeof(img))) {
		int st = strstr(b.data, "\"photos\"") ? PHOTO_NONE : PHOTO_FAILED;
		free(b.data);
		return st;
	}
	if (!json_str(b.data, "photographer", who, who_len))
		who[0] = 0;
	free(b.data);
	b = (buf_t){0};
	code = http_get(img, &b, NULL);
	if (code != 200 || !b.data) {
		free(b.data);
		return PHOTO_FAILED;
	}
	*rgb = decode_jpeg((const uint8_t *)b.data, b.len, w, h);
	free(b.data);
	if (!*rgb)
		return PHOTO_FAILED;
	bgr_from_rgb(*rgb, *w * *h);
	return PHOTO_OK;
}

static slot_t *find(uint32_t icao)
{
	for (int i = 0; i < CACHE; i++)
		if (s_slots[i].used && s_slots[i].d.icao == icao)
			return &s_slots[i];
	return NULL;
}

static slot_t *take_slot(void)
{
	slot_t *best = NULL;
	for (int i = 0; i < CACHE; i++) {
		slot_t *s = &s_slots[i];
		if (!s->used)
			return s;
		if (s->pending)
			continue;
		if (!best || s->last_use < best->last_use)
			best = s;
	}
	if (best) {
		free(best->d.rgb);
		memset(best, 0, sizeof(*best));
	}
	return best;
}

static void *db_thread(void *arg)
{
	(void)arg;
	prepare_db();
	pthread_mutex_lock(&s_lock);
	s_db_ready = s_rows != NULL;
	for (int i = 0; i < CACHE; i++) {
		if (s_slots[i].used) {
			db_fill(&s_slots[i].d);
			s_slots[i].d.gen = ++s_gen;
		}
	}
	pthread_mutex_unlock(&s_lock);
	return NULL;
}

static void *worker(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&s_lock);
	for (;;) {
		slot_t *job = NULL;
		for (int i = 0; i < CACHE; i++)
			if (s_slots[i].used && s_slots[i].pending)
				job = &s_slots[i];
		if (!job) {
			pthread_cond_wait(&s_wake, &s_lock);
			continue;
		}
		uint32_t icao = job->d.icao;
		pthread_mutex_unlock(&s_lock);

		char who[64] = "";
		uint8_t *rgb = NULL;
		int w = 0, h = 0;
		int st = fetch_photo(icao, who, sizeof(who), &rgb, &w, &h);

		pthread_mutex_lock(&s_lock);
		slot_t *s = find(icao);
		if (!s) {
			free(rgb);
			continue;
		}
		s->pending = false;
		s->d.photo = st;
		snprintf(s->d.photographer, sizeof(s->d.photographer), "%s", who);
		free(s->d.rgb);
		s->d.rgb = rgb;
		s->d.w = w;
		s->d.h = h;
		s->failed_at = st == PHOTO_FAILED ? time(NULL) : 0;
		s->d.gen = ++s_gen;
	}
	return NULL;
}

void details_start(bool online, const char *agent)
{
	pthread_t t;
	s_online = online;
	snprintf(s_agent, sizeof(s_agent), "%s", agent);
	curl_global_init(CURL_GLOBAL_DEFAULT);
	if (pthread_create(&t, NULL, db_thread, NULL) == 0)
		pthread_detach(t);
	if (pthread_create(&t, NULL, worker, NULL) == 0)
		pthread_detach(t);
}

void details_request(uint32_t icao)
{
	pthread_mutex_lock(&s_lock);
	slot_t *s = find(icao);
	if (s && s->d.photo == PHOTO_FAILED && time(NULL) - s->failed_at >= RETRY_S) {
		s->d.photo = PHOTO_LOADING;
		s->pending = true;
		s->d.gen = ++s_gen;
		pthread_cond_signal(&s_wake);
	}
	if (!s && (s = take_slot()) != NULL) {
		s->used = true;
		s->d.icao = icao;
		db_fill(&s->d);
		s->d.photo = s_online ? PHOTO_LOADING : PHOTO_OFF;
		s->pending = s_online;
		s->d.gen = ++s_gen;
		if (s->pending)
			pthread_cond_signal(&s_wake);
	}
	if (s)
		s->last_use = ++s_clock;
	pthread_mutex_unlock(&s_lock);
}

bool details_get(uint32_t icao, details_t *out, uint8_t *rgb, int rgb_max)
{
	bool ok = false;
	pthread_mutex_lock(&s_lock);
	slot_t *s = find(icao);
	if (s) {
		uint32_t had = out->icao == icao ? out->gen : 0;
		*out = s->d;
		out->rgb = NULL;
		if (s->d.gen != had && s->d.photo == PHOTO_OK && s->d.rgb && s->d.w * s->d.h * 3 <= rgb_max) {
			memcpy(rgb, s->d.rgb, (size_t)s->d.w * s->d.h * 3);
			out->rgb = rgb;
		}
		s->last_use = ++s_clock;
		ok = true;
	}
	pthread_mutex_unlock(&s_lock);
	return ok;
}
