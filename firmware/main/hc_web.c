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

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "sdkconfig.h"

#include "lwip/sockets.h"

#include "gnss_rx.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "hc_log.h"
#include "hc_ota.h"
#include "hc_pps.h"
#include "hc_types.h"
#include "hc_web.h"
#include "hc_wifi.h"
#include "imu_mag.h"
#include "nav_out.h"
#include "solver.h"
#if CONFIG_HC_GNSS_BACKEND_LC29HEA
#include "lc29h_rx.h"
#endif

static const char *TAG = "web";

static httpd_handle_t s_srv;
static int s_hits;
static bool s_udp_running;
static int s_udp_port;
/* WebSocket status push rate (Hz, 0 = off). 'WS HZ=n' changes it and the
 * command layer persists it in NVS (g_cfg.ws_push_hz); hc_web_start() seeds
 * this from there, so the page selector keeps the chosen rate across boots. */
static int s_push_hz = 20;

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
    "#pin,#pin2{transition:transform .1s linear;transform-origin:50% 50%}"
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
    "<p class=dim>Mag cal <button id=calb onclick=cal()>start</button> <span id=cals>not calibrated</span></p>"
    "<p class=dim>ws push <select id=hz onchange='pzh(this.value)'>"
    "<option>1</option><option>2</option><option>5</option>"
    "<option>10</option><option>20</option></select> Hz</p>"
    "<h3>Diagnostics</h3><pre id=dx class=dim></pre>"
    "<h3>Command</h3><form onsubmit='return go()'>"
    "<input id=c placeholder='STAT | WIFI STATUS | SET MYAW=-170.2 | TLM HOST=192.168.6.139 ON'>"
    "<button>send</button></form><pre id=o>ready</pre>"
    "<h3>Logs <span class=dim id=lgn></span> <label><input type=checkbox id=fol>follow</label></h3>"
    "<pre id=log class=dim>(open follow to tail the device log)</pre>"
    "<h3>OTA <span class=dim>no-cable upgrade, rollback armed</span></h3>"
    "<input type=file id=fw><button id=up onclick=up()>upload+reboot</button> <span id=otas class=dim></span><script>"
    "var r=\"<circle cx=50 cy=50 r=40 fill=none stroke=#2a3138 stroke-width=2/>\";r+=(function(){var s='';"
    "for(var a=0;a<360;a+=10){var b=a%90==0;s+='<line x1=50 y1=10 x2=50 y2='+(b?18:14)+' transform=rotate('+a+' 50 50) stroke='+(b?'#8fc':'#567')+' stroke-width='+(b?1.2:0.6)+'/>'}"
    "s+=\"<text x=50 y=26 text-anchor=middle fill='#8fc' font-size=7>N</text>\";return s})();"
    "document.getElementById('rose').innerHTML=r;"
    "function f(v,n){if(v==null||!isFinite(v))return '--';return Number(v).toFixed(n)}"
    "async function go(){var q=await fetch('/cmd?c='+encodeURIComponent(document.getElementById('c').value));document.getElementById('o').textContent=await q.text();return false}"
    "var nb=0;"
    "var hz0=0;function pzh(v){try{fetch('/cmd?c='+encodeURIComponent('WS HZ='+v))}catch(e){}}"
    "var busy=0;async function tick(){if(busy)return;busy=1;var d;try{var q=await fetch('/status.json');d=await q.json()}catch(e){nb++;"
    "document.getElementById('st').innerHTML='<span class=bad>no data from the device</span> ('+nb+' fetch failed - check the radio link: NET)';busy=0;return}nb=0;busy=0;render(d)}"
    "function spin(el,deg){var c=el._a||0;var x=((deg-c)%360+540)%360-180;el._a=c+x;el.style.transform='rotate('+el._a+'deg)'}"
    "var crun=0;"
    "async function cal(){var b=document.getElementById('calb');b.disabled=1;"
    "try{var r;if(crun){r=await fetch('/cmd?c='+encodeURIComponent('CAL STOP'));var t=(await r.text()).trim();await fetch('/cmd?c='+encodeURIComponent('CAL REC OFF'));}"
    "else{await fetch('/cmd?c='+encodeURIComponent('CAL REC ON'));r=await fetch('/cmd?c='+encodeURIComponent('CAL START'));var t=(await r.text()).trim();}"
    "document.getElementById('o').textContent=t;document.getElementById('cals').textContent=t;}"
    "catch(e){document.getElementById('cals').textContent='cal failed: '+e}"
    "b.disabled=0;tick()}"
    "function render(d){if(d.up!=null){if(typeof __up=='number'&&d.up<__up-5)location.reload();__up=d.up}"
    "var cb=document.getElementById('calb'),cs=document.getElementById('cals');"
    "crun=d.calrun?1:0;cb.textContent=crun?'stop+store':'start';"
    "if(crun){var cspan=d.calspan||[0,0,0];cs.textContent='n '+d.caln+'  span '+f(cspan[0],0)+'/'+f(cspan[1],0)+'/'+f(cspan[2],0)+' uT (need >30 each)';}"
    "else if(d.magcal=='stored'){cs.textContent='stored';}else{cs.textContent='not calibrated';}"
    "if(!hz0&&d.hz){document.getElementById('hz').value=String(d.hz);hz0=1}"
    "document.getElementById('id').textContent=d.ip+' up '+d.up+'s'+(d.url?' | http://'+d.url+'/':'');"
    "var h=d.hdg_true,ok=d.valid&&h!=null;"
    "var g=(d.gnsshd==null||!isFinite(d.gnsshd))?null:d.gnsshd;"
    "document.getElementById('hdg').innerHTML=ok?f(h,1)+'&#176;':'--';"
    "var p=document.getElementById('pin');"
    "var preg=(ok&&d.src=='GNSS'&&d.fix&&d.qual==4);"
    "spin(p,preg?h:(p._a||0));"
    "p.style.opacity=preg?'1':'0';"
    "var mraw=(d.maghdg==null||!isFinite(d.maghdg))?null:d.maghdg;"
    "var mcal=(d.magcalhd==null||!isFinite(d.magcalhd))?null:d.magcalhd;"
    "var m=(mcal!=null)?mcal:mraw;"
    "var p2=document.getElementById('pin2');"
    "if(m==null){p2.style.display='none'}else{p2.style.display='block';spin(p2,m+(d.magdec||0));p2.style.opacity='0.9'}"
    "document.getElementById('lg').innerHTML='<span style=color:#e55>&#9650; GNSS '+(preg?(g!=null?f(g,1):f(h,1))+'&#176;':'-- (unfixed)')+'</span> &middot; '+"
    "'<span style=color:#4bd>&#9650; MAG '+(m==null?'--':f(m,1)+'&#176; magnetic')+'</span>'+"
    "'<span class=dim> (needle plotted in true north, dec '+f(d.magdec,1)+'&#176;)</span>';"
    "document.getElementById('st').innerHTML=(d.src=='GNSS'?(d.fix?'<span class=ok>RTK FIXED</span>':'<span class=bad>RTK float</span>'):"
    "d.src=='MAG'?'<span class=ok>compass</span>':d.src=='EKF-hold'?'<span class=ok>IMU hold</span>':'<span class=bad>no source</span>')+"
    "' &middot; '+(d.valid?'<span class=ok>published</span>':'<span class=bad>SUPPRESSED</span>')+"
    "' &middot; sv '+d.nsat+' &middot; '+(d.gnssage<0?'no GNSS data':d.gnssage+' ms old');"
    "document.getElementById('aux').innerHTML='mag '+f(d.hdg_mag,1)+'&#176; &middot; '+"
    "(d.lat==null?'<span class=bad>no position</span>':Number(d.lat).toFixed(6)+', '+Number(d.lon).toFixed(6)+' ('+d.posage+' ms)')+"
    "' &middot; magcal '+d.magcal+' &middot; '+d.wifi+' '+d.rssi+' dBm';"
    "document.getElementById('dx').textContent="
    "'GNSS link  a1 '+d.kbps[0]+' kB/s ('+d.pct[0]+'% of '+d.gbaud+') nmea '+d.nmea[0]+' ckerr '+d.ckerr[0]+'\\n'+"
    "' a2 '+d.kbps[1]+' kB/s ('+d.pct[1]+'%) nmea '+d.nmea[1]+' ckerr '+d.ckerr[1]+'\\n'+"
    "'Module     '+(d.mod0||'no PQTMVERNO reply on a1')+' / '+(d.mod1||'no reply on a2')+'\\n'+"
    "'TAR        qual '+d.qual+'  bl '+f(d.bl,3)+' m (cfg '+(d.cfgbl/1000).toFixed(3)+')  acc '+f(d.acc,2)+' deg  sv '+d.nsat+'  score '+f(d.gnssscore,0)+'  innov '+f(d.gnssinnov,1)+' deg  '+(d.fix?'gated ok':'gate: '+(d.gnssgate||'unfixed'))+'\\n'+"
    "'Sensors    PPS a1 '+(d.pps[0]?'LOCK':'free')+' a2 '+(d.pps[1]?'LOCK':'free')+'  |B| '+f(d.B,1)+' uT  magT '+f(d.magT,1)+' C  imu/mag err '+d.errs[0]+'/'+d.errs[1]+'  shock '+(d.accshock?1:0)+' imuok '+(d.imuok?1:0)+'\\n'+"
    "'Compass    hdg '+f(m,1)+' '+(d.magage<0?'no data':d.magage+'ms')+'  cal '+d.magcal+'  bridge '+(d.bvalid?f(d.bridge,1)+' uT':'measuring')+'  '+d.gate+'  score '+f(d.magscore,0)+'\\n'+"
    "'Output     N2K tx '+d.out[0]+' err '+d.out[1]+'  0183 tx '+d.out[2]+' @'+d.baud0183+'\\n'+"
    "'Config     bl '+d.cfgbl+' mm  dec '+d.dec+'  myaw '+d.myaw+'  hofs '+d.hofs+'\\n'+"
    "'System     free heap '+(d.heap/1024|0)+' kB  up '+d.up+'s';}"
    "var pT=0;function stopP(){if(pT){clearInterval(pT);pT=0}}"
    "var ws=null;function wc(){if(typeof WebSocket=='undefined')return;try{ws=new WebSocket('ws://'+location.host+'/ws')}catch(e){return}"
    "ws.onmessage=function(e){try{render(JSON.parse(e.data));nb=0;stopP()}catch(x){}};"
    "ws.onclose=function(){ws=null;if(!pT)pT=setInterval(tick,200)}};"
    "var lseq=0,lt=0;"
    "async function logt(){var q=await fetch('/log?since='+lseq);var t=await q.text();var k=t.indexOf('\\n');"
    "var hd=t.slice(0,k).split(' ');lseq=Number(hd[0].slice(1));var body=t.slice(k+1);"
    "if(body){var el=document.getElementById('log');el.textContent=(el.textContent+'\\n'+body).split('\\n').slice(-300).join('\\n');el.scrollTop=el.scrollHeight}"
    "document.getElementById('lgn').textContent=hd[1]+' dropped'}"
    "document.getElementById('fol').onchange=function(){if(lt){clearInterval(lt);lt=0}if(this.checked){lt=setInterval(logt,1000);logt()}};"
    "async function up(){var f=document.getElementById('fw').files[0];if(!f){return}"
    "var s=document.getElementById('otas');s.textContent='uploading '+(f.size>>10)+' kB...';"
    "try{var q=await fetch('/ota',{method:'POST',body:f});s.textContent=await q.text()}"
    "catch(e){s.textContent='upload dropped: '+e}"
    "setTimeout(function(){s.textContent='waiting for reboot...';},1500)}"
    "pT=setInterval(tick,200);wc();tick()"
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

/* Build the whole status document into buf(cap). Shared by /status.json and
 * the WebSocket push. jb() stops appending on overflow: the JSON degrades,
 * it cannot run past the buffer. */
static size_t build_json(char *buf, size_t cap)
{
    jb_t b = { buf, 0, cap };

    const hc_nav_t n = hc_solver_nav();
    const hc_solver_diag_t d = hc_solver_diag();

    jb(&b, "{\"ip\":\"%s\",\"up\":%lld",
       hc_wifi_ip(), (long long)(esp_timer_get_time() / 1000000LL));
    jb(&b, ",\"src\":\"%s\"",
       n.src == HC_SRC_GNSS ? "GNSS" : (n.src == HC_SRC_MAG ? "MAG" :
       (n.src == HC_SRC_EKF ? "EKF-hold" : "none")));
    jb(&b, ",\"valid\":%s,\"fix\":%s", n.valid ? "true" : "false",
       d.fix ? "true" : "false");
    jb_num(&b, "roll", n.roll_deg, 2);
    jb_num(&b, "pitch", n.pitch_deg, 2);
    jb_num(&b, "rot", n.rot_rads * HC_RAD2DEG, 2);
    jb_num(&b, "hdg_true", n.heading_true_deg, 2);
    jb_num(&b, "hdg_mag", n.heading_mag_deg, 2);
    /* The two needles: GNSS raw solved angle (float or fixed, published or not -
     * a float angle is still the honest direction the baseline points) and the
     * raw compass angle (magnetic north, before any gate). Both un-gated here;
     * the published values above stay the only navigation outputs. */
    jb_num(&b, "gnsshd", d.best_heading_deg, 2);
    jb_num(&b, "maghdg", d.mag_heading_raw_deg, 2);
    jb_num(&b, "magcalhd", d.mag_heading_cal_deg, 2);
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
        float sp[3] = { 0.0f, 0.0f, 0.0f };
        if (g_cfg.cal_running) {
            for (int i = 0; i < 3; i++) {
                sp[i] = g_cfg.cal_max[i] - g_cfg.cal_min[i];
                if (!isfinite(sp[i]) || sp[i] < 0.0f) {
                    sp[i] = 0.0f;
                }
            }
        }
        jb(&b, ",\"calrun\":%s,\"caln\":%lu,\"calspan\":[%.1f,%.1f,%.1f]",
           g_cfg.cal_running ? "true" : "false",
           (unsigned long)g_cfg.cal_n,
           (double)sp[0], (double)sp[1], (double)sp[2]);
    }

    /* ---- bench diagnostics: the lines the bench log prints, but on screen.
     * Each row answers one classic "why is there no heading" question. */
    jb(&b, ",\"gbaud\":%d,\"kbps\":[%.1f,%.1f],\"pct\":[%d,%d],"
           "\"nmea\":[%lu,%lu],\"ckerr\":[%lu,%lu]",
       (int)CONFIG_HC_GNSS_BAUD,
       (double)g_gnss[0].bus_kbps, (double)g_gnss[1].bus_kbps,
       g_gnss[0].bus_pct, g_gnss[1].bus_pct,
       (unsigned long)g_gnss[0].n_nmea, (unsigned long)g_gnss[1].n_nmea,
       (unsigned long)g_gnss[0].n_ckerr, (unsigned long)g_gnss[1].n_ckerr);
    {
        char m0[48] = "", m1[48] = "";
#if CONFIG_HC_GNSS_BACKEND_LC29HEA
        hc_lc29h_version(0, m0, sizeof m0);
        hc_lc29h_version(1, m1, sizeof m1);
#endif
        jb(&b, ",\"mod0\":\"%s\",\"mod1\":\"%s\"", m0, m1);
    }
    jb_num(&b, "bl", d.ext_baseline_m, 3);
    jb_num(&b, "acc", d.ext_acc_deg, 2);
    jb(&b, ",\"qual\":%d", d.ext_quality);
    jb(&b, ",\"gnssfixed\":%s,\"gnssscore\":%.0f,\"magscore\":%.0f,"
           "\"accshock\":%s,\"imuok\":%s,\"gnssreject\":%d,\"magreject\":%d",
       d.gnss_fixed ? "true" : "false", (double)d.gnss_score, (double)d.mag_score,
       d.acc_shock ? "true" : "false", d.imu_ok ? "true" : "false",
       d.gnss_reject, d.mag_reject);
    jb_num(&b, "gnssinnov", d.gnss_innov_deg, 2);
    jb_num(&b, "maginnov", d.mag_innov_deg, 2);
    {
        char ggate[72];
        size_t j = 0;
        for (const char *q = d.gnss_gate; q && *q && j < sizeof ggate - 1; q++) {
            ggate[j++] = (*q == '"' || *q == '\\' || (unsigned char)*q < 32) ? ' ' : *q;
        }
        ggate[j] = '\0';
        jb(&b, ",\"gnssgate\":\"%s\"", ggate);
    }
    {
        const hc_pps_stat_t *pa = hc_pps_status(0), *pb = hc_pps_status(1);
        jb(&b, ",\"pps\":[%d,%d]", pa->locked ? 1 : 0, pb->locked ? 1 : 0);
    }
    {
        const hc_sensor_stat_t *s = hc_sensors_status();
        jb_num(&b, "B", sqrtf(s->mag_last[0] * s->mag_last[0] +
                              s->mag_last[1] * s->mag_last[1] +
                              s->mag_last[2] * s->mag_last[2]), 1);
        /* Raw sensor vector: the jig sweep CSV and an offline ellipsoid fit
         * need the components, not just |B|. */
        jb_num(&b, "magx", s->mag_last[0], 2);
        jb_num(&b, "magy", s->mag_last[1], 2);
        jb_num(&b, "magz", s->mag_last[2], 2);
        jb_num(&b, "magT", s->mag_temp_c, 1);
        jb(&b, ",\"errs\":[%lu,%lu]",
           (unsigned long)s->n_imu_read_err, (unsigned long)s->n_mag_read_err);
        /* The compass chain's own vital signs, separate from raw |B| above:
         * bridge_off is the AMR zero-field offset measured by the SET/RESET
         * differential - a big one is sensor/mechanics, not geomagnetism. */
        jb(&b, ",\"magage\":%d,\"bvalid\":%s,\"bridge\":%.1f",
           d.mag_age_ms, s->bridge_valid ? "true" : "false",
           (double)sqrtf(s->bridge_off_uT[0] * s->bridge_off_uT[0] +
                         s->bridge_off_uT[1] * s->bridge_off_uT[1] +
                         s->bridge_off_uT[2] * s->bridge_off_uT[2]));
    }
    {
        /* gate = why the magnetic path refuses right now; "gate ok" = accepted. */
        char gate[72];
        if (!d.mag_gate[0]) {
            snprintf(gate, sizeof gate, "gate ok");
        } else {
            size_t j = 0;
            for (const char *p = d.mag_gate; *p && j < sizeof gate - 1; p++) {
                gate[j++] = (*p == '"' || *p == '\\' || (unsigned char)*p < 32)
                                ? ' ' : *p;
            }
            gate[j] = '\0';
        }
        jb(&b, ",\"gate\":\"%s\"", gate);
    }
    jb(&b, ",\"out\":[%lu,%lu,%lu],\"baud0183\":%lu",
       (unsigned long)hc_n2k_tx_frames(), (unsigned long)hc_n2k_tx_errors(),
       (unsigned long)hc_nmea0183_tx_lines(),
       (unsigned long)hc_nmea0183_baud());
    jb(&b, ",\"cfgbl\":%d,\"dec\":%.1f,\"myaw\":%.1f,\"hofs\":%.1f",
       (int)lroundf(g_cfg.baseline_m * 1000.0f),
       (double)g_cfg.declination_deg, (double)g_cfg.mag_yaw_deg,
       (double)g_cfg.heading_offset_deg);
    /* INTERNAL heap - the thing that actually OOMs this firmware. The total
     * (esp_get_free_heap_size) includes the 8 MB PSRAM and always looks safe. */
    jb(&b, ",\"heap\":%u",
       (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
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
        jb(&b, ",\"rssi\":%d,\"wifi\":\"%s\",\"udp\":\"%s (%u)\",\"hz\":%d",
           hc_wifi_rssi(), wdesc,
           s_udp_running ? "pushing" : "off", (unsigned)s_udp_port, s_push_hz);
        {
            char ota_desc[96] = "";
            hc_ota_report(ota_desc, sizeof ota_desc);
            jb(&b, ",\"ota\":\"%s\"", ota_desc);
        }
#if CONFIG_HC_ENABLE_MDNS
        {
            char host[HC_CFG_MDNS_MAX], mac[20];
            hc_cfg_mdns_host(host, sizeof host);
            hc_cfg_mac_str(mac, sizeof mac);
            jb(&b, ",\"url\":\"%s.local\",\"name\":\"%s\",\"mac\":\"%s\"",
               host, g_cfg.dev_name, mac);
        }
#else
        jb(&b, ",\"url\":\"\"");
#endif
    }
    jb(&b, "}");
    return b.n;
}

static esp_err_t handler_status_json(httpd_req_t *req)
{
    char *buf = malloc(2560);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        return ESP_FAIL;
    }
    const size_t len = build_json(buf, 2560);
    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, buf, (long)len);
    free(buf);
    s_hits++;
    return ESP_OK;
}

#if CONFIG_HTTPD_WS_SUPPORT
/* ------------------------------------------------------------- /ws push.
 * Polling cannot beat 1/RTT: one /status.json round trip measured 80-175 ms
 * over the phone AP, so no interval setting gets past ~10 Hz, and every poll
 * pays a fresh HTTP request. One WebSocket instead, pushed at 20 Hz: the
 * module solves at 10 Hz and the EKF republishes at 50 Hz, so 20 Hz is where
 * added smoothness is real rather than resampled. The page keeps plain
 * polling as fallback (old browser, ws dropped) so this can never strand
 * the only debug UI. */
static esp_timer_handle_t s_ws_timer;
static char s_ws_buf[2560];

static esp_err_t handler_ws(httpd_req_t *req)
{
    /* The page never sends frames on this socket - commands still go through
     * /cmd over plain HTTP - so there is nothing to read. */
    (void)req;
    return ESP_OK;
}

static void ws_push_cb(void *arg)
{
    (void)arg;
    if (!s_srv) {
        return;
    }
    static int sds[12];
    size_t n = sizeof sds / sizeof sds[0];
    httpd_get_client_list(s_srv, &n, sds);
    int live = 0;
    for (size_t i = 0; i < n; i++) {
        if (httpd_ws_get_fd_info(s_srv, sds[i]) == HTTPD_WS_CLIENT_WEBSOCKET) {
            live++;
        }
    }
    if (!live) {
        return;                       /* nobody looking: build nothing */
    }
    const size_t len = build_json(s_ws_buf, sizeof s_ws_buf);
    if (!len) {
        return;
    }
    httpd_ws_frame_t pkt = { 0 };
    pkt.final   = 1;
    pkt.type    = HTTPD_WS_TYPE_TEXT;
    pkt.payload = (uint8_t *)s_ws_buf;
    pkt.len     = len;
    for (size_t i = 0; i < n; i++) {
        if (httpd_ws_get_fd_info(s_srv, sds[i]) != HTTPD_WS_CLIENT_WEBSOCKET) {
            continue;
        }
        /* Half-dead clients (phone tab frozen, Wi-Fi drop without a close
         * frame) otherwise wedge the single httpd task inside an infinite
         * blocking send to a black-holed TCP window - the entire Web UI then
         * accepts connections but answers nothing (observed in the field).
         * With a send timeout the session send fails fast, and esp_http_server
         * deletes the session itself (httpd_main.c on sess_process error). */
        struct timeval tv = { .tv_sec = 1, .tv_usec = 500000 };
        setsockopt(sds[i], SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);
        const esp_err_t e = httpd_ws_send_frame_async(s_srv, sds[i], &pkt);
        if (e != ESP_OK) {
            static int64_t s_last_ws_err_us;
            const int64_t now = esp_timer_get_time();
            if (now - s_last_ws_err_us > 5000000LL) {
                s_last_ws_err_us = now;
                ESP_LOGW(TAG, "ws send to fd %d failed (%s) - dropping that client",
                         sds[i], esp_err_to_name(e));
            }
        }
    }
}
#endif

void hc_web_set_push_hz(int hz)
{
    if (hz < 0) {
        hz = 0;
    }
    if (hz > 50) {
        hz = 50;                /* above this the frames are fiction anyway:
                                 * the module only solves 10 Hz */
    }
    s_push_hz = hz;
#if CONFIG_HTTPD_WS_SUPPORT
    if (s_ws_timer) {
        esp_timer_stop(s_ws_timer);
        if (hz > 0) {
            esp_timer_start_periodic(s_ws_timer, 1000000 / (uint64_t)hz);
        }
    }
#endif
}

int hc_web_push_hz(void)
{
    return s_push_hz;
}

/* --------------------------------------------------------------- /log tail
 * Text protocol: first line "#<next_seq> <dropped>", then the raw captured
 * lines. The page asks again with since=next_seq, so follow-mode costs one
 * small delta per second instead of re-sending the whole ring. */
static esp_err_t handler_log(httpd_req_t *req)
{
    char *buf = malloc(3200);
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        return ESP_FAIL;
    }
    uint32_t since = 0, next = 0;
    const size_t ql = httpd_req_get_url_query_len(req);
    if (ql > 0 && ql < 64) {
        char q[64];
        if (httpd_req_get_url_query_str(req, q, sizeof q) == ESP_OK) {
            const char *p = strstr(q, "since=");
            if (p) {
                since = (uint32_t)strtoul(p + 6, NULL, 10);
            }
        }
    }
    size_t n = hc_log_tail(since, buf + 48, 3152, &next);
    const int h = snprintf(buf, 48, "#%lu %lu\n", (unsigned long)next,
                           (unsigned long)hc_log_dropped());
    /* Close the gap between header and body: leaving it uninitialized sent a
     * strip of heap garbage as the first line of every /log response. */
    memmove(buf + h, buf + 48, n);
    n = (size_t)h + n;
    httpd_resp_set_type(req, "text/plain");
    httpd_resp_set_hdr(req, "Cache-Control", "no-store");
    httpd_resp_send(req, buf, (long)n);
    free(buf);
    return ESP_OK;
}
/* --------------------------------------------------------------- /ota POST
 * Raw firmware image as the request body (the page posts the chosen file).
 * All the interesting failure handling lives in hc_ota.c: an interrupted or
 * invalid upload never touches the running slot. */
static esp_err_t handler_ota(httpd_req_t *req)
{
    return hc_ota_handle_upload(req);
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
    char line[512];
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
    cfg.max_uri_handlers = 8;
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
        { .uri = "/log",         .method = HTTP_GET, .handler = handler_log },
        { .uri = "/ota",         .method = HTTP_POST, .handler = handler_ota },
#if CONFIG_HTTPD_WS_SUPPORT
        { .uri = "/ws", .method = HTTP_GET, .handler = handler_ws, .is_websocket = true },
#endif
    };
    for (size_t i = 0; i < sizeof uris / sizeof uris[0]; i++) {
        httpd_register_uri_handler(s_srv, &uris[i]);
    }
#if CONFIG_HTTPD_WS_SUPPORT
    {
        s_push_hz = (g_cfg.ws_push_hz <= 50) ? (int)g_cfg.ws_push_hz : 20;
        static const esp_timer_create_args_t ta = { .callback = ws_push_cb,
                                                    .name = "ws_push" };
        if (esp_timer_create(&ta, &s_ws_timer) == ESP_OK && s_push_hz > 0) {
            esp_timer_start_periodic(s_ws_timer, 1000000 / (uint64_t)s_push_hz);
        }
    }
#endif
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
#if CONFIG_HTTPD_WS_SUPPORT
        if (s_ws_timer) {
            esp_timer_stop(s_ws_timer);
            esp_timer_delete(s_ws_timer);
            s_ws_timer = NULL;
        }
#endif
        httpd_stop(s_srv);
        s_srv = NULL;
    }
}
