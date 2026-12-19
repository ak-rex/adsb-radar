#pragma once

#include <stdbool.h>
#include <stdint.h>

enum {
	PHOTO_LOADING,
	PHOTO_OK,
	PHOTO_NONE,
	PHOTO_FAILED,
	PHOTO_OFF,
};

typedef struct {
	uint32_t icao;
	uint32_t gen;
	bool db_ready;
	bool db_found;
	char db_note[64];
	char reg[16];
	char type[8];
	char desc[64];
	char owner[64];
	char year[8];
	int photo;
	char photographer[64];
	int w;
	int h;
	uint8_t *rgb;
} details_t;

void details_start(bool online, const char *contact);
void details_request(uint32_t icao);
bool details_get(uint32_t icao, details_t *out, uint8_t *rgb, int rgb_max);
