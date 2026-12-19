#pragma once

#include <stdbool.h>

void tiles_start(const char *agent, const char *maps_dir, const char *key_file);
bool tiles_source(const char *style);
bool tiles_carto(const char *style);
void tiles_want(const char *style, int z, int x, int y);
unsigned tiles_landed(void);
