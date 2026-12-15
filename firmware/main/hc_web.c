/**
 * hc_web.c — the browser view of a HybridCompass on the bench.
 *
 * One HTML page (a heading compass), one JSON endpoint, one command endpoint.
 * The page polls /status.json twice a second (no server push, no websockets).
 *
 * Redesign 2026-12-08: the LC29H(EA) backend solves RTK heading inside the
 * module, so the carrier-phase debug panels (per-satellite table, channel
 * funnel, DD residuals, 1PPS pairing proof, receiver time-base diff) have no
 * data source here any more and were removed - from the page AND from the
 * JSON. That is also the ROM/RAM answer: PAGE[] is ~2.3 kB of .rodata instead
 * of ~7 kB, the per-epoch satellite dump (a ~5 kB static hc_epoch_t in .bss
 * plus the JSON loop) is gone, and status.json shrank from ~4 kB to <1 kB
 * (single small malloc, no PSRAM path).
 *
 * Safety: the page can only call the same command interpreter as UDP, and that
 * interpreter never republishes a heading by itself - so opening the page cannot
 * make the device emit a heading it would otherwise suppress.
 */
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "gnss_rx.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "hc_types.h"
#include "hc_web.h"
#include "hc_wifi.h"
#include "solver.h"

static const char *TAG = "web";

static httpd_handle_t s_srv;
static int s_hits;
static bool s_udp_running;
static int s_udp_port;

void hc_web_report_udp(bool running, int port)
{
    s_udp_running = running;
    s_udp_port = port;
}

bool hc_web_running(void)      { return s_srv != NULL; }
int  hc_web_client_count(void) { return s_hits; }

/* ------------------------------------------------------------------- page */
/* Compact on purpose: every byte here is .rodata in flash. The rose is drawn
 * by the JS loop below instead of shipped as SVG markup, and there is no
 * framework, no fonts, no favicon. */
static const char PAGE[] =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>HybridCompass</title><style>"
    "body{font:14px/1.5 system-ui,sans-serif;margin:1em;background:#101418;color:#dde;text-align:center}"
    ".dim{color:#789}.ok{color:#5d5}.bad{color:#f66}"
    "#d{width:280px;height:280px;margin:.4em auto;position:relative}"
    "#rose,#pin,#pin2{position:absolute;inset:0}"
    "#pin,#pin2{transition:transform .15s linear;transform-origin:50% 50%}"
    "#hdg{font-size:2.6em;font-weight:700}"
    "h3{font-size:1em;margin:.8em 0 .3em}"
    "input{width:60%;padding:.3em}"
    "pre{background:#0a0e12;padding:.4em;text-align:left;white-space:pre-wrap;border:1px solid #2a3138}"
    "</style></head><body>"
    "<h3>HybridCompass <span class=dim id=id></span></h3>"
    "<div id=hdg>--</div><div id=st class=dim>connecting...</div>"
    "<div id=d><svg id=rose viewBox='0 0 100 100'></svg>"
    "<svg id=pin viewBox='0 0 100 100'>"
    "<path d='M50 14 L55 52 L50 46 L45 52 Z' fill='#e55'/>"
    "<path d='M50 86 L45 52 L50 58 L55 52 Z' fill='#456'/></svg>"
    "<svg id=pin2 viewBox='0 0 100 100'>"
    "<path d='M50 24 L54 52 L50 48 L46 52 Z' fill='#4bd'/></svg></div>"
    "<div id=lg></div>"
    "<div id=aux class=dim></div>"
    "<h3>Command</h3><form onsubmit='return go()'>"
    "<input id=c placeholder='STAT | WIFI STATUS | SET MYAW=-170.2 | TLM HOST=192.168.6.139 ON'>"
    "<button>send</button></form><pre id=o>ready</pre><script>"
    "var r=\"<circle cx=50 cy=50 r=40 fill=none stroke=#2a3138 stroke-width=2/>\";r+=(function(){var s='';"
    "for(var a=0;a<360;a+=10){var b=a%90==0;s+='<line x1=50 y1=10 x2=50 y2='+(b?18:14)+' transform=rotate('+a+' 50 50) stroke='+(b?'#8fc':'#567')+' stroke-width='+(b?1.2:0.6)+'/>'}"
    "s+=\"<text x=50 y=26 text-anchor=middle fill='#8fc' font-size=7>N</text>\";return s})();"
    "document.getElementById('rose').innerHTML=r;"
    "function f(v,n){if(v==null||!isFinite(v))return '--';return Number(v).toFixed(n)}"
    "async function go(){var q=await fetch('/cmd?c='+encodeURIComponent(document.getElementById('c').value));document.getElementById('o').textContent=await q.text();return false}"
    "var nb=0;"
    "async function tick(){var d;try{var q=await fetch('/status.json');d=await q.json()}catch(e){nb++;"
    "document.getElementById('st').innerHTML='<span class=bad>no data from the device</span> ('+nb+' fetch failed - check the radio link: NET)';return}nb=0;"
    "document.getElementById('id').textContent=d.ip+' up '+d.up+'s';"
    "var h=d.hdg_true,ok=d.valid&&h!=null;"
    "var g=(d.gnsshd==null||!isFinite(d.gnsshd))?null:d.gnsshd;"
    "document.getElementById('hdg').innerHTML=ok?f(h,1)+'&#176;':'--';"
    "var p=document.getElementById('pin');"
    "p.style.transform='rotate('+((ok?h:(g==null?0:g)))+'deg)';"
    "p.style.opacity=ok?'1':(g==null?'0':'0.45');"
    "var m=(d.maghdg==null||!isFinite(d.maghdg))?null:d.maghdg;"
    "var p2=document.getElementById('pin2');"
    "if(m==null){p2.style.display='none'}else{p2.style.display='block';p2.style.transform='rotate('+(m+(d.magdec||0))+'deg)';p2.style.opacity='0.9'}"
    "document.getElementById('lg').innerHTML='<span style=color:#e55>&#9650; GNSS '+(g==null?'--':f(g,1)+'&#176;')+'</span> &middot; '+"
    "'<span style=color:#4bd>&#9650; MAG '+(m==null?'--':f(m,1)+'&#176; magnetic')+'</span>'+"
    "'<span class=dim> (needle plotted in true north, dec '+f(d.magdec,1)+'&#176;)</span>';"
    "document.getElementById('st').innerHTML=(d.src=='GNSS'?(d.fix?'<span class=ok>RTK FIXED</span>':'<span class=bad>RTK float</span>'):"
    "d.src=='MAG'?'<span class=ok>compass</span>':d.src=='EKF-hold'?'<span class=ok>IMU hold</span>':'<span class=bad>no source</span>')+"
    "' &middot; '+(d.valid?'<span class=ok>published</span>':'<span class=bad>SUPPRESSED</span>')+"
    "' &middot; sv '+d.nsat+' &middot; '+(d.gnssage<0?'no GNSS data':d.gnssage+' ms old');"
    "document.getElementById('aux').innerHTML='mag '+f(d.hdg_mag,1)+'&#176; &middot; '+"
    "(d.lat==null?'<span class=bad>no position</span>':Number(d.lat).toFixed(6)+', '+Number(d.lon).toFixed(6)+' ('+d.posage+' ms)')+"
    "' &middot; magcal '+d.magcal+' &middot; '+d.wifi+' '+d.rssi+' dBm';}"
    "setInterval(tick,500);tick()"
    "</script></body></html>";

/* -------------------------------------------------------------- JSON output */
typedef struct { char *p; size_t n, cap; } jb_t;

static void jb(jb_t *b, const char *fmt, ...)
{
    const size_t room = (b->cap > b->n) ? b->cap - b->n : 0;
    va_list ap;
    va_start(ap, fmt);
    const int w = vsnprintf(b->p ? b->p + b->n : NULL, room, fmt, ap);
    va_end(ap);
    if (w > 0 && (size_t)w < room) {
        b->n += (size_t)w;
    }
}

/** A suppressed heading must arrive as null, never as a plausible 0.0. */
static void jb_num(jb_t *b, const char *key, float v, int digits)
{
    if (key) {
        jb(b, ",\"%s\":", key);
    }
    if (isfinite(v)) {
        jb(b, "%.*f", digits, (double)v);
    } else {
        jb(b, "null");
    }
}

static esp_err_t handler_status_json(httpd_req_t *req)
{
    /* What the compass page actually renders fits in a few hundred bytes;
     * 1536 leaves room for a long version string and IP without the old
     * PSRAM round-trip. If jb() ever overflows it stops appending (the JSON
     * degrades, it cannot run past the buffer). */
    char *buf = malloc(1536);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        return ESP_FAIL;
    }
    jb_t b = { buf, 0, 1536 };

    const hc_nav_t n = hc_solver_nav();
    const hc_solver_diag_t d = hc_solver_diag();

    jb(&b, "{\"ip\":\"%s\",\"up\":%lld",
       hc_wifi_ip(), (long long)(esp_timer_get_time() / 1000000LL));
    jb(&b, ",\"src\":\"%s\"",
       n.src == HC_SRC_GNSS ? "GNSS" : (n.src == HC_SRC_MAG ? "MAG" :
       (n.src == HC_SRC_EKF ? "EKF-hold" : "none")));
    jb(&b, ",\"valid\":%s,\"fix\":%s", n.valid ? "true" : "false",
       d.fix ? "true" : "false");
    jb_num(&b, "hdg_true", n.heading_true_deg, 2);
    jb_num(&b, "hdg_mag", n.heading_mag_deg, 2);
    /* The two needles: GNSS raw solved angle (float or fixed, published or not -
     * a float angle is still the honest direction the baseline points) and the
     * raw compass angle (magnetic north, before any gate). Both un-gated here;
     * the published values above stay the only navigation outputs. */
    jb_num(&b, "gnsshd", d.best_heading_deg, 2);
    jb_num(&b, "maghdg", d.mag_heading_raw_deg, 2);
    jb_num(&b, "magdec", g_cfg.declination_deg, 1);
    jb(&b, ",\"nsat\":%d,\"gnssage\":%d", d.n_sat, d.gnss_age_ms);
    {
        hd_pos_t p;
        int age = 0;
        if (hc_gnss_position(0, &p, 0, &age)) {
            jb(&b, ",\"lat\":%.7f,\"lon\":%.7f,\"posage\":%d",
               p.lat_deg, p.lon_deg, age);
        } else {
            jb(&b, ",\"lat\":null,\"posage\":-1");
        }
    }
    jb(&b, ",\"magcal\":\"%s\"",
       g_cfg.mag_calibrated ? "stored" : (g_cfg.cal_running ? "RUNNING" : "none"));
    {
        char wdesc[24];
        hc_wifi_stat_t ws;
        hc_wifi_status(&ws);
        if (ws.mode == HC_WIFI_AP) {
            snprintf(wdesc, sizeof wdesc, "AP (%d cli)", ws.ap_clients);
        } else if (ws.mode == HC_WIFI_STA) {
            snprintf(wdesc, sizeof wdesc, "STA %s", ws.sta_up ? "up" : "down");
        } else {
            snprintf(wdesc, sizeof wdesc, "off");
        }
        jb(&b, ",\"rssi\":%d,\"wifi\":\"%s\",\"udp\":\"%s (%u)\"",
           hc_wifi_rssi(), wdesc,
           s_udp_running ? "pushing" : "off", (unsigned)s_udp_port);
    }
    jb(&b, "}");

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, buf, (long)b.n);
    free(buf);
    s_hits++;
    return ESP_OK;
}

/* --------------------------------------------------------------------- /cmd */
static void url_decode(const char *src, char *dst, size_t cap)
{
    size_t i = 0;
    while (*src && i + 1 < cap) {
        if (*src == '%' && src[1] && src[2]) {
            char hex[3] = { src[1], src[2], 0 };
            dst[i++] = (char)strtol(hex, NULL, 16);
            src += 3;
        } else if (*src == '+') {
            dst[i++] = ' ';
            src++;
        } else {
            dst[i++] = *src++;
        }
    }
    dst[i] = '\0';
}

static esp_err_t handler_cmd(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");

    const size_t need = httpd_req_get_url_query_len(req);
    if (need == 0 || need > 512) {
        httpd_resp_sendstr(req, "ERR no command (use /cmd?c=STAT)\r\n");
        return ESP_OK;
    }
    char q[520];
    httpd_req_get_url_query_str(req, q, sizeof q);
    const char *c = strstr(q, "c=");
    if (!c) {
        httpd_resp_sendstr(req, "ERR missing c= parameter\r\n");
        return ESP_OK;
    }
    char line[256];
    url_decode(c + 2, line, sizeof line);

    char *rep = malloc(HC_CMD_REPLY_MAX);   /* 1.2 kB, plain internal RAM */
    if (!rep) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        return ESP_FAIL;
    }
    const int w = hc_cmd_exec(line, rep, HC_CMD_REPLY_MAX);
    httpd_resp_send(req, rep, w);
    free(rep);
    ESP_LOGI(TAG, "web command: %.64s", line);
    s_hits++;
    return ESP_OK;
}

static esp_err_t handler_page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    /* No validators and no expiry means the browser caches this heuristically, so after
     * a firmware update the page in front of the user is the OLD one (tables missing,
     * fields renamed) and nothing in the log hints at it. Seen on the bench: the
     * satellite table was live on the device but invisible in the browser. */
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, PAGE, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

esp_err_t hc_web_start(void)
{
    if (s_srv) {
        return ESP_OK;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = (uint16_t)(g_cfg.web_port ? g_cfg.web_port : 80);
    cfg.max_uri_handlers = 4;
    cfg.stack_size = 6144;

    const esp_err_t e = httpd_start(&s_srv, &cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start on port %u failed (%s)",
                 (unsigned)cfg.server_port, esp_err_to_name(e));
        s_srv = NULL;
        return e;
    }
    static const httpd_uri_t uris[] = {
        { .uri = "/",            .method = HTTP_GET, .handler = handler_page },
        { .uri = "/status.json", .method = HTTP_GET, .handler = handler_status_json },
        { .uri = "/cmd",         .method = HTTP_GET, .handler = handler_cmd },
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(s_srv, &uris[i]);
    }
    ESP_LOGI(TAG, "Web UI: http://%s:%u/   (radio role: %s)",
             hc_wifi_ip(), (unsigned)cfg.server_port,
             (hc_cfg_wifi_role() == HC_WIFI_AP) ? "soft-AP"
             : (hc_cfg_wifi_role() == HC_WIFI_STA) ? g_cfg.wifi_ssid
             : (g_cfg.wifi_silenced ? "silenced this boot" : "off"));
    return ESP_OK;
}

void hc_web_stop(void)
{
    if (s_srv) {
        httpd_stop(s_srv);
        s_srv = NULL;
    }
}
