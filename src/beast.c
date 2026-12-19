#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <ifaddrs.h>
#include <math.h>
#include <netdb.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include "adsb.h"
#include "beast_codec.h"
#include "beast.h"

#define MAX_CLIENTS 8
#define RETRY_S 10

typedef struct {
	int64_t us;
	uint8_t len;
	uint8_t sig;
	uint8_t msg[14];
} frame_t;

typedef struct {
	int fd;
	bool beast;
} client_t;

typedef enum {
	IN_OFF,
	IN_CONNECTING,
	IN_UP,
	IN_FAILED,
} in_state_t;

static int s_pipe[2] = {-1, -1};
static volatile int s_nclients;
static volatile bool s_out_want;
static volatile bool s_out_open;
static char s_out_why[96];
static pthread_mutex_t s_lock = PTHREAD_MUTEX_INITIALIZER;
static char s_target[256];
static volatile unsigned s_gen;
static beast_in_fn s_in_fn;
static in_state_t s_in_state;
static char s_in_why[48];
static int s_in_port;
static int s_in_fmt;
static volatile unsigned s_in_rate;
static const int s_ports[] = {BEAST_PORT, RAW_PORT};

static int64_t mono_us(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000000 + ts.tv_nsec / 1000;
}

void beast_frame(const uint8_t *msg, int bits, double signal)
{
	if (s_pipe[1] < 0 || s_nclients == 0 || !s_out_open)
		return;
	frame_t f;
	f.us = mono_us();
	f.len = (uint8_t)(bits / 8);
	double level = signal > 0 ? sqrt(signal / ADSB_FULL_SCALE) * 255.0 : 0;
	f.sig = (uint8_t)(level > 255 ? 255 : level);
	memcpy(f.msg, msg, f.len);
	ssize_t w = write(s_pipe[1], &f, sizeof(f));
	(void)w;
}

static int listener(int port, char *why, size_t wl)
{
	int off = 0, one = 1;
	int fd = socket(AF_INET6, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd >= 0) {
		setsockopt(fd, IPPROTO_IPV6, IPV6_V6ONLY, &off, sizeof(off));
		setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
		struct sockaddr_in6 a = {.sin6_family = AF_INET6, .sin6_port = htons(port), .sin6_addr = in6addr_any};
		if (bind(fd, (struct sockaddr *)&a, sizeof(a)) == 0 && listen(fd, 4) == 0)
			return fd;
		close(fd);
	}
	fd = socket(AF_INET, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
	struct sockaddr_in a = {.sin_family = AF_INET, .sin_port = htons(port), .sin_addr.s_addr = htonl(INADDR_ANY)};
	if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 4) != 0) {
		if (errno == EADDRINUSE)
			snprintf(why, wl, "port %d is in use (is readsb or dump1090 running?)", port);
		else
			snprintf(why, wl, "can't open port %d: %s", port, strerror(errno));
		close(fd);
		return -1;
	}
	return fd;
}

static int count_clients(const client_t *c)
{
	int n = 0;
	for (int i = 0; i < MAX_CLIENTS; i++)
		if (c[i].fd >= 0)
			n++;
	return n;
}

static void drop(client_t *c, int i)
{
	close(c[i].fd);
	c[i].fd = -1;
	s_nclients = count_clients(c);
}

static void take(int lfd, bool beast, client_t *c)
{
	int fd = accept4(lfd, NULL, NULL, SOCK_NONBLOCK | SOCK_CLOEXEC);
	if (fd < 0)
		return;
	for (int i = 0; i < MAX_CLIENTS; i++) {
		if (c[i].fd < 0) {
			int one = 1;
			setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
			c[i].fd = fd;
			c[i].beast = beast;
			s_nclients = count_clients(c);
			printf("adsb-radar: %s client connected, %d now\n", beast ? "beast" : "raw", s_nclients);
			return;
		}
	}
	close(fd);
}

static void *out_thread(void *arg)
{
	(void)arg;
	client_t c[MAX_CLIENTS];
	uint8_t bb[BEAST_MAX_FRAME];
	char rb[40], junk[256], why[96];
	int lb = -1, lr = -1;
	int64_t next_try = 0;

	for (int i = 0; i < MAX_CLIENTS; i++)
		c[i].fd = -1;
	for (;;) {
		if (!s_out_want && (lb >= 0 || lr >= 0)) {
			for (int i = 0; i < MAX_CLIENTS; i++)
				if (c[i].fd >= 0)
					drop(c, i);
			close(lb);
			close(lr);
			lb = lr = -1;
			s_out_open = false;
			printf("adsb-radar: feed out off\n");
		}
		if (s_out_want && lb < 0 && mono_us() >= next_try) {
			why[0] = 0;
			lb = listener(BEAST_PORT, why, sizeof(why));
			lr = lb >= 0 ? listener(RAW_PORT, why, sizeof(why)) : -1;
			if (lb < 0 || lr < 0) {
				if (lb >= 0)
					close(lb);
				lb = lr = -1;
				pthread_mutex_lock(&s_lock);
				snprintf(s_out_why, sizeof(s_out_why), "%s", why);
				pthread_mutex_unlock(&s_lock);
				fprintf(stderr, "adsb-radar: feed out: %s\n", why);
				next_try = mono_us() + 5000000;
			} else {
				s_out_why[0] = 0;
				s_out_open = true;
				printf("adsb-radar: feed out: Beast on port %d, raw on %d\n", BEAST_PORT, RAW_PORT);
			}
		}
		struct pollfd p[3 + MAX_CLIENTS];
		int idx[MAX_CLIENTS];
		int np = 0;
		p[np++] = (struct pollfd){.fd = s_pipe[0], .events = POLLIN};
		p[np++] = (struct pollfd){.fd = lb, .events = POLLIN};
		p[np++] = (struct pollfd){.fd = lr, .events = POLLIN};
		for (int i = 0; i < MAX_CLIENTS; i++) {
			if (c[i].fd >= 0) {
				idx[np - 3] = i;
				p[np++] = (struct pollfd){.fd = c[i].fd, .events = POLLIN};
			}
		}
		if (poll(p, (nfds_t)np, 500) <= 0)
			continue;
		if (lb >= 0 && (p[1].revents & POLLIN))
			take(lb, true, c);
		if (lr >= 0 && (p[2].revents & POLLIN))
			take(lr, false, c);
		for (int k = 3; k < np; k++) {
			if (!p[k].revents)
				continue;
			int i = idx[k - 3];
			ssize_t r = recv(c[i].fd, junk, sizeof(junk), MSG_DONTWAIT);
			if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) {
				drop(c, i);
				printf("adsb-radar: feed client left, %d now\n", s_nclients);
			}
		}
		if (!(p[0].revents & POLLIN))
			continue;
		frame_t f;
		while (read(s_pipe[0], &f, sizeof(f)) == (ssize_t)sizeof(f)) {
			int nb = beast_encode(bb, (uint64_t)f.us * 12, f.sig, f.msg, f.len);
			int nr = beast_raw(rb, f.msg, f.len);
			for (int i = 0; i < MAX_CLIENTS; i++) {
				if (c[i].fd < 0)
					continue;
				ssize_t w = send(c[i].fd, c[i].beast ? (const void *)bb : (const void *)rb, (size_t)(c[i].beast ? nb : nr),
					MSG_DONTWAIT | MSG_NOSIGNAL);
				if (w < 0 && errno != EAGAIN && errno != EWOULDBLOCK)
					drop(c, i);
			}
		}
	}
	return NULL;
}

void beast_out_set(bool on)
{
	s_out_want = on;
	if (!on) {
		pthread_mutex_lock(&s_lock);
		s_out_why[0] = 0;
		pthread_mutex_unlock(&s_lock);
	}
}

bool beast_out_on(void)
{
	return s_out_want;
}

static void local_ip(char *ip, size_t len)
{
	struct ifaddrs *list = NULL, *a;
	ip[0] = 0;
	if (getifaddrs(&list) != 0)
		return;
	for (a = list; a; a = a->ifa_next) {
		if (!a->ifa_addr || a->ifa_addr->sa_family != AF_INET || (a->ifa_flags & IFF_LOOPBACK) || !(a->ifa_flags & IFF_UP))
			continue;
		inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, ip, (socklen_t)len);
		break;
	}
	freeifaddrs(list);
}

void beast_out_status(char *text, size_t len)
{
	char ip[INET_ADDRSTRLEN];
	if (!s_out_want) {
		snprintf(text, len, "off");
		return;
	}
	pthread_mutex_lock(&s_lock);
	if (s_out_why[0]) {
		snprintf(text, len, "%s, trying again", s_out_why);
		pthread_mutex_unlock(&s_lock);
		return;
	}
	pthread_mutex_unlock(&s_lock);
	if (!s_out_open) {
		snprintf(text, len, "starting");
		return;
	}
	local_ip(ip, sizeof(ip));
	snprintf(text, len, "Beast on %s:%d, raw on %d, %d connected", ip[0] ? ip : "this computer", BEAST_PORT, RAW_PORT, s_nclients);
}

static void set_in(in_state_t st, const char *why)
{
	pthread_mutex_lock(&s_lock);
	s_in_state = st;
	snprintf(s_in_why, sizeof(s_in_why), "%s", why ? why : "");
	pthread_mutex_unlock(&s_lock);
}

static void set_port(int port, int fmt)
{
	pthread_mutex_lock(&s_lock);
	s_in_port = port;
	s_in_fmt = fmt;
	pthread_mutex_unlock(&s_lock);
}

void beast_in_set(const char *target)
{
	char t[sizeof(s_target)];
	size_t n = 0;
	while (*target == ' ')
		target++;
	while (target[n] && target[n] != ' ' && n < sizeof(t) - 1) {
		t[n] = target[n];
		n++;
	}
	t[n] = 0;
	pthread_mutex_lock(&s_lock);
	memcpy(s_target, t, n + 1);
	s_gen++;
	pthread_mutex_unlock(&s_lock);
}

void beast_in_get(char *target, size_t len)
{
	pthread_mutex_lock(&s_lock);
	snprintf(target, len, "%s", s_target);
	pthread_mutex_unlock(&s_lock);
}

bool beast_in_up(void)
{
	return s_in_state == IN_UP && s_in_fmt != FEED_OTHER;
}

void beast_in_status(char *text, size_t len)
{
	pthread_mutex_lock(&s_lock);
	switch (s_in_state) {
	case IN_OFF:
		snprintf(text, len, "off");
		break;
	case IN_CONNECTING:
		snprintf(text, len, "connecting to %.60s port %d", s_target, s_in_port);
		break;
	case IN_UP:
		if (s_in_fmt == FEED_UNKNOWN)
			snprintf(text, len, "%.60s port %d, connected, no messages yet", s_target, s_in_port);
		else
			snprintf(text, len, "%.60s port %d %s, %u msg/s", s_target, s_in_port, feed_format_name(s_in_fmt), s_in_rate);
		break;
	default:
		snprintf(text, len, "%.60s: %s, retrying in %d s", s_target, s_in_why, RETRY_S);
		break;
	}
	pthread_mutex_unlock(&s_lock);
}

static bool changed(unsigned gen)
{
	return gen != s_gen;
}

static void pause_s(int secs, unsigned gen)
{
	for (int i = 0; i < secs * 4 && !changed(gen); i++)
		usleep(250000);
}

static void on_in_msg(void *arg, const uint8_t *msg, int len, uint8_t sig, uint64_t ts)
{
	(void)ts;
	(*(unsigned *)arg)++;
	s_in_fn(msg, len * 8, sig);
}

static int dial(const char *host, const char *port, const char **why)
{
	struct addrinfo hints = {.ai_family = AF_UNSPEC, .ai_socktype = SOCK_STREAM};
	struct addrinfo *res = NULL;
	if (getaddrinfo(host, port, &hints, &res) != 0 || !res) {
		*why = "can't find that host";
		return -1;
	}
	int fd = -1;
	*why = "no answer";
	for (struct addrinfo *a = res; a && fd < 0; a = a->ai_next) {
		fd = socket(a->ai_family, a->ai_socktype | SOCK_NONBLOCK | SOCK_CLOEXEC, a->ai_protocol);
		if (fd < 0)
			continue;
		if (connect(fd, a->ai_addr, a->ai_addrlen) != 0 && errno != EINPROGRESS) {
			if (errno == ECONNREFUSED)
				*why = "refused";
			close(fd);
			fd = -1;
			continue;
		}
		struct pollfd p = {.fd = fd, .events = POLLOUT};
		int err = 0;
		socklen_t el = sizeof(err);
		if (poll(&p, 1, 5000) <= 0 || getsockopt(fd, SOL_SOCKET, SO_ERROR, &err, &el) != 0 || err != 0) {
			if (err == ECONNREFUSED)
				*why = "refused";
			close(fd);
			fd = -1;
		}
	}
	freeaddrinfo(res);
	if (fd < 0)
		return -1;
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) & ~O_NONBLOCK);
	struct timeval rt = {1, 0};
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &rt, sizeof(rt));
	int one = 1;
	setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
	return fd;
}

static bool split(const char *target, char *host, size_t hl, int *port)
{
	const char *c;
	*port = 0;
	if (target[0] == '[') {
		const char *e = strchr(target, ']');
		if (!e)
			return false;
		snprintf(host, hl, "%.*s", (int)(e - target - 1), target + 1);
		c = e[1] == ':' ? e + 1 : NULL;
	} else {
		c = strrchr(target, ':');
		if (c && strchr(target, ':') != c)
			c = NULL;
		if (c)
			snprintf(host, hl, "%.*s", (int)(c - target), target);
		else
			snprintf(host, hl, "%s", target);
	}
	if (c) {
		char *end;
		long p = strtol(c + 1, &end, 10);
		if (*end || p <= 0 || p > 65535)
			return false;
		*port = (int)p;
	}
	return host[0] != 0;
}

static const char *feed_from(const char *host, int port, unsigned gen)
{
	uint8_t buf[4096];
	char ps[8];
	feed_parser_t p;
	unsigned frames = 0, last = 0;
	const char *why = "";

	snprintf(ps, sizeof(ps), "%d", port);
	set_port(port, FEED_UNKNOWN);
	set_in(IN_CONNECTING, NULL);
	int fd = dial(host, ps, &why);
	if (fd < 0)
		return why;
	printf("adsb-radar: feed in from %s port %d\n", host, port);
	set_in(IN_UP, NULL);
	feed_parser_init(&p);
	int64_t mark = mono_us();
	why = "connection lost";
	while (!changed(gen)) {
		ssize_t r = recv(fd, buf, sizeof(buf), 0);
		if (r > 0) {
			int fmt = feed_parse(&p, buf, (size_t)r, on_in_msg, &frames);
			if (fmt != s_in_fmt) {
				set_port(port, fmt);
				printf("adsb-radar: feed port %d is %s\n", port, feed_format_name(fmt));
			}
			if (fmt == FEED_OTHER) {
				why = "not Beast or raw";
				break;
			}
		} else if (r == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
			break;
		}
		int64_t now = mono_us();
		if (now - mark >= 1000000) {
			s_in_rate = (unsigned)((frames - last) * 1000000LL / (now - mark));
			last = frames;
			mark = now;
		}
	}
	close(fd);
	s_in_rate = 0;
	if (changed(gen))
		why = "new address";
	return why;
}

static void *in_thread(void *arg)
{
	(void)arg;
	char target[sizeof(s_target)], host[sizeof(s_target)];

	for (;;) {
		pthread_mutex_lock(&s_lock);
		memcpy(target, s_target, sizeof(target));
		unsigned gen = s_gen;
		pthread_mutex_unlock(&s_lock);
		if (!target[0]) {
			set_in(IN_OFF, NULL);
			pause_s(3600, gen);
			continue;
		}
		int port;
		if (!split(target, host, sizeof(host), &port)) {
			set_in(IN_FAILED, "not host or host:port");
			pause_s(3600, gen);
			continue;
		}
		const char *why = NULL;
		int tries = port ? 1 : (int)(sizeof(s_ports) / sizeof(s_ports[0]));
		for (int k = 0; k < tries && !changed(gen); k++) {
			int pt = port ? port : s_ports[k];
			const char *w = feed_from(host, pt, gen);
			fprintf(stderr, "adsb-radar: feed in %s port %d: %s\n", host, pt, w);
			if (!why || (strcmp(w, "refused") != 0 && strcmp(w, "no answer") != 0))
				why = w;
		}
		if (changed(gen))
			continue;
		if (!port && (strcmp(why, "refused") == 0 || strcmp(why, "no answer") == 0))
			why = "nothing on 30005 or 30002";
		set_in(IN_FAILED, why);
		pause_s(RETRY_S, gen);
	}
	return NULL;
}

void beast_start(beast_in_fn fn)
{
	pthread_t t;
	s_in_fn = fn;
	if (pipe2(s_pipe, O_NONBLOCK | O_CLOEXEC) != 0)
		fprintf(stderr, "adsb-radar: feed out: no pipe\n");
	else if (pthread_create(&t, NULL, out_thread, NULL) == 0)
		pthread_detach(t);
	if (pthread_create(&t, NULL, in_thread, NULL) == 0)
		pthread_detach(t);
}
