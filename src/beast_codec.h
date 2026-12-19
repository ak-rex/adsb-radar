#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BEAST_MAX_FRAME (2 + 2 * (6 + 1 + 14))

typedef void (*beast_msg_fn)(void *arg, const uint8_t *msg, int len, uint8_t sig, uint64_t ts);

typedef struct {
	int state;
	int need;
	int got;
	uint8_t buf[6 + 1 + 14];
} beast_parser_t;

enum {
	FEED_UNKNOWN,
	FEED_BEAST,
	FEED_RAW,
	FEED_OTHER,
};

typedef struct {
	int fmt;
	int junk;
	beast_parser_t beast;
	char line[64];
	int len;
	bool in_line;
} feed_parser_t;

void beast_parser_init(beast_parser_t *p);
void beast_parse(beast_parser_t *p, const uint8_t *data, size_t n, beast_msg_fn fn, void *arg);
int beast_encode(uint8_t *out, uint64_t ts, uint8_t sig, const uint8_t *msg, int len);
int beast_raw(char *out, const uint8_t *msg, int len);
void feed_parser_init(feed_parser_t *p);
int feed_parse(feed_parser_t *p, const uint8_t *data, size_t n, beast_msg_fn fn, void *arg);
const char *feed_format_name(int fmt);
