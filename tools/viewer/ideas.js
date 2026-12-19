/* Two ideas to try on the view from above (top.js); the game does neither yet.
   Loading: only the pieces near the car are in RAM, those on the game's lists
   from a little behind it to as far ahead as it gets in a few seconds.
   Hidden: from places all along the road the graphics card draws what is
   around, and the groups no pixel of which shows are left out of the lists. */
'use strict';
const HIDDEN = 8, OUT = 16, BEHIND = 30, STEP = 10, SIDES = [-5, 0, 5], FACE = 1024;
const idea = { load: false, hide: false, ahead: 4, lists: null, near: null, nearKey: '', seen: null, baking: 0 };
const groupBytes = g => g.nv * 12 + g.ns * 8 + 64; // as in RAM: dcm_pvert, dcm_strip, dcm_group and its grid

function ideasReset() { idea.lists = idea.near = idea.seen = null; idea.nearKey = ''; idea.baking++; bakeText(); }
const steps = () => Math.max(1, Math.floor(top3.road.length / STEP));
const stepAt = i => top3.road.closed ? (i % steps() + steps()) % steps() : Math.max(0, Math.min(steps() - 1, i));

// the groups of the track that are in RAM with the car where it is
function loaded() {
  if (!dc.vision) return null;
  if (!idea.lists) idea.lists = Array.from({ length: steps() }, (_, i) => { const p = along(i * STEP); return shownModels(dc.vision, [p[0], p[1] + 2.2, p[2]]); });
  const at = Math.floor(top3.at / STEP), far = Math.ceil(Math.max(top3.speed, 20) * idea.ahead / STEP), key = at + ',' + far;
  if (key !== idea.nearKey) {
    const s = new Set(); for (let i = -BEHIND / STEP; i <= far; i++) for (const m of idea.lists[stepAt(at + i)]) s.add(m);
    idea.near = s; idea.nearKey = key;
  }
  return idea.near;
}

// the groups seen from the places around the car: seen[step][set] has a byte a group
function seenHere() {
  if (!idea.seen) return null;
  const i = Math.floor(top3.at / STEP); // the camera is 6.5 m behind the car
  return [-2, -1, 0, 1].map(k => idea.seen[stepAt(i + k)]);
}

const bakeText = t => { $('#bake').textContent = t || (idea.seen ? 'Hidden pieces found' : 'Find what is hidden'); $('#hide').disabled = !idea.seen; if (!idea.seen) idea.hide = $('#hide').checked = false; };
async function bake() {
  if (!dc || !top3.road || kind !== 'crs') return;
  const me = ++idea.baking, side = dc, seen = [], t = target('bake', FACE, FACE), n = steps(), play = top3.play;
  topPlay(false); idea.seen = null; bakeText('0%');
  for (const s of [0, 1]) { // each group's runs, its own triangles only
    const d = side.sets[s]; let k = 0;
    for (const g of d.groups) {
      g.runs = [];
      while (k && d.runs[k].first > g.first) k--;
      for (; k < d.runs.length && d.runs[k].first < g.first + g.n; k++) {
        const r = d.runs[k], a = Math.max(r.first, g.first), b = Math.min(r.first + r.n, g.first + g.n);
        if (b > a && !hidden(r)) g.runs.push({ ...r, first: a, n: b - a });
        if (r.first + r.n > g.first + g.n) break;
      }
    }
  }
  const paint = (r, m) => {
    if (r.flags & CULL) gl.enable(gl.CULL_FACE); else gl.disable(gl.CULL_FACE);
    const cut = r.tex >= 0 && r.func !== 255;
    if (cut) gl.bindTexture(gl.TEXTURE_2D, side.gltex[r.tex]);
    gl.uniform1i(U.textured, cut ? 1 : 0); gl.uniform1i(U.func, r.func); gl.uniform1f(U.ref, r.ref);
    gl.drawArrays(gl.TRIANGLES, r.first * 3, r.n * 3);
  };
  const look = (e, yaw, found) => {
    const keep = { ...cam }; Object.assign(cam, { p: e, yaw, pitch: 0, fov: 90, orbit: null });
    const m = matrix(1, false), list = side.vision ? shownModels(side.vision, e) : null; Object.assign(cam, keep);
    gl.bindFramebuffer(gl.FRAMEBUFFER, t.fb); clear(0, FACE, FACE);
    gl.useProgram(prog); gl.uniformMatrix4fv(U.m, false, m); gl.uniform1i(U.s, 0); gl.uniform1i(U.wire, 0); gl.uniform1i(U.env, 0); gl.uniform1i(U.pick, 0); gl.uniform3f(U.at, 0, 0, 0);
    gl.disable(gl.BLEND); gl.enable(gl.DEPTH_TEST); gl.depthFunc(gl.LEQUAL); gl.colorMask(false, false, false, false);
    const near = [0, 1].map(s => side.sets[s].groups.map((g, i) => ({ g, i })).filter(({ g }) => g.runs.length && !(s === 0 && list && !list.has(g.model)) && !boxOut(m, g, [0, 0, 0])));
    // what hides things first: not the see-through layers
    for (const s of [0, 1]) { gl.bindVertexArray(side.sets[s].vao); for (const { g } of near[s]) for (const r of g.runs) if (!(r.flags & BLEND)) paint(r); }
    gl.depthMask(false);
    const asked = [];
    for (const s of [0, 1]) {
      gl.bindVertexArray(side.sets[s].vao);
      for (const { g, i } of near[s]) {
        if (found[s][i]) continue;
        const q = gl.createQuery(); gl.beginQuery(gl.ANY_SAMPLES_PASSED, q); for (const r of g.runs) paint(r); gl.endQuery(gl.ANY_SAMPLES_PASSED);
        asked.push([q, s, i]);
      }
    }
    gl.depthMask(true); gl.colorMask(true, true, true, true); gl.bindVertexArray(null); gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    return asked;
  };
  for (let i = 0; i < n; i++) {
    const p = along(i * STEP), q = along(i * STEP + 4), b = along(i * STEP - 4), l = Math.hypot(q[0] - b[0], q[2] - b[2]) || 1, fx = (q[0] - b[0]) / l, fz = (q[2] - b[2]) / l;
    const found = [0, 1].map(s => new Uint8Array(side.sets[s].groups.length)); let asked = [];
    for (const w of SIDES) for (let k = 0; k < 4; k++) asked.push(...look([p[0] - fz * w, p[1] + 2.2, p[2] + fx * w], k * Math.PI / 2, found));
    gl.flush();
    for (const [q2, s, g] of asked) { // the answers come once the page has had a turn
      while (!gl.getQueryParameter(q2, gl.QUERY_RESULT_AVAILABLE)) await new Promise(r => setTimeout(r, 0));
      if (me !== idea.baking || side !== dc) { gl.deleteQuery(q2); continue; }
      if (gl.getQueryParameter(q2, gl.QUERY_RESULT)) found[s][g] = 1;
      gl.deleteQuery(q2);
    }
    if (me !== idea.baking || side !== dc) return;
    seen.push(found); bakeText(Math.round(100 * (i + 1) / n) + '%');
  }
  idea.seen = seen; bakeText(); $('#hide').checked = idea.hide = true; top3.most = 0; topPlay(play); dirty = true;
}

function ideaRows(now) {
  let h = '';
  if (idea.load) h += `<tr><td>Track's shapes in RAM</td><td colspan="2">${N(Math.round(now.ram / 1024))} of ${N(Math.round(now.ramAll / 1024))} KB</td></tr>`;
  if (idea.hide) h += `<tr><td>Left out as hidden</td><td colspan="2">${N(now.hid)} triangles, ${N(Math.round(now.hidBytes / 1024))} KB</td></tr>`;
  return h;
}
$('#load').onchange = e => { idea.load = e.target.checked; dirty = true; };
$('#hide').onchange = e => { idea.hide = e.target.checked; top3.most = 0; dirty = true; };
$('#bake').onclick = () => bake().catch(e => status(e.message, true));
bakeText();

/* A car without most of its textures (the user's idea): a surface whose picture
   hardly differs from plain colours gets the picture's colours in its vertices.
   plainCar measures it: each texture's error where the car uses it (RMS, 0..255),
   and whether holes in it give a shape, which no vertex colour can. */
const plain = { limit: 24, side: null, info: null, env: null, of: null, solid: false };
const GRID = 10, SPOTS = [];
for (let i = 0; i < GRID; i++) for (let j = 0; i + j < GRID; j++) SPOTS.push([(i + 1 / 3) / GRID, (j + 1 / 3) / GRID]);
function texel(T, u, v) {
  const x = Math.min(T.w - 1, Math.floor((T.cu ? Math.min(1, Math.max(0, u)) : u - Math.floor(u)) * T.w)), y = Math.min(T.h - 1, Math.floor((T.cv ? Math.min(1, Math.max(0, v)) : v - Math.floor(v)) * T.h));
  return (y * T.w + x) * 4;
}
function plainCar(side) {
  const d = side.sets[0], verts = new Map(), id = new Int32Array(d.n * 3), sum = [], use = side.tex.map(() => ({ err: 0, n: 0, holes: 0, rgb: [0, 0, 0] }));
  const each = (t, f) => {
    const T = side.tex[d.tex[t]], o = t * 6, w = d.uv;
    for (const [b, c] of SPOTS) { const a = 1 - b - c; f(T.rgba, texel(T, w[o] * a + w[o + 2] * b + w[o + 4] * c, w[o + 1] * a + w[o + 3] * b + w[o + 5] * c), a, b, c); }
  };
  for (let t = 0; t < d.n; t++) {
    if (d.tex[t] < 0) continue;
    for (let c = 0; c < 3; c++) {
      const k = d.stripAt[t] + ',' + d.pos.subarray(t * 9 + c * 3, t * 9 + c * 3 + 3).join() + ',' + d.uv.subarray(t * 6 + c * 2, t * 6 + c * 2 + 2).join();
      if (!verts.has(k)) { verts.set(k, sum.length / 5); sum.push(0, 0, 0, 0, 0); }
      id[t * 3 + c] = verts.get(k);
    }
    const U0 = use[d.tex[t]], p = d.pos, q = t * 9, e = i => p[q + 3 + i] - p[q + i], g = i => p[q + 6 + i] - p[q + i];
    const area = Math.hypot(e(1) * g(2) - e(2) * g(1), e(2) * g(0) - e(0) * g(2), e(0) * g(1) - e(1) * g(0)) + 1e-9;
    each(t, (px, at, a, b, c) => {
      U0.n += area; if (px[at + 3] < 128 && d.flags[t] & CUT) { U0.holes += area; return; }
      for (let j = 0; j < 3; j++) U0.rgb[j] += px[at + j] * area;
      [a, b, c].forEach((w, i) => { const o = id[t * 3 + i] * 5, k = w * w; for (let j = 0; j < 4; j++) sum[o + j] += px[at + j] * k; sum[o + 4] += k; });
    });
    U0.area = (U0.area || 0) + area;
  }
  for (const u of use) u.rgb = u.rgb.map(v => v / Math.max(1e-9, u.n - u.holes));
  const colour = (t, c) => { const o = id[t * 3 + c] * 5, w = sum[o + 4] || 1; return [0, 1, 2, 3].map(j => sum[o + j] / w); };
  for (let t = 0; t < d.n; t++) if (d.tex[t] >= 0) {
    const u = use[d.tex[t]], C = [0, 1, 2].map(c => colour(t, c));
    each(t, (px, at, a, b, c) => { if (px[at + 3] < 128 && d.flags[t] & CUT) return; for (let j = 0; j < 3; j++) u.err += (px[at + j] - C[0][j] * a - C[1][j] * b - C[2][j] * c) ** 2; });
    u.spots = (u.spots || 0) + SPOTS.length;
  }
  for (const u of use) { u.rms = Math.sqrt(u.err / 3 / (u.spots || 1)); u.shape = u.holes > u.n * .01; }
  return { use, colour };
}
const goesPlain = (info, t, limit) => t >= 0 && info.use[t].n > 0 && !info.use[t].shape && info.use[t].rms <= limit;
// what the PVR's buffer and memory save: a plain surface with a reflection on it goes once, the colour as the offset colour
function plainSums(side, info, limit) {
  const d = side.sets[0], at = new Set(), r = { tex: 0, texNow: 0, left: 0, count: 0, shapes: 0, now: 0, then: 0 }, key = t => [0, 1, 2].map(c => [0, 1, 2].map(x => d.pos[t * 9 + c * 3 + x].toFixed(4)).join()).sort().join(';') + d.model[t];
  info.use.forEach((u, i) => { if (!u.n) return; r.count++; r.texNow += side.tex[i].bytes; if (goesPlain(info, i, limit)) r.tex += side.tex[i].bytes; else { r.left++; if (u.shape) r.shapes += side.tex[i].bytes; } });
  for (let t = 0; t < d.n; t++) if (d.flags[t] & ENV) at.add(key(t));
  const took = new Set(), words = (n, w) => n * w * 4;
  const runs = []; for (let t = 0; t < d.n; t++) { if (d.flags[t] & LAMP_ON || d.model[t] === 14) continue; const l = runs[runs.length - 1]; if (l && l.k === d.stripAt[t]) l.t.push(t); else runs.push({ k: d.stripAt[t], t: [t] }); }
  for (const q of runs) if (!(d.flags[q.t[0]] & ENV)) { // strips: n triangles have n + 2 corners
    const n = q.t.length + 2, t0 = q.t[0], textured = d.tex[t0] >= 0, p = goesPlain(info, d.tex[t0], limit) || !textured, shiny = p && q.t.every(t => at.has(key(t)));
    r.now += words(n, textured ? 6 : 4); r.then += words(n, shiny ? 7 : p ? 4 : 6); if (shiny) q.t.forEach(t => took.add(key(t)));
  }
  for (const q of runs) if (d.flags[q.t[0]] & ENV) { const n = q.t.length + 2; r.now += words(n, 6); if (!q.t.every(t => took.has(key(t)))) r.then += words(n, 6); }
  return r;
}

// the reflections are the first corner's of Tsukuba, as in a race there
async function plainEnv() {
  if (plain.env || plain.asked) return;
  plain.asked = true;
  try {
    const ab = await get('/data/dc/crs/tsukuba'), d = new DataView(ab), u = o => d.getUint32(o, true), n = d.getInt32(300, true);
    let o = 372 + 60 + u(360) + u(364); for (let i = 0; i < n; i++) o += 16 + u(o + 8);
    const t = decodeDT(ab.slice(o + 16, o + 16 + u(o + 8))), id = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, id); gl.texImage2D(gl.TEXTURE_2D, 0, gl.RGBA, t.w, t.h, 0, gl.RGBA, gl.UNSIGNED_BYTE, t.rgba); gl.generateMipmap(gl.TEXTURE_2D);
    plain.env = { id, shine: [d.getFloat32(292, true), d.getFloat32(296, true)] }; dirty = true;
  } catch (e) { plain.asked = false; status('No reflections: ' + e.message, true); }
}
function plainReset() { if (plain.side) release(plain.side); plain.side = plain.info = null; }
function plainSide() {
  if (!plain.info) plain.info = plainCar(dc);
  if (plain.side) return plain.side;
  const d = dc.sets[0], e = { ...d, col: d.col.slice(), amb: d.amb.slice(), tex: d.tex.slice(), func: d.func.slice() };
  for (let t = 0; t < d.n; t++) if (goesPlain(plain.info, d.tex[t], plain.limit)) {
    e.tex[t] = -1; e.func[t] = 255;
    for (let c = 0; c < 3; c++) { const k = plain.info.colour(t, c); if (plain.solid) plain.info.use[d.tex[t]].rgb.forEach((v, j) => { k[j] = v; }); for (let j = 0; j < 4; j++) { const o = t * 12 + c * 4 + j; e.col[o] *= k[j] / 255; if (j < 3) e.amb[o] *= k[j] / 255; } }
  }
  plain.side = { ...dc, sets: [e, ...dc.sets.slice(1).map(s => ({ ...s }))] }; upload(plain.side);
  return plain.side;
}
function plainStats() {
  const r = plainSums(dc, plain.info, plain.limit), kb = v => N(Math.round(v / 1024)) + ' KB', row = (a, b, c) => `<tr><td>${a}</td><td>${b}</td><td>${c}</td></tr>`;
  $('#stats').innerHTML = '<tr><th>The whole car</th><th>Now</th><th>Plain</th></tr>' + row('Textures', r.count, r.left) + row('Texture memory', kb(r.texNow), kb(r.texNow - r.tex)) + row('Vertex buffer', kb(r.now), kb(r.then)) +
    `<tr><td colspan="3" class="dim">Kept for their shape: ${kb(r.shapes)}. Vertex buffer: every side of the car, colour and reflection in one go where a plain part has both.</td></tr>`;
}
$('#limit').oninput = e => { plain.limit = +e.target.value; if (plain.side) { release(plain.side); plain.side = null; } dirty = true; };
$('#solid').onchange = e => { plain.solid = e.target.checked; $('#limit').oninput({ target: $('#limit') }); };
