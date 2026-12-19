/* From above: a car goes round the driving line and every triangle of the track
   is coloured by whether the Dreamcast sends it for the chase view. The test is
   dc_render.c's: the game's list for where the eye is, then each group's box
   against the view, then each triangle's corners. */
'use strict';
const OFF_LIST = 1, OFF_VIEW = 2, SENT = 3, BIG = 4; // 0: never drawn (hidden())
const LENS = { x: 320 / (1.73205 * 448 * 4 / 3 / 2), y: 240 / (1.73205 * 1.30122 * 240) }; // dc_game_cam: half the view at 1 m
const FAR = 4000, NEAR = .2, BUFFER_KB = 2048;
const top3 = { x: 0, z: 0, s: 1, at: 0, play: true, follow: false, speed: 40, road: null, most: 0, mostAt: 0, now: null };
const ov = $('#ov'), oc = ov.getContext('2d');

const TVS = `#version 300 es
layout(location=0) in vec3 p; layout(location=1) in vec2 uv; layout(location=2) in vec4 col;
uniform vec4 v; uniform highp usampler2D st; out vec2 t; out vec4 c; flat out uint k, big, e;
void main(){ int i=gl_VertexID/3; k=texelFetch(st,ivec2(i&2047,i>>11),0).r; big=k>>2&1u; e=k>>3; k&=3u; t=uv; c=vec4(col.rgb*2.,col.a);
 // what is drawn lies over what is not, then the higher over the lower;
 // the ground's huge triangles under all of it
 float h=clamp((p.y+2000.)/8000.,0.,1.);
 gl_Position=k==0u?vec4(2.,2.,2.,1.):vec4((p.x-v.x)*v.z,(v.y-p.z)*v.w,big>0u?.98-h*.01-float(k)*.004:.9-(float(k)-1.+h)*.5,1.); }`;
const TFS = `#version 300 es
precision highp float; in vec2 t; in vec4 c; flat in uint k, big, e; out vec4 o; uniform sampler2D s; uniform int textured;
void main(){ vec4 x=textured==1?texture(s,t):vec4(1.); if(x.a*c.a<.2) discard;
 float l=.35+.65*clamp(dot(x.rgb*c.rgb,vec3(.3,.6,.1))*1.5,0.,1.);
 o=vec4((e==1u?vec3(1.,.55,.1):e==2u?vec3(.16,.13,.15):k==3u?vec3(.25,1.,.35):k==2u?vec3(.2,.38,.75):vec3(.40,.32,.32))*l*(big>0u?.45:1.),1.); }`;
const tprog = program(TVS, TFS), T = {};
for (const n of ['v', 'st', 's', 'textured']) T[n] = gl.getUniformLocation(tprog, n);

// One lap down the middle of the road. The runway's points are the track's two
// edges, then pieces such as the pit lane, one after another.
function parseRoad(ab) {
  const d = new DataView(ab), r = d.getUint32(0xdc, true), n = d.getUint16(r + 0x4e, true), o = r + d.getUint32(r + 0x84, true);
  const lap = d.getFloat32(r + 0x14, true), all = [], dist = (a, b) => Math.sqrt((a[0] - b[0]) ** 2 + (a[1] - b[1]) ** 2 + (a[2] - b[2]) ** 2);
  for (let i = 0; i < n; i++) all.push([0, 4, 8].map(k => d.getFloat32(o + i * 16 + k, true)));
  const loops = [], open = [];
  for (let a = 0; a < n - 1;) {
    let cut = 0, gap = 60, i = a + 1, len = 0;
    for (; i < n; i++) {
      const step = dist(all[i], all[i - 1]), g = dist(all[i], all[a]);
      if (step > 30 || len + step > lap * 1.25) break; // the points jump: another piece
      len += step;
      if (len > lap * .75 && g < gap) { gap = g; cut = i; }
    }
    if (cut) loops.push(all.slice(a, cut + 1)); else open.push({ p: all.slice(a, i), len });
    a = cut ? cut + 1 : i;
  }
  const closed = loops.length > 0;
  let p = closed ? loops[0] : open.sort((a, b) => b.len - a.len)[0]?.p;
  if (!p || p.length < 2) return null;
  if (loops.length > 1) {
    const q = loops[1];
    p = p.map(([x, y, z]) => { // halfway to the nearest place on the other edge
      let best = 3600, X = x, Y = y, Z = z;
      for (let i = 0; i < q.length; i++) {
        const b = q[i];
        if ((x - b[0]) ** 2 + (z - b[2]) ** 2 > 8100) continue;
        const c = q[(i + 1) % q.length], ux = c[0] - b[0], uy = c[1] - b[1], uz = c[2] - b[2], l = ux * ux + uy * uy + uz * uz;
        const t = l ? Math.max(0, Math.min(1, ((x - b[0]) * ux + (y - b[1]) * uy + (z - b[2]) * uz) / l)) : 0;
        const ex = b[0] + ux * t, ey = b[1] + uy * t, ez = b[2] + uz * t, g = (x - ex) ** 2 + (y - ey) ** 2 + (z - ez) ** 2;
        if (g < best) { best = g; X = ex; Y = ey; Z = ez; }
      }
      return [(x + X) / 2, (y + Y) / 2, (z + Z) / 2];
    });
    // the nearest place jumps in bends: evened out over 5 points each way
    const m = p, len = m.length;
    p = m.map((_, i) => [0, 1, 2].map(k => { let v = 0; for (let j = -5; j <= 5; j++) v += m[(i + j + len) % len][k]; return v / 11; }));
  }
  // the way the cars on the grid face
  if (d.getUint16(r + 0x3a, true)) {
    const g = r + d.getUint32(r + 0x5c, true), at = [0, 4, 8].map(k => d.getFloat32(g + k, true)), h = d.getFloat32(g + 12, true);
    let near = 0; p.forEach((q, i) => { if (dist(q, at) < dist(p[near], at)) near = i; });
    const a = p[Math.max(0, near - 1)], b = p[Math.min(p.length - 1, near + 1)];
    if ((b[0] - a[0]) * -Math.sin(h) + (b[2] - a[2]) * -Math.cos(h) < 0) p.reverse();
  }
  const s = [0];
  for (let i = 1; i < p.length; i++) s.push(s[i - 1] + dist(p[i], p[i - 1]));
  return { p, s, length: s[s.length - 1], closed, edges: loops.length };
}
function along(m) {
  const { p, s, length, closed } = top3.road;
  m = closed ? (m % length + length) % length : Math.max(0, Math.min(length, m));
  let a = 0, b = s.length - 1;
  while (b - a > 1) { const c = a + b >> 1; if (s[c] <= m) a = c; else b = c; }
  const f = (m - s[a]) / (s[b] - s[a] || 1);
  return p[a].map((v, k) => v + (p[b][k] - v) * f);
}
// the race's chase camera (race_camera.h) behind a car on the line
function chase() {
  const car = along(top3.at), q = along(top3.at + 6), b = along(top3.at - 6);
  let f = [q[0] - b[0], 0, q[2] - b[2]]; const n = Math.hypot(f[0], f[2]) || 1; f = f.map(v => v / n);
  const eye = [car[0] - f[0] * 6.5, car[1] + 2.2, car[2] - f[2] * 6.5];
  return { car, f, eye, yaw: Math.atan2(f[0], -f[2]), pitch: Math.atan2(.8 - 2.2, 8.5) };
}

function inspect(c) {
  const cy = Math.cos(c.yaw), sy = Math.sin(c.yaw), cp = Math.cos(c.pitch), sp = Math.sin(c.pitch);
  const F = [sy * cp, sp, -cy * cp], R = [cy, 0, sy], U1 = [-sy * sp, cp, cy * sp];
  const list = dc.vision ? shownModels(dc.vision, c.eye) : null, tx = LENS.x, ty = LENS.y;
  const near = idea.load ? loaded() : null, seen = idea.hide ? seenHere() : null;
  const now = { hid: 0, hidBytes: 0, ram: 0, ramAll: 0, sent: 0, view: 0, list: 0, verts: 0, bytes: 0, groups: 0, all: 0 };
  // which sides of the view a point is past: left, right, up, down, near, far
  const past = (x, y, z) => {
    const X = x * R[0] + y * R[1] + z * R[2], Y = x * U1[0] + y * U1[1] + z * U1[2], Z = x * F[0] + y * F[1] + z * F[2];
    return (X < -tx * Z) | (X > tx * Z) << 1 | (Y > ty * Z) << 2 | (Y < -ty * Z) << 3 | (Z < NEAR) << 4 | (Z > FAR) << 5;
  };
  for (const s of [0, 1, 2, 4]) {
    const d = dc.sets[s]; if (!d || !d.n) continue;
    if (!d.big) { // longer than 60 m
      d.big = new Uint8Array(d.n);
      for (let i = 0, o = 0; i < d.n; i++, o += 9) {
        let m = 0;
        for (const [a, b] of [[0, 3], [3, 6], [6, 0]]) m = Math.max(m, Math.hypot(d.pos[o + a] - d.pos[o + b], d.pos[o + a + 2] - d.pos[o + b + 2]));
        if (m > 60 || s === 1) d.big[i] = BIG;
      }
    }
    const e = s === 2 ? [0, 0, 0] : c.eye, st = d.state;
    for (let gi = 0; gi < d.groups.length; gi++) {
      const g = d.groups[gi], end = g.first + g.n, gone = near && s === 0 && !near.has(g.model);
      const unseen = seen && s < 2 && !seen.some(f => f[s][gi]);
      let why = SENT;
      if (s === 0) { now.ramAll += groupBytes(g); if (!gone) now.ram += groupBytes(g); }
      if (s === 0 && list && !list.has(g.model)) why = OFF_LIST;
      else {
        let all = 63;
        for (let k = 0; k < 8 && all; k++) all &= past((k & 1 ? g.hi : g.lo)[0] - e[0], (k & 2 ? g.hi : g.lo)[1] - e[1], (k & 4 ? g.hi : g.lo)[2] - e[2]);
        if (all) why = OFF_VIEW; else now.groups++;
      }
      let run = 0, strip = -1;
      const close = () => { // a run of triangles as the PVR keeps it: pieces of 6, 3 words and 6 a vertex
        if (!run) return;
        const pieces = Math.ceil(run / 6), b = pieces * 12 + (run + 2 * pieces) * 24; if (unseen) now.hidBytes += b; else { now.verts += run + 2; now.bytes += b; } run = 0;
      };
      for (let i = g.first; i < end; i++) {
        if (d.flags[i] & DEST) { st[i] = 0; continue; }
        let k = why, clip = false;
        if (why === SENT) {
          const p = d.pos, o = i * 9;
          const a = past(p[o] - e[0], p[o + 1] - e[1], p[o + 2] - e[2]), b = past(p[o + 3] - e[0], p[o + 4] - e[1], p[o + 5] - e[2]), q = past(p[o + 6] - e[0], p[o + 7] - e[1], p[o + 8] - e[2]);
          if (a & b & q & 31) k = OFF_VIEW; else clip = !!((a | b | q) & 16);
          if (d.stripAt[i] !== strip || k !== SENT || clip) close();
          strip = d.stripAt[i];
          if (k === SENT) { run++; if (clip) close(); }
        }
        st[i] = k | d.big[i] | (gone ? OUT : unseen && k === SENT ? HIDDEN : 0);
        if (s === 0) { now.all++; if (k === SENT) unseen ? now.hid++ : now.sent++; else if (k === OFF_VIEW) now.view++; else now.list++; }
      }
      close();
    }
  }
  now.kb = now.bytes / 1024;
  return now;
}

function stateTexture(d) {
  const h = Math.ceil(d.n / 2048);
  gl.activeTexture(gl.TEXTURE1);
  if (!d.statetex) {
    d.statetex = gl.createTexture(); gl.bindTexture(gl.TEXTURE_2D, d.statetex);
    gl.texStorage2D(gl.TEXTURE_2D, 1, gl.R8UI, 2048, h);
    for (const f of [gl.TEXTURE_MIN_FILTER, gl.TEXTURE_MAG_FILTER]) gl.texParameteri(gl.TEXTURE_2D, f, gl.NEAREST);
  } else gl.bindTexture(gl.TEXTURE_2D, d.statetex);
  gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1);
  gl.texSubImage2D(gl.TEXTURE_2D, 0, 0, 0, 2048, h, gl.RED_INTEGER, gl.UNSIGNED_BYTE, d.state);
  gl.pixelStorei(gl.UNPACK_ALIGNMENT, 4);
  gl.activeTexture(gl.TEXTURE0);
}

function topFit() {
  if (!top3.road) return;
  const p = top3.road.p, x = p.map(v => v[0]), z = p.map(v => v[2]), lo = [Math.min(...x), Math.min(...z)], hi = [Math.max(...x), Math.max(...z)];
  top3.x = (lo[0] + hi[0]) / 2; top3.z = (lo[1] + hi[1]) / 2;
  top3.s = Math.min(cv.clientWidth / (hi[0] - lo[0] + 120), cv.clientHeight / (hi[1] - lo[1] + 120));
  top3.follow = $('#follow').checked = false; dirty = true;
}
function topOpen(road) {
  top3.road = road; top3.at = 0; top3.most = 0; top3.now = null; ideasReset();
  if (road) { $('#lap').max = Math.floor(road.length); topFit(); }
}

function drawTop(w, h) {
  gl.bindFramebuffer(gl.FRAMEBUFFER, null); clear(0, w, h);
  gl.clearColor(.07, .075, .09, 1); gl.clear(gl.COLOR_BUFFER_BIT);
  const W = cv.clientWidth, H = cv.clientHeight, ratio = w / W;
  ov.width = w; ov.height = h; oc.setTransform(ratio, 0, 0, ratio, 0, 0);
  if (!dc || !top3.road) { oc.fillStyle = '#d8dce3'; oc.font = '14px system-ui'; oc.fillText(dc ? 'This track has no driving line.' : 'Not converted yet: run make assets.', 20, 50); return; }
  const c = chase(), now = top3.now = inspect(c);
  if (now.kb > top3.most) { top3.most = now.kb; top3.mostAt = top3.at; }
  if (top3.follow) { top3.x = c.car[0]; top3.z = c.car[2]; }

  gl.useProgram(tprog); gl.uniform4f(T.v, top3.x, top3.z, 2 * top3.s / W, 2 * top3.s / H);
  gl.uniform1i(T.s, 0); gl.uniform1i(T.st, 1);
  gl.enable(gl.DEPTH_TEST); gl.depthFunc(gl.LEQUAL); gl.depthMask(true); gl.disable(gl.BLEND); gl.disable(gl.CULL_FACE);
  for (const s of [1, 0]) {
    const d = dc.sets[s]; if (!d || !d.n || !shown[s]) continue;
    stateTexture(d); gl.bindVertexArray(d.vao);
    for (const r of d.runs) {
      gl.uniform1i(T.textured, r.tex >= 0 ? 1 : 0); if (r.tex >= 0) gl.bindTexture(gl.TEXTURE_2D, dc.gltex[r.tex]);
      gl.drawArrays(gl.TRIANGLES, r.first * 3, r.n * 3);
    }
  }
  gl.bindVertexArray(null);

  // what the car's camera sees, in the corner
  const iw = Math.min(360, W * .34), ih = iw * 3 / 4, keep = { ...cam }, box = [w - Math.round((iw + 10) * ratio), Math.round(10 * ratio), Math.round(iw * ratio), Math.round(ih * ratio)];
  Object.assign(cam, { p: c.eye, yaw: c.yaw, pitch: c.pitch, fov: Math.atan(LENS.y) * 360 / Math.PI, orbit: null });
  gl.viewport(...box); gl.scissor(...box); gl.clearColor(.32, .36, .42, 1); gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
  drawSide(dc, LENS.x / LENS.y, 'dc');
  Object.assign(cam, keep); gl.scissor(0, 0, w, h);
  oc.strokeStyle = '#d8dce3'; oc.lineWidth = 1; oc.strokeRect(W - iw - 10, H - ih - 10, iw, ih);

  // the line, the view and the car
  const at = q => [(q[0] - top3.x) * top3.s + W / 2, (q[2] - top3.z) * top3.s + H / 2];
  oc.save(); oc.beginPath(); oc.rect(0, 0, W, H); oc.rect(W - iw - 10, H - ih - 10, iw, ih); oc.clip('evenodd');
  oc.strokeStyle = '#ffffff55'; oc.beginPath(); top3.road.p.forEach((q, i) => oc[i ? 'lineTo' : 'moveTo'](...at(q))); oc.stroke();
  const e = at(c.eye), far = 3000, edge = k => at([c.eye[0] + (c.f[0] - c.f[2] * k) * far, 0, c.eye[2] + (c.f[2] + c.f[0] * k) * far]);
  oc.fillStyle = '#f0b42918'; oc.strokeStyle = '#f0b429'; oc.beginPath(); oc.moveTo(...edge(-LENS.x)); oc.lineTo(...e); oc.lineTo(...edge(LENS.x)); oc.fill(); oc.stroke();
  const p = at(c.car), a = Math.atan2(c.f[2], c.f[0]);
  oc.translate(...p); oc.rotate(a); oc.fillStyle = '#fff'; oc.strokeStyle = '#000'; oc.beginPath(); oc.moveTo(10, 0); oc.lineTo(-7, 6); oc.lineTo(-7, -6); oc.closePath(); oc.fill(); oc.stroke(); oc.restore();
  $('#lap').value = top3.at; $('#lapm').textContent = `${Math.round(top3.at)} of ${Math.round(top3.road.length)} m`;
}

function topStats() {
  const n = top3.now; if (!n) return;
  const row = (c, t, v) => `<tr><td><span class="key" style="background:${c}"></span>${t}</td><td>${N(v)}</td><td>${(100 * v / n.all).toFixed(0)}%</td></tr>`;
  $('#stats').innerHTML = `<tr><th>Track triangles</th><th>Now</th><th></th></tr>` + row('#40ff59', 'Drawn', n.sent) + row('#3361bf', 'Skipped: outside the camera', n.view) + row('#665252', "Skipped: not on the game's list", n.list) + ideaRows(n) +
    `<tr><td>Vertex buffer, estimated</td><td colspan="2" ${n.kb > BUFFER_KB ? 'style="color:var(--bad)"' : ''}>${N(Math.round(n.kb))} of ${BUFFER_KB} KB</td></tr>` +
    `<tr><td>Most so far</td><td colspan="2">${N(Math.round(top3.most))} KB at ${Math.round(top3.mostAt)} m</td></tr>` +
    `<tr><td colspan="3" class="dim">With far scenery, sky and road shine mask; without cars, the mirrored scenery and the HUD.</td></tr>`;
}

function topStep(dt) {
  if (mode !== 'top' || !top3.play || !top3.road || drag) return;
  top3.at += top3.speed * dt; if (top3.at >= top3.road.length) top3.at = 0; dirty = true;
}
function topDrag(dx, dy) { top3.x -= dx / top3.s; top3.z -= dy / top3.s; top3.follow = $('#follow').checked = false; dirty = true; }
function topWheel(e, k) {
  const r = cv.getBoundingClientRect(), x = e.clientX - r.left - r.width / 2, y = e.clientY - r.top - r.height / 2, s = Math.max(.02, Math.min(40, top3.s * k));
  if (!top3.follow) { top3.x += x / top3.s - x / s; top3.z += y / top3.s - y / s; }
  top3.s = s; dirty = true;
}
// a click puts the car at the nearest place on the line
function topClick(e) {
  if (!top3.road) return;
  const r = cv.getBoundingClientRect(), x = top3.x + (e.clientX - r.left - r.width / 2) / top3.s, z = top3.z + (e.clientY - r.top - r.height / 2) / top3.s;
  let best = 1e18; top3.road.p.forEach((q, i) => { const d = (q[0] - x) ** 2 + (q[2] - z) ** 2; if (d < best) { best = d; top3.at = top3.road.s[i]; } });
  dirty = true;
}
function topPlay(on) { top3.play = on; $('#play').textContent = on ? 'Pause' : 'Play'; }
$('#play').onclick = () => topPlay(!top3.play);
$('#lap').oninput = e => { topPlay(false); top3.at = +e.target.value; dirty = true; };
$('#speed').oninput = e => { top3.speed = +e.target.value / 3.6; $('#speedv').textContent = `${e.target.value} km/h`; };
$('#follow').onchange = e => { top3.follow = e.target.checked; if (top3.follow && top3.s < 1) top3.s = 1; dirty = true; };
$('#fit').onclick = topFit;
$('#speed').oninput({ target: $('#speed') });

fetch('/list').then(r => r.json()).then(l => { lists = l; fillList(); go(); }).catch(e => status('The viewer\'s server does not answer: ' + e.message, true));
requestAnimationFrame(frame);
