/* ---------- Rig core: DOM-free line finding and live wavetable building (ported from the first laser prototype) ---------- */

/* Find the laser line in an RGBA frame. For each position along the line, locate the
   brightest spot across it, then refine to sub-pixel with a weighted centroid.
   o: {dir:'h'|'v', channel, thresh, win}  Returns {pos, valid, along, across}. */
function extractLine(data, w, h, o) {
  const horiz = o.dir === 'h';
  const L = horiz ? w : h, S = horiz ? h : w;
  const pos = new Float32Array(L), valid = new Uint8Array(L), col = new Float32Array(S);
  for (let i = 0; i < L; i++) {
    for (let s = 0; s < S; s++) {
      const k = (horiz ? s * w + i : i * w + s) * 4;
      const r = data[k], g = data[k + 1], b = data[k + 2];
      let v;
      switch (o.channel) {
        case 'r': v = r; break;
        case 'b': v = b; break;
        case 'max': v = r > g ? (r > b ? r : b) : (g > b ? g : b); break;
        case 'green': v = g - 0.5 * (r + b); break;
        default: v = g;
      }
      col[s] = v;
    }
    let peak = -1, pi = -1;
    for (let s = 1; s < S - 1; s++) {
      const sm = (col[s - 1] + 2 * col[s] + col[s + 1]) * 0.25;
      if (sm > peak) { peak = sm; pi = s; }
    }
    if (peak < o.thresh) continue;
    const cut = peak * 0.4;                      // ignore the dim halo, keep the core
    const lo = Math.max(0, pi - o.win), hi = Math.min(S - 1, pi + o.win);
    let sw = 0, sx = 0;
    for (let s = lo; s <= hi; s++) {
      const wt = col[s] - cut;
      if (wt > 0) { sw += wt; sx += wt * s; }
    }
    if (sw <= 0) continue;
    pos[i] = sx / sw; valid[i] = 1;
  }
  return { pos, valid, along: L, across: S };
}

/* Turn an extracted line into one cycle of a waveform, with a band-limited copy per harmonic cap, exactly the
   layout the Microwave voice reads. The table is always the full cycle, so pitch comes only from the key played.
   o: {minPts, seam:'ramp'|'mirror'|'mirrorinv'|'none', level:'rms'|'peak', dir}
   Returns {levels|null, raw, spec, coverage, n, harmonics}. Up in the picture is positive. */
function buildLive(ex, o, caps) {
  const { pos, valid } = ex, L = pos.length, N = TABLE_SIZE;
  let a = -1, b = -1, cnt = 0;
  for (let i = 0; i < L; i++) if (valid[i]) { if (a < 0) a = i; b = i; cnt++; }
  const out = { levels: null, raw: null, spec: null, coverage: cnt / L, n: 0, harmonics: 0 };
  if (cnt < o.minPts || b - a < 3) return out;

  const n = b - a + 1, sg = o.dir === 'h' ? -1 : 1;   // image rows count downwards, so flip them
  const seg = new Float64Array(n);                    // line positions with gaps filled in
  let prev = a; seg[0] = sg * pos[a];
  for (let i = a + 1; i <= b; i++) {
    if (!valid[i]) continue;
    const p0 = sg * pos[prev], p1 = sg * pos[i];
    for (let j = prev + 1; j < i; j++) seg[j - a] = p0 + (p1 - p0) * (j - prev) / (i - prev);
    seg[i - a] = p1; prev = i;
  }
  out.n = n;

  let mean = 0; for (let i = 0; i < n; i++) mean += seg[i]; mean /= n;
  for (let i = 0; i < n; i++) seg[i] -= mean;
  let rawPeak = 1e-9; for (let i = 0; i < n; i++) rawPeak = Math.max(rawPeak, Math.abs(seg[i]));
  out.raw = new Float32Array(n); for (let i = 0; i < n; i++) out.raw[i] = seg[i] / rawPeak;

  // Make the loop continuous where the end meets the start.
  let src, len, period;
  if (o.seam === 'mirror' || o.seam === 'mirrorinv') {
    const sign = o.seam === 'mirrorinv' ? -1 : 1;
    if (sign < 0) {                                   // ends must sit at zero for the flipped half to join smoothly, so take out the ramp first
      const e0 = seg[0], e1 = seg[n - 1];
      for (let i = 0; i < n; i++) seg[i] -= e0 + (e1 - e0) * i / (n - 1);
    }
    len = 2 * (n - 1); src = new Float64Array(len); period = len;
    for (let i = 0; i < n; i++) src[i] = seg[i];
    for (let i = 1; i <= n - 2; i++) src[n - 1 + i] = sign * seg[n - 1 - i];
  } else {
    if (o.seam === 'ramp') {
      const e0 = seg[0], e1 = seg[n - 1];
      for (let i = 0; i < n; i++) seg[i] -= e0 + (e1 - e0) * i / (n - 1);
    }
    src = seg; len = n; period = n - 1;
  }

  // Resample to the fixed table length; this is what pins the pitch regardless of line length.
  const re = new Float64Array(N), im = new Float64Array(N);
  for (let j = 0; j < N; j++) {
    const t = j * period / N, i0 = Math.floor(t), f = t - i0;
    let i1 = i0 + 1; if (i1 >= len) i1 -= len;
    re[j] = src[i0] * (1 - f) + src[i1] * f;
  }
  fft(re, im, false);

  const levels = new Float32Array(caps.length * N), tr = new Float64Array(N), ti = new Float64Array(N);
  let scale = 1;
  for (let l = 0; l < caps.length; l++) {
    const H = Math.max(1, Math.min(caps[l], N / 2 - 1));
    tr.set(re); ti.set(im);
    tr[0] = 0; ti[0] = 0;
    for (let k = H + 1; k <= N - H - 1; k++) { tr[k] = 0; ti[k] = 0; }
    if (l === 0) {                                    // spectrum for the display, before the inverse transform
      out.harmonics = H; out.spec = new Float32Array(64);
      for (let k = 1; k <= 64; k++) out.spec[k - 1] = k <= H ? 2 * Math.hypot(tr[k], ti[k]) / N : 0;
    }
    fft(tr, ti, true);
    if (l === 0) {                                    // loudness is set from the fullest copy so all copies stay in step
      let peak = 1e-12, ss = 0;
      for (let j = 0; j < N; j++) { peak = Math.max(peak, Math.abs(tr[j])); ss += tr[j] * tr[j]; }
      const rms = Math.sqrt(ss / N);
      if (rms < 1e-9) return out;
      scale = o.level === 'peak' ? 0.9 / peak : Math.min(0.25 / rms, 0.95 / peak);
      for (let k = 0; k < 64; k++) out.spec[k] *= scale;
    }
    for (let j = 0; j < N; j++) levels[l * N + j] = tr[j] * scale;
  }
  out.levels = levels;
  return out;
}
