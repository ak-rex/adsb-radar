#include <string.h>
#include "beast_codec.h"

enum {
	WAIT_SYNC,
	WAIT_TYPE,
	BODY,
	BODY_ESC,
};

void beast_parser_init(beast_parser_t *p)
{
	memset(p, 0, sizeof(*p));
	p->state = WAIT_SYNC;
}

static int body_len(uint8_t type)
{
	switch (type) {
	case '1':
		return 2;
	case '2':
		return 7;
	case '3':
		return 14;
	default:
		return 0;
	}
}

static void start(beast_parser_t *p, uint8_t type)
{
	int len = body_len(type);
	if (!len) {
		p->state = type == 0x1a ? WAIT_TYPE : WAIT_SYNC;
		return;
	}
	p->need = 6 + 1 + len;
	p->got = 0;
	p->state = BODY;
}

static void put(beast_parser_t *p, uint8_t b, beast_msg_fn fn, void *arg)
{
	p->buf[p->got++] = b;
	if (p->got < p->need)
		return;
	p->state = WAIT_SYNC;
	int len = p->need - 7;
	if (len < 7)
		return;
	uint64_t ts = 0;
	for (int i = 0; i < 6; i++)
		ts = (ts << 8) | p->buf[i];
	fn(arg, p->buf + 7, len, p->buf[6], ts);
}

void beast_parse(beast_parser_t *p, const uint8_t *data, size_t n, beast_msg_fn fn, void *arg)
{
	for (size_t i = 0; i < n; i++) {
		uint8_t b = data[i];
		switch (p->state) {
		case WAIT_SYNC:
			if (b == 0x1a)
				p->state = WAIT_TYPE;
			break;
		case WAIT_TYPE:
			start(p, b);
			break;
		case BODY:
			if (b == 0x1a)
				p->state = BODY_ESC;
			else
				put(p, b, fn, arg);
			break;
		case BODY_ESC:
			if (b == 0x1a) {
				p->state = BODY;
				put(p, b, fn, arg);
			} else {
				start(p, b);
			}
			break;
		}
	}
}

static int put_esc(uint8_t *o, int n, uint8_t b)
{
	o[n++] = b;
	if (b == 0x1a)
		o[n++] = 0x1a;
	return n;
}

int beast_encode(uint8_t *out, uint64_t ts, uint8_t sig, const uint8_t *msg, int len)
{
	int n = 0;
	out[n++] = 0x1a;
	out[n++] = len == 7 ? '2' : '3';
	for (int i = 5; i >= 0; i--)
		n = put_esc(out, n, (uint8_t)(ts >> (i * 8)));
	n = put_esc(out, n, sig);
	for (int i = 0; i < len; i++)
		n = put_esc(out, n, msg[i]);
	return n;
}

int beast_raw(char *out, const uint8_t *msg, int len)
{
	static const char hex[] = "0123456789ABCDEF";
	int n = 0;
	out[n++] = '*';
	for (int i = 0; i < len; i++) {
		out[n++] = hex[msg[i] >> 4];
		out[n++] = hex[msg[i] & 15];
	}
	out[n++] = ';';
	out[n++] = '\n';
	return n;
}

#define SNIFF_MAX 256

void feed_parser_init(feed_parser_t *p)
{
	memset(p, 0, sizeof(*p));
	beast_parser_init(&p->beast);
}

static int hexval(char c)
{
	if (c >= '0' && c <= '9')
		return c - '0';
	if (c >= 'a' && c <= 'f')
		return c - 'a' + 10;
	if (c >= 'A' && c <= 'F')
		return c - 'A' + 10;
	return -1;
}

static void raw_line(feed_parser_t *p, beast_msg_fn fn, void *arg)
{
	const char *h = p->line + 1;
	int n = p->len - 1;
	if (p->line[0] == '@') {
		h += 12;
		n -= 12;
	}
	if (n != 14 && n != 28)
		return;
	uint8_t msg[14];
	for (int i = 0; i < n / 2; i++) {
		int a = hexval(h[i * 2]), b = hexval(h[i * 2 + 1]);
		if (a < 0 || b < 0)
			return;
		msg[i] = (uint8_t)(a << 4 | b);
	}
	fn(arg, msg, n / 2, 0, 0);
}

static void raw_byte(feed_parser_t *p, uint8_t b, beast_msg_fn fn, void *arg)
{
	if (b == '*' || b == '@') {
		p->line[0] = (char)b;
		p->len = 1;
		p->in_line = true;
		return;
	}
	if (!p->in_line)
		return;
	if (b == ';') {
		raw_line(p, fn, arg);
		p->in_line = false;
		return;
	}
	if (b == '\r' || b == '\n' || p->len >= (int)sizeof(p->line)) {
		p->in_line = false;
		return;
	}
	p->line[p->len++] = (char)b;
}

int feed_parse(feed_parser_t *p, const uint8_t *data, size_t n, beast_msg_fn fn, void *arg)
{
	size_t i = 0;
	while (p->fmt == FEED_UNKNOWN && i < n) {
		uint8_t b = data[i];
		if (b == 0x1a)
			p->fmt = FEED_BEAST;
		else if (b == '*' || b == '@')
			p->fmt = FEED_RAW;
		else if (++p->junk >= SNIFF_MAX)
			p->fmt = FEED_OTHER;
		else
			i++;
	}
	if (p->fmt == FEED_BEAST)
		beast_parse(&p->beast, data + i, n - i, fn, arg);
	else if (p->fmt == FEED_RAW)
		for (; i < n; i++)
			raw_byte(p, data[i], fn, arg);
	return p->fmt;
}

const char *feed_format_name(int fmt)
{
	switch (fmt) {
	case FEED_BEAST:
		return "Beast";
	case FEED_RAW:
		return "raw";
	case FEED_OTHER:
		return "not Beast or raw";
	default:
		return "";
	}
}
