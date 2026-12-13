/**
 * hc_web.c — the browser view of a HybridCompass on the bench.
 *
 * Deliberately small: one HTML page, one JSON endpoint, one command endpoint.
 * The page polls /status.json once a second, which keeps the rendering honest
 * (no server push, no websockets, no extra RAM).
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
#include "esp_timer.h"
#include "sdkconfig.h"

#include "gnss_rx.h"
#include "hc_cfg.h"
#include "hc_cmd.h"
#include "hc_pps.h"
#include "hc_types.h"
#include "hc_web.h"
#include "hc_wifi.h"
#include "imu_mag.h"
#include "nav_out.h"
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
static const char PAGE[] =
    "<!doctype html><html><head><meta charset='utf-8'>"
    "<meta name='viewport' content='width=device-width,initial-scale=1'>"
    "<title>HybridCompass</title><style>"
    "body{font:14px/1.5 system-ui,sans-serif;margin:1.2em;background:#101418;color:#dde}"
    "h1{font-size:1.15em;margin:0 0 .3em}h2{font-size:1em;margin:1.1em 0 .3em;color:#8fc}"
    "table{border-collapse:collapse;width:100%;max-width:940px}"
    "td,th{padding:.16em .5em;border-bottom:1px solid #2a3138;text-align:right}"
    "th{color:#9ab;font-weight:600}td.l,th.l{text-align:left}"
    ".ok{color:#5d5}.bad{color:#f66}.dim{color:#789}"
    "pre{background:#0a0e12;padding:.5em;white-space:pre-wrap;border:1px solid #2a3138}"
    "input{width:72%;padding:.3em}</style></head><body>"
    "<h1>HybridCompass <span class=dim id=id></span></h1>"
    "<div id=hdg style='font-size:1.7em'></div><div class=dim id=why>connecting...</div>"
    "<div id=pos class=dim></div>"
    "<h2>Solution quality</h2><table id=sol></table>"
    "<h2>Attitude and sensors</h2><table id=att></table>"
    "<h2>Raw angles &#8212; one row per sensor (debug)</h2>"
    "<div class=dim>Ungated, unblended, no mounting offset: what each sensor actually measured. The GNSS row is the carrier-phase baseline search's best candidate <b>even while the solution is only float and no heading is published</b>. 'GNSS - compass' is the mounting-offset question in a single number - the same one the ALIGN: log line prints.</div>"
    "<table id=raw></table>"
    "<h2>Satellites &#8212; per-satellite look angles</h2>"
    "<div class=dim>0x01 0x30 NAV-SVINFO. El = elevation 0-90 deg. Az = azimuth 0-360 deg clockwise from TRUE NORTH (ENU): the receiver computes it from its position and the broadcast ephemerides, so it is a sky position and NOT an angle in the antenna's own frame. Compare it with a compass heading only after adding the mounting offset - the antenna axes and true north are two different frames.</div><table id=sv></table>"
    "<h2>Command</h2><form onsubmit='return go()'>"
    "<input id=c placeholder='STAT | CFG | SV | SET L=730 | TLM HOST=192.168.1.20 PORT=18100 RATE=5 ON'>"
    "<button>send</button></form><pre id=o>ready</pre><script>"
    "function f(v,n){if(v===null||v===undefined||!isFinite(v)){return 'nan'}return Number(v).toFixed(n)}"
    "function yn(v){return v?'<span class=ok>yes</span>':'<span class=bad>no</span>'}"
    "function row(a){var s='<tr>',i;for(i=0;i<a.length;i++){s+=(i%2?'<td>':'<td class=l>')+a[i]+'</td>'}return s+'</tr>'}"
    "function head(a){var s='<tr>',i;for(i=0;i<a.length;i++){s+=(i%2?'<th>':'<th class=l>')+a[i]+'</th>'}return s+'</tr>'}"
    "async function go(){var q=await fetch('/cmd?c='+encodeURIComponent(document.getElementById('c').value));document.getElementById('o').textContent=await q.text();return false}"
    "var nbad=0;"
    "async function tick(){var d;try{var q=await fetch('/status.json');d=await q.json()}catch(e){nbad++;document.getElementById('why').innerHTML='<span class=bad>no data from the device</span> ('+nbad+' fetch failed - check the radio link: NET)';return}nbad=0;"
    "document.getElementById('id').textContent=d.id+' at '+d.ip+', up '+d.up+'s';"
    "document.getElementById('hdg').innerHTML='HDG '+f(d.hdg_true,2)+'&#176; true <span class=dim>/</span> '+f(d.hdg_mag,2)+'&#176; mag';"
    "document.getElementById('why').innerHTML=(d.valid?'<span class=ok>heading published</span>':'<span class=bad>OUTPUT SUPPRESSED</span>')+' &nbsp; src='+d.src+' &nbsp; rms='+f(d.rms,4)+' cyc';"
    "function pc(p){if(p===null||p===undefined)return '<span class=bad>no fix</span>';return Number(p[0]).toFixed(6)+', '+Number(p[1]).toFixed(6)+' &#8212; alt '+f(p[2],1)+' m MSL ('+f(p[3],1)+' m ell) &#177; '+f(p[4],1)+' m h / '+f(p[5],1)+' m v, '+p[6]+' ms old';}"
    "document.getElementById('pos').innerHTML='antenna 1 (aft/stern) '+pc(d.posa)+'<br>antenna 2 (bow) '+pc(d.posb)+(d.f2f===null||d.f2f===undefined?'':'<br><span class=dim>fix-to-fix '+f(d.f2f[0],2)+' m apart, bearing '+f(d.f2f[1],1)+' deg &#8212; code-level noise between two independent fixes, NOT the baseline: two code fixes on a 0.73 m baseline sit metres apart, which is why the heading comes from carrier phase</span>')+(d.posa===null&&d.posb===null?' <span class=bad>(the 0183 port stays silent)</span>':'');"
    "document.getElementById('sol').innerHTML=row(['fix',yn(d.fix),'published',yn(d.valid),'nsat/ndd',d.nsat+'/'+d.ndd])+row(['rms [cyc]',f(d.rms,4),'dd sigma [cyc]',f(d.dds,4),'worst resid [cyc]',f(d.worst,4)])+row(['channel funnel',d.funnel.join(' > '),'inliers',d.nin,'rejected',d.nout]);"
    "document.getElementById('att').innerHTML=row(['roll',f(d.roll,2),'pitch',f(d.pitch,2),'yaw rate',f(d.rot,3),'compass heading',f(d.maghdg,2)])+row(['|B| [uT]',f(d.B,1),'mag temp [C]',f(d.magT,1),'mag cal',d.magcal,'imu/mag errors',d.imuerr+'/'+d.magerr])+row(['PPS ant1',d.pps1,'PPS ant2',d.pps2,'skew [ns]',d.skew,'wifi',d.wifi+' '+d.rssi+' dBm','udp',d.udp]);"
    "document.getElementById('raw').innerHTML=row(['GNSS carrier phase',f(d.gnsshd,2)+'&#176; true','state',d.fix?'<span class=ok>FIXED</span>':'<span class=bad>float, no fix</span>','pitch',f(d.gnsspt,2)+'&#176;'])"
    "+row(['  search rms',f(d.rms,4)+' cyc','2nd best',f(d.gnss2rms,4)+' cyc','separated by',f(d.gnss2sep,0)+'&#176;'])"
    "+row(['  last accepted AR fix',f(d.gnssar,2)+'&#176;','sample age',d.gnssage+' ms','sats used',d.nsat])"
    "+row(['  pairing',d.pairwhy,'epoch offset [ms]',f(d.pairdt,1),'channels a1/a2',(d.pairch||[]).join(' / '),'epoch pairs/refused',(d.paircnt||[]).join(' / ')])"
    "+row(['  NAV time of the two receivers differs by',f(d.itowdiff,3)+' s','rawx epochs differ by',f(d.pairdt,1)+' ms','if NAV agrees but rawx does not, the fix is the 1PPS wires','',''])"
    "+row(['  pairing key',d.pairkey,'1PPS edge offset [ms]',f(d.pairpps,3),'1PPS second diff',(d.pairedge===undefined?'':d.pairedge)])"
    "+row(['  a1 epoch base follows its 1PPS',(d.pairlock||[])[0]?'yes':'NO','a2',(d.pairlock||[])[1]?'yes':'NO','ok/bad checks a1',(d.pairlok||[]).join('/')+' ok, '+(d.pairlbad||[]).join('/')+' bad','residual a1/a2 [ms]',(d.pairresid||[]).map(function(v){return f(v,1)}).join(' / ')])"
    "+row(['  receiver UART load a1/a2',(d.gnsskbps||[]).join(' / ')+' kB/s','share of the line',(d.gnssbus||[]).join(' / ')+' %','line rate',d.gnssbaud+' bps','',''])"
    "+row(['Magnetometer',f(d.maghdg,2)+'&#176; MAGNETIC','declination',f(d.magdec,1)+'&#176;','= true',f(d.maghdgtrue,2)+'&#176;'])"
    "+row(['  |B|',f(d.B,1)+' uT','cal',d.magcal,'sample age',d.magage+' ms'])"
    "+row(['GNSS - compass',f(d.hdgdiff,1)+'&#176;','computed from',d.gnssbasis,'imu age',d.imuage+' ms'])"
    "+row(['  to align: rotate the module, or','SET MYAW='+f(-d.hdgdiff,1),'(NVS key myaw)','','','']);"
    "var t=head(['SV','El','Az','C/N0','SNR','lock','signal','carr frac']),i;"
    "if(!d.svs||!d.svs.length){t+=row(['no rows: the receiver sent no look angles','-','check STAT: raw=/geo=',d.nchan||0,'-','-','-','-'])}"
    "else{for(i=0;i<d.svs.length;i++){var v=d.svs[i];t+=row([v[0],v[1],v[2],v[3],v[4],v[5],v[6],f(v[7],4)])}}"
    "document.getElementById('sv').innerHTML=t}"
    "setInterval(tick,1000);tick()"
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

/* One receiver's own fix as a JSON array: lat, lon, hMSL, hEll, hAcc, vAcc, age_ms.
 * null when that receiver has no fix - never a plausible-looking zero. */
static void jb_posarr(jb_t *b, const char *key, bool have, const hd_pos_t *p, int age)
{
    if (!have) { jb(b, ",\"%s\":null", key); return; }
    jb(b, ",\"%s\":[%.7f,%.7f,%.1f,%.1f,%.1f,%.1f,%d]", key,
       p->lat_deg, p->lon_deg, (double)p->hmsl_m, (double)p->alt_m,
       (double)p->hacc_m, (double)p->vacc_m, age);
}

static esp_err_t handler_status_json(httpd_req_t *req)
{
    size_t cap = 4096;
    char *buf = NULL;
    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) > (16u << 10)) {
        buf = heap_caps_malloc(8192, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (buf) {
            cap = 8192;
        }
    }
    if (!buf) {
        buf = malloc(cap);
    }
    if (!buf) {
        httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "no memory");
        return ESP_FAIL;
    }

    const hc_nav_t n = hc_solver_nav();
    const hc_solver_diag_t d = hc_solver_diag();
    const hc_sensor_stat_t *s = hc_sensors_status();
    const hc_pps_stat_t *p1 = hc_pps_status(0), *p2 = hc_pps_status(1);
    jb_t b = { buf, 0, cap };

    jb(&b, "{\"id\":\"%s\",\"ip\":\"%s\",\"up\":%lld",
       hc_cmd_version_string(), hc_wifi_ip(),
       (long long)(esp_timer_get_time() / 1000000LL));
    jb(&b, ",\"src\":\"%s\"",
       n.src == HC_SRC_GNSS ? "GNSS" : (n.src == HC_SRC_MAG ? "MAG" :
       (n.src == HC_SRC_EKF ? "EKF-hold" : "none")));
    jb(&b, ",\"valid\":%s,\"fix\":%s,\"magvalid\":%s,\"decset\":%s",
       n.valid ? "true" : "false", d.fix ? "true" : "false",
       n.mag_valid ? "true" : "false", n.declination_set ? "true" : "false");
    jb_num(&b, "hdg_true", n.heading_true_deg, 2);
    jb_num(&b, "hdg_mag", n.heading_mag_deg, 2);
    jb_num(&b, "roll", n.roll_deg, 2);
    jb_num(&b, "pitch", n.pitch_deg, 2);
    jb_num(&b, "rot", n.rot_rads * HC_RAD2DEG, 3);
    jb_num(&b, "rms", d.rms_cycles, 4);
    jb_num(&b, "dds", d.dd_sigma_cycles, 4);
    jb_num(&b, "worst", d.worst_res_cycles, 4);
    jb(&b, ",\"nsat\":%d,\"ndd\":%d,\"nchan\":%d,\"nin\":%d,\"nout\":%d",
       d.n_sat, d.n_dd, d.n_chan_in, d.n_inlier, d.n_outlier);
    jb(&b, ",\"funnel\":[%d,%d,%d,%d,%d]",
       d.n_chan_in, d.n_snr_ok, d.n_pair_ok, d.n_geo_ok, d.n_elev_ok);
    jb_num(&b, "maghdg", d.mag_heading_raw_deg, 2);
    /* Raw angle of every sensor, separately, with its age. Nothing here is gated,
     * blended or mounting-corrected: the GNSS number is the baseline search's best
     * candidate even while the solution is only FLOAT and the heading output is
     * suppressed - which is exactly what you need when compass and baseline
     * disagree. These are NOT outputs; hdg_true above is the only published one. */
    jb_num(&b, "gnsshd", d.best_heading_deg, 2);
    jb_num(&b, "gnsspt", d.best_pitch_deg, 2);
    jb_num(&b, "gnss2rms", d.second_rms_cycles, 4);
    jb_num(&b, "gnss2sep", d.second_sep_deg, 0);
    jb_num(&b, "gnssar", d.accepted_fix_deg, 2);
    jb_num(&b, "magdec", g_cfg.declination_deg, 1);
    jb_num(&b, "maghdgtrue", isfinite(d.mag_heading_raw_deg)
             ? hc_wrap360f(d.mag_heading_raw_deg + g_cfg.declination_deg) : NAN, 2);
    /* Same rule as the ALIGN: log line - prefer the last AR-confirmed fix, and
     * report which of the two the difference was computed from. */
    {
        const float g = isfinite(d.accepted_fix_deg) ? d.accepted_fix_deg
                                                      : d.best_heading_deg;
        jb_num(&b, "hdgdiff", (isfinite(g) && isfinite(d.mag_heading_raw_deg))
                 ? hc_wrap180f(g - hc_wrap360f(d.mag_heading_raw_deg
                                               + g_cfg.declination_deg)) : NAN, 1);
        jb(&b, ",\"gnssbasis\":\"%s\"",
           isfinite(d.accepted_fix_deg) ? "accepted fix" : "best candidate");
    }
    {   /* Why there is (or is not) a GNSS angle at all. */
        hc_pair_diag_t pd;
        hc_gnss_pair_diag(&pd);
        jb(&b, ",\"pairwhy\":\"%s\"", pd.why);
        jb(&b, ",\"pairkey\":\"%s\",\"pairpps\":%.3f,\"pairedge\":%ld,"
               "\"pairlock\":[%d,%d],\"pairlok\":[%lu,%lu],\"pairlbad\":[%lu,%lu],"
               "\"pairresid\":[%.1f,%.1f],\"pairemit\":[%.0f,%.0f]",
           pd.used_pps ? "1PPS" : "none",
           (double)pd.dt_pps_ms, pd.edge_diff,
           pd.lock1 ? 1 : 0, pd.lock2 ? 1 : 0,
           (unsigned long)pd.lock_ok1, (unsigned long)pd.lock_ok2,
           (unsigned long)pd.lock_bad1, (unsigned long)pd.lock_bad2,
           (double)pd.resid1_ms, (double)pd.resid2_ms,
           (double)pd.emit1_ms, (double)pd.emit2_ms);
        jb(&b, ",\"pairdt\":%d,\"pairage1\":%d,\"pairage2\":%d,\"pairch\":[%d,%d],\"paircnt\":[%lu,%lu]"
           , (int)(pd.dt_s * 1000.0), pd.age1_ms, pd.age2_ms,
           pd.n_chan1, pd.n_chan2,
           (unsigned long)pd.n_ok, (unsigned long)pd.n_fail);
    }
    {   /* Do the two receivers agree on the time at which they measured?
         * itowdiff = difference of their NAV time bases; pairdt = difference of
         * their rawx epoch stamps. pairdt != 0 with itowdiff ~ 0 means the rawx
         * epoch base is per-receiver, and the carrier phases simply are not
         * simultaneous - the fix is the 1PPS lines, not the firmware. */
        hd_pos_t p0, p1;
        int ag0 = 0, ag1 = 0;
        if (hc_gnss_position(0, &p0, 0, &ag0) && hc_gnss_position(1, &p1, 0, &ag1)) {
            jb_num(&b, "itowdiff",
                   (float)((double)p1.itow_ms / 1000.0 - (double)p0.itow_ms / 1000.0), 3);
        } else {
            jb(&b, ",\"itowdiff\":null");
        }
    }
    jb(&b, ",\"gnssbaud\":%d,\"gnsskbps\":[%.1f,%.1f],\"gnssbus\":[%d,%d]",
       (int)CONFIG_HC_GNSS_BAUD,
       (double)g_gnss[0].bus_kbps, (double)g_gnss[1].bus_kbps,
       g_gnss[0].bus_pct, g_gnss[1].bus_pct);
    jb(&b, ",\"gnssevals\":%d,\"gnssage\":%d,\"magage\":%d,\"imuage\":%d",
       d.n_eval, d.gnss_age_ms, d.mag_age_ms, d.imu_age_ms);
    {
        /* Position of EACH receiver's own fix (NAV-POSLLH), both antennas. Shown on
         * the page as two rows because the two modules are separate receivers with
         * separate antennas and separate code-level fixes.
         *
         * 'f2f' is the offset between those two fixes. It is a DIAGNOSTIC, not the
         * baseline: on a 0.73 m bench baseline the two code-level fixes sit metres
         * apart, which is exactly why the heading comes from carrier phase and not
         * from subtracting coordinates. Both are published even while the heading
         * itself is suppressed: coordinates are not a heading. */
        hd_pos_t pa, pb;
        int agea = 0, ageb = 0;
        const bool ha = hc_gnss_position(0, &pa, 0, &agea);
        const bool hb = hc_gnss_position(1, &pb, 0, &ageb);
        if (ha) {
            jb_num(&b, "lat", (float)pa.lat_deg, 7);
            jb_num(&b, "lon", (float)pa.lon_deg, 7);
            jb_num(&b, "alt", pa.hmsl_m, 1);
            jb_num(&b, "acc", pa.hacc_m, 1);
            jb(&b, ",\"posage\":%d", agea);
        } else {
            jb(&b, ",\"lat\":null,\"posage\":-1");
        }
        jb_posarr(&b, "posa", ha, &pa, agea);
        jb_posarr(&b, "posb", hb, &pb, ageb);
        if (ha && hb) {
            /* Local ENU between the two fixes - flat earth is exact enough over a
             * few metres, and anything larger is a fault, not a baseline. */
            const double lat0 = (pa.lat_deg + pb.lat_deg) * 0.5;
            const double dn = (pb.lat_deg - pa.lat_deg) * 111320.0;
            const double de = (pb.lon_deg - pa.lon_deg) * 111320.0
                            * cos(lat0 * 0.0174532925199433);
            float brg = (float)(atan2(de, dn) * 57.29577951308232);
            if (brg < 0.0f) brg += 360.0f;
            jb(&b, ",\"f2f\":[%.2f,%.1f]", (double)sqrt(dn * dn + de * de), (double)brg);
        } else {
            jb(&b, ",\"f2f\":null");
        }
    }
    jb_num(&b, "B", sqrtf(s->mag_last[0] * s->mag_last[0] +
                          s->mag_last[1] * s->mag_last[1] +
                          s->mag_last[2] * s->mag_last[2]), 1);
    jb_num(&b, "magT", s->mag_temp_c, 1);
    jb(&b, ",\"magcal\":\"%s\",\"imuerr\":%lu,\"magerr\":%lu",
       g_cfg.mag_calibrated ? "stored" : (g_cfg.cal_running ? "RUNNING" : "none"),
       (unsigned long)s->n_imu_read_err, (unsigned long)s->n_mag_read_err);
    jb(&b, ",\"pps1\":\"%lu edges / %ld ns\",\"pps2\":\"%lu edges / %ld ns\",\"skew\":%ld",
       (unsigned long)p1->n_edges, (long)p1->jitter_ns,
       (unsigned long)p2->n_edges, (long)p2->jitter_ns, (long)p1->skew_ns);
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

    /* Satellite rows straight out of the last paired epoch of antenna 0. A static
     * hc_epoch_t is ~5 kB and must not sit on the httpd task stack. */
    static hc_epoch_t ep;
    jb(&b, ",\"svs\":[");
    if ((hc_gnss_snapshot(0, &ep) && ep.ngeo > 0) || hc_gnss_snapshot(1, &ep)) {
        for (int i = 0; i < ep.ngeo; i++) {
            int snr = 0, lock = 0;
            unsigned sig = 0;
            float carr = NAN;
            for (int j = 0; j < ep.nchan; j++) {
                if (ep.chan[j].key == ep.geo[i].key) {
                    snr = ep.chan[j].snr;
                    lock = ep.chan[j].lock;
                    sig = ep.chan[j].sig;
                    carr = ep.chan[j].carr_frac;
                    break;
                }
            }
            jb(&b, "%s[%u,%d,%d,%u,%u,%u,\"%04X\",", i ? "," : "",
               ep.geo[i].key, ep.geo[i].elev, ep.geo[i].azim, ep.geo[i].cno,
               snr, lock, sig);
            jb_num(&b, NULL, carr, 5);
            jb(&b, "]");
        }
    }
    jb(&b, "]}");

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

    char *rep = malloc(HC_CMD_REPLY_MAX);
    if (!rep) {
        rep = heap_caps_malloc(HC_CMD_REPLY_MAX, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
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
