#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "adsb.h"

static int s_fail;

#define CHECK(cond, ...) do { if (!(cond)) { s_fail++; printf("FAIL: "); printf(__VA_ARGS__); printf("\n"); } else { printf("ok:   "); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void hex_to_msg(const char *hex, uint8_t *msg)
{
	for (int i = 0; i < 14; i++) {
		unsigned v;
		sscanf(hex + 2 * i, "%2x", &v);
		msg[i] = (uint8_t)v;
	}
}

static adsb_aircraft_t *find(adsb_ctx_t *ctx, uint32_t icao)
{
	for (int i = 0; i < ADSB_MAX_AIRCRAFT; i++)
		if (ctx->aircraft[i].used && ctx->aircraft[i].icao == icao)
			return &ctx->aircraft[i];
	return NULL;
}

static void test_reference_frames(void)
{
	static adsb_ctx_t ctx;
	uint8_t m[14];

	adsb_init(&ctx);
	hex_to_msg("8D4840D6202CC371C32CE0576098", m);
	CHECK(adsb_crc24(m, 112) == 0x576098, "crc of KLM1023 ident = 0x%06X", adsb_crc24(m, 112));
	CHECK(adsb_handle_frame(&ctx, m, 112, 1000), "ident frame accepted");
	adsb_aircraft_t *a = find(&ctx, 0x4840D6);
	CHECK(a && strcmp(a->callsign, "KLM1023") == 0, "callsign '%s'", a ? a->callsign : "-");

	hex_to_msg("8D40621D58C386435CC412692AD6", m);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2000), "odd position frame accepted");
	hex_to_msg("8D40621D58C382D690C8AC2863A7", m);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2500), "even position frame accepted");
	a = find(&ctx, 0x40621D);
	CHECK(a && a->has_pos && fabs(a->lat - 52.25720) < 0.0001 && fabs(a->lon - 3.91937) < 0.0001,
		"position %.5f, %.5f (expect 52.25720, 3.91937)", a ? a->lat : 0, a ? a->lon : 0);
	CHECK(a && a->has_alt && a->altitude_ft == 38000, "altitude %d ft", a ? a->altitude_ft : 0);

	hex_to_msg("8D485020994409940838175B284F", m);
	CHECK(adsb_handle_frame(&ctx, m, 112, 3000), "velocity frame accepted");
	a = find(&ctx, 0x485020);
	CHECK(a && a->has_vel && fabs(a->speed_kt - 159.20) < 0.05 && fabs(a->track_deg - 182.88) < 0.05 && a->vrate_fpm == -832,
		"velocity %.2f kt, track %.2f, vrate %d (expect 159.20, 182.88, -832)", a ? a->speed_kt : 0, a ? a->track_deg : 0, a ? a->vrate_fpm : 0);

	hex_to_msg("8D485020994409940838175B284F", m);
	m[6] ^= 0x10;
	CHECK(adsb_handle_frame(&ctx, m, 112, 3100) && ctx.stats.fixed == 1 && fabs(find(&ctx, 0x485020)->speed_kt - 159.20) < 0.05,
		"one flipped bit corrected (fixed %u)", ctx.stats.fixed);
	m[9] ^= 0x01;
	CHECK(!adsb_handle_frame(&ctx, m, 112, 3200) && ctx.stats.crc_bad == 1, "two flipped bits rejected (crc_bad %u)", ctx.stats.crc_bad);
	hex_to_msg("8D485020994409940838175B284F", m);
	m[0] ^= 0x08;
	CHECK(!adsb_handle_frame(&ctx, m, 112, 3300), "a flip in the DF field is never 'fixed' into DF17");

	CHECK(adsb_cpr_nl(0) == 59 && adsb_cpr_nl(52.2572) == 36 && adsb_cpr_nl(87) == 2 && adsb_cpr_nl(88) == 1, "NL table spots");
}

static void put_bits(uint8_t *m, int start, int len, uint32_t v)
{
	for (int i = 0; i < len; i++) {
		int b = start + i;
		uint8_t mask = (uint8_t)(0x80 >> (b & 7));
		if ((v >> (len - 1 - i)) & 1)
			m[b >> 3] |= mask;
		else
			m[b >> 3] &= (uint8_t)~mask;
	}
}

static void df17(uint8_t *m, uint32_t icao, int tc)
{
	memset(m, 0, 14);
	put_bits(m, 0, 5, 17);
	put_bits(m, 5, 3, 5);
	put_bits(m, 8, 24, icao);
	put_bits(m, 32, 5, (uint32_t)tc);
}

static void seal(uint8_t *m, int bits, uint32_t ap)
{
	put_bits(m, bits - 24, 24, adsb_crc24(m, bits) ^ ap);
}

static uint32_t id13_of(int squawk)
{
	int a = squawk / 1000, b = squawk / 100 % 10, c = squawk / 10 % 10, d = squawk % 10;
	uint32_t id = 0;
	if (c & 1) id |= 0x1000;
	if (a & 1) id |= 0x800;
	if (c & 2) id |= 0x400;
	if (a & 2) id |= 0x200;
	if (c & 4) id |= 0x100;
	if (a & 4) id |= 0x80;
	if (b & 1) id |= 0x20;
	if (d & 1) id |= 0x10;
	if (b & 2) id |= 0x08;
	if (d & 2) id |= 0x04;
	if (b & 4) id |= 0x02;
	if (d & 4) id |= 0x01;
	return id;
}

static void test_extra_fields(void)
{
	static adsb_ctx_t ctx;
	uint8_t m[14];
	adsb_aircraft_t *a;

	adsb_init(&ctx);
	hex_to_msg("8DA05F219B06B6AF189400CBC33F", m);
	CHECK(adsb_handle_frame(&ctx, m, 112, 1000), "airspeed frame accepted");
	a = find(&ctx, 0xA05F21);
	CHECK(a && a->has_heading && fabs(a->heading_deg - 243.98) < 0.01 && a->has_airspeed && a->airspeed_kt == 375 && a->tas && a->vrate_fpm == -2304,
		"heading %.2f, %s %d kt, vrate %d (expect 243.98, TAS 375, -2304)", a ? a->heading_deg : 0, a && a->tas ? "TAS" : "IAS",
		a ? a->airspeed_kt : 0, a ? a->vrate_fpm : 0);

	df17(m, 0xABCDEF, 4);
	put_bits(m, 37, 3, 5);
	for (int i = 0; i < 8; i++)
		put_bits(m, 40 + i * 6, 6, (uint32_t)"TEST123 "[i] == ' ' ? 32 : (uint32_t)("TEST123 "[i] >= 'A' ? "TEST123 "[i] - 'A' + 1 : "TEST123 "[i]));
	seal(m, 112, 0);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2000), "ident frame with category accepted");
	a = find(&ctx, 0xABCDEF);
	CHECK(a && strcmp(a->category, "A5") == 0 && strcmp(a->callsign, "TEST123") == 0, "category '%s', callsign '%s' (expect A5, TEST123)",
		a ? a->category : "-", a ? a->callsign : "-");

	df17(m, 0xABCDEF, 28);
	put_bits(m, 37, 3, 1);
	put_bits(m, 40, 3, 1);
	put_bits(m, 43, 13, id13_of(7700));
	seal(m, 112, 0);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2100) && a->has_squawk && a->squawk == 7700 && a->emergency == 1,
		"emergency status: squawk %04d, emergency %d (expect 7700, 1)", a->squawk, a->emergency);

	df17(m, 0xABCDEF, 29);
	put_bits(m, 37, 2, 1);
	put_bits(m, 41, 11, 36000 / 32 + 1);
	put_bits(m, 52, 9, (uint32_t)lround((1013.6 - 800.0) / 0.8) + 1);
	put_bits(m, 61, 1, 1);
	put_bits(m, 62, 9, (uint32_t)lround(250.0 * 256.0 / 180.0));
	put_bits(m, 78, 1, 1);
	put_bits(m, 79, 1, 1);
	put_bits(m, 85, 1, 1);
	seal(m, 112, 0);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2200) && a->has_nav_alt && a->nav_alt_ft == 36000 && a->has_qnh && fabs(a->qnh_hpa - 1013.6) < 0.05 &&
		a->has_nav_hdg && fabs(a->nav_hdg_deg - 250.0) < 0.5 && a->has_nav_modes && a->nav_modes == (ADSB_NAV_AP | ADSB_NAV_LNAV),
		"target state: %d ft, QNH %.1f, hdg %.1f, modes 0x%02x (expect 36000, 1013.6, 250, 0x11)", a->nav_alt_ft, a->qnh_hpa, a->nav_hdg_deg, a->nav_modes);

	df17(m, 0xABCDEF, 20);
	put_bits(m, 40, 12, 3000);
	seal(m, 112, 0);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2300) && a->has_gnss_alt && a->gnss_alt_ft == 9843 && !a->has_alt,
		"GNSS position: %d ft (expect 9843), no baro altitude", a->gnss_alt_ft);

	df17(m, 0xABCDEF, 11);
	put_bits(m, 40, 12, ((35000 + 1000) / 25 & 0x7F0) << 1 | 0x10 | ((35000 + 1000) / 25 & 0x0F));
	seal(m, 112, 0);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2400) && a->has_alt && a->altitude_ft == 35000, "baro position: %d ft", a->altitude_ft);
	df17(m, 0xABCDEF, 19);
	put_bits(m, 37, 3, 1);
	put_bits(m, 46, 10, 101);
	put_bits(m, 57, 10, 201);
	put_bits(m, 69, 9, 1);
	put_bits(m, 80, 1, 1);
	put_bits(m, 81, 7, 9);
	seal(m, 112, 0);
	CHECK(adsb_handle_frame(&ctx, m, 112, 2500) && a->has_gnss_alt && a->gnss_alt_ft == 34800, "GNSS from baro difference: %d ft (expect 34800)", a->gnss_alt_ft);

	memset(m, 0, 14);
	put_bits(m, 0, 5, 5);
	put_bits(m, 19, 13, id13_of(1234));
	seal(m, 56, 0xABCDEF);
	CHECK(adsb_handle_frame(&ctx, m, 56, 2600) && a->squawk == 7700, "first DF5 squawk held back (still %04d)", a->squawk);
	CHECK(adsb_handle_frame(&ctx, m, 56, 2700) && a->squawk == 1234, "repeated DF5 squawk taken: %04d", a->squawk);
	seal(m, 56, 0x123456);
	CHECK(!adsb_handle_frame(&ctx, m, 56, 2800), "DF5 for an untracked address ignored");

	memset(m, 0, 14);
	put_bits(m, 0, 5, 4);
	put_bits(m, 19, 13, 0);
	seal(m, 56, 0xA05F21);
	CHECK(adsb_handle_frame(&ctx, m, 56, 2900) && !find(&ctx, 0xA05F21)->has_alt, "DF4 with no altitude leaves it unset");
	put_bits(m, 19, 13, (uint32_t)(((24000 + 1000) / 25 & 0x7E0) << 2 | ((24000 + 1000) / 25 & 0x10) << 1 | 0x10 | ((24000 + 1000) / 25 & 0x0F)));
	seal(m, 56, 0xA05F21);
	CHECK(adsb_handle_frame(&ctx, m, 56, 3000) && find(&ctx, 0xA05F21)->has_alt && find(&ctx, 0xA05F21)->altitude_ft == 24000,
		"DF4 altitude %d ft (expect 24000)", find(&ctx, 0xA05F21)->altitude_ft);
	CHECK(adsb_ac13_ft(0) == -100000 && adsb_id13_squawk(id13_of(7531)) == 7531, "AC13/ID13 helpers");
	CHECK(ctx.stats.modes == 4, "mode S replies counted: %u", ctx.stats.modes);
}

static double frand(void)
{
	return rand() / (double)RAND_MAX;
}

static double gauss(void)
{
	double u = frand() + 1e-12, v = frand();
	return sqrt(-2.0 * log(u)) * cos(2.0 * M_PI * v);
}

static void put_sample(uint8_t *iq, size_t idx, double amp, double noise)
{
	double ph = frand() * 2.0 * M_PI;
	double i = 127.5 + amp * cos(ph) + noise * gauss();
	double q = 127.5 + amp * sin(ph) + noise * gauss();
	iq[2 * idx] = (uint8_t)(i < 0 ? 0 : i > 255 ? 255 : i);
	iq[2 * idx + 1] = (uint8_t)(q < 0 ? 0 : q > 255 ? 255 : q);
}

static void modulate(uint8_t *iq, size_t at, const uint8_t *msg, double amp, double noise)
{
	static const int pre[ADSB_PREAMBLE_SAMPLES] = {1, 0, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 0, 0, 0};
	for (int s = 0; s < ADSB_PREAMBLE_SAMPLES; s++)
		put_sample(iq, at + s, pre[s] ? amp : 0.0, noise);
	for (int b = 0; b < 112; b++) {
		int bit = (msg[b >> 3] >> (7 - (b & 7))) & 1;
		put_sample(iq, at + ADSB_PREAMBLE_SAMPLES + 2 * b, bit ? amp : 0.0, noise);
		put_sample(iq, at + ADSB_PREAMBLE_SAMPLES + 2 * b + 1, bit ? 0.0 : amp, noise);
	}
}

static int test_demod(double amp, double noise, int frames_wanted, int min_ok)
{
	static adsb_ctx_t ctx;
	const char *hexes[] = {"8D4840D6202CC371C32CE0576098", "8D40621D58C386435CC412692AD6",
		"8D40621D58C382D690C8AC2863A7", "8D485020994409940838175B284F"};
	size_t samples = 2000000;
	uint8_t *iq = malloc(samples * 2);
	uint8_t m[14];

	srand(1090);
	adsb_init(&ctx);
	for (size_t s = 0; s < samples; s++)
		put_sample(iq, s, 0.0, noise);
	size_t spacing = samples / (frames_wanted + 1);
	for (int f = 0; f < frames_wanted; f++) {
		hex_to_msg(hexes[f % 4], m);
		modulate(iq, spacing * (f + 1) + (size_t)(frand() * 50), m, amp, noise);
	}
	size_t pos = 0;
	size_t chunk = 7919 * 2;
	while (pos < samples * 2) {
		size_t n = samples * 2 - pos < chunk ? samples * 2 - pos : chunk;
		adsb_feed_iq(&ctx, iq + pos, n, 4000 + (int64_t)(pos / 4000));
		pos += n;
	}
	free(iq);
	double snr_db = 10.0 * log10(amp * amp / (2.0 * noise * noise));
	if (min_ok < 0) {
		printf("sweep SNR %5.1f dB: %3u of %d decoded, %u fixed, %u false CRC passes\n", snr_db, ctx.stats.crc_ok,
			frames_wanted, ctx.stats.fixed, ctx.stats.crc_ok > (unsigned)frames_wanted ? ctx.stats.crc_ok - frames_wanted : 0);
		return (int)ctx.stats.crc_ok;
	}
	CHECK((int)ctx.stats.crc_ok >= min_ok && (int)ctx.stats.crc_ok <= frames_wanted,
		"demod SNR %.1f dB: %u of %d frames decoded, %u fixed (crc_bad %u, preambles %u)",
		snr_db, ctx.stats.crc_ok, frames_wanted, ctx.stats.fixed, ctx.stats.crc_bad, ctx.stats.preambles);
	adsb_aircraft_t *a = find(&ctx, 0x40621D);
	CHECK(a && a->has_pos && fabs(a->lat - 52.2572) < 0.001, "position decoded through the demod");
	double want = amp * amp;
	CHECK(a && a->signal > want * 0.7 && a->signal < want * 1.5, "signal %.0f (expect about %.0f)", a ? a->signal : 0, want);
	return (int)ctx.stats.crc_ok;
}

int main(void)
{
	test_reference_frames();
	test_extra_fields();
	test_demod(60.0, 3.0, 200, 200);
	test_demod(30.0, 5.0, 200, 195);
	for (double amp = 10.0; amp <= 30.0; amp += 2.0)
		test_demod(amp, 5.0, 200, -1);
	test_demod(22.0, 5.0, 200, 170);
	printf(s_fail ? "\n%d FAILED\n" : "\nALL PASSED\n", s_fail);
	return s_fail ? 1 : 0;
}
