// Runs the web page's own DOM-free code and dumps reference data for the C++ port to be checked against.
const fs = require('fs'), vm = require('vm');
const html = fs.readFileSync(process.argv[2], 'utf8');
const grab = id => { const m = html.match(new RegExp('<script id="' + id + '">([\\s\\S]*?)</script>')); return m[1]; };
const ctx = vm.createContext({ console, Math, Float32Array, Float64Array, Uint8Array, Uint16Array, Uint32Array, Int32Array, DataView, TextDecoder, atob: s => Buffer.from(s, 'base64').toString('binary'), Array, Object });
vm.runInContext(grab('core') + '\n;this.Core = Core;', ctx);
vm.runInContext(grab('shapes') + '\n;this.Shapes = Shapes;', ctx);
const { Core, Shapes } = ctx, out = process.argv[3]; fs.mkdirSync(out, { recursive: true });
const want = (process.argv[4] || 'bunny,castillo').split(',');
const FR = 144, L = Core.LEVEL_CAPS.length, N = Core.TABLE_SIZE, B = Core.BINS;
for (const name of want) {
  const o = Shapes.list.find(s => s.id === name || s.name.toLowerCase().includes(name));
  if (!o) { console.error('no shape', name); process.exit(1); }
  const raw = Float32Array.from(o.make());
  const m = Core.orient(raw, 'z'), bank = new Float32Array(FR * L * N), p = new Float32Array(B), v = new Uint8Array(B);
  let ok = new Uint8Array(FR);
  for (let f = 0; f < FR; f++) {
    Core.sliceProfile(m.tri, m.F, -2 * Math.PI * f / FR, m.H, B, p, m.accel);
    for (let k = 0; k < B; k++) v[k] = p[k] > -1e30 ? 1 : 0;
    const lv = Core.buildLevels({ pos: p, valid: v }, { minPts: 16 }, Core.LEVEL_CAPS);
    if (lv) { bank.set(lv, f * L * N); ok[f] = 1; }
  }
  for (let f = 0; f < FR; f++) { if (ok[f]) continue; let s = f; while (!ok[s]) s = (s - 1 + FR) % FR; bank.copyWithin(f * L * N, s * L * N, (s + 1) * L * N); }
  // voice scenario
  const sr = 48000, vc = new Core.Voice(sr), blocks = [];
  vc.msg({ bank, M: FR, L, caps: Core.LEVEL_CAPS });
  vc.msg({ speed: 0.8, run: true, vol: 0.7, dist: 0.5 });
  const res = [];
  const run = (n, bs) => { for (let o = 0; o < n; o += bs) { const b = new Float32Array(Math.min(bs, n - o)); vc.render(b); res.push(b); } };
  vc.msg({ note: { gate: 1, freq: 110, retrig: true, glide: 0.07 } }); run(24000, 256);
  vc.msg({ note: { gate: 1, freq: 165, retrig: false, glide: 0.07 } }); run(24000, 480);
  vc.msg({ dist: 0.9, speed: -1.5 }); run(12000, 128);
  vc.msg({ phase: 0.3 }); run(6000, 333);
  vc.msg({ note: { gate: 0 } }); run(12000, 512);
  const tot = res.reduce((a, b) => a + b.length, 0), all = new Float32Array(tot); let q = 0; for (const b of res) { all.set(b, q); q += b.length; }
  fs.writeFileSync(`${out}/${name}.raw`, Buffer.from(raw.buffer));
  fs.writeFileSync(`${out}/${name}.bank`, Buffer.from(bank.buffer));
  fs.writeFileSync(`${out}/${name}.voice`, Buffer.from(all.buffer));
  console.log(name, 'tris', m.F, 'bank', bank.length, 'voice samples', tot);
}
