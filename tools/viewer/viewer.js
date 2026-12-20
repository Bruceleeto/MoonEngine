/* The tracks and cars as the disc has them and as make assets made them, under
   one camera. Formats: write_view (tools/assets/gt4_dcmesh.c) and dcm.h. */
'use strict';
const $ = s => document.querySelector(s);
const BLEND = 1, CUT = 2, DEST = 4, ENV = 8, CULL = 16, LAMP_ON = 64, NO_DEPTH = 128;
const SETS = {
  crs: ['Track', 'Far scenery', 'Sky', '', 'Road shine mask', 'Mirrored scenery', 'Mirrored sky'],
  car: ['Car', 'Shadow under it', 'Shadow shape', 'Lamp glow on the road'],
};
const cv = $('#cv'), gl = cv.getContext('webgl2', { antialias: true, preserveDrawingBuffer: true });
const status = (t, bad) => { $('#status').textContent = t; $('#status').className = bad ? 'err' : ''; };
if (!gl) { status('This browser has no WebGL2.', true); throw new Error('no WebGL2'); }

/* ---- files ---------------------------------------------------------------- */

// a set: n triangles, 3 corners each, colours as 16 bits of half their value
function newSet(n) {
  return { n, pos: new Float32Array(n * 9), uv: new Float32Array(n * 6), col: new Uint16Array(n * 12),
    amb: new Uint16Array(n * 12), nrm: new Int8Array(n * 12), tex: new Int16Array(n), model: new Uint16Array(n),
    flags: new Uint8Array(n), blend: new Uint8Array(n), func: new Uint8Array(n).fill(255), ref: new Uint8Array(n),
    strips: 0, verts: 0, stripAt: null };
}

function parseOriginal(ab) {
  const dv = new DataView(ab);
  if (dv.getUint32(0, true) !== 0x57565447) throw new Error('not an original');
  const ntex = dv.getUint32(4, true), nsets = dv.getUint32(8, true);
  const start = [...new Float32Array(ab, 16, 4)], hub = new Float32Array(ab.slice(32, 80));
  let o = 80;
  const tex = [], sets = [];
  for (let i = 0; i < ntex; i++) {
    const w = dv.getUint16(o, true), h = dv.getUint16(o + 2, true);
    tex.push({ w, h, cu: dv.getUint8(o + 4), cv: dv.getUint8(o + 5), hash: dv.getUint32(o + 8, true),
      rgba: new Uint8Array(ab, o + 12, w * h * 4), format: 'PS2, as decoded' });
    o += 12 + w * h * 4;
  }
  for (let s = 0; s < nsets; s++) {
    const n = dv.getUint32(o, true), d = newSet(n); o += 4;
    const take = (A, count) => { const a = new A(ab.slice(o, o + count * A.BYTES_PER_ELEMENT)); o += a.byteLength; return a; };
    d.pos = take(Float32Array, n * 9); d.uv = take(Float32Array, n * 6);
    d.col = take(Uint16Array, n * 12); d.amb = take(Uint16Array, n * 12); d.nrm = take(Int8Array, n * 12);
    for (let i = 0; i < n; i++, o += 8) {
      d.tex[i] = dv.getInt16(o, true); d.model[i] = dv.getUint16(o + 2, true);
      d.flags[i] = dv.getUint8(o + 4); d.blend[i] = dv.getUint8(o + 5); d.func[i] = dv.getUint8(o + 6); d.ref[i] = dv.getUint8(o + 7);
    }
    sets.push(d);
  }
  return { tex, sets, start, hub };
}

function twid(x, y, w, h) {
  const m = Math.min(w, h);
  let idx = 0, sh = 0;
  for (let b = 1; b < m; b <<= 1) { if (y & b) idx |= 1 << sh; sh++; if (x & b) idx |= 1 << sh; sh++; }
  const lm = Math.log2(m);
  if (w > h) idx += (x >> lm) * m * m; else if (h > w) idx += (y >> lm) * m * m;
  return idx;
}

// the top level of pvrtex's .dt (from iortcw's viewer): VQ or plain 1555, 565, 4444; 8-bit palette
function decodeDT(ab) {
  const dv = new DataView(ab), u8 = new Uint8Array(ab);
  if (dv.getUint32(0, true) !== 0x78546344) return null;
  const chunk = dv.getUint32(4, true), type = dv.getUint32(16, true), data = (u8[9] + 1) * 32;
  const w = 8 << ((type >>> 3) & 7), h = 8 << (type & 7), pf = (type >>> 27) & 7;
  const vq = (type >>> 30) & 1, mip = type >>> 31, tw = !((type >>> 26) & 1);
  if (pf > 2 && pf !== 6) return null;
  let raw;
  if (vq) {
    const n = u8[10] + 1;
    let idx = data + n * 8;
    if (mip) { let off = 1; for (let s = 2; s < w; s *= 2) off += s * s / 4; idx += off; }
    raw = (x, y) => dv.getUint16(data + 8 * (u8[idx + twid(x >> 1, y >> 1, w >> 1, h >> 1)] - 256 + n) + 2 * (((x & 1) << 1) | (y & 1)), true);
  } else if (pf === 6) {
    let top = data;
    if (mip) { top += 3; for (let s = 1; s < w; s *= 2) top += s * s; }
    raw = (x, y) => u8[top + (tw ? twid(x, y, w, h) : y * w + x)];
  } else {
    let top = data;
    if (mip) { top += 6; for (let s = 1; s < w; s *= 2) top += 2 * s * s; }
    raw = (x, y) => dv.getUint16(top + 2 * (tw ? twid(x, y, w, h) : y * w + x), true);
  }
  const pal = [];
  if (pf === 6) for (let o = chunk; o + 4 <= ab.byteLength; o += 4) pal.push(dv.getUint32(o, true));
  const rgba = new Uint8Array(w * h * 4);
  for (let y = 0, o = 0; y < h; y++) for (let x = 0; x < w; x++, o += 4) {
    const v = raw(x, y);
    if (pf === 6) { const c = pal[v] || 0; rgba[o] = c >>> 16; rgba[o + 1] = c >>> 8; rgba[o + 2] = c; rgba[o + 3] = c >>> 24; }
    else if (pf === 0) { rgba[o] = (v >> 10 & 31) * 255 / 31; rgba[o + 1] = (v >> 5 & 31) * 255 / 31; rgba[o + 2] = (v & 31) * 255 / 31; rgba[o + 3] = v & 0x8000 ? 255 : 0; }
    else if (pf === 1) { rgba[o] = (v >> 11 & 31) * 255 / 31; rgba[o + 1] = (v >> 5 & 63) * 255 / 63; rgba[o + 2] = (v & 31) * 255 / 31; rgba[o + 3] = 255; }
    else { rgba[o] = (v >> 8 & 15) * 17; rgba[o + 1] = (v >> 4 & 15) * 17; rgba[o + 2] = (v & 15) * 17; rgba[o + 3] = (v >> 12 & 15) * 17; }
  }
  return { w, h, rgba, format: ['1555', '565', '4444', '', '', '', 'PAL8'][pf] + (vq ? ' VQ' : '') + (mip ? ', mipmaps' : '') };
}

function parseDCM(ab) {
  const dv = new DataView(ab), u32 = o => dv.getUint32(o, true), f32 = o => dv.getFloat32(o, true);
  const magic = u32(0), packed = magic === 0x424d4344, car = magic === 0x41434d44;
  if (!packed && !car) throw new Error('a .dcm of another version: run make assets');
  const ntex = u32(4), lamp = u32(360), visSize = u32(364);
  const hub = new Float32Array(ab.slice(236, 284));
  let o = 372 + (car ? 76 : 60) + lamp;
  const vision = visSize ? new DataView(ab, o, visSize) : null;
  o += visSize;
  const tex = [], sets = [];
  for (let i = 0; i < ntex; i++) {
    const size = u32(o + 8), clamp = u32(o + 12), dt = ab.slice(o + 16, o + 16 + size), u8 = new Uint8Array(dt);
    const t = decodeDT(dt) || { w: 1, h: 1, rgba: new Uint8Array([255, 0, 255, 255]), format: 'unknown format' };
    tex.push({ ...t, cu: clamp & 1, cv: clamp >> 1 & 1, bytes: size - (u8[9] + 1) * 32 });
    o += 16 + size;
  }
  for (let s = 0; s < (packed ? 7 : 4); s++) {
    const ng = u32(o), ns = u32(o + 4), nv = u32(o + 8), nm = u32(o + 12);
    const g0 = o + 16, s0 = g0 + ng * 44;
    o = s0 + ns * 8;
    let grid = 0, colours = 0, v0, nrm = 0, mat = 0;
    if (packed) { grid = o; o += ng * 20; const n = u32(o); colours = o + 4; v0 = colours + n * 4; o = v0 + nv * 12; }
    else { v0 = o; o += nv * 24; }
    if (nm) { nrm = o; mat = o + nv * 4; o = mat + nm * 44; }
    let n = 0;
    // a car's painted strip (DCM_STRIP_PAINTED) with its reflection in it: shown as the surface and the layer
    const twice = fl => car && (fl & 136) === 136 ? 2 : 1;
    for (let i = 0; i < ns; i++) n += (dv.getUint16(s0 + i * 8, true) - 2) * twice(dv.getUint8(s0 + i * 8 + 4));
    const d = newSet(n);
    d.strips = ns; d.verts = nv; d.stripAt = new Uint32Array(n);
    d.groups = []; d.state = new Uint8Array(Math.ceil(n / 2048) * 2048); // for top.js
    let t = 0;
    for (let g = 0; g < ng; g++) {
      const at = g0 + g * 44, first = u32(at), count = u32(at + 4), model = u32(at + 16);
      let v = u32(at + 8);
      const G0 = { first: t, n: 0, model, ns: count, nv: u32(at + 12), lo: [20, 24, 28].map(k => f32(at + k)), hi: [32, 36, 40].map(k => f32(at + k)) };
      d.groups.push(G0);
      for (let k = first; k < first + count; k++) {
        const sp = s0 + k * 8, len = dv.getUint16(sp, true), raw = dv.getUint8(sp + 4), painted = car && raw & 128;
        const fixed = dv.getUint8(sp + 6), m = dv.getUint8(sp + 7);
        const M = m && nm ? mat + (m - 1) * 44 : 0;
        for (let layer = 0; layer < twice(raw); layer++) for (let j = 0; j + 2 < len; j++, t++) {
          const fl = !painted ? raw : layer ? raw & ~128 | BLEND : raw & ~(128 | ENV), bl = layer ? 0x58 : dv.getUint8(sp + 5);
          d.tex[t] = dv.getInt16(sp + 2, true); d.model[t] = model; d.flags[t] = fl; d.blend[t] = bl; d.stripAt[t] = k;
          if (fl & CUT) { d.func[t] = 5; d.ref[t] = 64; } // the PVR's punch-through list
          for (let c = 0; c < 3; c++) {
            const q = v + j + (j & 1 && c ? 3 - c : c), P = t * 9 + c * 3, C = t * 12 + c * 4;
            let argb;
            if (packed) {
              const a = v0 + q * 12, G = grid + g * 20, step = f32(G + 12), us = f32(G + 16);
              for (let x = 0; x < 3; x++) d.pos[P + x] = f32(G + x * 4) + dv.getUint16(a + x * 2, true) * step;
              d.uv[t * 6 + c * 2] = dv.getInt16(a + 6, true) * us; d.uv[t * 6 + c * 2 + 1] = dv.getInt16(a + 8, true) * us;
              argb = u32(colours + dv.getUint16(a + 10, true) * 4);
            } else {
              const a = v0 + q * 24;
              for (let x = 0; x < 3; x++) d.pos[P + x] = f32(a + x * 4);
              d.uv[t * 6 + c * 2] = f32(a + 12); d.uv[t * 6 + c * 2 + 1] = f32(a + 16);
              argb = u32(a + 20);
            }
            const shine = layer ? f32(v0 + q * 24 + 12) : 0, half = x => Math.max(0, Math.min(65535, x * 32767.5));
            for (let x = 0; x < 3; x++) {
              if (fl & ENV && (M || layer)) { d.amb[C + x] = half(layer ? shine : f32(M + x * 4)); d.nrm[C + x] = dv.getInt8(nrm + q * 4 + x); } // for envmap
              if (M && !(fl & ENV)) {
                const scale = f32(M + 40) * (painted ? (argb >>> (16 - 8 * x) & 255) / 255 : 1);
                d.col[C + x] = half(f32(M + x * 4) * scale); d.amb[C + x] = half(f32(M + 12 + x * 4) * scale);
                d.nrm[C + x] = dv.getInt8(nrm + q * 4 + x);
              } else d.col[C + x] = half((argb >>> (16 - 8 * x) & 255) / 255);
            }
            d.col[C + 3] = layer ? 65535 : (bl >> 4 & 3) === 2 && fl & BLEND ? Math.min(1, fixed / 128) * 65535 : (argb >>> 24) * 257;
          }
        }
        v += len;
      }
      G0.n = t - G0.first;
    }
    sets.push(d);
  }
  return { tex, sets, hub, vision };
}

/* ---- the game's own lists (gt4_course_vision_select) ---------------------- */

function shownModels(d, p) {
  const u = o => d.getUint32(o, true), f = o => d.getFloat32(o, true);
  const nx = d.getUint16(16, true), nz = d.getUint16(18, true), clamp = (v, n) => v <= 0 ? 0 : v >= n - 1 ? n - 1 : Math.trunc(v);
  const ix = clamp((p[0] - f(24)) * nx * f(40), nx), iz = clamp((p[2] - f(28)) * nz * f(44), nz);
  let c = u(u(20) + (iz * nx + ix) * 4), best = u(c), near = Infinity;
  for (; u(c); c += 4) {
    const a = u(c), r = (f(a + 4) - p[0]) ** 2 + (f(a + 8) - p[1]) ** 2 + (f(a + 12) - p[2]) ** 2;
    if (r < near) { near = r; best = a; }
  }
  const l = u(best), n = d.getUint16(l, true), out = new Set();
  for (let i = 0; i < n; i++) out.add(d.getUint16(l + 2 + i * 2, true));
  return out;
}

/* ---- drawing -------------------------------------------------------------- */

const VS = `#version 300 es
layout(location=0) in vec3 p; layout(location=1) in vec2 uv; layout(location=2) in vec4 col; layout(location=3) in vec4 amb; layout(location=4) in vec4 nrm; layout(location=5) in vec4 sc;
uniform mat4 m; uniform vec3 at, sun, eye; uniform vec2 shine; uniform int env, strips; out vec2 t; out vec4 c; out vec3 b;
void main(){ gl_Position=m*vec4(p+at,1.);
 vec3 l=col.rgb*2.; if(env==0&&dot(nrm.xyz,nrm.xyz)>.1) l=amb.rgb*1.2+col.rgb*2.*max(dot(normalize(nrm.xyz),sun),0.);
 t=uv; c=vec4(l,col.a);
 if(env==2){ vec3 n=nrm.xyz, i=normalize(p+at-eye); float d=dot(i,n); vec3 w=i-2.*d*n; vec2 q=w.xz/max(1.+w.y,.05)*.7; float f=length(q); if(f>.98) q*=.98/f;
  t=.5+.5*q; c=vec4(min(amb.rgb*2.*(shine.x+shine.y*min(d,0.)),1.),col.a); } // reflect_vertex, dc_render.c
 if(strips==1) c=vec4(sc.rgb,1.);
 int k=gl_VertexID%3; b=vec3(k==0,k==1,k==2); }`;
const FS = `#version 300 es
precision highp float; precision highp int; in vec2 t; in vec4 c; in vec3 b; out vec4 o;
uniform sampler2D s; uniform int textured, func, wire, env, pick, strips; uniform float ref;
void main(){ vec4 x=textured==1&&strips==0?texture(s,t):vec4(1.);
 if(env==1&&strips==0) x=vec4(.35,.4,.5,1.);
 if(func!=255){ float a=x.a*127.5; if(func==0||(func==2&&a>=ref)||(func==3&&a>ref+.5)||(func==4&&abs(a-ref)>.5)||(func==5&&a<ref-.25)||(func==6&&a<ref+.25)||(func==7&&abs(a-ref)<.5)) discard; }
 o=min(x*c,1.);
 if(pick==1) o=vec4(mix(o.rgb,vec3(1.,.7,.1),.55),max(o.a,.6));
 if(wire==1){ vec3 d=fwidth(b); float e=min(min(b.x/d.x,b.y/d.y),b.z/d.z); o=vec4(mix(vec3(.1,1.,.6),o.rgb*.45,smoothstep(.4,1.3,e)),max(o.a,1.-smoothstep(.4,1.3,e))); } }`;
const QVS = `#version 300 es
out vec2 u; void main(){ vec2 p=vec2(gl_VertexID&1,gl_VertexID>>1)*2.; u=p; gl_Position=vec4(p*2.-1.,0.,1.); }`;
const QFS = `#version 300 es
precision highp float; in vec2 u; out vec4 o; uniform sampler2D A,B; void main(){ o=vec4(min(abs(texture(A,u).rgb-texture(B,u).rgb)*3.,1.),1.); }`;

function program(v, f) {
  const p = gl.createProgram();
  for (const [k, t] of [[gl.VERTEX_SHADER, v], [gl.FRAGMENT_SHADER, f]]) {
    const s = gl.createShader(k); gl.shaderSource(s, t); gl.compileShader(s);
    if (!gl.getShaderParameter(s, gl.COMPILE_STATUS)) throw new Error(gl.getShaderInfoLog(s));
    gl.attachShader(p, s);
  }
  gl.linkProgram(p);
  if (!gl.getProgramParameter(p, gl.LINK_STATUS)) throw new Error(gl.getProgramInfoLog(p));
  return p;
}
const prog = program(VS, FS), qprog = program(QVS, QFS), U = {};
for (const n of ['m', 'at', 'sun', 's', 'textured', 'func', 'wire', 'env', 'pick', 'ref', 'eye', 'shine', 'strips']) U[n] = gl.getUniformLocation(prog, n);

function upload(side) {
  side.gltex = side.tex.map(t => {
    const id = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, id);
    gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, t.w, t.h, 0, gl.RGBA, gl.UNSIGNED_BYTE, t.rgba);
    gl.generateMipmap(gl.TEXTURE_2D);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR_MIPMAP_LINEAR);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, t.cu ? gl.CLAMP_TO_EDGE : gl.REPEAT);
    gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, t.cv ? gl.CLAMP_TO_EDGE : gl.REPEAT);
    return id;
  });
  for (const d of side.sets) {
    // runs of triangles drawn alike, in the file's order
    d.runs = [];
    for (let i = 0; i < d.n; i++) {
      let r = d.runs[d.runs.length - 1];
      if (!r || r.tex !== d.tex[i] || r.model !== d.model[i] || r.flags !== d.flags[i] || r.blend !== d.blend[i] || r.func !== d.func[i] || r.ref !== d.ref[i])
        d.runs.push(r = { first: i, n: 0, tex: d.tex[i], model: d.model[i], flags: d.flags[i], blend: d.blend[i], func: d.func[i], ref: d.ref[i], lo: [1e9, 1e9, 1e9], hi: [-1e9, -1e9, -1e9] });
      r.n++;
      for (let k = 0; k < 9; k++) { const v = d.pos[i * 9 + k], x = k % 3; if (v < r.lo[x]) r.lo[x] = v; if (v > r.hi[x]) r.hi[x] = v; }
    }
    // the strips view: each of the file's strips its own colour (the original has none: grey)
    const sc = new Uint8Array(d.n * 12).fill(110);
    if (d.stripAt) for (let i = 0; i < d.n; i++) {
      let h = Math.imul(d.stripAt[i] + 1, 0x9e3779b1); h ^= h >>> 15; h = Math.imul(h, 0x85ebca6b); h ^= h >>> 13;
      for (let c = 0; c < 3; c++) for (let x = 0; x < 3; x++) sc[i * 12 + c * 4 + x] = 40 + (h >>> (x * 8) & 255) * 215 / 255;
    }
    d.vao = gl.createVertexArray(); d.bufs = [];
    gl.bindVertexArray(d.vao);
    [[d.pos, 3, gl.FLOAT, false], [d.uv, 2, gl.FLOAT, false], [d.col, 4, gl.UNSIGNED_SHORT, true], [d.amb, 4, gl.UNSIGNED_SHORT, true], [d.nrm, 4, gl.BYTE, true], [sc, 4, gl.UNSIGNED_BYTE, true]].forEach(([a, n, type, norm], i) => {
      const b = gl.createBuffer(); d.bufs.push(b);
      gl.bindBuffer(gl.ARRAY_BUFFER, b); gl.bufferData(gl.ARRAY_BUFFER, a, gl.STATIC_DRAW);
      gl.enableVertexAttribArray(i); gl.vertexAttribPointer(i, n, type, norm, 0, 0);
    });
    gl.bindVertexArray(null);
  }
}
function release(side) {
  if (!side) return;
  side.gltex.forEach(t => gl.deleteTexture(t));
  for (const d of side.sets) { d.bufs.forEach(b => gl.deleteBuffer(b)); gl.deleteVertexArray(d.vao); if (d.statetex) gl.deleteTexture(d.statetex); }
}

let kind = 'crs', name = '', orig = null, dc = null, mode = 'side', dirty = true, loading = 0;
let shown = {}, stats = {}, picked = { orig: -1, dc: -1 };
const cam = { p: [0, 2, 0], yaw: 0, pitch: 0, fov: 60, orbit: null, dist: 8 };

const mul = (a, b) => { const o = new Float32Array(16); for (let c = 0; c < 4; c++) for (let r = 0; r < 4; r++) for (let k = 0; k < 4; k++) o[c * 4 + r] += a[k * 4 + r] * b[c * 4 + k]; return o; };
function axes() {
  const cy = Math.cos(cam.yaw), sy = Math.sin(cam.yaw), cp = Math.cos(cam.pitch), sp = Math.sin(cam.pitch);
  const f = [sy * cp, sp, -cy * cp], r = [cy, 0, sy];
  return { f, r, u: [r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]] };
}
function eye() { if (!cam.orbit) return cam.p; const { f } = axes(); return cam.orbit.map((c, i) => c - f[i] * cam.dist); }
function matrix(aspect, sky) {
  const { f, r, u } = axes(), e = sky ? [0, 0, 0] : eye(), t = 1 / Math.tan(cam.fov * Math.PI / 360), n = kind === 'car' ? .05 : .2, far = 20000;
  const dot = a => -(a[0] * e[0] + a[1] * e[1] + a[2] * e[2]);
  const view = new Float32Array([r[0], u[0], -f[0], 0, r[1], u[1], -f[1], 0, r[2], u[2], -f[2], 0, dot(r), dot(u), -dot(f), 1]);
  return mul(new Float32Array([t / aspect, 0, 0, 0, 0, t, 0, 0, 0, 0, (far + n) / (n - far), -1, 0, 0, 2 * far * n / (n - far), 0]), view);
}
function boxOut(m, r, at) {
  let all = 63;
  for (let c = 0; c < 8 && all; c++) {
    const x = (c & 1 ? r.hi : r.lo)[0] + at[0], y = (c & 2 ? r.hi : r.lo)[1] + at[1], z = (c & 4 ? r.hi : r.lo)[2] + at[2];
    const X = m[0] * x + m[4] * y + m[8] * z + m[12], Y = m[1] * x + m[5] * y + m[9] * z + m[13], W = m[3] * x + m[7] * y + m[11] * z + m[15];
    all &= (X < -W) | (X > W) << 1 | (Y < -W) << 2 | (Y > W) << 3 | (W < .05) << 4;
  }
  return all;
}
// a car's wheels are about their hubs; the rest is where it is
const place = (side, model) => kind === 'car' && model >= 1 && model <= 12 ? [...side.hub.subarray(((model - 1) & 3) * 3, ((model - 1) & 3) * 3 + 3)] : [0, 0, 0];
// what the game does not draw either: other-lamp and fitted-wing variants, layers by the frame's alpha
const hidden = r => r.flags & DEST || (kind === 'car' && (r.flags & LAMP_ON || r.model === 14));

const factor = (k, m) => m > 0 ? (k ? gl.ONE : gl.SRC_ALPHA) : m < 0 ? (k ? gl.ONE_MINUS_SRC_ALPHA : gl.ZERO) : (k ? gl.ONE : gl.ZERO);
function drawSide(side, aspect, key) {
  const st = { tris: 0, draws: 0, strips: new Set() };
  stats[key] = st;
  if (!side) return;
  const list = ($('#vis').checked || mode === 'top') && dc && dc.vision ? shownModels(dc.vision, eye()) : null;
  gl.useProgram(prog);
  gl.uniform3f(U.sun, .35, .8, .49); gl.uniform1i(U.s, 0); gl.uniform1i(U.wire, $('#wire').checked ? 1 : 0); gl.uniform1i(U.strips, $('#strips').checked ? 1 : 0);
  const order = kind === 'crs' ? [6, 2, 1, 5, 0, 4] : [1, 2, 3, 0];
  for (const s of order) {
    const d = side.sets[s];
    if (!d || !shown[s] || !d.n) continue;
    const sky = kind === 'crs' && (s === 2 || s === 6), m = matrix(aspect, sky);
    gl.uniformMatrix4fv(U.m, false, m);
    gl.bindVertexArray(d.vao);
    for (let pass = 0; pass < 2; pass++) for (const r of d.runs) {
      if ((r.flags & (BLEND | ENV) ? 1 : 0) !== pass || hidden(r) || (list && s === 0 && !list.has(r.model)) || (r.flags & ENV && !(mode === 'plain' ? plain.env : $('#s_env')?.checked))) continue;
      const at = place(side, r.model);
      if (boxOut(m, r, at)) continue;
      const a = r.blend & 3, b = r.blend >> 2 & 3, dd = r.blend >> 6 & 3, env = r.flags & ENV;
      if (pass) {
        gl.enable(gl.BLEND);
        if (env) gl.blendFunc(gl.SRC_ALPHA, gl.ONE);
        else if (s === 4 && kind === 'crs') gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
        else gl.blendFunc(factor(dd === 0, (a === 0) - (b === 0)), factor(dd === 1, (a === 1) - (b === 1)));
      } else gl.disable(gl.BLEND);
      gl.depthMask(!sky && !(pass && r.flags & NO_DEPTH));
      gl.depthFunc(gl.LEQUAL);
      if (sky) gl.disable(gl.DEPTH_TEST); else gl.enable(gl.DEPTH_TEST);
      if (r.flags & CULL) gl.enable(gl.CULL_FACE); else gl.disable(gl.CULL_FACE);
      const textured = r.tex >= 0 && $('#tex').checked;
      if (r.tex >= 0) gl.bindTexture(gl.TEXTURE_2D, side.gltex[r.tex]);
      gl.uniform1i(U.textured, textured || (r.tex >= 0 && r.func !== 255) ? 1 : 0); gl.uniform1i(U.func, r.func); gl.uniform1f(U.ref, r.ref);
      if (env && mode === 'plain') { gl.bindTexture(gl.TEXTURE_2D, plain.env.id); gl.uniform1i(U.textured, 1); gl.uniform3fv(U.eye, eye()); gl.uniform2fv(U.shine, plain.env.shine); }
      gl.uniform1i(U.env, env ? mode === 'plain' ? 2 : 1 : 0); gl.uniform1i(U.pick, r.tex >= 0 && r.tex === picked[key] ? 1 : 0); gl.uniform3fv(U.at, at);
      gl.drawArrays(gl.TRIANGLES, r.first * 3, r.n * 3);
      st.tris += r.n; st.draws++;
      if (d.stripAt) st.stripRuns = (st.stripRuns || 0) + d.stripAt[r.first + r.n - 1] - d.stripAt[r.first] + 1;
    }
  }
  gl.bindVertexArray(null); gl.depthMask(true);
}

const targets = {};
function target(k, w, h) {
  let t = targets[k];
  if (t && t.w === w && t.h === h) return t;
  if (t) { gl.deleteFramebuffer(t.fb); gl.deleteTexture(t.tex); gl.deleteRenderbuffer(t.z); }
  t = targets[k] = { w, h, fb: gl.createFramebuffer(), tex: gl.createTexture(), z: gl.createRenderbuffer() };
  gl.bindTexture(gl.TEXTURE_2D, t.tex);
  gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, w, h, 0, gl.RGBA, gl.UNSIGNED_BYTE, null);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.LINEAR);
  gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE); gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
  gl.bindRenderbuffer(gl.RENDERBUFFER, t.z); gl.renderbufferStorage(gl.RENDERBUFFER, gl.DEPTH_COMPONENT24, w, h);
  gl.bindFramebuffer(gl.FRAMEBUFFER, t.fb);
  gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, t.tex, 0);
  gl.framebufferRenderbuffer(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.RENDERBUFFER, t.z);
  return t;
}
function clear(x, w, h) {
  gl.viewport(x, 0, w, h); gl.scissor(x, 0, w, h); gl.enable(gl.SCISSOR_TEST); gl.depthMask(true);
  gl.clearColor(.32, .36, .42, 1); gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT); gl.frontFace(gl.CCW);
}
function draw() {
  const ratio = Math.min(2, devicePixelRatio || 1), w = Math.max(2, Math.round(cv.clientWidth * ratio)), h = Math.max(2, Math.round(cv.clientHeight * ratio));
  if (cv.width !== w || cv.height !== h) { cv.width = w; cv.height = h; }
  stats = {};
  if (mode === 'top') { drawTop(w, h); topStats(); return; }
  if (mode === 'plain') {
    const half = w >> 1, b = plainSide();
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    clear(0, half - 1, h); drawSide(dc, (half - 1) / h, 'orig');
    clear(half + 1, w - half - 1, h); drawSide(b, (w - half - 1) / h, 'dc');
    plainStats(); return;
  }
  if (mode === 'side') {
    const half = w >> 1;
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    clear(0, half - 1, h); drawSide(orig, (half - 1) / h, 'orig');
    clear(half + 1, w - half - 1, h); drawSide(dc, (w - half - 1) / h, 'dc');
  } else if (mode === 'diff') {
    for (const [k, side] of [['orig', orig], ['dc', dc]]) { const t = target(k, w, h); gl.bindFramebuffer(gl.FRAMEBUFFER, t.fb); clear(0, w, h); drawSide(side, w / h, k); }
    gl.bindFramebuffer(gl.FRAMEBUFFER, null); clear(0, w, h);
    gl.disable(gl.DEPTH_TEST); gl.disable(gl.BLEND); gl.disable(gl.CULL_FACE); gl.useProgram(qprog);
    ['orig', 'dc'].forEach((k, i) => { gl.activeTexture(gl.TEXTURE0 + i); gl.bindTexture(gl.TEXTURE_2D, targets[k].tex); gl.uniform1i(gl.getUniformLocation(qprog, 'AB'[i]), i); });
    gl.drawArrays(gl.TRIANGLES, 0, 3); gl.activeTexture(gl.TEXTURE0);
  } else {
    gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    clear(0, w, h); drawSide(mode === 'orig' ? orig : dc, w / h, mode);
  }
  showStats();
}

/* ---- panels --------------------------------------------------------------- */

const N = v => v.toLocaleString('en');
function showStats() {
  const row = (t, a, b) => `<tr><td>${t}</td><td>${a}</td><td>${b}</td></tr>`, o = stats.orig, d = stats.dc, na = '–';
  const verts = d && d.stripRuns !== undefined ? d.tris + 2 * d.stripRuns : 0;
  $('#stats').innerHTML = '<tr><th></th><th>Original</th><th>Dreamcast</th></tr>' + row('Triangles', o ? N(o.tris) : na, d ? N(d.tris) : na) +
    row('Vertices sent', na, d ? N(verts) : na) + row('Vertex data a frame', na, d ? N(Math.round(verts * 32 / 1024)) + ' KB' : na);
}
function showSets() {
  const box = $('#sets'); box.textContent = '';
  const add = (id, text, on, change) => {
    const l = document.createElement('label'), c = document.createElement('input');
    c.type = 'checkbox'; c.checked = on; c.id = id; l.style.display = 'block';
    c.onchange = () => { change(c.checked); dirty = true; }; l.append(c, ' ' + text); box.append(l);
  };
  SETS[kind].forEach((t, i) => {
    const n = orig?.sets[i]?.n || 0, m = dc?.sets[i]?.n || 0;
    if (t && (n || m)) add('s_' + i, `${t} (${N(n)} / ${N(m)} triangles)`, !!shown[i], v => { shown[i] = v; });
  });
  if (kind === 'car') add('s_env', 'Reflection layer (plain grey here)', false, () => {});
}
function showTextures() {
  const by = {}; let all = 0;
  for (const t of dc ? dc.tex : []) { const b = by[t.format] = by[t.format] || [0, 0]; b[0]++; b[1] += t.bytes; all += t.bytes; }
  $('#texsum').innerHTML = !dc ? '' : '<table><tr><th>Format</th><th>Count</th><th>KB</th></tr>' +
    Object.entries(by).sort((a, b) => b[1][1] - a[1][1]).map(([f, b]) => `<tr><td>${f}</td><td>${b[0]}</td><td>${N(Math.round(b[1] / 1024))}</td></tr>`).join('') +
    `<tr><td>All</td><td>${dc.tex.length}</td><td>${N(Math.round(all / 1024))}</td></tr></table>`;
}

/* ---- picking -------------------------------------------------------------- */

function cast(side, dir) {
  const e = eye(), hits = [], list = $('#vis').checked && dc?.vision ? shownModels(dc.vision, e) : null;
  side.sets.forEach((d, s) => {
    if (!shown[s] || !d.n || (kind === 'crs' && (s === 2 || s === 6))) return;
    for (const r of d.runs) {
      if (hidden(r) || r.flags & ENV || (list && s === 0 && !list.has(r.model))) continue;
      const at = place(side, r.model), O = [e[0] - at[0], e[1] - at[1], e[2] - at[2]];
      let t0 = 0, t1 = 1e9;
      for (let k = 0; k < 3; k++) { const a = (r.lo[k] - .01 - O[k]) / dir[k], b = (r.hi[k] + .01 - O[k]) / dir[k]; t0 = Math.max(t0, Math.min(a, b)); t1 = Math.min(t1, Math.max(a, b)); }
      if (t0 > t1) continue;
      for (let i = r.first; i < r.first + r.n; i++) {
        const p = d.pos, o = i * 9, ax = p[o], ay = p[o + 1], az = p[o + 2];
        const ux = p[o + 3] - ax, uy = p[o + 4] - ay, uz = p[o + 5] - az, vx = p[o + 6] - ax, vy = p[o + 7] - ay, vz = p[o + 8] - az;
        const hx = dir[1] * vz - dir[2] * vy, hy = dir[2] * vx - dir[0] * vz, hz = dir[0] * vy - dir[1] * vx, det = ux * hx + uy * hy + uz * hz;
        if (Math.abs(det) < 1e-12 || (r.flags & CULL && det < 0)) continue;
        const sx = O[0] - ax, sy = O[1] - ay, sz = O[2] - az, a = (sx * hx + sy * hy + sz * hz) / det;
        if (a < 0 || a > 1) continue;
        const qx = sy * uz - sz * uy, qy = sz * ux - sx * uz, qz = sx * uy - sy * ux, b = (dir[0] * qx + dir[1] * qy + dir[2] * qz) / det;
        const t = (vx * qx + vy * qy + vz * qz) / det;
        if (b < 0 || a + b > 1 || t < .01) continue;
        if (r.tex >= 0) { // nothing there where the texture has a hole
          const T = side.tex[r.tex], w = d.uv, j = i * 6, U1 = w[j] + a * (w[j + 2] - w[j]) + b * (w[j + 4] - w[j]), V1 = w[j + 1] + a * (w[j + 3] - w[j + 1]) + b * (w[j + 5] - w[j + 1]);
          const X = Math.min(T.w - 1, Math.floor((T.cu ? Math.min(1, Math.max(0, U1)) : U1 - Math.floor(U1)) * T.w)), Y = Math.min(T.h - 1, Math.floor((T.cv ? Math.min(1, Math.max(0, V1)) : V1 - Math.floor(V1)) * T.h));
          if (T.rgba[(Y * T.w + X) * 4 + 3] < 8) continue;
        }
        hits.push({ t, s, tri: i, tex: r.tex, model: r.model, flags: r.flags });
      }
    }
  });
  hits.sort((a, b) => a.t - b.t);
  const near = hits.length ? hits[0].t : 0, seen = new Set(); // what lies on the same surface goes with it
  return hits.filter(h => h.t < near + Math.max(.04, near * .004) && !seen.has(h.tex + ',' + h.s) && seen.add(h.tex + ',' + h.s)).slice(0, 6);
}
function pick(x, y) {
  const r = cv.getBoundingClientRect(), half = mode === 'side' || mode === 'plain' ? r.width / 2 : r.width;
  const X = ((x - r.left) % half) / half * 2 - 1, Y = 1 - (y - r.top) / r.height * 2, k = Math.tan(cam.fov * Math.PI / 360), A = axes();
  const dir = [0, 1, 2].map(i => A.f[i] + A.r[i] * X * k * half / r.height + A.u[i] * Y * k), box = $('#hit');
  box.textContent = ''; box.className = ''; picked = { orig: -1, dc: -1 };
  for (const [key, side, title] of [['orig', orig, 'Original'], ['dc', dc, 'Dreamcast']]) {
    if (!side) continue;
    const hits = cast(side, dir), h = document.createElement('div');
    h.innerHTML = `<b>${title}</b>${hits.length ? ` <span class="dim">${hits[0].t.toFixed(1)} m away</span>` : ': nothing here'}`;
    box.append(h);
    for (const q of hits) {
      const el = document.createElement('div'), t = side.tex[q.tex]; el.className = 'layer';
      const fl = [q.flags & BLEND ? 'see-through' : q.flags & CUT ? 'cut-out' : 'solid', q.flags & CULL ? 'one-sided' : 'two-sided'].join(', ');
      el.innerHTML = t ? `${t.w} × ${t.h}, ${t.format}${t.bytes ? `, ${(t.bytes / 1024).toFixed(1)} KB` : ''}` : 'No texture';
      if (t) {
        const c = document.createElement('canvas'); c.width = t.w; c.height = t.h; c.title = 'Click to light up everything with this texture';
        c.getContext('2d').putImageData(new ImageData(new Uint8ClampedArray(t.rgba), t.w, t.h), 0, 0);
        c.onclick = () => { const on = picked[key] !== q.tex; picked[key] = on ? q.tex : -1; box.querySelectorAll('.layer').forEach(e => e.dataset.side === key && e.classList.toggle('on', on && e === el)); dirty = true; };
        el.append(c);
      }
      el.dataset.side = key;
      const i = document.createElement('div'); i.className = 'dim';
      i.textContent = `${SETS[kind][q.s]}, model ${q.model}, ${fl}` + (t ? `, texture ${q.tex}` : '') + (t?.hash !== undefined ? `, id ${t.hash.toString(16).padStart(8, '0')}` : '');
      el.append(i); box.append(el);
    }
  }
  dirty = true;
}

/* ---- loading -------------------------------------------------------------- */

const get = async u => { const r = await fetch(u); if (!r.ok) throw new Error(JSON.parse(await r.text())); return r.arrayBuffer(); };
function spot() {
  if (mode === 'plain') return `#plain/${name}@${[cam.dist, 0, 0, cam.yaw, cam.pitch].map(v => +v.toFixed(3)).join(',')},${plain.limit}${plain.solid ? ',1' : ''}`;
  if (mode === 'top') return `#top/${name}@${Math.round(top3.at)}`;
  const p = cam.orbit ? [cam.dist, 0, 0] : cam.p;
  return `#${kind}/${name}@${[...p, cam.yaw, cam.pitch].map(v => +v.toFixed(3)).join(',')}`;
}
async function open(k, n, at) {
  const me = ++loading;
  status(`Loading ${n}…`);
  let a = null, b = null, road = null; const bad = [];
  await Promise.all([get(`/data/orig/${k}/${n}`).then(x => { a = parseOriginal(x); }).catch(e => bad.push('original: ' + e.message)),
    get(`/data/dc/${k}/${n}`).then(x => { b = parseDCM(x); }).catch(e => bad.push('Dreamcast: ' + e.message)),
    k === 'crs' && get(`/data/road/crs/${n}`).then(x => { road = parseRoad(x); }).catch(() => {})]);
  if (me !== loading) return;
  release(orig); release(dc); plainReset();
  kind = k; name = n; orig = a; dc = b; picked = { orig: -1, dc: -1 };
  if (orig) upload(orig);
  if (dc) upload(dc);
  shown = k === 'crs' ? { 0: true, 1: true, 2: true } : { 0: true };
  $('#hit').textContent = 'Click a surface to see its texture on both sides.'; $('#hit').className = 'dim';
  if (k === 'car') {
    const lo = [1e9, 1e9, 1e9], hi = [-1e9, -1e9, -1e9];
    for (const r of (orig || dc)?.sets[0].runs || []) if (r.model === 0) for (let i = 0; i < 3; i++) { lo[i] = Math.min(lo[i], r.lo[i]); hi[i] = Math.max(hi[i], r.hi[i]); }
    cam.orbit = lo.map((v, i) => (v + hi[i]) / 2); cam.dist = Math.hypot(...lo.map((v, i) => hi[i] - v)) * 1.15; cam.yaw = 2.5; cam.pitch = -.25;
    if (at) { cam.dist = at[0]; cam.yaw = at[3]; cam.pitch = at[4]; }
  } else {
    cam.orbit = null;
    const s = orig ? orig.start : [0, 5, 0, 0];
    cam.p = [s[0], s[1] + 1.6, s[2]]; cam.yaw = Math.atan2(-Math.sin(s[3]), Math.cos(s[3])); cam.pitch = -.04;
    if (at) { cam.p = at.slice(0, 3); cam.yaw = at[3]; cam.pitch = at[4]; }
  }
  $('#visl').style.display = k === 'crs' ? '' : 'none';
  $('#topb').style.display = k === 'crs' ? '' : 'none';
  $('#plainb').style.display = k === 'car' ? '' : 'none';
  topOpen(road); if ((mode === 'top' && k !== 'crs') || (mode === 'plain' && (k !== 'car' || !dc))) setMode('dc'); else helpText();
  showSets(); showTextures(); markList(); dirty = true;
  history.replaceState(null, '', `#${k}/${n}`);
  document.title = n + ' – MoonEngine viewer';
  status(bad.length ? bad.join('; ') : n, bad.length);
}
let lists = { crs: [], car: [] }, tab = 'crs';
function fillList() {
  const f = $('#filter').value.toLowerCase(), box = $('#list'); box.textContent = '';
  for (const [n, size] of lists[tab]) if (n.toLowerCase().includes(f)) {
    const b = document.createElement('button'); b.dataset.n = n;
    b.innerHTML = `<span>${n}</span><span>${size > 1048576 ? (size / 1048576).toFixed(1) + ' MB' : Math.round(size / 1024) + ' KB'}</span>`;
    b.onclick = () => open(tab, n); box.append(b);
  }
  if (!box.children.length) box.innerHTML = `<p class="dim" style="padding:0 10px">${lists[tab].length ? 'No match.' : 'Nothing converted yet. Run make assets.'}</p>`;
  $('#kcrs').setAttribute('aria-pressed', tab === 'crs'); $('#kcar').setAttribute('aria-pressed', tab === 'car');
  markList();
}
function markList() { document.querySelectorAll('#list button').forEach(b => b.classList.toggle('sel', tab === kind && b.dataset.n === name)); }

/* ---- input ---------------------------------------------------------------- */

function helpText() {
  $('#help').textContent = mode === 'top' ? 'Drag to move, wheel to zoom, Space to pause. Click to put the car there.'
    : kind === 'crs' ? 'Drag to look. W A S D move, Q E down and up, Shift faster, wheel changes the speed. Click a surface.' : 'Drag to turn, wheel to zoom. Click a surface.';
}
function setMode(m) {
  if ((m === 'top' && kind !== 'crs') || (m === 'plain' && (kind !== 'car' || !dc))) return;
  mode = m; document.querySelectorAll('#modes button').forEach(b => b.setAttribute('aria-pressed', b.dataset.m === m));
  $('#tagl').textContent = { side: 'Original', orig: 'Original', dc: 'Dreamcast', diff: 'Difference, 3× (black: the same)', top: '', plain: 'Dreamcast now' }[m];
  $('#tagl').style.display = m === 'top' ? 'none' : ''; $('#drive').hidden = $('#ov').hidden = m !== 'top'; helpText();
  $('#tagr').style.display = m === 'side' || m === 'plain' ? '' : 'none'; $('#tagr').textContent = m === 'plain' ? 'Plain colours' : 'Dreamcast';
  $('#plainbar').style.display = m === 'plain' ? 'flex' : 'none'; if (m === 'plain') plainEnv(); dirty = true;
}
document.querySelectorAll('#modes button').forEach(b => { b.onclick = () => setMode(b.dataset.m); });
['#tex', '#wire', '#strips', '#vis'].forEach(s => { $(s).onchange = () => { dirty = true; }; });
$('#filter').oninput = fillList;
$('#kcrs').onclick = () => { tab = 'crs'; fillList(); };
$('#kcar').onclick = () => { tab = 'car'; fillList(); };
$('#link').onclick = async () => {
  history.replaceState(null, '', spot());
  try { await navigator.clipboard.writeText(location.href); status('Link copied'); } catch { status('The link is in the address bar'); }
};
const held = new Set(); let speed = 25, drag = null;
const typing = e => e.target.matches && e.target.matches('input:not([type=checkbox]),select');
addEventListener('keydown', e => {
  if (typing(e) || e.ctrlKey || e.metaKey || e.altKey) return;
  const m = { Digit1: 'side', Digit2: 'orig', Digit3: 'dc', Digit4: 'diff', Digit5: 'top', Digit6: 'plain' }[e.code];
  if (mode === 'top' && e.code === 'Space' && e.target.tagName !== 'BUTTON') { e.preventDefault(); topPlay(!top3.play); return; }
  if (m) setMode(m); else held.add(e.code);
});
addEventListener('keyup', e => held.delete(e.code));
addEventListener('blur', () => held.clear());
addEventListener('resize', () => { dirty = true; });
cv.addEventListener('pointerdown', e => { drag = { x: e.clientX, y: e.clientY, moved: 0 }; cv.setPointerCapture(e.pointerId); cv.focus(); });
cv.addEventListener('pointermove', e => {
  if (!drag) return;
  const dx = e.clientX - drag.x, dy = e.clientY - drag.y; drag.x = e.clientX; drag.y = e.clientY; drag.moved += Math.abs(dx) + Math.abs(dy);
  if (drag.moved < 4) return;
  if (mode === 'top') { topDrag(dx, dy); return; }
  cam.yaw += dx * .004; cam.pitch = Math.max(-1.55, Math.min(1.55, cam.pitch - dy * .004)); dirty = true;
});
cv.addEventListener('pointerup', e => { if (drag && drag.moved < 4) (mode === 'top' ? topClick(e) : pick(e.clientX, e.clientY)); drag = null; });
cv.addEventListener('wheel', e => {
  e.preventDefault(); const k = Math.exp(-Math.sign(e.deltaY) * .15);
  if (mode === 'top') { topWheel(e, k); return; }
  if (cam.orbit) cam.dist = Math.max(.5, Math.min(60, cam.dist / k)); else { speed = Math.max(1, Math.min(400, speed * k)); status(`Speed ${speed.toFixed(0)} m/s`); }
  dirty = true;
}, { passive: false });
addEventListener('hashchange', go);

let last = performance.now();
function frame(now) {
  const dt = Math.min(.1, (now - last) / 1000); last = now;
  topStep(dt);
  if (mode !== 'top' && !cam.orbit && held.size) {
    const { f, r } = axes(), v = speed * dt * (held.has('ShiftLeft') || held.has('ShiftRight') ? 4 : 1), on = k => held.has(k) ? 1 : 0;
    const a = on('KeyW') + on('ArrowUp') - on('KeyS') - on('ArrowDown'), b = on('KeyD') + on('ArrowRight') - on('KeyA') - on('ArrowLeft'), c = on('KeyE') - on('KeyQ');
    if (a || b || c) { cam.p = cam.p.map((x, i) => x + (f[i] * a + r[i] * b + (i === 1 ? c : 0)) * v); dirty = true; }
  }
  if (dirty) { dirty = false; try { draw(); } catch (e) { status(e.message, true); throw e; } }
  requestAnimationFrame(frame);
}
function go() {
  const t = location.hash.match(/^#top\/([\w+-]+)(?:@(\d+))?$/);
  if (t) { tab = 'crs'; fillList(); open('crs', t[1]).then(() => { if (t[2]) { top3.at = +t[2]; topPlay(false); } setMode('top'); }); return; }
  const q = location.hash.match(/^#plain\/([\w+-]+)(?:@([-\d.,]+))?$/);
  if (q) {
    const a = q[2] ? q[2].split(',').map(Number) : []; if (a.length > 5) { $('#limit').value = plain.limit = a[5]; $('#solid').checked = plain.solid = !!a[6]; }
    tab = 'car'; fillList(); open('car', q[1], a.length > 5 ? a : null).then(() => setMode('plain')); return;
  }
  const m = location.hash.match(/^#(crs|car)\/([\w+-]+)(?:@([-\d.,]+))?$/);
  const at = m && m[3] ? m[3].split(',').map(Number) : null;
  if (m) { tab = m[1]; fillList(); open(m[1], m[2], at && at.length === 5 ? at : null); } else if (lists.crs.length) open('crs', lists.crs.some(l => l[0] === 'tsukuba') ? 'tsukuba' : lists.crs[0][0]);
  else status('Nothing converted yet. Run make assets.', true);
}
// top.js, loaded next, starts it all
