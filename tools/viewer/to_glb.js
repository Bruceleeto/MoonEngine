// A track as .glb, for other engines (DMS-Engine's examples/tsukuba):
//   node tools/viewer/to_glb.js <track> <out dir>
//   node tools/viewer/to_glb.js car/<label> <out dir>
// From the disc's own triangles (build/linux/viewer/crs_<track>.gtv, made when
// the viewer opens the track): track.glb, far.glb, sky.glb, one mesh a material,
// the light in vertex colours; lap.bin, the middle of the road every 2 m (floats
// x y z). Left out: the road's shine and mirrored scenery, layers that blend by
// the frame's alpha, vertex alpha (DMS has none of them). The output is game
// data: never commit it.
'use strict';
const fs = require('fs'), path = require('path'), zlib = require('zlib');
const [name, out] = process.argv.slice(2), root = path.join(__dirname, '../..');
if (!out) { console.error('node to_glb.js <track> <out dir>'); process.exit(2); }
// car/<label>: the car's own triangles as car.glb (build/linux/viewer/car_<label>.gtv)
const car = name.startsWith('car/');
const d = fs.readFileSync(`${root}/build/linux/viewer/${car ? 'car_' + name.slice(4) : 'crs_' + name}.gtv`);
let o = 80;
const textures = [], sets = [];
for (let i = 0; i < d.readUInt32LE(4); i++) {
  const w = d.readUInt16LE(o), h = d.readUInt16LE(o + 2);
  textures.push({ w, h, u: d[o + 4], v: d[o + 5], hash: d.readUInt32LE(o + 8), px: d.subarray(o + 12, o + 12 + w * h * 4) });
  o += 12 + w * h * 4;
}
for (let s = 0; s < d.readUInt32LE(8); s++) {
  const n = d.readUInt32LE(o); o += 4;
  const part = size => { const a = o; o += n * size; return a; };
  sets.push({ n, pos: part(36), uv: part(24), col: part(24), amb: part(24), nrm: part(12), info: part(8) });
}

// Texels are often half bright with colours up to 2: some of that moves into the
// texture, as in gt4_dcmesh (tex_gain)
for (const t of textures) {
  const hist = new Uint32Array(256); let n = 0, over = 0, top = 255;
  t.clear = false;
  for (let i = 0; i < t.px.length; i += 4) {
    if (t.px[i + 3] < 250) t.clear = true;
    if (t.px[i + 3]) { hist[Math.max(t.px[i], t.px[i + 1], t.px[i + 2])]++; n++; }
  }
  while (top > 1 && (over += hist[top]) <= n / 200) top--;
  t.gain = Math.min(2, 255 / top);
}

const crcs = Uint32Array.from({ length: 256 }, (_, i) => { for (let k = 0; k < 8; k++) i = i & 1 ? i >>> 1 ^ 0xedb88320 : i >>> 1; return i; });
function chunk(type, body) {
  const b = Buffer.concat([Buffer.alloc(4), Buffer.from(type), body, Buffer.alloc(4)]);
  let c = ~0; for (let i = 4; i < b.length - 4; i++) c = crcs[(c ^ b[i]) & 255] ^ c >>> 8;
  b.writeUInt32BE(body.length, 0); b.writeUInt32BE(~c >>> 0, b.length - 4); return b;
}
function png(t, alpha) {
  const n = alpha ? 4 : 3, rows = Buffer.alloc((t.w * n + 1) * t.h);
  for (let y = 0, q = 0; y < t.h; y++) {
    q++;
    for (let x = 0; x < t.w; x++) {
      const p = (y * t.w + x) * 4;
      for (let k = 0; k < 3; k++) rows[q++] = Math.min(255, Math.round(t.px[p + k] * t.gain));
      if (alpha) rows[q++] = t.px[p + 3];
    }
  }
  const head = Buffer.alloc(13); head.writeUInt32BE(t.w, 0); head.writeUInt32BE(t.h, 4); head[8] = 8; head[9] = alpha ? 6 : 2;
  return Buffer.concat([Buffer.from('\x89PNG\r\n\x1a\n', 'latin1'), chunk('IHDR', head), chunk('IDAT', zlib.deflateSync(rows)), chunk('IEND', Buffer.alloc(0))]);
}

function write(file, s) {
  const groups = new Map(); let left = 0, faint = 0, faded = 0, bright = 0;
  for (let i = 0; i < s.n; i++) {
    const q = s.info + i * 8, tex = d.readInt16LE(q), flags = d[q + 4], func = d[q + 6], ref = d[q + 7];
    if (flags & 4) { left++; continue; }
    // no vertex alpha there: a faint layer would come out solid, so it goes
    if (!car && (flags & 1) && [6, 14, 22].reduce((v, k) => v + d.readUInt16LE(s.col + i * 24 + k), 0) < 3 * 40000) { faint++; continue; }
    const t = tex < 0 ? null : textures[tex], alpha = t && t.clear;
    // a blended layer with a test that throws most soft texels away is a cut-out
    const mode = !alpha ? 'OPAQUE' : flags & 1 && !(func !== 255 && ref >= 64) ? 'BLEND' : 'MASK';
    const key = [t ? t.hash : 'none', t && t.w, t && t.u, t && t.v, mode, flags & 16].join();
    if (!groups.has(key)) groups.set(key, { t, mode, two: !(flags & 16), tris: [] });
    groups.get(key).tris.push(i);
  }
  const bin = []; let at = 0;
  const g = { asset: { version: '2.0' }, scene: 0, scenes: [{ nodes: [] }], nodes: [], meshes: [], materials: [], textures: [], images: [], samplers: [], accessors: [], bufferViews: [], buffers: [] };
  const view = b => { const pad = Buffer.alloc(-b.length & 3); g.bufferViews.push({ buffer: 0, byteOffset: at, byteLength: b.length }); bin.push(b, pad); at += b.length + pad.length; return g.bufferViews.length - 1; };
  const images = new Map(); let count = 0;
  for (const m of groups.values()) {
    const seen = new Map(), P = [], U = [], C = [], I = [], gain = m.t ? m.t.gain : 1;
    for (const i of m.tris) for (let j = 0; j < 3; j++) {
      const p = s.pos + i * 36 + j * 12, u = s.uv + i * 24 + j * 8, c = s.col + i * 24 + j * 8;
      const rgb = [0, 2, 4].map(k => { const v = d.readUInt16LE(c + k) / 65535 * 2 / gain; if (v > 1.02) bright++; return Math.round(Math.min(1, v) * 255); });
      if (d.readUInt16LE(c + 6) < 64000) faded++;
      const key = d.toString('latin1', p, p + 12) + d.toString('latin1', u, u + 8) + rgb;
      let v = seen.get(key);
      if (v === undefined) {
        seen.set(key, v = P.length / 3);
        P.push(d.readFloatLE(p), d.readFloatLE(p + 4), d.readFloatLE(p + 8)); U.push(d.readFloatLE(u), d.readFloatLE(u + 4)); C.push(...rgb, 255);
      }
      I.push(v);
    }
    count += m.tris.length;
    const acc = (a, type, comp, n, more) => { g.accessors.push({ bufferView: view(Buffer.from(a.buffer)), componentType: comp, count: n, type, ...more }); return g.accessors.length - 1; };
    const n = P.length / 3, lo = [1e9, 1e9, 1e9], hi = [-1e9, -1e9, -1e9];
    P.forEach((v, i) => { lo[i % 3] = Math.min(lo[i % 3], Math.fround(v)); hi[i % 3] = Math.max(hi[i % 3], Math.fround(v)); });
    const pbr = { metallicFactor: 0, roughnessFactor: 1 };
    if (m.t) {
      const key = m.t.hash + ',' + m.t.w + (m.mode === 'OPAQUE');
      if (!images.has(key)) { g.images.push({ bufferView: view(png(m.t, m.mode !== 'OPAQUE')), mimeType: 'image/png' }); images.set(key, g.images.length - 1); }
      g.samplers.push({ magFilter: 9729, minFilter: 9987, wrapS: m.t.u ? 33071 : 10497, wrapT: m.t.v ? 33071 : 10497 });
      g.textures.push({ source: images.get(key), sampler: g.samplers.length - 1 });
      pbr.baseColorTexture = { index: g.textures.length - 1 };
    }
    const mat = { name: `m${g.materials.length}`, pbrMetallicRoughness: pbr, alphaMode: m.mode, doubleSided: m.two };
    if (m.mode === 'MASK') mat.alphaCutoff = .5;
    g.materials.push(mat);
    g.meshes.push({ primitives: [{ material: g.materials.length - 1, indices: acc(Uint32Array.from(I), 'SCALAR', 5125, I.length), attributes: {
      POSITION: acc(Float32Array.from(P), 'VEC3', 5126, n, { min: lo, max: hi }), TEXCOORD_0: acc(Float32Array.from(U), 'VEC2', 5126, n), COLOR_0: acc(Uint8Array.from(C), 'VEC4', 5121, n, { normalized: true }) } }] });
    g.nodes.push({ mesh: g.meshes.length - 1 }); g.scenes[0].nodes.push(g.nodes.length - 1);
  }
  if (!count) return;
  for (const k of ['textures', 'images', 'samplers']) if (!g[k].length) delete g[k];
  g.buffers.push({ byteLength: at });
  let json = Buffer.from(JSON.stringify(g)); json = Buffer.concat([json, Buffer.alloc(-json.length & 3, 32)]);
  const head = Buffer.alloc(20), mid = Buffer.alloc(8);
  head.write('glTF'); head.writeUInt32LE(2, 4); head.writeUInt32LE(28 + json.length + at, 8); head.writeUInt32LE(json.length, 12); head.write('JSON', 16);
  mid.writeUInt32LE(at, 0); mid.write('BIN\0', 4);
  fs.writeFileSync(`${out}/${file}`, Buffer.concat([head, json, mid, ...bin]));
  console.log(`${file}: ${count} triangles, ${groups.size} materials, ${images.size} images; left out ${left} by the frame's alpha, ${faint} faint; corners: ${faded} lost their alpha, ${bright} channels too bright`);
}

fs.mkdirSync(out, { recursive: true });
if (car) { write('car.glb', sets[0]); process.exit(0); }
['track', 'far', 'sky'].forEach((f, i) => sets[i] && write(f + '.glb', sets[i]));

const top = fs.readFileSync(`${__dirname}/top.js`, 'utf8'), from = top.indexOf('function parseRoad');
const parseRoad = new Function(top.slice(from, top.indexOf('function along', from)) + '\nreturn parseRoad;')();
const crs = fs.readFileSync(`${root}/pc/dc/crs/${name}.crs`), road = parseRoad(crs.buffer.slice(crs.byteOffset, crs.byteOffset + crs.length));
if (road) {
  const p = road.p, lap = []; let over = 0;
  p.forEach((a, i) => {
    const b = p[(i + 1) % p.length], len = Math.hypot(b[0] - a[0], b[1] - a[1], b[2] - a[2]);
    for (; over < len; over += 2) lap.push(...a.map((v, k) => v + (b[k] - v) * over / len));
    over -= len;
  });
  fs.writeFileSync(`${out}/lap.bin`, Buffer.from(Float32Array.from(lap).buffer));
  console.log(`lap.bin: ${lap.length / 3} points`);
}
