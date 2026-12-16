"""Generate standalone interactive WebGL 3D exploded & 3-mode showcase for Y3-Final v2 Enclosure."""
import os
import json

BUNDLE_PATH = r"C:\Users\HP\.gemini\antigravity\brain\fb63e795-d918-4504-b984-0ea1b7a4fd52\scratch\y3_webgl_bundle.json"
OUT_HTML = r"D:\Work\LowPriceCompass\mechanical\y3_enclosure\y3_enclosure_3d_guide.html"

bundle = json.load(open(BUNDLE_PATH, "r", encoding="utf-8"))
bundle_json = json.dumps({"names": bundle["names"], "b64": bundle["b64"]})
params_json = json.dumps(bundle["params"])

HTML_TEMPLATE = r"""<!DOCTYPE html>
<html lang="zh-CN">
<head>
  <meta charset="UTF-8" />
  <meta name="viewport" content="width=device-width, initial-scale=1.0" />
  <title>LowPriceCompass Y3-Final v2 隐形水翼外壳 · 1:1 FreeCAD 交互式 3D 与爆炸图</title>
  <style>
    :root {
      --bg: #0b1120; --card: #131c31; --border: #263554; --fg: #f1f5f9;
      --muted: #94a3b8; --accent: #0ea5e9; --orange: #f97316;
    }
    * { box-sizing: border-box; }
    body { margin: 0; padding: 10px; background: var(--bg); color: var(--fg); font-family: system-ui, "Microsoft YaHei", sans-serif; user-select: none; }
    .wrap { max-width: 1560px; margin: 0 auto; display: flex; flex-direction: column; gap: 10px; }
    .bar { background: var(--card); border: 1px solid var(--border); border-radius: 12px; padding: 12px 14px; display: flex; flex-wrap: wrap; justify-content: space-between; align-items: center; gap: 10px; }
    .bar h1 { margin: 0; font-size: 16px; }
    .bar p { margin: 3px 0 0; font-size: 12px; color: var(--muted); }
    .grid { display: grid; grid-template-columns: 1fr 360px; gap: 10px; }
    @media (max-width: 1050px) { .grid { grid-template-columns: 1fr; } }
    .viewport { position: relative; height: 640px; background: #0f172a; border: 1px solid var(--border); border-radius: 12px; overflow: hidden; cursor: grab; }
    .viewport:active { cursor: grabbing; }
    canvas { position: absolute; inset: 0; width: 100%; height: 100%; display: block; }
    #hud { pointer-events: none; }
    .panel { background: var(--card); border: 1px solid var(--border); border-radius: 12px; padding: 12px; display: flex; flex-direction: column; gap: 10px; }
    .sec { background: #0d1526; border: 1px solid #1e2d48; border-radius: 9px; padding: 10px; display: flex; flex-direction: column; gap: 8px; }
    .sec-title { font-size: 12px; font-weight: 700; color: #e2e8f0; display: flex; justify-content: space-between; align-items: center; }
    .btn-row { display: grid; grid-template-columns: repeat(3, 1fr); gap: 6px; }
    .btn-row-2 { display: grid; grid-template-columns: repeat(2, 1fr); gap: 6px; }
    button { background: #162238; color: var(--fg); border: 1px solid var(--border); border-radius: 7px; padding: 7px 8px; font-size: 12px; font-weight: 600; cursor: pointer; transition: 0.15s; }
    button:hover { border-color: var(--accent); opacity: 0.92; }
    button.active { background: var(--accent); color: #fff; border-color: var(--accent); }
    input[type="range"] { width: 100%; accent-color: var(--accent); cursor: pointer; }
    .cam-bar { position: absolute; left: 10px; bottom: 10px; display: flex; flex-wrap: wrap; gap: 6px; z-index: 10; }
    .legend { position: absolute; left: 10px; top: 10px; display: flex; flex-wrap: wrap; gap: 6px; pointer-events: none; }
    .chip { font-size: 11px; padding: 4px 8px; border-radius: 6px; background: rgba(15, 23, 42, 0.88); border: 1px solid var(--border); }
    .spec-grid { display: grid; grid-template-columns: 1fr 1fr; gap: 6px; font-size: 11px; }
    .kv { background: #131f36; padding: 6px 8px; border-radius: 6px; border: 1px solid #1e2e4a; }
    .kv b { display: block; color: #38bdf8; font-family: ui-monospace, Consolas, monospace; font-size: 12px; margin-top: 2px; }
    label.chk { display: flex; align-items: center; gap: 6px; font-size: 12px; cursor: pointer; color: #cbd5e1; }
  </style>
</head>
<body>
<div class="wrap">
  <div class="bar">
    <div>
      <h1>LowPriceCompass · Y3-Final v2 隐形水翼外壳 1:1 原生 FreeCAD 3D 交互与爆炸图</h1>
      <p>路线 3 共模架构（Core + Bow 100% 同模上下壳 + 居中中空刀锋底梁 + 底部 IP68 M8 8芯航插 + 全无磁紧固） · 左键旋转 · 滚轮缩放 · 右键平移</p>
    </div>
    <div style="display:flex;gap:8px;flex-wrap:wrap;">
      <button id="btnExplodeQuick">💥 一键爆炸分解</button>
      <button id="btnXrayQuick">🔍 透视内部 PCB/天线</button>
      <button id="btnReset">重置视角</button>
    </div>
  </div>

  <div class="grid">
    <div class="viewport" id="vp">
      <canvas id="gl"></canvas>
      <canvas id="hud"></canvas>
      <div class="legend">
        <span class="chip">⚪ 抗UV陶瓷白 ASA 上壳 (零顶/侧孔)</span>
        <span class="chip">🟠 抗UV安全橙 ASA 前缘嵌条</span>
        <span class="chip">🩵 侧翼冰蓝/暖黄 PC 导光条</span>
        <span class="chip">⬛ 深海岩板灰下舱与中空刀锋底梁</span>
      </div>
      <div class="cam-bar">
        <button data-cam="hero">✈️ 双舱英雄视角</button>
        <button data-cam="standalone">🧭 单机特写</button>
        <button data-cam="under">🔌 仰视M8藏线与压板</button>
        <button data-cam="internal">🔬 内部PCB/天线净空</button>
        <button data-cam="top">📐 俯视菱形比例</button>
      </div>
    </div>

    <div class="panel">
      <div class="sec">
        <div class="sec-title"><span>1. 三种模块化使用形态切换（路线 3 共模）</span></div>
        <div class="btn-row">
          <button id="mDual" class="active">⛵ 双舱一体杆</button>
          <button id="mSingle">🧭 单机核心舱</button>
          <button id="mSplit">📡 分体长基线</button>
        </div>
        <div id="modeNote" style="font-size:11px;color:var(--muted);line-height:1.5;">
          双舱合体态：船尾 Core Pod + 船首 Bow Pod 100% 共模锁固于居中刀锋中空底梁，1"-14 桅杆底座绝对居中，8 芯 M8 线全隐藏。
        </div>
      </div>

      <div class="sec">
        <div class="sec-title">
          <span>2. 整机多层级爆炸展开</span>
          <span id="lblExp" style="font-family:monospace;color:#38bdf8;">0%</span>
        </div>
        <input id="rngExp" type="range" min="0" max="100" value="0" />
        <div class="btn-row-2">
          <label class="chk"><input id="chkXray" type="checkbox" /> 隐藏白壳/盖板透视内部</label>
          <label class="chk"><input id="chkEdges" type="checkbox" checked /> 显示 B-Rep 特征折线</label>
        </div>
      </div>

      <div class="sec">
        <div class="sec-title"><span>3. 侧翼细缝状态导光条演示</span></div>
        <div class="btn-row">
          <button id="ledRtk" class="active">🩵 RTK 真北固定</button>
          <button id="ledHdg">🟡 磁惯航向有效</button>
          <button id="ledDual">✨ 冰蓝+暖黄双色</button>
        </div>
      </div>

      <div class="sec">
        <div class="sec-title"><span>4. Y3-Final v2 锁定结构参数快照</span></div>
        <div class="spec-grid">
          <div class="kv">单体水翼外包络<b id="spPod">250×104×30 mm</b></div>
          <div class="kv">合体天线基线<b id="spBase">350.0 mm (可调)</b></div>
          <div class="kv">居中中空刀锋底梁<b id="spRail">720×60×14 mm</b></div>
          <div class="kv">全套零干涉校验<b>19/19 = 0.00 mm³</b></div>
          <div class="kv">防水与接口规范<b>IP68 M8 8芯底出</b></div>
          <div class="kv">紧固件无磁红线<b>PA66 / H62 / 钛</b></div>
        </div>
      </div>
    </div>
  </div>
</div>

<script>
(() => {
  const CAD_BUNDLE = __BUNDLE_JSON__;
  const PARAMS = __PARAMS_JSON__;

  document.getElementById("spPod").textContent = `${PARAMS.pod_len}×${PARAMS.pod_wid}×${PARAMS.pod_h} mm`;
  document.getElementById("spBase").textContent = `${PARAMS.baseline.toFixed(1)} mm (可调)`;
  document.getElementById("spRail").textContent = `${PARAMS.rail_len}×${PARAMS.rail_wid}×${PARAMS.rail_h} mm`;

  const vp = document.getElementById("vp");
  const glCanvas = document.getElementById("gl");
  const hudCanvas = document.getElementById("hud");
  const gl = glCanvas.getContext("webgl", { antialias: true, alpha: false });
  const hud = hudCanvas.getContext("2d");

  const M4 = {
    ident: () => new Float32Array([1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]),
    mul: (a, b) => {
      const o = new Float32Array(16);
      for (let j = 0; j < 4; j++) {
        const b0=b[j*4], b1=b[j*4+1], b2=b[j*4+2], b3=b[j*4+3];
        o[j*4]   = a[0]*b0 + a[4]*b1 + a[8]*b2  + a[12]*b3;
        o[j*4+1] = a[1]*b0 + a[5]*b1 + a[9]*b2  + a[13]*b3;
        o[j*4+2] = a[2]*b0 + a[6]*b1 + a[10]*b2 + a[14]*b3;
        o[j*4+3] = a[3]*b0 + a[7]*b1 + a[11]*b2 + a[15]*b3;
      }
      return o;
    },
    trans: (x, y, z) => new Float32Array([1,0,0,0, 0,1,0,0, 0,0,1,0, x,y,z,1]),
    persp: (fov, asp, n, f) => {
      const t = 1 / Math.tan(fov * Math.PI / 360), nf = 1 / (n - f);
      return new Float32Array([t/asp,0,0,0, 0,t,0,0, 0,0,(f+n)*nf,-1, 0,0,2*f*n*nf,0]);
    },
    lookAt: (eye, ctr, up) => {
      let fx=ctr[0]-eye[0], fy=ctr[1]-eye[1], fz=ctr[2]-eye[2], fl=Math.hypot(fx,fy,fz)||1;
      fx/=fl; fy/=fl; fz/=fl;
      let sx=fy*up[2]-fz*up[1], sy=fz*up[0]-fx*up[2], sz=fx*up[1]-fy*up[0], sl=Math.hypot(sx,sy,sz)||1;
      sx/=sl; sy/=sl; sz/=sl;
      const ux=sy*fz-sz*fy, uy=sz*fx-sx*fz, uz=sx*fy-sy*fx;
      return new Float32Array([
        sx,ux,-fx,0, sy,uy,-fy,0, sz,uz,-fz,0,
        -(sx*eye[0]+sy*eye[1]+sz*eye[2]), -(ux*eye[0]+uy*eye[1]+uz*eye[2]), (fx*eye[0]+fy*eye[1]+fz*eye[2]), 1
      ]);
    },
    xformPt: (m, p) => [
      m[0]*p[0]+m[4]*p[1]+m[8]*p[2]+m[12],
      m[1]*p[0]+m[5]*p[1]+m[9]*p[2]+m[13],
      m[2]*p[0]+m[6]*p[1]+m[10]*p[2]+m[14]
    ]
  };

  const vs = `precision highp float; attribute vec3 aPos; attribute vec4 aNormAo; uniform mat4 uVP; uniform mat4 uModel; varying vec3 vN; varying float vA;
    void main(){ gl_Position = uVP * uModel * vec4(aPos,1.0); vN = mat3(uModel[0].xyz,uModel[1].xyz,uModel[2].xyz)*aNormAo.xyz; vA = aNormAo.w; }`;
  const fs = `precision mediump float; varying vec3 vN; varying float vA; uniform vec3 uCol; uniform float uGlow; uniform float uEdge;
    void main(){
      if(uEdge > 0.5){ gl_FragColor = vec4(uCol,1.0); return; }
      vec3 n = normalize(vN + vec3(0.0,0.0,1e-5));
      float d1 = max(dot(n, normalize(vec3(0.42,-0.48,0.77))), 0.0);
      float d2 = max(dot(n, normalize(vec3(-0.55,0.52,0.55))), 0.0);
      float d3 = max(dot(n, normalize(vec3(0.15,0.20,-0.96))), 0.0);
      float lit = (0.32 + 0.44*d1 + 0.22*d2 + 0.28*d3) * vA;
      gl_FragColor = vec4(clamp(uCol * lit + uCol * uGlow, 0.0, 1.0), 1.0);
    }`;
  const mkSh = (t, s) => { const sh = gl.createShader(t); gl.shaderSource(sh, s); gl.compileShader(sh); return sh; };
  const prog = gl.createProgram();
  gl.attachShader(prog, mkSh(gl.VERTEX_SHADER, vs)); gl.attachShader(prog, mkSh(gl.FRAGMENT_SHADER, fs));
  gl.bindAttribLocation(prog, 0, "aPos"); gl.bindAttribLocation(prog, 1, "aNormAo");
  gl.linkProgram(prog); gl.useProgram(prog);
  const locPos = 0, locNA = 1, locVP = gl.getUniformLocation(prog, "uVP"), locM = gl.getUniformLocation(prog, "uModel"),
        locC = gl.getUniformLocation(prog, "uCol"), locG = gl.getUniformLocation(prog, "uGlow"), locE = gl.getUniformLocation(prog, "uEdge");

  function inflateRaw(src) {
    let pos=0, bb=0, bc=0, out=new Uint8Array(src.length*3), op=0;
    const ens = (n)=>{ if(op+n>out.length){ const nx=new Uint8Array(Math.max(out.length*2,op+n)); nx.set(out); out=nx; } };
    const bits = (n)=>{ while(bc<n){ bb|=(src[pos++]||0)<<bc; bc+=8; } const v=bb&((1<<n)-1); bb>>>=n; bc-=n; return v; };
    const tree = (lens)=>{
      const cnt=new Int32Array(16), nc=new Int32Array(16); let mb=0;
      for(let i=0;i<lens.length;i++) if(lens[i]){ cnt[lens[i]]++; if(lens[i]>mb) mb=lens[i]; }
      if(!mb) return {t:new Int32Array(2), mb:1};
      let c=0; for(let b=1;b<=15;b++){ c=(c+cnt[b-1])<<1; nc[b]=c; }
      const t=new Int32Array(1<<mb).fill(-1);
      for(let s=0;s<lens.length;s++){ const l=lens[s]; if(!l) continue; let k=nc[l]++, r=0; for(let b=0;b<l;b++){ r=(r<<1)|(k&1); k>>>=1; }
        for(let idx=r; idx<t.length; idx+=(1<<l)) t[idx]=(s<<4)|l; }
      return {t, mb};
    };
    const dec = (tr)=>{ while(bc<tr.mb){ bb|=(src[pos++]||0)<<bc; bc+=8; } const v=tr.t[bb&((1<<tr.mb)-1)], l=v&15; bb>>>=l; bc-=l; return v>>>4; };
    const fl=new Uint8Array(288); for(let i=0;i<=143;i++)fl[i]=8; for(let i=144;i<=255;i++)fl[i]=9; for(let i=256;i<=279;i++)fl[i]=7; for(let i=280;i<=287;i++)fl[i]=8;
    const fLT=tree(fl), fDT=tree(new Uint8Array(32).fill(5));
    const lB=[3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258], lE=[0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0];
    const dB=[1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,2049,3073,4097,6145,8193,12289,16385,24577], dE=[0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13];
    const clO=[16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15];
    let bf=0;
    while(!bf){
      bf=bits(1); const bt=bits(2);
      if(bt===0){ bb=0; bc=0; const len=src[pos]|(src[pos+1]<<8); pos+=4; ens(len); out.set(src.subarray(pos,pos+len),op); pos+=len; op+=len; }
      else {
        let lt=fLT, dt=fDT;
        if(bt===2){
          const hl=bits(5)+257, hd=bits(5)+1, hc=bits(4)+4, cl=new Uint8Array(19);
          for(let i=0;i<hc;i++) cl[clO[i]]=bits(3);
          const ct=tree(cl), al=new Uint8Array(hl+hd);
          for(let i=0;i<al.length;){ const s=dec(ct); if(s<16)al[i++]=s; else if(s===16){ let r=bits(2)+3, p=al[i-1]; while(r-->0)al[i++]=p; } else if(s===17) i+=bits(3)+3; else i+=bits(7)+11; }
          lt=tree(al.subarray(0,hl)); dt=tree(al.subarray(hl));
        }
        while(true){
          const s=dec(lt); if(s===256) break;
          if(s<256){ ens(1); out[op++]=s; }
          else { const li=s-257, len=lB[li]+bits(lE[li]), di=dec(dt), dist=dB[di]+bits(dE[di]); ens(len); let si=op-dist; for(let k=0;k<len;k++) out[op++]=out[si++]; }
        }
      }
    }
    return out.buffer.slice(0, op);
  }

  const parts = {};
  (() => {
    const bs = atob(CAD_BUNDLE.b64), c = new Uint8Array(bs.length);
    for (let i=0;i<bs.length;i++) c[i] = bs.charCodeAt(i);
    const raw = inflateRaw(c), dv = new DataView(raw); let off = 0;
    for (const nm of CAD_BUNDLE.names) {
      const nv = dv.getUint32(off,true), nt = dv.getUint32(off+4,true), ne = dv.getUint32(off+8,true); off += 12;
      const p16 = new Int16Array(raw.slice(off, off+nv*6)); off += nv*6;
      const n8  = new Int8Array(raw.slice(off, off+nv*4));  off += nv*4;
      const i16 = new Uint16Array(raw.slice(off, off+nt*6)); off += nt*6;
      const e16 = new Int16Array(raw.slice(off, off+ne*12)); off += ne*12;
      const pf = new Float32Array(p16.length); for(let i=0;i<p16.length;i++) pf[i]=p16[i]*0.05;
      const nf = new Float32Array(n8.length);  for(let i=0;i<n8.length;i++) nf[i]=n8[i]/127.0;
      const ef = new Float32Array(e16.length); for(let i=0;i<e16.length;i++) ef[i]=e16[i]*0.05;
      const pb=gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER,pb); gl.bufferData(gl.ARRAY_BUFFER,pf,gl.STATIC_DRAW);
      const nb=gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER,nb); gl.bufferData(gl.ARRAY_BUFFER,nf,gl.STATIC_DRAW);
      const ib=gl.createBuffer(); gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER,ib); gl.bufferData(gl.ELEMENT_ARRAY_BUFFER,i16,gl.STATIC_DRAW);
      const eb=gl.createBuffer(); gl.bindBuffer(gl.ARRAY_BUFFER,eb); gl.bufferData(gl.ARRAY_BUFFER,ef,gl.STATIC_DRAW);
      parts[nm] = { pb, nb, ib, ic: i16.length, eb, ec: ne*2 };
    }
  })();

  const C = {
    white:  [0.95, 0.96, 0.98],
    slate:  [0.24, 0.29, 0.35],
    slate2: [0.30, 0.36, 0.43],
    orange: [0.95, 0.40, 0.10],
    cyan:   [0.22, 0.86, 1.00],
    amber:  [1.00, 0.72, 0.16],
    seal:   [0.10, 0.12, 0.15],
    tray:   [0.84, 0.86, 0.90],
    pcb:    [0.10, 0.48, 0.24],
    copper: [0.84, 0.65, 0.30],
    patch:  [0.90, 0.83, 0.72],
    gold:   [0.86, 0.72, 0.26],
    cable:  [0.14, 0.62, 0.88],
    edgeD:  [0.16, 0.22, 0.30],
    edgeL:  [0.46, 0.54, 0.64],
  };

  const st = {
    mode: "dual", explode: 0, targetExp: 0, xray: false, edges: true, led: "rtk",
    cam: { az: -52, el: 24, dist: 760, tgt: [0, 0, 12] },
    goal: { az: -52, el: 24, dist: 760, tgt: [0, 0, 12] },
    drag: null, lx: 0, ly: 0, time: 0
  };

  function draw(nm, m, col, glow=0, lightEdge=false) {
    const p = parts[nm]; if (!p) return;
    gl.uniformMatrix4fv(locM, false, m);
    gl.enable(gl.POLYGON_OFFSET_FILL); gl.polygonOffset(1, 1);
    gl.uniform1f(locE, 0); gl.uniform3fv(locC, col); gl.uniform1f(locG, glow);
    gl.bindBuffer(gl.ARRAY_BUFFER, p.pb); gl.enableVertexAttribArray(locPos); gl.vertexAttribPointer(locPos, 3, gl.FLOAT, false, 0, 0);
    gl.bindBuffer(gl.ARRAY_BUFFER, p.nb); gl.enableVertexAttribArray(locNA); gl.vertexAttribPointer(locNA, 4, gl.FLOAT, false, 0, 0);
    gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, p.ib); gl.drawElements(gl.TRIANGLES, p.ic, gl.UNSIGNED_SHORT, 0);
    gl.disable(gl.POLYGON_OFFSET_FILL);
    if (st.edges && p.ec > 0) {
      gl.uniform1f(locE, 1); gl.uniform3fv(locC, lightEdge ? C.edgeL : C.edgeD);
      gl.disableVertexAttribArray(locNA); gl.vertexAttrib4f(locNA, 0, 0, 1, 1);
      gl.bindBuffer(gl.ARRAY_BUFFER, p.eb); gl.vertexAttribPointer(locPos, 3, gl.FLOAT, false, 0, 0);
      gl.drawArrays(gl.LINES, 0, p.ec);
    }
  }

  function drawPod(cx, cz, isCore, e, flip180=false) {
    const ledCol = st.led === "hdg" ? C.amber : (st.led === "dual" ? (isCore ? C.cyan : C.amber) : C.cyan);
    const ledGlow = 0.52 + 0.18 * Math.sin(st.time * 3.5);
    const xform = (dz) => flip180
      ? new Float32Array([-1,0,0,0, 0,-1,0,0, 0,0,1,0, cx,0,cz+dz,1])
      : M4.trans(cx, 0, cz + dz);
    if (!st.xray) {
      draw("pod_upper", xform(110 * e), C.white, 0, false);
      draw("pod_trim",  xform(88 * e), C.orange, 0.05, false);
    }
    draw("ref_rf_patch", xform(68 * e), C.patch, 0, false);
    draw("ref_rf_disc",  xform(54 * e), C.copper, 0, false);
    draw("pod_tray",     xform(40 * e), C.tray, 0, false);
    draw(isCore ? "ref_core_pcb" : "ref_bow_pcb", xform(22 * e), C.pcb, 0, true);
    draw("pod_seal",     xform(30 * e), C.seal, 0, true);
    draw("pod_light",    xform(4 * e),  ledCol, ledGlow, true);
    draw("pod_lower",    xform(0 * e),  C.slate, 0, true);
    draw(isCore ? "pod_ins_core" : "pod_ins_bow", xform(-26 * e), C.slate2, 0, true);
    draw(isCore ? "ref_m8_core" : "ref_m8_bow",   xform(-38 * e), C.gold, 0, false);
  }

  // UI Bindings
  function syncUI() {
    for (const [id, m] of [["mDual","dual"],["mSingle","single"],["mSplit","split"]])
      document.getElementById(id).classList.toggle("active", st.mode === m);
    for (const [id, l] of [["ledRtk","rtk"],["ledHdg","hdg"],["ledDual","dual"]])
      document.getElementById(id).classList.toggle("active", st.led === l);
    document.getElementById("rngExp").value = Math.round(st.targetExp * 100);
    document.getElementById("lblExp").textContent = `${Math.round(st.targetExp * 100)}%`;
    document.getElementById("chkXray").checked = st.xray;
    document.getElementById("btnExplodeQuick").classList.toggle("active", st.targetExp > 0.1);
    document.getElementById("btnXrayQuick").classList.toggle("active", st.xray);
    const notes = {
      dual:   "双舱合体态：船尾 Core Pod + 船首 Bow Pod 100% 共模锁固于居中刀锋中空底梁，1\"-14 桅杆底座绝对居中，8 芯 M8 线全隐藏。",
      single: "单机核心态：仅安装 1 颗 Core Pod 直装于船规 1\"-14 UNS / 4孔底座，内置九轴磁惯导 + 单星 GNSS，底部扩展 M8 口拧防水盲帽。",
      split:  "分体长基线扩展态：拆离底梁后两颗同模舱通过 1~2 m 船用 M8 8芯防水延长线直连，分别安装于船顶两端秒变专业长基线卫星罗经！"
    };
    document.getElementById("modeNote").textContent = notes[st.mode];
  }

  document.getElementById("mDual").onclick   = () => { st.mode = "dual";   st.goal = { az:-52, el:24, dist:760, tgt:[0,0,12] }; syncUI(); };
  document.getElementById("mSingle").onclick = () => { st.mode = "single"; st.goal = { az:-48, el:24, dist:360, tgt:[0,0,8] }; syncUI(); };
  document.getElementById("mSplit").onclick  = () => { st.mode = "split";  st.goal = { az:-56, el:24, dist:980, tgt:[0,0,8] }; syncUI(); };
  document.getElementById("ledRtk").onclick  = () => { st.led = "rtk"; syncUI(); };
  document.getElementById("ledHdg").onclick  = () => { st.led = "hdg"; syncUI(); };
  document.getElementById("ledDual").onclick = () => { st.led = "dual"; syncUI(); };
  document.getElementById("rngExp").oninput  = (e) => { st.targetExp = Number(e.target.value)/100; syncUI(); };
  document.getElementById("chkXray").onchange = (e) => { st.xray = e.target.checked; syncUI(); };
  document.getElementById("chkEdges").onchange = (e) => { st.edges = e.target.checked; };
  document.getElementById("btnExplodeQuick").onclick = () => { st.targetExp = st.targetExp > 0.2 ? 0 : 1; syncUI(); };
  document.getElementById("btnXrayQuick").onclick = () => { st.xray = !st.xray; syncUI(); };
  document.getElementById("btnReset").onclick = () => { st.goal = { az:-52, el:24, dist:st.mode==="single"?360:760, tgt:[0,0,12] }; };

  document.querySelectorAll("[data-cam]").forEach(b => b.onclick = () => {
    const k = b.dataset.cam;
    if (k === "hero")      { st.mode="dual"; st.xray=false; st.targetExp=0; st.goal={az:-52, el:24, dist:760, tgt:[0,0,12]}; }
    if (k === "standalone"){ st.mode="single"; st.xray=false; st.targetExp=0; st.goal={az:-46, el:22, dist:340, tgt:[0,0,6]}; }
    if (k === "under")     { st.mode="dual"; st.xray=false; st.targetExp=0.55; st.goal={az:-52, el:-30, dist:780, tgt:[0,0,-20]}; }
    if (k === "internal")  { st.mode="single"; st.xray=true; st.targetExp=0.25; st.goal={az:-45, el:34, dist:320, tgt:[0,0,22]}; }
    if (k === "top")       { st.mode="dual"; st.xray=false; st.targetExp=0; st.goal={az:-90, el:88, dist:780, tgt:[0,0,12]}; }
    syncUI();
  });

  vp.addEventListener("pointerdown", e => { if (e.target.closest("button")) return; vp.setPointerCapture(e.pointerId); st.drag = (e.button===2||e.shiftKey)?"pan":"orbit"; st.lx=e.clientX; st.ly=e.clientY; });
  vp.addEventListener("pointermove", e => {
    if (!st.drag) return;
    const dx=e.clientX-st.lx, dy=e.clientY-st.ly; st.lx=e.clientX; st.ly=e.clientY;
    if (st.drag === "orbit") { st.goal.az -= dx*0.45; st.goal.el = Math.max(-88, Math.min(88, st.goal.el + dy*0.42)); st.cam.az=st.goal.az; st.cam.el=st.goal.el; }
    else {
      const a=st.cam.az*Math.PI/180, el=st.cam.el*Math.PI/180, sc=st.cam.dist*0.0012;
      st.goal.tgt[0] += (Math.sin(a)*dx - Math.sin(el)*Math.cos(a)*dy)*sc;
      st.goal.tgt[1] += (-Math.cos(a)*dx - Math.sin(el)*Math.sin(a)*dy)*sc;
      st.goal.tgt[2] += Math.cos(el)*dy*sc; st.cam.tgt=[...st.goal.tgt];
    }
  });
  vp.addEventListener("pointerup", () => st.drag = null);
  vp.addEventListener("contextmenu", e => e.preventDefault());
  vp.addEventListener("wheel", e => { e.preventDefault(); st.goal.dist = Math.max(150, Math.min(1800, st.goal.dist*(1+e.deltaY*0.001))); }, {passive:false});

  function projHud(pt, vpM, w, h) {
    const cw = vpM[3]*pt[0]+vpM[7]*pt[1]+vpM[11]*pt[2]+vpM[15];
    if (cw <= 10) return null;
    const cx = (vpM[0]*pt[0]+vpM[4]*pt[1]+vpM[8]*pt[2]+vpM[12])/cw;
    const cy = (vpM[1]*pt[0]+vpM[5]*pt[1]+vpM[9]*pt[2]+vpM[13])/cw;
    return [(cx*0.5+0.5)*w, (0.5-cy*0.5)*h];
  }
  function tag(x, y, txt, col) {
    hud.font = "bold 11px system-ui, sans-serif";
    const tw = hud.measureText(txt).width;
    hud.fillStyle = "rgba(15,23,42,0.88)"; hud.strokeStyle = col; hud.lineWidth = 1.4;
    hud.beginPath(); hud.roundRect(x-tw*0.5-6, y-10, tw+12, 20, 4); hud.fill(); hud.stroke();
    hud.fillStyle = "#f8fafc"; hud.fillText(txt, x-tw*0.5, y+4);
  }

  let prev = performance.now();
  function loop(ts) {
    const dt = Math.min(0.05, (ts - prev)*0.001); prev = ts; st.time += dt;
    const k = 1 - Math.exp(-6.0*dt);
    if (!st.drag) {
      st.cam.az += (st.goal.az - st.cam.az)*k; st.cam.el += (st.goal.el - st.cam.el)*k; st.cam.dist += (st.goal.dist - st.cam.dist)*k;
      for (let i=0;i<3;i++) st.cam.tgt[i] += (st.goal.tgt[i]-st.cam.tgt[i])*k;
    }
    st.explode += (st.targetExp - st.explode)*k;
    const e = st.explode;

    const dpr = Math.min(window.devicePixelRatio||1, 2), cw = vp.clientWidth, ch = vp.clientHeight;
    if (glCanvas.width !== Math.round(cw*dpr) || glCanvas.height !== Math.round(ch*dpr)) {
      glCanvas.width = hudCanvas.width = Math.round(cw*dpr); glCanvas.height = hudCanvas.height = Math.round(ch*dpr);
    }
    gl.viewport(0, 0, glCanvas.width, glCanvas.height);
    gl.clearColor(0.08, 0.11, 0.17, 1); gl.enable(gl.DEPTH_TEST); gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);

    const a=st.cam.az*Math.PI/180, el=st.cam.el*Math.PI/180;
    const eye = [st.cam.tgt[0]+st.cam.dist*Math.cos(el)*Math.cos(a), st.cam.tgt[1]+st.cam.dist*Math.cos(el)*Math.sin(a), st.cam.tgt[2]+st.cam.dist*Math.sin(el)];
    const vpM = M4.mul(M4.persp(36, cw/Math.max(1,ch), 15, 4500), M4.lookAt(eye, st.cam.tgt, [0,0,1]));
    gl.uniformMatrix4fv(locVP, false, vpM);

    const hx = PARAMS.baseline * 0.5;
    hud.save(); hud.scale(dpr, dpr); hud.clearRect(0, 0, cw, ch);

    if (st.mode === "dual") {
      drawPod(-hx, PARAMS.rail_h + 26*e, true, e, !!PARAMS.mirror);
      drawPod( hx, PARAMS.rail_h + 26*e, false, e, false);
      draw("rail_body", M4.trans(0, 0, -14*e), C.slate, 0, true);
      draw("rail_cables", M4.trans(0, 0, -28*e), C.cable, 0.12, true);
      if (!st.xray) draw("rail_cover", M4.trans(0, 0, -56*e), C.slate2, 0, true);
      draw("pedestal", M4.trans(0, 0, -92*e), C.slate, 0, true);
      const p1=projHud([-hx,0,58+130*e],vpM,cw,ch), p2=projHud([hx,0,58+130*e],vpM,cw,ch), p3=projHud([0,0,-24-92*e],vpM,cw,ch);
      if(p1) tag(p1[0],p1[1],"后舱 Core Pod (主控+9轴+U2)","#38bdf8");
      if(p2) tag(p2[0],p2[1],"前舱 Bow Pod (U3+天线2 · 100%共模)","#f97316");
      if(p3) tag(p3[0],p3[1],"居中 1\"-14 UNS 底座 (零偏心弯矩)","#94a3b8");
    } else if (st.mode === "single") {
      drawPod(0, 0, true, e);
      draw("pedestal", M4.trans(0, 0, -68*e), C.slate, 0, true);
      const p1=projHud([0,0,46+115*e],vpM,cw,ch), p2=projHud([0,0,-24-68*e],vpM,cw,ch);
      if(p1) tag(p1[0],p1[1],"单机 Core Pod (9轴磁惯导+单星定位)","#38bdf8");
      if(p2) tag(p2[0],p2[1],"直装船用 1\"-14 桅杆 / 4孔法兰底座","#94a3b8");
    } else {
      const sx = 280;
      drawPod(-sx, 0, true, e);
      drawPod( sx, 0, false, e);
      draw("pedestal", M4.trans(-sx, 0, -56*e), C.slate, 0, true);
      draw("pedestal", M4.trans( sx, 0, -56*e), C.slate, 0, true);
      const sA=projHud([-sx,0,-40],vpM,cw,ch), sB=projHud([sx,0,-40],vpM,cw,ch), sM=projHud([0,0,-65],vpM,cw,ch);
      if(sA && sB && sM){
        hud.strokeStyle="#38bdf8"; hud.lineWidth=3; hud.setLineDash([8,5]); hud.lineDashOffset=-(st.time*30);
        hud.beginPath(); hud.moveTo(sA[0],sA[1]); hud.quadraticCurveTo(sM[0],sM[1],sB[0],sB[1]); hud.stroke(); hud.setLineDash([]);
        tag(sM[0], sM[1], "1~2m 船规 IP68 M8 8芯防水延长线 (分体超高精度长基线)", "#38bdf8");
      }
      const p1=projHud([-sx,0,46+115*e],vpM,cw,ch), p2=projHud([sx,0,46+115*e],vpM,cw,ch);
      if(p1) tag(p1[0],p1[1],"船尾独立安装 Core Pod","#38bdf8");
      if(p2) tag(p2[0],p2[1],"船首独立安装 Bow Pod","#f97316");
    }
    hud.restore();
    requestAnimationFrame(loop);
  }
  syncUI();
  requestAnimationFrame(loop);
})();
</script>
</body>
</html>
"""

html_out = HTML_TEMPLATE.replace("__BUNDLE_JSON__", bundle_json).replace("__PARAMS_JSON__", params_json)
open(OUT_HTML, "w", encoding="utf-8").write(html_out)
print(f"Wrote interactive Y3 WebGL 3D guide: {OUT_HTML} ({len(html_out)//1024} KB)")
