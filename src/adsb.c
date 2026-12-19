#include <math.h>
#include <stdlib.h>
#include <string.h>
#include "adsb.h"

#define CRC_POLY 0xFFF409u

static uint16_t s_square[256];
static uint32_t s_syndrome[ADSB_LONG_BITS];
static bool s_tables_ready;

static const char s_charset[] = "#ABCDEFGHIJKLMNOPQRSTUVWXYZ##### ###############0123456789######";

static uint32_t bits_at(const uint8_t *msg, int start, int len)
{
	uint32_t v = 0;
	for (int i = start; i < start + len; i++)
		v = (v << 1) | ((msg[i >> 3] >> (7 - (i & 7))) & 1);
	return v;
}

uint32_t adsb_crc24(const uint8_t *msg, int bits)
{
	uint32_t crc = 0;
	for (int i = 0; i < bits - 24; i++) {
		uint32_t b = (msg[i >> 3] >> (7 - (i & 7))) & 1;
		uint32_t top = (crc >> 23) & 1;
		crc = (crc << 1) & 0xFFFFFF;
		if (top ^ b)
			crc ^= CRC_POLY;
	}
	return crc;
}

int adsb_frame_bits(const uint8_t *msg)
{
	return (msg[0] & 0x80) ? ADSB_LONG_BITS : ADSB_SHORT_BITS;
}

void adsb_init(adsb_ctx_t *ctx)
{
	memset(ctx, 0, sizeof(*ctx));
	if (!s_tables_ready) {
		for (int i = 0; i < 256; i++) {
			int d = i - 127;
			int v = d * d;
			s_square[i] = (uint16_t)(v > 0x7fff ? 0x7fff : v);
		}
		for (int b = 0; b < ADSB_LONG_BITS; b++) {
			uint8_t m[14] = {0};
			m[b >> 3] = (uint8_t)(0x80 >> (b & 7));
			uint32_t parity = ((uint32_t)m[11] << 16) | ((uint32_t)m[12] << 8) | m[13];
			s_syndrome[b] = adsb_crc24(m, ADSB_LONG_BITS) ^ parity;
		}
		s_tables_ready = true;
	}
}

static adsb_aircraft_t *find_aircraft(adsb_ctx_t *ctx, uint32_t icao, int64_t now_ms, bool create)
{
	adsb_aircraft_t *free_slot = NULL;
	adsb_aircraft_t *oldest = NULL;

	for (int i = 0; i < ADSB_MAX_AIRCRAFT; i++) {
		adsb_aircraft_t *a = &ctx->aircraft[i];
		if (a->used && a->icao == icao)
			return a;
		if (!a->used && !free_slot)
			free_slot = a;
		if (a->used && (!oldest || a->last_ms < oldest->last_ms))
			oldest = a;
	}
	if (!create)
		return NULL;
	adsb_aircraft_t *a = free_slot ? free_slot : oldest;
	memset(a, 0, sizeof(*a));
	a->used = true;
	a->icao = icao;
	a->last_ms = now_ms;
	return a;
}

void adsb_expire(adsb_ctx_t *ctx, int64_t now_ms)
{
	for (int i = 0; i < ADSB_MAX_AIRCRAFT; i++) {
		if (ctx->aircraft[i].used && now_ms - ctx->aircraft[i].last_ms > ADSB_EXPIRE_MS)
			ctx->aircraft[i].used = false;
	}
}

int adsb_cpr_nl(double lat)
{
	double a = fabs(lat);
	if (a < 1e-9)
		return 59;
	if (fabs(a - 87.0) < 1e-9)
		return 2;
	if (a > 87.0)
		return 1;
	double nz = 15.0;
	double c = cos(M_PI / 180.0 * a);
	double t = 1.0 - (1.0 - cos(M_PI / (2.0 * nz))) / (c * c);
	return (int)floor(2.0 * M_PI / acos(t));
}

static double cpr_mod(double a, double b)
{
	double r = fmod(a, b);
	return r < 0 ? r + b : r;
}

bool adsb_cpr_global(uint32_t lat_even, uint32_t lon_even, uint32_t lat_odd, uint32_t lon_odd, bool odd_latest, double *lat, double *lon)
{
	double lat0 = lat_even / 131072.0;
	double lon0 = lon_even / 131072.0;
	double lat1 = lat_odd / 131072.0;
	double lon1 = lon_odd / 131072.0;
	double dlat0 = 360.0 / 60.0;
	double dlat1 = 360.0 / 59.0;
	double j = floor(59.0 * lat0 - 60.0 * lat1 + 0.5);
	double rlat0 = dlat0 * (cpr_mod(j, 60.0) + lat0);
	double rlat1 = dlat1 * (cpr_mod(j, 59.0) + lat1);

	if (rlat0 >= 270.0)
		rlat0 -= 360.0;
	if (rlat1 >= 270.0)
		rlat1 -= 360.0;
	if (rlat0 < -90.0 || rlat0 > 90.0 || rlat1 < -90.0 || rlat1 > 90.0)
		return false;
	if (adsb_cpr_nl(rlat0) != adsb_cpr_nl(rlat1))
		return false;
	double rlat = odd_latest ? rlat1 : rlat0;
	int nl = adsb_cpr_nl(rlat);
	int ni = odd_latest ? nl - 1 : nl;
	if (ni < 1)
		ni = 1;
	double m = floor(lon0 * (nl - 1) - lon1 * nl + 0.5);
	double rlon = (360.0 / ni) * (cpr_mod(m, ni) + (odd_latest ? lon1 : lon0));
	if (rlon >= 180.0)
		rlon -= 360.0;
	*lat = rlat;
	*lon = rlon;
	return true;
}

int adsb_ac13_ft(uint32_t ac)
{
	if (ac == 0 || (ac & 0x40) || !(ac & 0x10))
		return -100000;
	uint32_t n = ((ac & 0x1F80) >> 2) | ((ac & 0x20) >> 1) | (ac & 0x0F);
	return (int)n * 25 - 1000;
}

int adsb_id13_squawk(uint32_t id)
{
	int a = ((id & 0x80) ? 4 : 0) | ((id & 0x200) ? 2 : 0) | ((id & 0x800) ? 1 : 0);
	int b = ((id & 0x02) ? 4 : 0) | ((id & 0x08) ? 2 : 0) | ((id & 0x20) ? 1 : 0);
	int c = ((id & 0x100) ? 4 : 0) | ((id & 0x400) ? 2 : 0) | ((id & 0x1000) ? 1 : 0);
	int d = ((id & 0x01) ? 4 : 0) | ((id & 0x04) ? 2 : 0) | ((id & 0x10) ? 1 : 0);
	return a * 1000 + b * 100 + c * 10 + d;
}

static void note_signal(adsb_ctx_t *ctx, adsb_aircraft_t *a)
{
	if (ctx->cur_signal <= 0)
		return;
	a->signal = a->signal > 0 ? a->signal * 0.75 + ctx->cur_signal * 0.25 : ctx->cur_signal;
}

static void decode_ident(adsb_aircraft_t *a, const uint8_t *me, int tc)
{
	int ca = (int)bits_at(me, 5, 3);
	if (ca) {
		a->category[0] = (char)('A' + (4 - tc));
		a->category[1] = (char)('0' + ca);
		a->category[2] = 0;
	}
	char cs[9];
	for (int i = 0; i < 8; i++)
		cs[i] = s_charset[bits_at(me, 8 + i * 6, 6)];
	cs[8] = 0;
	for (int i = 7; i >= 0 && (cs[i] == ' ' || cs[i] == '#'); i--)
		cs[i] = 0;
	memcpy(a->callsign, cs, sizeof(cs));
}

static void decode_position(adsb_ctx_t *ctx, adsb_aircraft_t *a, const uint8_t *me, int tc, int64_t now_ms)
{
	uint32_t alt = bits_at(me, 8, 12);
	if (tc >= 9 && tc <= 18 && alt && (alt & 0x10)) {
		uint32_t n = ((alt & 0xFE0) >> 1) | (alt & 0x0F);
		a->altitude_ft = (int)n * 25 - 1000;
		a->has_alt = true;
	}
	if (tc >= 20 && tc <= 22 && alt) {
		a->gnss_alt_ft = (int)lround(alt * 3.28084);
		a->has_gnss_alt = true;
	}
	int odd = (int)bits_at(me, 21, 1);
	a->cpr_lat[odd] = bits_at(me, 22, 17);
	a->cpr_lon[odd] = bits_at(me, 39, 17);
	a->cpr_ms[odd] = now_ms;
	if (a->cpr_ms[0] && a->cpr_ms[1] && llabs(a->cpr_ms[0] - a->cpr_ms[1]) <= ADSB_CPR_PAIR_MS) {
		double lat, lon;
		if (adsb_cpr_global(a->cpr_lat[0], a->cpr_lon[0], a->cpr_lat[1], a->cpr_lon[1], odd == 1, &lat, &lon)) {
			a->lat = lat;
			a->lon = lon;
			a->has_pos = true;
			a->pos_ms = now_ms;
			ctx->stats.positions++;
		}
	}
}

static void decode_vrate_gnss(adsb_aircraft_t *a, const uint8_t *me)
{
	int dsign = (int)bits_at(me, 48, 1);
	int diff = (int)bits_at(me, 49, 7);
	if (diff && a->has_alt) {
		a->gnss_alt_ft = a->altitude_ft + (diff - 1) * 25 * (dsign ? -1 : 1);
		a->has_gnss_alt = true;
	}
}

static void decode_velocity(adsb_aircraft_t *a, const uint8_t *me)
{
	int st = (int)bits_at(me, 5, 3);
	if (st == 3 || st == 4) {
		if (bits_at(me, 13, 1)) {
			a->heading_deg = bits_at(me, 14, 10) * 360.0 / 1024.0;
			a->has_heading = true;
		}
		int as = (int)bits_at(me, 25, 10);
		if (as) {
			a->airspeed_kt = (as - 1) * (st == 4 ? 4 : 1);
			a->tas = bits_at(me, 24, 1) != 0;
			a->has_airspeed = true;
		}
		int svr = (int)bits_at(me, 36, 1);
		int vr = (int)bits_at(me, 37, 9);
		if (vr)
			a->vrate_fpm = (vr - 1) * 64 * (svr ? -1 : 1);
		decode_vrate_gnss(a, me);
		return;
	}
	if (st != 1 && st != 2)
		return;
	decode_vrate_gnss(a, me);
	int sew = (int)bits_at(me, 13, 1);
	int vew = (int)bits_at(me, 14, 10);
	int sns = (int)bits_at(me, 24, 1);
	int vns = (int)bits_at(me, 25, 10);
	int svr = (int)bits_at(me, 36, 1);
	int vr = (int)bits_at(me, 37, 9);
	if (vew == 0 || vns == 0)
		return;
	double mult = st == 2 ? 4.0 : 1.0;
	double ve = (vew - 1) * mult * (sew ? -1.0 : 1.0);
	double vn = (vns - 1) * mult * (sns ? -1.0 : 1.0);
	a->speed_kt = sqrt(ve * ve + vn * vn);
	double trk = atan2(ve, vn) * 180.0 / M_PI;
	a->track_deg = trk < 0 ? trk + 360.0 : trk;
	a->vrate_fpm = vr ? (vr - 1) * 64 * (svr ? -1 : 1) : 0;
	a->has_vel = true;
}

static void decode_status(adsb_aircraft_t *a, const uint8_t *me)
{
	if (bits_at(me, 5, 3) != 1)
		return;
	a->emergency = (int)bits_at(me, 8, 3);
	uint32_t id = bits_at(me, 11, 13);
	if (id) {
		a->squawk = adsb_id13_squawk(id);
		a->has_squawk = true;
	}
}

static void decode_target(adsb_aircraft_t *a, const uint8_t *me)
{
	if (bits_at(me, 5, 2) != 1)
		return;
	int alt = (int)bits_at(me, 9, 11);
	if (alt) {
		a->nav_alt_ft = (alt - 1) * 32;
		a->has_nav_alt = true;
	}
	int baro = (int)bits_at(me, 20, 9);
	if (baro) {
		a->qnh_hpa = 800.0 + (baro - 1) * 0.8;
		a->has_qnh = true;
	}
	if (bits_at(me, 29, 1)) {
		a->nav_hdg_deg = bits_at(me, 30, 9) * 180.0 / 256.0;
		a->has_nav_hdg = true;
	}
	if (bits_at(me, 46, 1)) {
		uint8_t m = 0;
		if (bits_at(me, 47, 1))
			m |= ADSB_NAV_AP;
		if (bits_at(me, 48, 1))
			m |= ADSB_NAV_VNAV;
		if (bits_at(me, 49, 1))
			m |= ADSB_NAV_ALTHOLD;
		if (bits_at(me, 51, 1))
			m |= ADSB_NAV_APPROACH;
		if (bits_at(me, 52, 1))
			m |= ADSB_NAV_TCAS;
		if (bits_at(me, 53, 1))
			m |= ADSB_NAV_LNAV;
		a->nav_modes = m;
		a->has_nav_modes = true;
	}
}

static bool handle_modes(adsb_ctx_t *ctx, const uint8_t *msg, int df, int bits, int64_t now_ms)
{
	int pb = bits - 24;
	uint32_t parity = bits_at(msg, pb, 24);
	uint32_t icao = adsb_crc24(msg, bits) ^ parity;
	adsb_aircraft_t *a = find_aircraft(ctx, icao, now_ms, false);
	if (!a)
		return false;
	uint32_t field = bits_at(msg, 19, 13);
	if (df == 4 || df == 20) {
		int ft = adsb_ac13_ft(field);
		if (ft > -100000 && !a->has_alt) {
			a->altitude_ft = ft;
			a->has_alt = true;
		}
	} else if (field & 0x1FBF) {
		int sq = adsb_id13_squawk(field);
		if (sq == a->squawk_seen) {
			a->squawk = sq;
			a->has_squawk = true;
		}
		a->squawk_seen = sq;
	}
	ctx->stats.modes++;
	if (ctx->on_frame)
		ctx->on_frame(msg, bits, ctx->on_frame_arg);
	a->last_ms = now_ms;
	a->messages++;
	note_signal(ctx, a);
	return true;
}

static int fix_single_bit(uint8_t *msg, uint32_t syndrome)
{
	for (int b = 5; b < ADSB_LONG_BITS; b++) {
		if (s_syndrome[b] == syndrome) {
			msg[b >> 3] ^= (uint8_t)(0x80 >> (b & 7));
			return b;
		}
	}
	return -1;
}

bool adsb_handle_frame(adsb_ctx_t *ctx, const uint8_t *in, int bits, int64_t now_ms)
{
	uint8_t msg[14];
	int df = in[0] >> 3;

	if ((df == 4 || df == 5) && bits == ADSB_SHORT_BITS)
		return handle_modes(ctx, in, df, bits, now_ms);
	if ((df == 20 || df == 21) && bits == ADSB_LONG_BITS)
		return handle_modes(ctx, in, df, bits, now_ms);
	if (bits != ADSB_LONG_BITS || (df != 17 && df != 18))
		return false;
	memcpy(msg, in, sizeof(msg));
	uint32_t parity = ((uint32_t)msg[11] << 16) | ((uint32_t)msg[12] << 8) | msg[13];
	uint32_t syndrome = adsb_crc24(msg, bits) ^ parity;
	if (syndrome != 0) {
		if (fix_single_bit(msg, syndrome) < 0) {
			ctx->stats.crc_bad++;
			return false;
		}
		ctx->stats.fixed++;
	}
	ctx->stats.crc_ok++;
	ctx->stats.df17++;
	if (ctx->on_frame)
		ctx->on_frame(msg, bits, ctx->on_frame_arg);
	uint32_t icao = ((uint32_t)msg[1] << 16) | ((uint32_t)msg[2] << 8) | msg[3];
	adsb_aircraft_t *a = find_aircraft(ctx, icao, now_ms, true);
	const uint8_t *me = &msg[4];
	int tc = me[0] >> 3;
	a->last_ms = now_ms;
	a->messages++;
	note_signal(ctx, a);
	if (tc >= 1 && tc <= 4)
		decode_ident(a, me, tc);
	else if ((tc >= 9 && tc <= 18) || (tc >= 20 && tc <= 22))
		decode_position(ctx, a, me, tc, now_ms);
	else if (tc == 19)
		decode_velocity(a, me);
	else if (tc == 28)
		decode_status(a, me);
	else if (tc == 29)
		decode_target(a, me);
	return true;
}

static bool is_preamble(const uint16_t *m)
{
	if (!(m[0] > m[1] && m[1] < m[2] && m[2] > m[3] && m[3] < m[0] && m[4] < m[0] &&
	      m[5] < m[0] && m[6] < m[0] && m[7] > m[8] && m[8] < m[9] && m[9] > m[6]))
		return false;
	uint32_t high = ((uint32_t)m[0] + m[2] + m[7] + m[9]) / 6;
	if (m[4] >= high || m[5] >= high)
		return false;
	if (m[11] >= high || m[12] >= high || m[13] >= high || m[14] >= high)
		return false;
	return true;
}

static void demod(adsb_ctx_t *ctx, int count, int64_t now_ms)
{
	const uint16_t *mag = ctx->mag;
	int last = count - ADSB_TAIL;
	uint8_t msg[14];

	for (int i = 0; i < last; i++) {
		if (!is_preamble(&mag[i]))
			continue;
		ctx->stats.preambles++;
		const uint16_t *p = &mag[i + ADSB_PREAMBLE_SAMPLES];
		memset(msg, 0, sizeof(msg));
		for (int b = 0; b < ADSB_LONG_BITS; b++) {
			if (p[2 * b] > p[2 * b + 1])
				msg[b >> 3] |= (uint8_t)(0x80 >> (b & 7));
		}
		int bits = adsb_frame_bits(msg);
		uint32_t sum = 0;
		for (int b = 0; b < bits; b++)
			sum += p[2 * b] > p[2 * b + 1] ? p[2 * b] : p[2 * b + 1];
		ctx->cur_signal = (double)sum / bits;
		bool ok = adsb_handle_frame(ctx, msg, bits, now_ms);
		ctx->cur_signal = 0;
		if (ok)
			i += ADSB_PREAMBLE_SAMPLES + bits * 2 - 1;
	}
}

void adsb_feed_iq(adsb_ctx_t *ctx, const uint8_t *iq, size_t len, int64_t now_ms)
{
	size_t samples = len / 2;
	size_t done = 0;

	while (done < samples) {
		size_t n = samples - done;
		if (n > ADSB_MAX_CHUNK)
			n = ADSB_MAX_CHUNK;
		const uint8_t *src = iq + done * 2;
		uint16_t *dst = ctx->mag + ctx->tail_len;
		for (size_t k = 0; k < n; k++)
			dst[k] = (uint16_t)(s_square[src[2 * k]] + s_square[src[2 * k + 1]]);
		int count = ctx->tail_len + (int)n;
		demod(ctx, count, now_ms);
		int keep = count < ADSB_TAIL ? count : ADSB_TAIL;
		memmove(ctx->mag, ctx->mag + count - keep, keep * sizeof(uint16_t));
		ctx->tail_len = keep;
		done += n;
	}
}
