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
