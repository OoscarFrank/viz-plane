/* Aircraft photos for the flight card, from the Planespotters.net photo API (credit the photographer).
 * The data thread downloads and decodes them; the last few are kept, decoded, for the card to show
 * at once when an aircraft is opened again. The photos are progressive JPEGs, which LVGL's decoder
 * (tjpgd) cannot read: stb_image (public domain / MIT) decodes them. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cJSON.h"
#include "plat.h"
#include "app_internal.h"

#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
static void *big_realloc(void *p, size_t old, size_t n)   /* required by stb_image, unused for JPEG */
{
    void *q = plat_big_alloc(n);
    if (q && p) memcpy(q, p, old < n ? old : n);
    plat_big_free(p);
    return q;
}
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_JPEG
#define STBI_NO_STDIO
#define STBI_NO_LINEAR
#define STBI_NO_HDR
#define STBI_NO_FAILURE_STRINGS
#define STBI_MALLOC(n) plat_big_alloc(n)
#define STBI_FREE(p) plat_big_free(p)
#define STBI_REALLOC_SIZED(p, old, n) big_realloc(p, old, n)
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wunused-but-set-variable"
#include "stb_image.h"
#pragma GCC diagnostic pop

#define PHOTO_CACHE 6
#define MAX_SIDE 1024               /* larger images are refused */

typedef struct {
    char hex[7];
    photo_state_t state;
    char credit[48];
    lv_img_dsc_t img;
    uint32_t used;                  /* last time shown, for eviction */
} photo_t;

static photo_t cache[PHOTO_CACHE];  /* guarded by the LVGL lock */
static char wanted[7];              /* aircraft whose photo the card waits for */

static photo_t *find(const char *hex)
{
    for (int i = 0; i < PHOTO_CACHE; i++)
        if (cache[i].hex[0] && !strcmp(cache[i].hex, hex)) return &cache[i];
    return NULL;
}

void photo_get(const char *hex, photo_state_t *state, const char **credit, const lv_img_dsc_t **img)
{
    photo_t *p = find(hex);
    *state = p ? p->state : (strcmp(wanted, hex) ? PHOTO_NONE : PHOTO_LOADING);
    *credit = p ? p->credit : "";
    *img = p && p->state == PHOTO_OK ? &p->img : NULL;
    if (p) p->used = plat_ms();
}

void photo_request(const char *hex)
{
    if (!hex[0] || find(hex)) return;
    snprintf(wanted, sizeof wanted, "%s", hex);
}

/* ---------- decoding: crop the middle to the card's aspect, scale to PHOTO_W x PHOTO_H (bilinear) ---------- */
static lv_color_t *decode(const uint8_t *jpg, size_t len)
{
    int w, h, comp;
    uint8_t *rgb = stbi_load_from_memory(jpg, (int)len, &w, &h, &comp, 3);
    if (!rgb) return NULL;
    lv_color_t *out = w >= 2 && h >= 2 && w <= MAX_SIDE && h <= MAX_SIDE ? plat_big_alloc(PHOTO_W * PHOTO_H * sizeof(lv_color_t)) : NULL;
    if (out) {
        float sw = w, sh = w * (float)PHOTO_H / PHOTO_W;          /* source window, full width */
        if (sh > h) { sh = h; sw = sh * PHOTO_W / PHOTO_H; }
        float x0 = (w - sw) / 2, y0 = (h - sh) / 2, k = sw / PHOTO_W;
        for (int y = 0; y < PHOTO_H; y++)
            for (int x = 0; x < PHOTO_W; x++) {
                float fx = x0 + (x + 0.5f) * k - 0.5f, fy = y0 + (y + 0.5f) * k - 0.5f;
                int ix = LV_CLAMP(0, (int)fx, w - 2), iy = LV_CLAMP(0, (int)fy, h - 2);
                float tx = LV_CLAMP(0.0f, fx - ix, 1.0f), ty = LV_CLAMP(0.0f, fy - iy, 1.0f);
                const uint8_t *a = &rgb[(iy * w + ix) * 3], *c = a + w * 3;
                uint8_t v[3];
                for (int ch = 0; ch < 3; ch++) {
                    float top = a[ch] + (a[ch + 3] - a[ch]) * tx, bot = c[ch] + (c[ch + 3] - c[ch]) * tx;
                    v[ch] = (uint8_t)(top + (bot - top) * ty + 0.5f);
                }
                out[y * PHOTO_W + x] = lv_color_make(v[0], v[1], v[2]);
            }
    }
    stbi_image_free(rgb);
    return out;
}

/* ---------- data thread ---------- */
static const char *str(cJSON *o, const char *k)
{
    cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);
    return cJSON_IsString(v) ? v->valuestring : NULL;
}

static void store(const char *hex, photo_state_t st, const char *credit, lv_color_t *px)
{
    plat_lock(-1);
    int pick = 0;                                 /* least recently shown */
    for (int i = 0; i < PHOTO_CACHE; i++) {
        if (!cache[i].hex[0]) { pick = i; break; }
        if (cache[i].used < cache[pick].used) pick = i;
    }
    photo_t *p = &cache[pick];
    if (p->img.data) {
        lv_img_cache_invalidate_src(&p->img);
        plat_big_free((void *)p->img.data);
    }
    memset(p, 0, sizeof *p);
    snprintf(p->hex, sizeof p->hex, "%s", hex);
    snprintf(p->credit, sizeof p->credit, "%s", credit);
    p->state = st;
    p->used = plat_ms();
    if (px) {
        p->img.header.cf = LV_IMG_CF_TRUE_COLOR;
        p->img.header.w = PHOTO_W;
        p->img.header.h = PHOTO_H;
        p->img.data_size = PHOTO_W * PHOTO_H * sizeof(lv_color_t);
        p->img.data = (const uint8_t *)px;
    }
    if (!strcmp(wanted, hex)) wanted[0] = 0;
    ui_photo_ready(hex);
    plat_unlock();
}

bool photo_serve(char *buf, size_t cap)
{
    char hex[7];
    plat_lock(-1);
    snprintf(hex, sizeof hex, "%s", wanted);
    plat_unlock();
    if (!hex[0]) return false;

    char url[160], src[160] = "", credit[48] = "";
    size_t len;
    int retry;
    snprintf(url, sizeof url, "https://api.planespotters.net/pub/photos/hex/%s", hex);
    int st = plat_http_get(url, buf, cap - 1, &len, &retry);
    if (st != 200) {
        printf("[radar] photo %s: HTTP %d\n", hex, st);
        store(hex, PHOTO_FAILED, "", NULL);
        return true;
    }
    buf[len] = 0;
    cJSON *root = cJSON_Parse(buf);
    cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "photos"), 0);
    const char *s = str(cJSON_GetObjectItemCaseSensitive(first, "thumbnail_large"), "src");
    if (s) snprintf(src, sizeof src, "%s", s);
    if ((s = str(first, "photographer"))) snprintf(credit, sizeof credit, "%s", s);
    cJSON_Delete(root);
    if (!src[0]) {
        store(hex, PHOTO_NONE, "", NULL);
        return true;
    }
    uint32_t t0 = plat_ms();
    st = plat_http_get(src, buf, cap, &len, &retry);
    lv_color_t *px = st == 200 ? decode((const uint8_t *)buf, len) : NULL;
    printf("[radar] photo %s: HTTP %d, %u bytes, %s in %u ms\n", hex, st, (unsigned)len, px ? "decoded" : "not decoded",
           (unsigned)(plat_ms() - t0));
    store(hex, px ? PHOTO_OK : PHOTO_FAILED, credit, px);
    return true;
}
