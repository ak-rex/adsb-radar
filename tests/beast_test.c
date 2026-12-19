#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "beast_codec.h"

static int s_fail;
static int s_got;
static uint8_t s_msg[8][14];
static int s_len[8];
static uint8_t s_sig[8];
static uint64_t s_ts[8];

#define CHECK(c, ...) do { if (!(c)) { printf("FAIL %s:%d: ", __FILE__, __LINE__); printf(__VA_ARGS__); printf("\n"); s_fail++; } } while (0)

static void on_msg(void *arg, const uint8_t *msg, int len, uint8_t sig, uint64_t ts)
{
	(void)arg;
	if (s_got < 8) {
		memcpy(s_msg[s_got], msg, (size_t)len);
		s_len[s_got] = len;
		s_sig[s_got] = sig;
		s_ts[s_got] = ts;
	}
	s_got++;
}

static void hex(const char *h, uint8_t *o)
{
	for (int i = 0; h[i * 2]; i++) {
		unsigned v;
		sscanf(h + i * 2, "%2x", &v);
		o[i] = (uint8_t)v;
	}
}

static void test_round_trip(void)
{
	uint8_t a[14], b[7], wire[4 * BEAST_MAX_FRAME];
	hex("8D4840D6202CC371C32CE0576098", a);
	hex("5D4840D6A1B2C3", b);
	int n = 0;
	n += beast_encode(wire + n, 0x1a1a00001a01ull, 0x1a, a, 14);
	n += beast_encode(wire + n, 123456789ull, 200, b, 7);
	beast_parser_t p;
	beast_parser_init(&p);
	s_got = 0;
	beast_parse(&p, wire, (size_t)n, on_msg, NULL);
	CHECK(s_got == 2, "round trip gave %d frames", s_got);
	CHECK(s_len[0] == 14 && memcmp(s_msg[0], a, 14) == 0, "long frame mangled");
	CHECK(s_sig[0] == 0x1a && s_ts[0] == 0x1a1a00001a01ull, "escaped timestamp/signal wrong: %llx %02x", (unsigned long long)s_ts[0], s_sig[0]);
	CHECK(s_len[1] == 7 && memcmp(s_msg[1], b, 7) == 0 && s_sig[1] == 200 && s_ts[1] == 123456789ull, "short frame mangled");

	s_got = 0;
	beast_parser_init(&p);
	for (int i = 0; i < n; i++)
		beast_parse(&p, wire + i, 1, on_msg, NULL);
	CHECK(s_got == 2, "byte by byte gave %d frames", s_got);
}

static void test_resync(void)
{
	uint8_t a[14], wire[3 * BEAST_MAX_FRAME + 16];
	hex("8D4840D6202CC371C32CE0576098", a);
	int n = 0;
	wire[n++] = 0x55;
	wire[n++] = 0x1a;
	wire[n++] = '1';
	wire[n++] = 0;
	wire[n++] = 0;
	wire[n++] = 0;
	wire[n++] = 0x1a;
	wire[n++] = '9';
	int cut = beast_encode(wire + n, 1, 2, a, 14);
	n += cut / 2;
	n += beast_encode(wire + n, 7, 9, a, 14);
	beast_parser_t p;
	beast_parser_init(&p);
	s_got = 0;
	beast_parse(&p, wire, (size_t)n, on_msg, NULL);
	CHECK(s_got >= 1, "no frame after junk, got %d", s_got);
	CHECK(s_got >= 1 && s_ts[s_got - 1] == 7 && memcmp(s_msg[s_got - 1], a, 14) == 0, "last frame wrong after resync");
}

static void test_raw(void)
{
	uint8_t a[14];
	char out[40];
	hex("8D4840D6202CC371C32CE0576098", a);
	int n = beast_raw(out, a, 14);
	out[n] = 0;
	CHECK(strcmp(out, "*8D4840D6202CC371C32CE0576098;\n") == 0, "raw: %s", out);
}

static void test_feed_sniff(void)
{
	uint8_t a[14], b[7], wire[2 * BEAST_MAX_FRAME];
	hex("8D4840D6202CC371C32CE0576098", a);
	hex("5D4840D6A1B2C3", b);
	int n = beast_encode(wire, 99, 0x1a, a, 14);
	n += beast_encode(wire + n, 100, 50, b, 7);
	feed_parser_t p;
	feed_parser_init(&p);
	s_got = 0;
	int fmt = FEED_UNKNOWN;
	for (int i = 0; i < n; i++)
		fmt = feed_parse(&p, wire + i, 1, on_msg, NULL);
	CHECK(fmt == FEED_BEAST && s_got == 2, "beast sniff: fmt %d, %d frames", fmt, s_got);
	CHECK(s_got == 2 && memcmp(s_msg[0], a, 14) == 0 && s_sig[0] == 0x1a && s_ts[1] == 100, "beast via feed parser mangled");

	const char *raw = "\r\n*8D4840D6202CC371C32CE0576098;\n*5d4840d6a1b2c3;\r\n*0200;\n*8D48ZZ;\n@0000001A2B3C8D4840D6202CC371C32CE0576098;\n*5D4840D6A1B2";
	feed_parser_init(&p);
	s_got = 0;
	size_t rl = strlen(raw);
	fmt = feed_parse(&p, (const uint8_t *)raw, rl / 2, on_msg, NULL);
	fmt = feed_parse(&p, (const uint8_t *)raw + rl / 2, rl - rl / 2, on_msg, NULL);
	CHECK(fmt == FEED_RAW && s_got == 3, "raw sniff: fmt %d, %d frames", fmt, s_got);
	CHECK(s_got >= 3 && s_len[0] == 14 && memcmp(s_msg[0], a, 14) == 0, "raw long frame mangled");
	CHECK(s_got >= 3 && s_len[1] == 7 && memcmp(s_msg[1], b, 7) == 0 && s_sig[1] == 0, "raw short frame mangled");
	CHECK(s_got >= 3 && s_len[2] == 14 && memcmp(s_msg[2], a, 14) == 0, "@ mlat frame mangled");

	const char *sbs = "MSG,3,1,1,4840D6,1,2026/12/18,20:00:00.000,2026/12/18,20:00:00.000,,38000,,,52.1,4.5,,,0,0,0,0\r\n";
	feed_parser_init(&p);
	s_got = 0;
	fmt = FEED_UNKNOWN;
	for (int k = 0; k < 4 && fmt == FEED_UNKNOWN; k++)
		fmt = feed_parse(&p, (const uint8_t *)sbs, strlen(sbs), on_msg, NULL);
	CHECK(fmt == FEED_OTHER && s_got == 0, "sbs: fmt %d, %d frames", fmt, s_got);

	feed_parser_init(&p);
	CHECK(feed_parse(&p, (const uint8_t *)"\r\n", 2, on_msg, NULL) == FEED_UNKNOWN, "blank lines decided too early");
}

int main(void)
{
	test_round_trip();
	test_resync();
	test_raw();
	test_feed_sniff();
	if (s_fail) {
		printf("%d FAILED\n", s_fail);
		return 1;
	}
	printf("ALL PASSED\n");
	return 0;
}
