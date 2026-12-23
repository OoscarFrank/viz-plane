#pragma once
#include <stdbool.h>
#include <stdint.h>
#include "lvgl.h"

#define MAX_AC 96

#include "assets/zones.h"

/* The place on screen (assets/zones.c), changed from the place list */
extern const zone_t *zone;
extern int zone_gen;                /* bumped on every change: data fetched before is dropped */
#define LON0 (zone->lon0)
#define LON1 (zone->lon1)
#define LAT0 (zone->lat0)
#define LAT1 (zone->lat1)
#define SCR_W 800
#define TOP_H 40
#define MAP_H 440
#define PANEL_W 276                 /* flight card and list, on the right of the map */
#define RADIUS_NM 36                /* covers the 114 x 63 km map */

typedef enum { KIND_JET, KIND_LIGHT, KIND_HELI } ac_kind_t;

typedef struct {
    char hex[7];
    char call[9];
    char reg[12];
    char type[6];
    char desc[34];
    char squawk[5];
    float lat, lon, trk, gs;   /* degrees, degrees, degrees, knots */
    int alt, vs;               /* ft, ft/min */
    ac_kind_t kind;
    float seen_pos;            /* age of the position at the API, s */
    uint8_t db_flags;          /* readsb dbFlags: 1 = military */
    char emergency[10];        /* readsb emergency: general, lifeguard, minfuel, nordo, unlawful, downed */
} ac_t;

typedef struct {
    char from[5], to[5];
    char from_city[24], to_city[24];
    float from_lat, from_lon, to_lat, to_lon;
    char airline[32], flight[10];
} route_t;

/* adsb.c */
void adsb_start(void);
void adsb_zone_changed(void);                            /* poll the new place now; LVGL lock held */
void adsb_request_route(const char *callsign, bool urgent);  /* LVGL lock held */
bool adsb_route_pending(const char *callsign);           /* lookup not answered yet; LVGL lock held */
const route_t *adsb_route(const ac_t *a);                /* NULL if unknown or implausible; LVGL lock held */

/* photo.c: aircraft photo for the flight card (Planespotters.net) */
#define PHOTO_W 274
#define PHOTO_H 136
typedef enum { PHOTO_NONE, PHOTO_LOADING, PHOTO_OK, PHOTO_FAILED } photo_state_t;
void photo_request(const char *hex);                     /* LVGL lock held */
void photo_get(const char *hex, photo_state_t *state, const char **credit, const lv_img_dsc_t **img);   /* LVGL lock held */
bool photo_serve(char *buf, size_t cap);                 /* data thread: fetch one waiting photo; false if none */

/* routemap.c: the whole flight on a world map, left of the flight card. LVGL lock held */
void routemap_init(lv_obj_t *parent);
bool routemap_show(const route_t *r, const ac_t *a, lv_color_t col);   /* false: no memory for the view */
void routemap_update(const ac_t *a, lv_color_t col);    /* the aircraft moved */
void routemap_hide(void);
bool routemap_open(void);

/* ui.c */
const lv_img_dsc_t *icon_rot(ac_kind_t kind, bool outline, int step);   /* aircraft icon turned by step x 5 degrees */
#define C_OUTLINE lv_color_hex(0x0b1519)   /* aircraft outline: the icons are alpha masks, coloured when drawn */

/* ui.c: called by adsb.c, LVGL lock held */
void ui_apply_aircraft(const ac_t *list, int n, const char *source);
void ui_fetch_failed(void);
void ui_route_ready(const char *callsign);
void ui_photo_ready(const char *hex);
void ui_world_count(int n);                              /* aircraft tracked worldwide */

/* Assets */
LV_FONT_DECLARE(font_m12);
LV_FONT_DECLARE(font_m14);
LV_FONT_DECLARE(font_s16);
LV_FONT_DECLARE(font_s20);
LV_FONT_DECLARE(font_b24);
LV_FONT_DECLARE(font_clock);
LV_IMG_DECLARE(img_jet);
LV_IMG_DECLARE(img_jet_ol);
LV_IMG_DECLARE(img_light);
LV_IMG_DECLARE(img_light_ol);
LV_IMG_DECLARE(img_heli);
LV_IMG_DECLARE(img_heli_ol);
