/**
 * jig_web.c — remote Web debugging console for the ESP32-S3 test-jig controller.
 */
#include <ctype.h>
#include <math.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "jig_cmd.h"
#include "jig_compass.h"
#include "jig_log.h"
#include "jig_motor.h"
#include "jig_ota.h"
#include "jig_sensor.h"
#include "jig_test.h"
#include "jig_web.h"
#include "jig_wifi.h"

static const char *TAG = "web";
static httpd_handle_t s_srv;

#define JIG_FW_VERSION "0.1.0"

/* ------------------------------------------------------------------- page */
static const char PAGE[] =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>ESP32 Test Jig</title><style>"
    "body{font:14px/1.5 system-ui,sans-serif;margin:.8em;background:#101418;color:#dde}"
    ".dim{color:#789}.ok{color:#5d5}.bad{color:#f66}.big{font-size:1.8em;font-weight:700}"
    "button{padding:.35em .7em;margin:.15em;border:0;border-radius:4px;background:#2a3948;color:#dde;cursor:pointer}"
    "button:hover{background:#3a5068}.red{background:#7a2a2a}.red:hover{background:#993a3a}"
    "input{padding:.25em;margin:.15em;background:#0a0e12;color:#dde;border:1px solid #334;border-radius:4px}"
    "pre{background:#0a0e12;padding:.5em;white-space:pre-wrap;border:1px solid #2a3138;max-height:320px;overflow:auto}"
    ".card{border-radius:6px;padding:.5em;margin:.4em 0}"
    "h3{margin:.2em 0 .4em;font-size:1em;color:#8fc}.row{margin:.25em 0}"
    "</style></head><body>"
    "<h2>ESP32-S3 Test Jig <span id=meta class=dim></span></h2>"
    "<div class=card><h3>Motor (ZDT TTL 115200)</h3><div id=mpos class=big>--</div><div id=mst class=dim></div>"
    "<div class=row><button onclick=c('MOTOR ENABLE')>ENABLE</button><button onclick=c('MOTOR DISABLE')>DISABLE</button>"
    "<button class=red onclick=c('MOTOR STOP')>STOP</button><button onclick=c('MOTOR ZERO')>ZERO</button>"
    "<button onclick=c('MOTOR POS')>POS</button><button onclick=c('MOTOR STATUS')>STATUS</button>"
    "<button onclick=c('MOTOR VER')>VER</button></div>"
    "<div class=row>MOVE <input id=ang type=number step=1 value=0 style='width:5em'> deg "
    "<input id=rpm type=number step=1 value=10 style='width:4em'> rpm "
    "<button onclick=move()>MOVE(abs)</button><button onclick=jog(10)>+10</button><button onclick=jog(-10)>-10</button></div>"
    "<div class=row>RAW <input id=rawb placeholder='01 36 6B' style='width:16em'><button onclick=raw()>send</button></div></div>"
    "<div class=card><h3>Sensor (ITR9606 DO)</h3><div id=sst class=big>--</div><div id=sdet class=dim></div>"
    "<button onclick=c('SENSOR CLEAR')>CLEAR COUNT</button><button onclick=c('SENSOR')>READ</button></div>"
    "<div class=card><h3>Compass link / auto test</h3><div id=cst class=dim></div>"
    "<div class=row>Compass IP <input id=cid style='width:12em'><button onclick=setcomp()>SET</button>"
    "<button onclick=c('COMPASS')>STATUS</button></div>"
    "<div class=row><button onclick=run('MAG')>RUN MAG SWEEP</button><button onclick=run('GNSS')>RUN GNSS SWEEP</button>"
    " <input id=step type=number value=30 style='width:4em'> deg <input id=dw type=number step=0.1 value=1.5 style='width:4em'> s"
    " settle <input id=settle type=number step=0.1 value=0.4 style='width:4em'> s"
    " quiet <input id=quiet type=number step=0.1 value=0 style='width:4em'> s"
    " <button class=red onclick=c('TEST STOP')>STOP TEST</button> <a href='/test.csv'>test.csv</a></div>"
    "<pre id=tst></pre>"
    "<div class=card><h3>Wi-Fi</h3><div id=wifi class=dim></div>"
    "<div class=row>SSID <input id=ssid style='width:12em'> PASS <input id=pass style='width:10em'>"
    "<button onclick=wifi()>SAVE+CONNECT</button><button onclick=c('WIFI STATUS')>STATUS</button></div></div>"
    "<h3>Command</h3><div class=row><input id=cmd style='width:60%' placeholder='STAT | MOTOR RAW 01 36 6B'>"
    "<button onclick=c(cmd.value)>send</button><button onclick=c('LOG')>LOG</button>"
    "<button onclick=c('REBOOT')>REBOOT</button></div><pre id=out>ready</pre>"
    "<h3>Logs <span id=lgn class=dim></span> <label><input type=checkbox id=fol checked>follow</label></h3><pre id=log></pre>"
    "<h3>OTA <span id=otas class=dim></span></h3><input type=file id=fw><button onclick=up()>upload+reboot</button>"
    "<script>"
    "function c(s){fetch('/cmd?c='+encodeURIComponent(s)).then(r=>r.text()).then(t=>{document.getElementById('out').textContent=t;tick()})}"
    "function move(){c('MOTOR MOVE '+document.getElementById('ang').value+' SPD='+document.getElementById('rpm').value)}"
    "function jog(d){c('MOTOR JOG '+d+' SPD='+document.getElementById('rpm').value)}"
    "function raw(){c('MOTOR RAW '+document.getElementById('rawb').value)}"
    "function wifi(){c('WIFI SSID='+document.getElementById('ssid').value+' PASS='+document.getElementById('pass').value)}"
    "function setcomp(){c('COMPASS HOST='+document.getElementById('cid').value)}"
    "function run(k){c('TEST '+k+' STEP='+document.getElementById('step').value+' DWELL='+document.getElementById('dw').value+' SETTLE='+document.getElementById('settle').value+' QUIET='+document.getElementById('quiet').value+' RPM='+document.getElementById('rpm').value)}"
    "var f=function(v,n){return (v==null||!isFinite(v))?'--':Number(v).toFixed(n)};"
    "var ss0=0,cid0=0;"
    "function tick(){fetch('/status.json').then(r=>r.json()).then(d=>{"
    "document.getElementById('meta').textContent='up '+d.up+'s | STA '+d.ip+' | AP '+d.ap+' | '+d.fw;"
    "document.getElementById('mpos').textContent=(d.m_valid?f(d.m_pos,2)+' deg':'--');"
    "document.getElementById('mst').innerHTML=(d.m_ok?'<span class=ok>ONLINE</span>':'<span class=bad>OFFLINE</span>')"
    "+' pos_raw '+d.m_raw+' flags 0x'+(d.m_flags||0).toString(16)+' en '+(d.m_en?1:0)+' reached '+(d.m_reached?1:0)"
    "+' stall '+(d.m_stall?1:0)+' '+(d.m_ver||'')+' | err: '+(d.m_err||'none')+' | rx: '+(d.m_rx||'');"
    "document.getElementById('sst').innerHTML=(d.s_lvl?'<span class=bad>BLOCKED(HIGH)</span>':'<span class=ok>open(LOW)</span>');"
    "document.getElementById('sdet').textContent='edges '+d.s_edges+' last '+(d.s_age<0?'never':d.s_age+' ms ago');"
    "document.getElementById('wifi').textContent='STA '+(d.wifi?'UP':'DOWN')+' ssid '+d.ssid+' ip '+d.ip+' rssi '+d.rssi"
    "+' | AP '+d.ap+' | heap '+d.heap+' B | '+d.ota;"
    "if(!ss0&&d.ssid){document.getElementById('ssid').value=d.ssid;ss0=1}"
    "if(!cid0&&d.c_host){document.getElementById('cid').value=d.c_host;cid0=1}"
    "document.getElementById('cst').innerHTML=(d.c_online?'<span class=ok>ONLINE</span>':'<span class=bad>OFFLINE</span>')"
    "+' host '+d.c_host+' valid '+d.c_valid+' src '+d.c_src+' hdg_mag '+f(d.c_hdg_mag,2)+' hdg_true '+f(d.c_hdg_true,2);"
    "document.getElementById('tst').textContent=(d.t_running?'RUNNING':(d.t_done?'DONE':'idle'))"
    "+' ['+d.t_kind+' '+d.t_idx+'/'+d.t_total+'] '+d.t_msg+' | rows '+d.t_rows"
    "+(d.t_rms_mag!=null?' | MAG RMS '+f(d.t_rms_mag,2)+' max '+f(d.t_max_mag,2):'')"
    "+(d.t_rms_true!=null?' | TRUE RMS '+f(d.t_rms_true,2)+' max '+f(d.t_max_true,2):'')"
    "+(d.t_rms_magcal!=null?' | MAGCAL RMS '+f(d.t_rms_magcal,2)+' max '+f(d.t_max_magcal,2):'');"
    "}).catch(e=>{document.getElementById('meta').textContent='no data: '+e})}"
    "var lseq=0;function logt(){fetch('/log?since='+lseq).then(r=>r.text()).then(t=>{var k=t.indexOf('\\n');"
    "var hd=t.slice(0,k).split(' ');lseq=Number(hd[0].slice(1));var b=t.slice(k+1);"
    "if(b){var el=document.getElementById('log');el.textContent=(el.textContent+'\\n'+b).split('\\n').slice(-300).join('\\n');el.scrollTop=el.scrollHeight}"
    "document.getElementById('lgn').textContent=hd[1]+' dropped'}).catch(e=>{})}"
    "setInterval(logt,1000);setInterval(tick,300);tick();logt();"
    "function up(){var f=document.getElementById('fw').files[0];if(!f)return;var s=document.getElementById('otas');"
    "s.textContent='uploading '+(f.size>>10)+' kB...';fetch('/ota',{method:'POST',body:f}).then(r=>r.text())"
    ".then(t=>{s.textContent=t;setTimeout(()=>s.textContent='waiting reboot...',1500)}).catch(e=>s.textContent='failed '+e)}"
    "</script></body></html>";

/* -------------------------------------------------------------- JSON build */
typedef struct { char *p; size_t n, cap; } jb_t;

static void jb(jb_t *b, const char *fmt, ...)
{
    if (b->n >= b->cap) return;
    va_list ap;
    va_start(ap, fmt);
    const int w = vsnprintf(b->p + b->n, b->cap - b->n, fmt, ap);
    va_end(ap);
    if (w > 0) {
        b->n += ((size_t)w < b->cap - b->n) ? (size_t)w : (b->cap - b->n - 1);
    }
}

static void jb_num(jb_t *b, const char *key, float v, int digits)
{
    jb(b, ",\"%s\":", key);
    if (isfinite(v)) {
        jb(b, "%.*f", digits, (double)v);
    } else {
        jb(b, "null");
    }
}

static void jb_esc(jb_t *b, const char *s)
{
    jb(b, "\"");
    if (!s) s = "";
    for (const char *p = s; *p && b->n + 8 < b->cap; p++) {
        const unsigned char c = (unsigned char)*p;
        if (c == '"' || c == '\\') {
            jb(b, "\\%c", c);
        } else if (c < 0x20) {
            jb(b, " ");
        } else {
            jb(b, "%c", c);
        }
    }
    jb(b, "\"");
}

static size_t build_json(char *buf, size_t cap)
{
    jb_t b = { buf, 0, cap };
    jig_wifi_status_t w;
    jig_wifi_status(&w);
    jig_motor_status_t m;
    jig_motor_status_get(&m);
    char ota[96] = "";
    jig_ota_report(ota, sizeof ota);

    const int64_t now = esp_timer_get_time();
    const int64_t le = jig_sensor_last_edge_us();
    const int sage = le ? (int)((now - le) / 1000LL) : -1;

    jb(&b, "{\"up\":%lld,\"fw\":\"%s\",\"ip\":\"%s\",\"ap\":\"%s\",\"ssid\":",
       (long long)(now / 1000000LL), "test_jig " JIG_FW_VERSION,
       w.sta_ip, w.ap_ip);
    jb_esc(&b, w.ssid);
    jb(&b, ",\"rssi\":%d,\"wifi\":%s,\"heap\":%u",
       w.rssi, w.sta_connected ? "true" : "false",
       (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    jb(&b, ",\"m_ok\":%s,\"m_valid\":%s", m.online ? "true" : "false",
       m.pos_valid ? "true" : "false");
    jb_num(&b, "m_pos", m.pos_deg, 2);
    jb_num(&b, "m_motor", m.pos_motor_deg, 2);
    jb(&b, ",\"m_raw\":%lu,\"m_neg\":%d,\"m_flags\":%u,\"m_en\":%s,\"m_reached\":%s,\"m_stall\":%s",
       (unsigned long)m.pos_raw, m.pos_neg ? 1 : 0, (unsigned)m.flags,
       m.enabled ? "true" : "false", m.reached ? "true" : "false",
       m.stall ? "true" : "false");
    jb(&b, ",\"m_ver\":"); jb_esc(&b, m.ver_known ? m.ver_text : "");
    jb(&b, ",\"m_err\":"); jb_esc(&b, m.last_err);
    jb(&b, ",\"m_rx\":"); jb_esc(&b, m.last_rx_hex);
    {
        jig_compass_state_t c;
        jig_compass_status(&c);
        jb(&b, ",\"c_online\":%s,\"c_valid\":%s,\"c_host\":",
           c.online ? "true" : "false", c.valid ? "true" : "false");
        jb_esc(&b, c.host);
        jb(&b, ",\"c_src\":"); jb_esc(&b, c.src);
        jb(&b, ",\"c_magcal\":"); jb_esc(&b, c.magcal);
        jb_num(&b, "c_hdg_mag", c.has_mag ? c.hdg_mag : NAN, 2);
        jb_num(&b, "c_hdg_true", c.has_true ? c.hdg_true : NAN, 2);
        jb_num(&b, "c_magcalhd", c.has_cal ? c.magcalhd : NAN, 2);
    }
    {
        jig_test_status_t ts;
        jig_test_status_get(&ts);
        jb(&b, ",\"t_running\":%s,\"t_done\":%s,\"t_aborted\":%s,\"t_kind\":",
           ts.running ? "true" : "false", ts.done ? "true" : "false",
           ts.aborted ? "true" : "false");
        jb_esc(&b, ts.kind);
        jb(&b, ",\"t_idx\":%d,\"t_total\":%d,\"t_rows\":%d,\"t_msg\":",
           ts.idx + 1, ts.total, ts.rows);
        jb_esc(&b, ts.msg);
        jb_num(&b, "t_rms_mag", ts.have_mag_stats ? ts.rms_mag : NAN, 2);
        jb_num(&b, "t_max_mag", ts.have_mag_stats ? ts.max_mag : NAN, 2);
        jb_num(&b, "t_rms_true", ts.have_true_stats ? ts.rms_true : NAN, 2);
        jb_num(&b, "t_max_true", ts.have_true_stats ? ts.max_true : NAN, 2);
        jb_num(&b, "t_rms_magcal", ts.have_magcal_stats ? ts.rms_magcal : NAN, 2);
        jb_num(&b, "t_max_magcal", ts.have_magcal_stats ? ts.max_magcal : NAN, 2);
    }
    jb(&b, ",\"s_lvl\":%d,\"s_edges\":%lu,\"s_age\":%d",
       jig_sensor_level() ? 1 : 0, (unsigned long)jig_sensor_edges(), sage);
    jb(&b, ",\"ota\":"); jb_esc(&b, ota);
    jb(&b, "}");
    return b.n;
}

/* --------------------------------------------------------------- handlers */
static esp_err_t handler_page(httpd_req_t *req)
{
    httpd_resp_set_type(req, "text/html; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, PAGE, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t handler_status(httpd_req_t *req)
{
    static char buf[2048];
    const size_t n = build_json(buf, sizeof buf);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    return httpd_resp_send(req, buf, (long)n);
}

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
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    const size_t need = httpd_req_get_url_query_len(req);
    if (need == 0 || need > 512) {
        httpd_resp_sendstr(req, "ERR no command (use /cmd?c=STAT)\r\n");
        return ESP_OK;
    }
    char q[520];
    if (httpd_req_get_url_query_str(req, q, sizeof q) != ESP_OK) {
        httpd_resp_sendstr(req, "ERR query parse\r\n");
        return ESP_OK;
    }
    const char *p = strstr(q, "c=");
    if (!p) {
        httpd_resp_sendstr(req, "ERR missing c=...\r\n");
        return ESP_OK;
    }
    char cmd[512];
    url_decode(p + 2, cmd, sizeof cmd);
    static char reply[JIG_CMD_REPLY_MAX];
    const int n = jig_cmd_exec(cmd, reply, sizeof reply);
    return httpd_resp_send(req, reply, (long)n);
}

static esp_err_t handler_log(httpd_req_t *req)
{
    const size_t need = httpd_req_get_url_query_len(req);
    uint32_t since = 0;
    if (need > 0 && need < 64) {
        char q[64];
        if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
            const char *p = strstr(q, "since=");
            if (p) {
                since = (uint32_t)strtoul(p + 6, NULL, 10);
            }
        }
    }
    const size_t cap = 9000;
    char *buf = malloc(cap);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no mem");
        return ESP_FAIL;
    }
    uint32_t next = 0;
    const size_t n = jig_log_tail(since, buf + 64, cap - 64, &next);
    char hdr[48];
    const int h = snprintf(hdr, sizeof hdr, "#%lu %lu\n",
                           (unsigned long)next, (unsigned long)jig_log_dropped());
    memmove(buf + h, buf + 64, n);
    memcpy(buf, hdr, (size_t)h);
    httpd_resp_set_type(req, "text/plain; charset=utf-8");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, buf, (long)((size_t)h + n));
    free(buf);
    return ESP_OK;
}

static esp_err_t handler_csv(httpd_req_t *req)
{
    char *buf = malloc(32768);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no mem");
        return ESP_FAIL;
    }
    const size_t n = jig_test_csv(buf, 32768);
    httpd_resp_set_type(req, "text/csv");
    httpd_resp_set_hdr(req, "Content-Disposition", "attachment; filename=\"test.csv\"");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, buf, (long)n);
    free(buf);
    return ESP_OK;
}

static esp_err_t handler_ota(httpd_req_t *req)
{
    return jig_ota_handle_upload(req);
}

esp_err_t jig_web_start(void)
{
    if (s_srv) {
        return ESP_OK;
    }
    httpd_config_t cfg = HTTPD_DEFAULT_CONFIG();
    cfg.server_port = CONFIG_JIG_WEB_PORT;
    cfg.max_uri_handlers = 8;
    cfg.stack_size = 6144;
    cfg.lru_purge_enable = true;
    const esp_err_t e = httpd_start(&s_srv, &cfg);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "httpd_start failed: %s", esp_err_to_name(e));
        s_srv = NULL;
        return e;
    }
    static const httpd_uri_t uris[] = {
        { .uri = "/",            .method = HTTP_GET,  .handler = handler_page },
        { .uri = "/status.json", .method = HTTP_GET,  .handler = handler_status },
        { .uri = "/cmd",         .method = HTTP_GET,  .handler = handler_cmd },
        { .uri = "/log",         .method = HTTP_GET,  .handler = handler_log },
        { .uri = "/test.csv",    .method = HTTP_GET,  .handler = handler_csv },
        { .uri = "/ota",         .method = HTTP_POST, .handler = handler_ota },
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(s_srv, &uris[i]);
    }
    ESP_LOGI(TAG, "Web debug UI on port %d (/, /status.json, /cmd?c=..., /log?since=, POST /ota)",
             CONFIG_JIG_WEB_PORT);
    return ESP_OK;
}

bool jig_web_running(void)
{
    return s_srv != NULL;
}
