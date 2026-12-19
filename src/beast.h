#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define BEAST_PORT 30005
#define RAW_PORT 30002

typedef void (*beast_in_fn)(const uint8_t *msg, int bits, uint8_t sig);

void beast_start(beast_in_fn fn);
void beast_frame(const uint8_t *msg, int bits, double signal);
void beast_out_set(bool on);
bool beast_out_on(void);
void beast_out_status(char *text, size_t len);
void beast_in_set(const char *target);
void beast_in_get(char *target, size_t len);
bool beast_in_up(void);
void beast_in_status(char *text, size_t len);
