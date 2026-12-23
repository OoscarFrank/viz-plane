/* Route view of the flight card: the map zooms out to the whole flight, departure to arrival.
 * The countries (assets/world.c) are filled and outlined into a canvas, framed on the great-circle
 * route and the aircraft; country names, large cities, the two airports, the route (flown part solid,
 * the rest dashed) and the aircraft are LVGL objects on top. It covers the map left of the card. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "plat.h"
#include "app_internal.h"
#include "assets/world.h"

#define VW (SCR_W - PANEL_W)        /* visible map, left of the card */
#define VH MAP_H
#define ARC_N 48                    /* great-circle samples per part */
#define MAX_LABELS 48
#define C_SEA lv_color_hex(0x0e2029)
#define C_LAND lv_color_hex(0x152930)
#define C_BORDER lv_color_hex(0x35535e)
#define C_NAME lv_color_hex(0x5f7c87)
#define C_CITY lv_color_hex(0x93aab2)
#define C_AIRPORT lv_color_hex(0xe6eff1)
#define C_ROUTE_LEFT lv_color_hex(0x93aab2)

static lv_obj_t *view, *canvas, *flown, *left, *plane_ol, *plane_ic;
static lv_color_t *px;
static lv_point_t flown_pts[ARC_N], left_pts[ARC_N];
static int flown_n, left_n, shown_n;      /* shown_n: points drawn so far by the opening animation */
static lv_timer_t *anim;
static uint32_t anim_t0;
static float lon_c, lat_c, kx, ky;          /* projection: x = (lon - lon_c) * kx, y = (lat_c - lat) * ky */
static route_t route;

/* ---------- projection and great circles ---------- */
static float wrap(float lon, float ref)        /* the copy of lon nearest to ref */
{
    while (lon - ref > 180) lon -= 360;
    while (lon - ref < -180) lon += 360;
    return lon;
}

static void project(float lat, float lon, float *x, float *y)
{
    *x = VW / 2.0f + (wrap(lon, lon_c) - lon_c) * kx;
    *y = VH / 2.0f + (lat_c - lat) * ky;
}

static void gc_points(float lat1, float lon1, float lat2, float lon2, float *lat, float *lon, int n)
{
    float p1 = lat1 * 0.0174533f, l1 = lon1 * 0.0174533f, p2 = lat2 * 0.0174533f, l2 = lon2 * 0.0174533f;
    float a[3] = {cosf(p1) * cosf(l1), cosf(p1) * sinf(l1), sinf(p1)}, b[3] = {cosf(p2) * cosf(l2), cosf(p2) * sinf(l2), sinf(p2)};
    float d = acosf(fminf(1, fmaxf(-1, a[0] * b[0] + a[1] * b[1] + a[2] * b[2])));
    for (int i = 0; i < n; i++) {
        float t = n > 1 ? (float)i / (n - 1) : 0, wa = d > 1e-6f ? sinf((1 - t) * d) / sinf(d) : 1 - t, wb = d > 1e-6f ? sinf(t * d) / sinf(d) : t;
        float v[3] = {wa * a[0] + wb * b[0], wa * a[1] + wb * b[1], wa * a[2] + wb * b[2]};
        lat[i] = atan2f(v[2], sqrtf(v[0] * v[0] + v[1] * v[1])) / 0.0174533f;
        lon[i] = atan2f(v[1], v[0]) / 0.0174533f;
        if (i) lon[i] = wrap(lon[i], lon[i - 1]);   /* continuous across the antimeridian */
    }
}

/* ---------- drawing into the canvas ---------- */
static inline void blend(int x, int y, lv_color_t c, int a)
{
    if (x < 0 || y < 0 || x >= VW || y >= VH || a <= 0) return;
    lv_color_t *p = &px[y * VW + x];
    *p = a >= 255 ? c : lv_color_mix(c, *p, (lv_opa_t)a);
}

static void line_aa(float x0, float y0, float x1, float y1, lv_color_t c)   /* Xiaolin Wu */
{
    bool steep = fabsf(y1 - y0) > fabsf(x1 - x0);
    if (steep) { float t = x0; x0 = y0; y0 = t; t = x1; x1 = y1; y1 = t; }
    if (x0 > x1) { float t = x0; x0 = x1; x1 = t; t = y0; y0 = y1; y1 = t; }
    float g = x1 - x0 > 1e-6f ? (y1 - y0) / (x1 - x0) : 0, y = y0 + g * (roundf(x0) - x0);
    for (int x = (int)roundf(x0); x <= (int)roundf(x1); x++, y += g) {
        int yi = (int)floorf(y);
        int a = (int)((y - yi) * 255);
        if (steep) { blend(yi, x, c, 255 - a); blend(yi + 1, x, c, a); }
        else { blend(x, yi, c, 255 - a); blend(x, yi + 1, c, a); }
    }
}

/* One country (all its rings, even-odd: holes stay sea), shifted by `shift` degrees of longitude:
 * its outline is projected and thinned to one point per pixel, filled with an edge table (each row
 * only visits the edges crossing it), then outlined. Work buffers: see routemap_show. */
#define MAXV 5600                   /* > the largest country in assets/world.c (Canada, 5455 points) */
typedef struct { float x, dxdy; int16_t last, next; } edge_t;
static float *vx, *vy, *xs;        /* in PSRAM: internal RAM is short */
static edge_t *edges;
static int16_t *active;
static int16_t head[VH];

static void draw_country(const world_country_t *c, float shift)
{
    int nv = 0, ne = 0, ring_start[64], nring = 0;
    for (int r = c->ring0; r < c->ring0 + c->nring && nring < 63; r++) {
        int first = nv;
        for (uint32_t i = world_rings[r]; i < world_rings[r + 1] && nv < MAXV; i++) {
            float x = VW / 2.0f + (world_pts[2 * i] / 100.0f + shift - lon_c) * kx, y = VH / 2.0f + (lat_c - world_pts[2 * i + 1] / 100.0f) * ky;
            if (nv > first && fabsf(x - vx[nv - 1]) + fabsf(y - vy[nv - 1]) < 0.8f) continue;
            vx[nv] = x; vy[nv] = y; nv++;
        }
        if (nv - first < 3) nv = first;                 /* a ring smaller than a pixel */
        else ring_start[nring++] = first;
    }
    ring_start[nring] = nv;

    /* edges, bucketed by the first row they cross (row centres at y + 0.5) */
    int r0 = VH, r1 = -1;
    for (int y = 0; y < VH; y++) head[y] = -1;
    for (int r = 0; r < nring; r++)
        for (int i = ring_start[r]; i < ring_start[r + 1]; i++) {
            int j = i + 1 < ring_start[r + 1] ? i + 1 : ring_start[r];
            float xa = vx[i], ya = vy[i], xb = vx[j], yb = vy[j];
            if (ya == yb) continue;
            if (ya > yb) { float t = xa; xa = xb; xb = t; t = ya; ya = yb; yb = t; }
            int first = LV_MAX((int)ceilf(ya - 0.5f), 0), last = LV_MIN((int)ceilf(yb - 0.5f) - 1, VH - 1);
            if (first > last) continue;
            edge_t *e = &edges[ne];
            e->dxdy = (xb - xa) / (yb - ya);
            e->x = xa + (first + 0.5f - ya) * e->dxdy;
            e->last = (int16_t)last;
            e->next = head[first];
            head[first] = (int16_t)ne++;
            r0 = LV_MIN(r0, first);
            r1 = LV_MAX(r1, last);
        }

    int na = 0;
    for (int y = r0; y <= r1; y++) {
        for (int e = head[y]; e >= 0; e = edges[e].next) active[na++] = (int16_t)e;
        int n = 0, keep = 0;
        for (int k = 0; k < na; k++) {
            edge_t *e = &edges[active[k]];
            xs[n++] = e->x;
            e->x += e->dxdy;
            if (e->last > y) active[keep++] = active[k];
        }
        na = keep;
        for (int i = 1; i < n; i++)                     /* insertion sort: few crossings per row */
            for (int k = i; k > 0 && xs[k - 1] > xs[k]; k--) { float t = xs[k]; xs[k] = xs[k - 1]; xs[k - 1] = t; }
        lv_color_t *row = &px[y * VW];
        for (int i = 0; i + 1 < n; i += 2) {
            int xa = LV_MAX((int)ceilf(xs[i] - 0.5f), 0), xb = LV_MIN((int)ceilf(xs[i + 1] - 0.5f) - 1, VW - 1);
            for (int x = xa; x <= xb; x++) row[x] = C_LAND;
        }
    }
    for (int r = 0; r < nring; r++)
        for (int i = ring_start[r]; i < ring_start[r + 1]; i++) {
            int j = i + 1 < ring_start[r + 1] ? i + 1 : ring_start[r];
            if ((vx[i] < -2 && vx[j] < -2) || (vx[i] > VW + 2 && vx[j] > VW + 2) || (vy[i] < -2 && vy[j] < -2) || (vy[i] > VH + 2 && vy[j] > VH + 2)) continue;
            line_aa(vx[i], vy[i], vx[j], vy[j], C_BORDER);
        }
}

/* the copies (-360, 0, +360) of a country that fall in the view */
static int shifts(const world_country_t *c, float *out)
{
    int n = 0;
    for (int k = -1; k <= 1; k++) {
        float s = k * 360.0f;
        float xa = VW / 2.0f + (c->x0 / 100.0f + s - lon_c) * kx, xb = VW / 2.0f + (c->x1 / 100.0f + s - lon_c) * kx;
        float ya = VH / 2.0f + (lat_c - c->y1 / 100.0f) * ky, yb = VH / 2.0f + (lat_c - c->y0 / 100.0f) * ky;
        if (xb >= 0 && xa < VW && yb >= 0 && ya < VH) out[n++] = s;
    }
    return n;
}

/* ---------- labels, placed without overlap (airports first, then cities, then countries) ---------- */
typedef struct { int x0, y0, x1, y1; } box_t;
static box_t taken[MAX_LABELS + ARC_N + 8];
static int ntaken;

static bool take(int x0, int y0, int x1, int y1)
{
    if (x0 < 2 || y0 < 2 || x1 > VW - 2 || y1 > VH - 2) return false;
    for (int i = 0; i < ntaken; i++)
        if (x0 < taken[i].x1 && x1 > taken[i].x0 && y0 < taken[i].y1 && y1 > taken[i].y0) return false;
    if (ntaken < (int)(sizeof taken / sizeof taken[0])) taken[ntaken++] = (box_t){x0, y0, x1, y1};
    return true;
}

static lv_obj_t *text(const lv_font_t *f, lv_color_t c, const char *t)
{
    lv_obj_t *l = lv_label_create(view);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, c, 0);
    lv_label_set_text(l, t);
    lv_obj_clear_flag(l, LV_OBJ_FLAG_CLICKABLE);
    return l;
}

static lv_obj_t *dot(int x, int y, int d, lv_color_t c)
{
    lv_obj_t *o = lv_obj_create(view);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, d, d);
    lv_obj_set_pos(o, x - d / 2, y - d / 2);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_clear_flag(o, LV_OBJ_FLAG_CLICKABLE);
    return o;
}

static void upper(char *out, size_t cap, const char *in)   /* ASCII and Latin-1 letters (é -> É) */
{
    size_t o = 0;
    for (const unsigned char *s = (const unsigned char *)in; *s && o + 3 < cap; s++) {
        if (*s == 0xC3 && s[1] >= 0xA0 && s[1] <= 0xBE && s[1] != 0xB7) { out[o++] = (char)0xC3; out[o++] = (char)(s[1] - 0x20); s++; }
        else out[o++] = (char)(*s >= 'a' && *s <= 'z' ? *s - 32 : *s);
    }
    out[o] = 0;
}

static void airport(const char *code, const char *city, float lat, float lon)
{
    float x, y;
    project(lat, lon, &x, &y);
    dot((int)x, (int)y, 10, C_AIRPORT);
    lv_obj_t *c = text(&font_s16, C_AIRPORT, code[0] && code[0] != '?' ? code : "");
    lv_obj_t *n = text(&font_m12, C_CITY, city);
    lv_obj_update_layout(c);
    lv_obj_update_layout(n);
    int w = LV_MAX(lv_obj_get_width(c), lv_obj_get_width(n)), h = 34;
    /* the first free spot around the dot (right, left, above, below, the corners), close first, then
     * further out (the aircraft often sits on the airport); if none, the first one, kept clear of cities */
    const int X = (int)x, Y = (int)y;
    int lx = X + 10, ly = Y - h / 2;
    bool found = false;
    for (int d = 10; d <= 42 && !found; d += 16) {
        const int cand[8][2] = {{X + d, Y - h / 2}, {X - d - w, Y - h / 2}, {X - w / 2, Y - d - 2 - h}, {X - w / 2, Y + d + 2},
                                {X + d, Y - d + 4 - h}, {X - d - w, Y - d + 4 - h}, {X + d, Y + d - 4}, {X - d - w, Y + d - 4}};
        for (int i = 0; i < 8 && !found; i++)
            if (take(cand[i][0] - 4, cand[i][1] - 2, cand[i][0] + w + 4, cand[i][1] + h + 2)) { lx = cand[i][0]; ly = cand[i][1]; found = true; }
    }
    lx = LV_CLAMP(4, lx, VW - w - 4);
    ly = LV_CLAMP(4, ly, VH - h - 4);
    if (!found && ntaken < (int)(sizeof taken / sizeof taken[0])) taken[ntaken++] = (box_t){lx - 4, ly - 2, lx + w + 4, ly + h + 2};
    lv_obj_set_pos(c, lx, ly);
    lv_obj_set_pos(n, lx, ly + 18);
}

static void place_labels(float plane_x, float plane_y)
{
    ntaken = 0;
    float ax, ay, bx, by;                               /* the dots and the aircraft stay clear */
    project(route.from_lat, route.from_lon, &ax, &ay);
    project(route.to_lat, route.to_lon, &bx, &by);
    taken[ntaken++] = (box_t){(int)ax - 8, (int)ay - 8, (int)ax + 8, (int)ay + 8};
    taken[ntaken++] = (box_t){(int)bx - 8, (int)by - 8, (int)bx + 8, (int)by + 8};
    taken[ntaken++] = (box_t){(int)plane_x - 18, (int)plane_y - 18, (int)plane_x + 18, (int)plane_y + 18};
    airport(route.from, route.from_city, route.from_lat, route.from_lon);
    airport(route.to, route.to_city, route.to_lat, route.to_lon);
    float la[ARC_N], lo[ARC_N];                         /* city and country names keep off the route */
    gc_points(route.from_lat, route.from_lon, route.to_lat, route.to_lon, la, lo, ARC_N);
    for (int i = 0; i < ARC_N && ntaken < (int)(sizeof taken / sizeof taken[0]); i++) {
        float x, y;
        project(la[i], lo[i], &x, &y);
        taken[ntaken++] = (box_t){(int)x - 5, (int)y - 5, (int)x + 5, (int)y + 5};
    }
    int ncity = 0;
    for (int i = 0; i < world_cities_n && ncity < 12; i++) {
        const world_city_t *c = &world_cities[i];
        float x, y;
        project(c->y / 100.0f, c->x / 100.0f, &x, &y);
        if (x < 8 || y < 8 || x > VW - 8 || y > VH - 8) continue;
        lv_point_t sz;
        lv_txt_get_size(&sz, c->name, &font_m12, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
        int lx = (int)x + 6, ly = (int)y - sz.y / 2;
        if (!take((int)x - 4, ly, lx + sz.x + 2, ly + sz.y)) continue;
        dot((int)x, (int)y, 4, C_CITY);
        lv_obj_set_pos(text(&font_m12, C_CITY, c->name), lx, ly);
        ncity++;
    }
    for (int i = 0; i < world_countries_n; i++) {
        const world_country_t *c = &world_countries[i];
        float sh[3];
        int n = shifts(c, sh);
        for (int k = 0; k < n; k++) {
            float w = (c->x1 - c->x0) / 100.0f * kx;           /* only countries wide enough on screen */
            if (w < 70) continue;
            float x = VW / 2.0f + (c->lx / 100.0f + sh[k] - lon_c) * kx, y = VH / 2.0f + (lat_c - c->ly / 100.0f) * ky;
            char up[64];
            upper(up, sizeof up, c->name);
            lv_point_t sz;
            lv_txt_get_size(&sz, up, &font_m12, 2, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
            static const int8_t DX[] = {0, 0, 0, -40, 40, 0, -60, 60, 0, -60, 60}, DY[] = {0, 22, -22, 0, 0, 44, 22, -22, -44, -22, 22};
            int lx = 0, ly = 0, t = 0;                  /* around the label point */
            for (; t < 11; t++) {
                lx = (int)x - sz.x / 2 + DX[t];
                ly = (int)y - sz.y / 2 + DY[t];
                if (take(lx - 4, ly - 2, lx + sz.x + 4, ly + sz.y + 2)) break;
            }
            if (t == 11) continue;
            lv_obj_t *l = text(&font_m12, C_NAME, up);
            lv_obj_set_style_text_letter_space(l, 2, 0);
            lv_obj_set_pos(l, lx, ly);
        }
    }
}

/* ---------- the route and the aircraft ---------- */
static void arc(float lat1, float lon1, float lat2, float lon2, lv_point_t *pts, int *n)
{
    float la[ARC_N], lo[ARC_N];
    gc_points(lat1, lon1, lat2, lon2, la, lo, ARC_N);
    for (int i = 0; i < ARC_N; i++) {
        float x, y;
        project(la[i], lo[i], &x, &y);
        pts[i].x = (lv_coord_t)lroundf(x);
        pts[i].y = (lv_coord_t)lroundf(y);
    }
    *n = ARC_N;
}

static lv_point_t plane_at;

/* only what changed: each change redraws the object's area */
static void place_plane(const ac_t *a, lv_color_t col)
{
    float x, y;
    project(a->lat, a->lon, &x, &y);
    int step = (int)lroundf(a->trk / 5) % 72;
    const lv_img_dsc_t *ol = icon_rot(a->kind, true, step), *ic = icon_rot(a->kind, false, step);
    if (lv_img_get_src(plane_ol) != ol) lv_img_set_src(plane_ol, ol);
    if (lv_img_get_src(plane_ic) != ic) lv_img_set_src(plane_ic, ic);
    if (lv_obj_get_style_img_recolor(plane_ic, 0).full != col.full) lv_obj_set_style_img_recolor(plane_ic, col, 0);
    plane_at.x = (lv_coord_t)x;
    plane_at.y = (lv_coord_t)y;
    lv_obj_set_pos(plane_ol, plane_at.x - ic->header.w / 2, plane_at.y - ic->header.h / 2);
    lv_obj_set_pos(plane_ic, plane_at.x - ic->header.w / 2, plane_at.y - ic->header.h / 2);
}

static void split(const ac_t *a)
{
    arc(route.from_lat, route.from_lon, a->lat, a->lon, flown_pts, &flown_n);
    arc(a->lat, a->lon, route.to_lat, route.to_lon, left_pts, &left_n);
}

/* opening: the route draws itself from the departure to the arrival */
static void anim_cb(lv_timer_t *t)
{
    (void)t;
    int n = (int)((plat_ms() - anim_t0) * (2 * ARC_N) / 700);
    if (n >= 2 * ARC_N) { n = 2 * ARC_N; lv_timer_del(anim); anim = NULL; }
    shown_n = n;
    lv_line_set_points(flown, flown_pts, LV_MIN(n, flown_n));
    lv_line_set_points(left, left_pts, n > ARC_N ? LV_MIN(n - ARC_N, left_n) : 0);
}

static void view_tap(lv_event_t *e) { (void)e; routemap_hide(); }

void routemap_init(lv_obj_t *parent)
{
    view = lv_obj_create(parent);
    lv_obj_remove_style_all(view);
    lv_obj_set_pos(view, 0, TOP_H);
    lv_obj_set_size(view, VW, VH);
    lv_obj_set_style_bg_color(view, C_SEA, 0);
    lv_obj_set_style_bg_opa(view, LV_OPA_COVER, 0);
    lv_obj_clear_flag(view, LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_add_event_cb(view, view_tap, LV_EVENT_CLICKED, NULL);   /* a tap goes back to the local map */
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
}

bool routemap_open(void) { return view && !lv_obj_has_flag(view, LV_OBJ_FLAG_HIDDEN); }

static void free_buffers(void)
{
    plat_big_free(px); plat_big_free(vx); plat_big_free(vy); plat_big_free(edges); plat_big_free(xs); plat_big_free(active);
    px = NULL; vx = vy = xs = NULL; edges = NULL; active = NULL;
}

void routemap_hide(void)
{
    if (!routemap_open()) return;
    if (anim) { lv_timer_del(anim); anim = NULL; }
    lv_obj_add_flag(view, LV_OBJ_FLAG_HIDDEN);
    lv_obj_clean(view);
    free_buffers();
}

bool routemap_show(const route_t *r, const ac_t *a, lv_color_t col)
{
    routemap_hide();
    /* the buffers live while the view is open (the photo decoder needs the memory otherwise) */
    px = plat_big_alloc(VW * VH * sizeof(lv_color_t));
    vx = plat_big_alloc(MAXV * sizeof(float));
    vy = plat_big_alloc(MAXV * sizeof(float));
    edges = plat_big_alloc(MAXV * sizeof(edge_t));
    xs = plat_big_alloc(MAXV * sizeof(float));
    active = plat_big_alloc(MAXV * sizeof(int16_t));
    if (!px || !vx || !vy || !edges || !xs || !active) {
        printf("[radar] route view: no memory\n");
        free_buffers();
        return false;
    }
    route = *r;
    uint32_t t0 = plat_ms();

    /* frame: the whole great circle and the aircraft, with room for the labels */
    float la[ARC_N], lo[ARC_N];
    gc_points(r->from_lat, r->from_lon, r->to_lat, r->to_lon, la, lo, ARC_N);
    float lat0 = a->lat, lat1 = a->lat, lon0 = wrap(a->lon, lo[0]), lon1 = lon0;
    for (int i = 0; i < ARC_N; i++) {
        lat0 = fminf(lat0, la[i]); lat1 = fmaxf(lat1, la[i]);
        lon0 = fminf(lon0, lo[i]); lon1 = fmaxf(lon1, lo[i]);
    }
    lat_c = (lat0 + lat1) / 2;
    lon_c = (lon0 + lon1) / 2;
    float cl = cosf(fminf(fabsf(lat_c), 70) * 0.0174533f);
    float span_lon = fmaxf(lon1 - lon0, 1), span_lat = fmaxf(lat1 - lat0, 1);
    float k = fminf((VW - 170) / (span_lon * cl), (VH - 120) / span_lat);
    k = fminf(k, 90);                                   /* at least ~3.5 degrees of latitude in view */
    kx = k * cl;
    ky = k;

    for (int i = 0; i < VW * VH; i++) px[i] = C_SEA;
    for (int i = 0; i < world_countries_n; i++) {
        float sh[3];
        int n = shifts(&world_countries[i], sh);
        for (int s = 0; s < n; s++) draw_country(&world_countries[i], sh[s]);
    }
    plat_big_free(vx); plat_big_free(vy); plat_big_free(edges); plat_big_free(xs); plat_big_free(active);   /* only the image stays */
    vx = vy = xs = NULL; edges = NULL; active = NULL;
    canvas = lv_canvas_create(view);
    lv_canvas_set_buffer(canvas, px, VW, VH, LV_IMG_CF_TRUE_COLOR);
    lv_obj_clear_flag(canvas, LV_OBJ_FLAG_CLICKABLE);

    split(a);
    left = lv_line_create(view);
    lv_obj_set_style_line_width(left, 2, 0);
    lv_obj_set_style_line_color(left, C_ROUTE_LEFT, 0);
    lv_obj_set_style_line_opa(left, LV_OPA_70, 0);
    lv_obj_set_style_line_dash_width(left, 6, 0);
    lv_obj_set_style_line_dash_gap(left, 5, 0);
    flown = lv_line_create(view);
    lv_obj_set_style_line_width(flown, 3, 0);
    lv_obj_set_style_line_color(flown, col, 0);
    lv_obj_set_style_line_rounded(flown, true, 0);
    lv_obj_clear_flag(left, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(flown, LV_OBJ_FLAG_CLICKABLE);
    float plx, ply;
    project(a->lat, a->lon, &plx, &ply);
    place_labels(plx, ply);
    plane_ol = lv_img_create(view);
    plane_ic = lv_img_create(view);
    lv_obj_set_style_img_recolor_opa(plane_ic, LV_OPA_COVER, 0);
    lv_obj_set_style_img_recolor(plane_ol, C_OUTLINE, 0);
    lv_obj_set_style_img_recolor_opa(plane_ol, LV_OPA_COVER, 0);
    lv_obj_clear_flag(plane_ol, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_clear_flag(plane_ic, LV_OBJ_FLAG_CLICKABLE);
    place_plane(a, col);
    printf("[radar] route view %s-%s: drawn in %u ms\n", r->from, r->to, (unsigned)(plat_ms() - t0));

    lv_obj_clear_flag(view, LV_OBJ_FLAG_HIDDEN);
    shown_n = 0;
    lv_line_set_points(flown, flown_pts, 0);
    lv_line_set_points(left, left_pts, 0);
    anim_t0 = plat_ms();
    anim = lv_timer_create(anim_cb, 10, NULL);
    return true;
}

/* every second while open: the aircraft moves along */
void routemap_update(const ac_t *a, lv_color_t col)
{
    if (!routemap_open()) return;
    lv_point_t was = plane_at;
    place_plane(a, col);
    if (lv_obj_get_style_line_color(flown, 0).full != col.full) lv_obj_set_style_line_color(flown, col, 0);
    if (plane_at.x == was.x && plane_at.y == was.y) return;   /* the lines span the route: redraw them only on a move */
    split(a);
    if (anim) return;
    lv_line_set_points(flown, flown_pts, flown_n);
    lv_line_set_points(left, left_pts, left_n);
}
