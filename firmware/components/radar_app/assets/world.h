/* World map for the route view (tools/gen_world.py). Coordinates in 0.01 degree steps (lon, lat). */
#pragma once
#include <stdint.h>

typedef struct {
    const char *name;               /* French name */
    int16_t lx, ly;                 /* label point */
    int16_t x0, y0, x1, y1;         /* bounding box */
    uint16_t ring0, nring;          /* its rings in world_rings */
} world_country_t;

typedef struct {
    const char *name;
    int16_t x, y;
} world_city_t;

extern const int16_t world_pts[];         /* x, y pairs */
extern const uint32_t world_rings[];      /* ring i: points world_rings[i] .. world_rings[i + 1] - 1 (closed implicitly) */
extern const world_country_t world_countries[];
extern const int world_countries_n;
extern const world_city_t world_cities[]; /* largest first */
extern const int world_cities_n;
