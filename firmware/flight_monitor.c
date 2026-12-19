/*
 * Overhead flight monitor for the CrowPanel 2.13 Muse gadget.
 * Polls OpenSky (anonymous, 1 credit/call for this small box; 240 s poll =
 * 360/day, under the 400/day anonymous quota), enriches the nearest
 * aircraft via adsbdb, and draws a landscape 250x122 flight card through
 * the SDK display API (led_status_draw_rect/done), rotated into the
 * panel's portrait 128x250 canvas. Wi-Fi comes from gadget provisioning;
 * no credentials here. UNTESTED on hardware.
 */
#include "flight_monitor.h"
#include "led_status.h"
#include "pixel_font.h"
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include "cJSON.h"
#include "esp_crt_bundle.h"
#include "esp_heap_caps.h"
#include "esp_netif_sntp.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs.h"
#include "driver/gpio.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"

static const char *TAG = "flight";
#define HOME_LAT_DEFAULT 0.0
#define HOME_LON_DEFAULT 0.0
static double s_home_lat = HOME_LAT_DEFAULT, s_home_lon = HOME_LON_DEFAULT;
#define HOME_LAT s_home_lat
#define HOME_LON s_home_lon

/* Card clock follows the configured home coordinates (approximate US
 * zones by standard-meridian midpoints), so the board shows local time
 * wherever home is set -- not just Pacific. Arizona (no DST) and zone
 * boundary towns may be off; outside the US bands, fall back to UTC. */
static void apply_tz_for_latlon(double lat, double lon) {
    const char *tz;
    if (lat < 24.0 && lon >= -172.5 && lon < -154.0) tz = "HST10";
    else if (lat > 54.0 && lon >= -172.5 && lon < -130.0) tz = "AKST9AKDT,M3.2.0,M11.1.0";
    else if (lon >= -82.5 && lon < -52.0)  tz = "EST5EDT,M3.2.0,M11.1.0";
    else if (lon >= -97.5 && lon < -82.5)  tz = "CST6CDT,M3.2.0,M11.1.0";
    else if (lon >= -112.5 && lon < -97.5) tz = "MST7MDT,M3.2.0,M11.1.0";
    else if (lon >= -127.5 && lon < -112.5) tz = "PST8PDT,M3.2.0,M11.1.0";
    else if (lon >= -172.5 && lon < -142.5) tz = "AKST9AKDT,M3.2.0,M11.1.0";
    else                                   tz = "UTC0";
    setenv("TZ", tz, 1);
    tzset();
    ESP_LOGI(TAG, "clock timezone %s (home lon %.2f)", tz, lon);
}
/* Home updates can arrive on the serial console or the gadget session
 * task. The session task runs on a PSRAM stack, where mapping flash (an
 * NVS write) is unsafe, so callers only queue the coordinates here; the
 * flight task applies them and writes NVS on its own internal-RAM stack. */
static portMUX_TYPE s_home_mux = portMUX_INITIALIZER_UNLOCKED;
static double s_pending_lat, s_pending_lon;
static bool s_home_pending;
static unsigned s_home_gen;
static volatile unsigned s_refresh_gen;

void flight_monitor_refresh_now(void) {
    __atomic_add_fetch(&s_refresh_gen, 1, __ATOMIC_SEQ_CST);
}

/* Serial: >home=lat,lon / draw_url ?home=lat,lon (queued; flight task
 * stores to NVS, survives reflash) */
bool flight_monitor_set_home(const char *arg) {
    double la, lo;
    if (!arg || sscanf(arg, "%lf,%lf", &la, &lo) != 2) return false;
    if (la < -90 || la > 90 || lo < -180 || lo > 180) return false;
    portENTER_CRITICAL(&s_home_mux);
    s_pending_lat = la; s_pending_lon = lo;
    s_home_pending = true;
    s_home_gen++;
    portEXIT_CRITICAL(&s_home_mux);
    flight_monitor_refresh_now();
    printf("@home queued %.4f,%.4f\n", la, lo);
    fflush(stdout);
    return true;
}

/* Flight task only: apply queued coordinates and persist them. */
static void apply_pending_home(void) {
    double la, lo;
    unsigned gen;
    portENTER_CRITICAL(&s_home_mux);
    if (!s_home_pending) { portEXIT_CRITICAL(&s_home_mux); return; }
    la = s_pending_lat; lo = s_pending_lon; gen = s_home_gen;
    portEXIT_CRITICAL(&s_home_mux);
    s_home_lat = la; s_home_lon = lo;
    apply_tz_for_latlon(la, lo);
    nvs_handle_t h;
    if (nvs_open("flight", NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_i32(h, "lat_e6", (int32_t)(la * 1e6));
        nvs_set_i32(h, "lon_e6", (int32_t)(lo * 1e6));
        nvs_commit(h); nvs_close(h);
    }
    portENTER_CRITICAL(&s_home_mux);
    if (gen == s_home_gen) s_home_pending = false;
    portEXIT_CRITICAL(&s_home_mux);
    ESP_LOGI(TAG, "home set %.4f,%.4f", la, lo);
}
static void load_home(void) {
    nvs_handle_t h;
    if (nvs_open("flight", NVS_READONLY, &h) == ESP_OK) {
        int32_t v;
        if (nvs_get_i32(h, "lat_e6", &v) == ESP_OK) s_home_lat = v / 1e6;
        if (nvs_get_i32(h, "lon_e6", &v) == ESP_OK) s_home_lon = v / 1e6;
        nvs_close(h);
    }
}
#define BOX_DEG 0.35
#define POLL_SECONDS 240
#define BOOT_BERNIE_SECONDS 30  /* show status/Bernie screen first */
/* OpenSky OAuth2 client credentials (free account: 4000 credits/day;
   anonymous is 400/day = too few for 60 s polls). Fill in on your Mac
   from opensky-network.org > Account > API clients. Leave empty for anon. */
#define OPENSKY_CLIENT_ID ""
#define OPENSKY_CLIENT_SECRET ""
static char s_opensky_token[1024];
#define LW 250 /* landscape card */
#define LH 122
#define PW 128 /* portrait canvas (122 visible) */
#define PH 250

static char *http_get(const char *url, int *out_len) {
    esp_http_client_config_t cfg = {.url = url, .timeout_ms = 15000,
        .crt_bundle_attach = esp_crt_bundle_attach,
        .user_agent = "crowpanel-flight-monitor/1.0",
        .buffer_size = 4096, .buffer_size_tx = 1024};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return NULL;
    if (strstr(url, "opensky-network.org/api") && s_opensky_token[0]) {
        char auth[1100];
        snprintf(auth, sizeof(auth), "Bearer %s", s_opensky_token);
        esp_http_client_set_header(c, "Authorization", auth);
    }
    char *buf = NULL;
    if (esp_http_client_open(c, 0) == ESP_OK) {
        int total = esp_http_client_fetch_headers(c);
        int cap = total > 0 ? total + 1 : 65536;
        buf = heap_caps_malloc(cap, MALLOC_CAP_SPIRAM);
        if (buf) {
            int got = 0, n;
            while (got < cap - 1 &&
                   (n = esp_http_client_read(c, buf + got, cap - 1 - got)) > 0)
                got += n;
            buf[got] = 0;
            if (out_len) *out_len = got;
            if (esp_http_client_get_status_code(c) != 200) {
                free(buf); buf = NULL;
            }
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
    return buf;
}

typedef struct {
    bool found;
    bool route_checked;  /* adsbdb consulted; don't re-lookup on button press */
    char callsign[16], route[16], airline[32];
    double dist_km, alt_m, vel_ms, heading, lat, lon;
} flight_t;

#define MAX_FLIGHTS 8
static flight_t s_flights[MAX_FLIGHTS];
static int s_flight_count, s_flight_idx;
static unsigned s_flight_gen;  /* bumped each poll; guards stale write-backs */
static SemaphoreHandle_t s_lock;
static SemaphoreHandle_t s_draw_lock;  /* s_card/rows are shared statics */
static double haversine_km(double la1, double lo1, double la2, double lo2) {
    const double R = 6371.0, d2r = M_PI / 180.0;
    double dla = (la2 - la1) * d2r, dlo = (lo2 - lo1) * d2r;
    double a = sin(dla / 2) * sin(dla / 2) +
               cos(la1 * d2r) * cos(la2 * d2r) * sin(dlo / 2) * sin(dlo / 2);
    if (a < 0) a = 0;
    if (a > 1) a = 1;  /* float rounding near antipodes -> asin(NaN) */
    return 2 * R * asin(sqrt(a));
}
static double bearing_deg(double la1, double lo1, double la2, double lo2) {
    const double d2r = M_PI / 180.0;
    double y = sin((lo2 - lo1) * d2r) * cos(la2 * d2r);
    double x = cos(la1 * d2r) * sin(la2 * d2r) -
               sin(la1 * d2r) * cos(la2 * d2r) * cos((lo2 - lo1) * d2r);
    double b = atan2(y, x) / d2r;
    return b < 0 ? b + 360 : b;
}

static void lookup_route(flight_t *f) {
    f->route_checked = true;
    char url[128], cs[16];
    snprintf(cs, sizeof(cs), "%s", f->callsign);  /* ICAO for adsbdb */
    for (char *p = cs; *p; p++) if (*p == ' ') *p = 0;
    snprintf(url, sizeof(url), "https://api.adsbdb.com/v0/callsign/%s", cs);
    char *body = http_get(url, NULL);
    if (!body) return;
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return;
    cJSON *fr = cJSON_GetObjectItem(cJSON_GetObjectItem(root, "response"),
                                    "flightroute");
    if (fr) {
        const char *o = cJSON_GetStringValue(cJSON_GetObjectItem(
            cJSON_GetObjectItem(fr, "origin"), "iata_code"));
        const char *d = cJSON_GetStringValue(cJSON_GetObjectItem(
            cJSON_GetObjectItem(fr, "destination"), "iata_code"));
        const char *al = cJSON_GetStringValue(cJSON_GetObjectItem(
            cJSON_GetObjectItem(fr, "airline"), "name"));
        if (o && d) {
            /* adsbdb route is static per callsign; airlines reuse numbers
               across legs/days. Only show it if the plane is plausibly on
               that route: near the origin-destination path or an endpoint. */
            cJSON *org = cJSON_GetObjectItem(fr, "origin");
            cJSON *dst = cJSON_GetObjectItem(fr, "destination");
            double ola = cJSON_GetNumberValue(cJSON_GetObjectItem(org, "latitude"));
            double olo = cJSON_GetNumberValue(cJSON_GetObjectItem(org, "longitude"));
            double dla = cJSON_GetNumberValue(cJSON_GetObjectItem(dst, "latitude"));
            double dlo = cJSON_GetNumberValue(cJSON_GetObjectItem(dst, "longitude"));
            /* Missing coords come back NaN from cJSON, not 0: no geometry
               to judge by, so fall back to showing the route. */
            bool have_coords = isfinite(ola) && isfinite(olo) &&
                               isfinite(dla) && isfinite(dlo) &&
                               !(ola == 0 && olo == 0) &&
                               !(dla == 0 && dlo == 0);
            bool plausible = true;
            if (have_coords) {
                double d_org = haversine_km(f->lat, f->lon, ola, olo);
                double d_dst = haversine_km(f->lat, f->lon, dla, dlo);
                double d_route = haversine_km(ola, olo, dla, dlo);
                plausible = d_org + d_dst < d_route + 300 ||
                            d_org < 250 || d_dst < 250;
                /* Reversed leg: same path, opposite direction (common
                   when a number flies SAN<>SJC both ways). Geometry
                   passes, but at speed the heading should point roughly
                   toward the destination. Skip near the destination,
                   where arrival turns make heading meaningless. */
                if (plausible && d_dst > 50 && f->vel_ms > 50 &&
                    isfinite(f->heading)) {
                    double to_dst = bearing_deg(f->lat, f->lon, dla, dlo);
                    double diff = fabs(f->heading - to_dst);
                    if (diff > 180) diff = 360 - diff;
                    if (diff > 90) plausible = false;
                }
            }
            if (plausible)
                snprintf(f->route, sizeof(f->route), "%s>%s", o, d);
            else
                ESP_LOGI(TAG, "route %s>%s implausible for %s, hiding", o, d, f->callsign);
        }
        if (al) snprintf(f->airline, sizeof(f->airline), "%s", al);
    }
    cJSON_Delete(root);
}

static void opensky_fetch_token(void) {
    if (!OPENSKY_CLIENT_ID[0]) return;
    char post[512];
    snprintf(post, sizeof(post),
             "grant_type=client_credentials&client_id=%s&client_secret=%s",
             OPENSKY_CLIENT_ID, OPENSKY_CLIENT_SECRET);
    esp_http_client_config_t cfg = {
        .url = "https://auth.opensky-network.org/auth/realms/opensky-network/protocol/openid-connect/token",
        .timeout_ms = 15000, .crt_bundle_attach = esp_crt_bundle_attach,
        .buffer_size = 4096, .buffer_size_tx = 1024};
    esp_http_client_handle_t c = esp_http_client_init(&cfg);
    if (!c) return;
    esp_http_client_set_method(c, HTTP_METHOD_POST);
    esp_http_client_set_header(c, "Content-Type", "application/x-www-form-urlencoded");
    if (esp_http_client_open(c, strlen(post)) == ESP_OK) {
        esp_http_client_write(c, post, strlen(post));
        esp_http_client_fetch_headers(c);
        char buf[2048]; int got = 0, n;
        while (got < (int)sizeof(buf) - 1 &&
               (n = esp_http_client_read(c, buf + got, sizeof(buf) - 1 - got)) > 0)
            got += n;
        buf[got] = 0;
        cJSON *root = cJSON_Parse(buf);
        if (root) {
            const char *tok = cJSON_GetStringValue(cJSON_GetObjectItem(root, "access_token"));
            if (tok) snprintf(s_opensky_token, sizeof(s_opensky_token), "%s", tok);
            cJSON_Delete(root);
        }
    }
    esp_http_client_close(c);
    esp_http_client_cleanup(c);
}

static int cmp_speed(const void *a, const void *b) {
    double d = ((const flight_t *)b)->vel_ms - ((const flight_t *)a)->vel_ms;
    return d < 0 ? -1 : d > 0 ? 1 : 0;
}
static void poll_opensky(void) {
    if (OPENSKY_CLIENT_ID[0] && !s_opensky_token[0]) opensky_fetch_token();
    char url[256];
    snprintf(url, sizeof(url),
             "https://opensky-network.org/api/states/all?lamin=%.4f&lomin=%.4f"
             "&lamax=%.4f&lomax=%.4f",
             HOME_LAT - BOX_DEG, HOME_LON - BOX_DEG,
             HOME_LAT + BOX_DEG, HOME_LON + BOX_DEG);
    char *body = http_get(url, NULL);
    if (!body) { ESP_LOGW(TAG, "OpenSky fetch failed"); return; }
    cJSON *root = cJSON_Parse(body);
    free(body);
    if (!root) return;
    static flight_t found[MAX_FLIGHTS * 4];  /* static: too big for task stack */
    int n = 0;
    cJSON *states = cJSON_GetObjectItem(root, "states");
    cJSON *s;
    cJSON_ArrayForEach(s, states) {
        if (cJSON_IsTrue(cJSON_GetArrayItem(s, 8))) continue;
        double lon = cJSON_GetNumberValue(cJSON_GetArrayItem(s, 5));
        double lat = cJSON_GetNumberValue(cJSON_GetArrayItem(s, 6));
        if (lat == 0 && lon == 0) continue;
        double vel = cJSON_GetNumberValue(cJSON_GetArrayItem(s, 9));
        if (vel < 15) continue;
        if (n >= (int)(sizeof(found) / sizeof(found[0]))) break;
        flight_t *f = &found[n++];
        memset(f, 0, sizeof(*f));
        const char *cs = cJSON_GetStringValue(cJSON_GetArrayItem(s, 1));
        f->lat = lat; f->lon = lon;
        f->dist_km = haversine_km(HOME_LAT, HOME_LON, lat, lon);
        f->alt_m = cJSON_GetNumberValue(cJSON_GetArrayItem(s, 7));
        f->vel_ms = vel;
        f->heading = cJSON_GetNumberValue(cJSON_GetArrayItem(s, 10));
        snprintf(f->callsign, sizeof(f->callsign), "%s", cs ? cs : "?");
        f->found = true;
    }
    cJSON_Delete(root);
    qsort(found, n, sizeof(flight_t), cmp_speed);
    if (n > MAX_FLIGHTS) n = MAX_FLIGHTS;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memcpy(s_flights, found, n * sizeof(flight_t));
    s_flight_count = n;
    s_flight_idx = 0;
    unsigned gen = ++s_flight_gen;
    flight_t first = n > 0 ? s_flights[0] : (flight_t){0};
    xSemaphoreGive(s_lock);
    if (n > 0) {
        lookup_route(&first);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (gen == s_flight_gen && s_flight_count > 0 &&
            !strcmp(s_flights[0].callsign, first.callsign))
            s_flights[0] = first;
        xSemaphoreGive(s_lock);
    }
}

/* ---- drawing: landscape card -> rotated portrait RGB565 rects ---- */
static uint8_t s_card[LW * LH / 8]; /* 1bpp, 1 = black ink */
static void px(int x, int y) {
    if (x < 0 || x >= LW || y < 0 || y >= LH) return;
    s_card[y * (LW / 8) + x / 8] |= 0x80 >> (x % 8);
}
static void text(int x, int y, const char *str, int scale) {
    for (; *str; str++, x += 6 * scale) {
        unsigned char ch = (unsigned char)*str;
        if (ch < PIXEL_FONT_FIRST || ch > PIXEL_FONT_LAST) continue;
        const uint8_t *g = pixel_font[ch - PIXEL_FONT_FIRST];
        for (int cx = 0; cx < PIXEL_FONT_WIDTH; cx++)
            for (int cy = 0; cy < PIXEL_FONT_HEIGHT; cy++)
                if (g[cx] & (1 << cy))
                    for (int dx = 0; dx < scale; dx++)
                        for (int dy = 0; dy < scale; dy++)
                            px(x + cx * scale + dx, y + cy * scale + dy);
    }
}
static void hline(int x0, int x1, int y) { for (int x = x0; x <= x1; x++) px(x, y); }

static const struct { const char *icao, *iata; } AIRLINES[] = {
    {"SWA","WN"},{"UAL","UA"},{"DAL","DL"},{"AAL","AA"},{"ASA","AS"},
    {"FFT","F9"},{"NKS","NK"},{"JBU","B6"},{"SKW","OO"},{"VOS","Y4"},
    {"AMX","AM"},{"ACA","AC"},{"WJA","WS"},{"HAL","HA"},{"QXE","QX"},
    {"ENY","MQ"},{"RPA","YX"},{"EDV","9E"},{"PDT","PT"},{"UCA","C5"},
    {"BAW","BA"},{"DLH","LH"},{"AFR","AF"},{"KLM","KL"},{"UAE","EK"},
    {"QFA","QF"},{"ANA","NH"},{"JAL","JL"},{"CPA","CX"},{"SIA","SQ"},
};
static void display_callsign(const char *cs, char *out, size_t n) {
    for (size_t i = 0; i < sizeof(AIRLINES)/sizeof(AIRLINES[0]); i++)
        if (!strncmp(cs, AIRLINES[i].icao, 3)) {
            snprintf(out, n, "%s%.12s", AIRLINES[i].iata, cs + 3);
            return;
        }
    snprintf(out, n, "%.15s", cs);
}

static void draw_card(const flight_t *f) {
    xSemaphoreTake(s_draw_lock, portMAX_DELAY);
    memset(s_card, 0, sizeof(s_card));
    char clk[8] = "--:--";
    time_t now = time(NULL);
    struct tm tmv;
    if (now > 1700000000 && localtime_r(&now, &tmv))
        strftime(clk, sizeof(clk), "%H:%M", &tmv);
    char hdr[40];
    if (s_flight_count > 1)
        snprintf(hdr, sizeof(hdr), "OVERHEAD %d/%d", s_flight_idx + 1, s_flight_count);
    else
        snprintf(hdr, sizeof(hdr), "OVERHEAD");
    text(4, 2, hdr, 2);
    text(250 - 4 - 5 * 12, 2, clk, 2);
    hline(2, 248, 19); hline(2, 248, 20);
    if (!f->found) {
        text(52, 48, "Clear skies", 3);
    } else {
        char buf[40], cs[16];
        display_callsign(f->callsign, cs, sizeof(cs));
        for (char *p = cs + strlen(cs) - 1; p >= cs && *p == ' '; p--) *p = 0;
        /* Big callsign: scale 4 if it fits (<=8 chars), else scale 3. */
        int cs_scale = strlen(cs) <= 8 ? 4 : 3;
        text(4, 24, cs, cs_scale);
        text(4, 60, f->route[0] ? f->route : "route n/a", 3);
        if (f->airline[0]) {
            snprintf(buf, sizeof(buf), "%.20s", f->airline);
            text(4, 86, buf, 2);
        }
        /* Stats bottom row, scale 2, full width. */
        hline(2, 248, 103);
        snprintf(buf, sizeof(buf), "FL%03d %dkt %.0fkm %03d",
                 (int)(f->alt_m * 3.28084) / 100, (int)(f->vel_ms * 1.94384),
                 f->dist_km, (int)f->heading);
        text(4, 107, buf, 2);
    }
    /* Rotate 90 deg CW into portrait: portrait (x,y) = landscape (y, LH-1-x)
       for x in [0,LH), y in [0,LW); remaining portrait columns stay white.
       Send in <=20-row rects (API cap is 23 rows). RGB565 BE: black=0x0000,
       white=0xFFFF (byte order irrelevant for both). */
    static uint16_t rows[PW * 20];
    for (int y0 = 0; y0 < PH; y0 += 20) {
        int h = PH - y0 < 20 ? PH - y0 : 20;
        for (int y = 0; y < h; y++)
            for (int x = 0; x < PW; x++) {
                bool ink = false;
                if (x < LH && y0 + y < LW) {
                    int lx = LW - 1 - (y0 + y), ly = LH - 1 - x;  /* orientation fix v2 Dec 15 */
                    ink = s_card[ly * (LW / 8) + lx / 8] & (0x80 >> (lx % 8));
                }
                rows[y * PW + x] = ink ? 0x0000 : 0xFFFF;
            }
        if (!led_status_draw_rect(0, y0, PW, h, rows)) {
            ESP_LOGW(TAG, "draw_rect failed at y=%d", y0);
            xSemaphoreGive(s_draw_lock);
            return;
        }
    }
    if (!led_status_draw_done()) ESP_LOGW(TAG, "draw_done failed");
    xSemaphoreGive(s_draw_lock);
}

static bool wifi_up(void) {
    esp_netif_t *n = esp_netif_get_handle_from_ifkey("WIFI_STA_DEF");
    esp_netif_ip_info_t ip;
    return n && esp_netif_get_ip_info(n, &ip) == ESP_OK && ip.ip.addr != 0;
}

static void flight_task(void *arg) {
    load_home();
    apply_tz_for_latlon(s_home_lat, s_home_lon);
    /* Let the Bernie status screen show at boot before first flight card. */
    vTaskDelay(pdMS_TO_TICKS(BOOT_BERNIE_SECONDS * 1000));
    for (;;) {
        /* Generation counter, not a flag: a refresh requested mid-poll
         * must not be cleared by the wait below. */
        unsigned gen_at_poll = __atomic_load_n(&s_refresh_gen, __ATOMIC_SEQ_CST);
        apply_pending_home();
        if (wifi_up()) {
            static bool sntp_started;
            if (!sntp_started) {
                esp_sntp_config_t cfg = ESP_NETIF_SNTP_DEFAULT_CONFIG("pool.ntp.org");
                if (esp_netif_sntp_init(&cfg) == ESP_OK) sntp_started = true;
            }
            poll_opensky();
            if (s_flight_count == 0) s_opensky_token[0] = 0;
            xSemaphoreTake(s_lock, portMAX_DELAY);
            flight_t f = s_flight_count ? s_flights[0] : (flight_t){0};
            xSemaphoreGive(s_lock);
            ESP_LOGI(TAG, "poll: %d flights, fastest %s %.1f km",
                     s_flight_count, f.found ? f.callsign : "clear", f.dist_km);
            draw_card(&f);
        } else {
            ESP_LOGI(TAG, "waiting for Wi-Fi provisioning");
        }
        for (int i = 0; i < POLL_SECONDS &&
             __atomic_load_n(&s_refresh_gen, __ATOMIC_SEQ_CST) == gen_at_poll; i++)
            vTaskDelay(pdMS_TO_TICKS(1000));
    }
}

/* Side buttons (active low, internal pull-up): MENU=IO2 next,
   EXIT=IO1 prev, rotary up=IO6 next, down=IO4 prev, click=IO5 closest. */
static void show_idx(int idx) {
    if (s_flight_count == 0) return;
    if (idx < 0) idx = s_flight_count - 1;
    if (idx >= s_flight_count) idx = 0;
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_flight_idx = idx;
    flight_t f = s_flights[idx];
    unsigned gen = s_flight_gen;
    xSemaphoreGive(s_lock);
    if (!f.route_checked) {
        lookup_route(&f);
        xSemaphoreTake(s_lock, portMAX_DELAY);
        if (gen == s_flight_gen && idx < s_flight_count &&
            !strcmp(s_flights[idx].callsign, f.callsign))
            s_flights[idx] = f;
        xSemaphoreGive(s_lock);
    }
    draw_card(&f);
}
static void button_task(void *arg) {
    const int pins[] = {2, 1, 6, 4, 5};
    gpio_config_t cfg = {.mode = GPIO_MODE_INPUT, .pull_up_en = GPIO_PULLUP_ENABLE};
    for (size_t i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
        cfg.pin_bit_mask = 1ULL << pins[i];
        gpio_config(&cfg);
    }
    int prev[5] = {1, 1, 1, 1, 1};
    for (;;) {
        for (int i = 0; i < 5; i++) {
            int lvl = gpio_get_level(pins[i]);
            if (prev[i] == 1 && lvl == 0) {  /* press */
                ESP_LOGI(TAG, "button IO%d", pins[i]);
                if (pins[i] == 2 || pins[i] == 6) show_idx(s_flight_idx + 1);
                else if (pins[i] == 1 || pins[i] == 4) show_idx(s_flight_idx - 1);
                else if (pins[i] == 5) show_idx(0);
                vTaskDelay(pdMS_TO_TICKS(250));  /* debounce / refresh settle */
            }
            prev[i] = lvl;
        }
        vTaskDelay(pdMS_TO_TICKS(50));
    }
}

void flight_monitor_start(void) {
    s_lock = xSemaphoreCreateMutex();
    s_draw_lock = xSemaphoreCreateMutex();
    xTaskCreate(button_task, "flight_btn", 16384, NULL, 4, NULL);  /* same TLS lookup chain as flight task */
    xTaskCreate(flight_task, "flight", 16384, NULL, 4, NULL);
}
