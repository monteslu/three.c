// Path, Shape, ShapeUtils, Earcut, ShapeGeometry, ExtrudeGeometry and CapsuleGeometry (src/shapes.inc) against
// three.js r187: builds shapes, paths and geometries with three.js, writes the same cases in the line language
// test/test_shapes.c reads, runs it, and diffs vertex counts, positions / normals / uvs (within TOL), index arrays and
// their type, groups, and triangulateShape faces (exact). three.c takes floats: every number is a float32 on both sides.
//   node test/test_shapes.mjs build/test/test_shapes
// The control (T3_TEST_CONTROL=1) diffs each case against the next case's three.js geometry and must fail.
import { execFileSync } from 'node:child_process';
import { mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { existsSync } from 'node:fs';
import { pathToFileURL } from 'node:url';
const HERE = dirname(fileURLToPath(import.meta.url));
const ROOT = resolve(HERE, '..');
const PROG = resolve(process.argv[2] || join(ROOT, 'build', 'test', 'test_shapes'));
const PKG = join(ROOT, 'build', 'three-r187', 'package');
if (!existsSync(join(PKG, 'build', 'three.webgpu.js'))) { console.log('skip  test_shapes (three.js r187 not fetched: node tools/gen-programs.mjs --states basic)'); process.exit(0); }
globalThis.self ??= globalThis;
const THREE = await import(pathToFileURL(join(PKG, 'build', 'three.webgpu.js')).href);
const f = Math.fround;
const TOL = 1e-5;

// ── the cases, each built once into three.js objects and once into the line language ──
const cases = [];
const lines = [];
const V = (x, y) => new THREE.Vector2(f(x), f(y));
const flat = (pts) => pts.flatMap((p) => [p.x, p.y]).map(String).join(' ');

// a recorder that drives a THREE.Shape / Path and writes the same statements
function recorder() {
  const shapes = [];
  let cur = null;
  const op = (name, args0, fn0) => { const args = args0.map((a) => (typeof a === 'number' ? f(a) : a)); const fn = (c) => fn0(c, args); lines.push([name, ...args].join(' ')); fn(cur); return api; };
  const api = {
    shapes,
    shape(pts) { const s = new THREE.Shape(pts); shapes.push(s); cur = s; lines.push(pts ? 'shape ' + flat(pts) : 'shape'); return api; },
    hole(pts) { const h = new THREE.Path(pts); shapes.at(-1).holes.push(h); cur = h; lines.push(pts ? 'hole ' + flat(pts) : 'hole'); return api; },
    M: (x, y) => op('M', [x, y], (c, a) => c.moveTo(...a)),
    L: (x, y) => op('L', [x, y], (c, a) => c.lineTo(...a)),
    Q: (a, b, x, y) => op('Q', [a, b, x, y], (c, q) => c.quadraticCurveTo(...q)),
    C: (a, b, d, e, x, y) => op('C', [a, b, d, e, x, y], (c, q) => c.bezierCurveTo(...q)),
    A: (x, y, r, a0, a1, cw) => op('A', [x, y, r, a0, a1, cw ? 1 : 0], (c, q) => c.absarc(q[0], q[1], q[2], q[3], q[4], !!q[5])),
    R: (x, y, r, a0, a1, cw) => op('R', [x, y, r, a0, a1, cw ? 1 : 0], (c, q) => c.arc(q[0], q[1], q[2], q[3], q[4], !!q[5])),
    E: (x, y, rx, ry, a0, a1, cw, rot) => op('E', [x, y, rx, ry, a0, a1, cw ? 1 : 0, rot], (c, q) => c.absellipse(q[0], q[1], q[2], q[3], q[4], q[5], !!q[6], q[7])),
    S: (pts) => op('S', [flat(pts)], (c) => c.splineThru(pts)),
    Z: () => op('Z', [], (c) => c.closePath()),
  };
  return api;
}
const u = (v) => (v === undefined ? 'u' : typeof v === 'boolean' ? (v ? 1 : 0) : f(v));
const fopts = (o) => Object.fromEntries(Object.entries(o).map(([k, v]) => [k, typeof v === 'number' ? f(v) : v]));
function extrude(name, build, opts = {}) {
  lines.push(`case ${name} extrude ${[opts.depth, opts.steps, opts.curveSegments, opts.bevelEnabled, opts.bevelThickness, opts.bevelSize, opts.bevelOffset, opts.bevelSegments].map(u).join(' ')}`);
  const r = recorder();
  build(r);
  lines.push('end');
  cases.push({ name, geo: new THREE.ExtrudeGeometry(r.shapes.length === 1 ? r.shapes[0] : r.shapes, fopts(opts)) });
}
function shapeGeo(name, build, curveSegments, array) {
  lines.push(`case ${name} ${array ? 'shapegeoarr' : 'shapegeo'} ${curveSegments}`);
  const r = recorder();
  build(r);
  lines.push('end');
  cases.push({ name, geo: new THREE.ShapeGeometry(array ? r.shapes : r.shapes[0], curveSegments) });
}
function capsule(name, ...a) {
  const full = [1, 1, 4, 8, 1].map((d, i) => a[i] ?? d); // three.js's defaults for what the call leaves out
  lines.push(`case ${name} capsule ${full.join(' ')}`, 'end');
  cases.push({ name, geo: new THREE.CapsuleGeometry(...[1, 1, 4, 8, 1].map((d, i) => f(a[i] ?? d))) });
}
function tri(name, contour, holes = []) {
  lines.push(`case ${name} tri`, 'contour ' + flat(contour), ...holes.map((h) => 'hole_pts ' + flat(h)), 'end');
  cases.push({ name, faces: THREE.ShapeUtils.triangulateShape(contour.map((p) => p.clone()), holes.map((h) => h.map((p) => p.clone()))).flat() });
}

// deterministic pseudo random (mulberry32)
let seed = 12345;
const rnd = () => { seed |= 0; seed = (seed + 0x6d2b79f5) | 0; let t = Math.imul(seed ^ (seed >>> 15), 1 | seed); t = (t + Math.imul(t ^ (t >>> 7), 61 | t)) ^ t; return ((t ^ (t >>> 14)) >>> 0) / 4294967296; };
const ring = (n, cx, cy, r0, r1, ccw = true) => {
  const pts = [];
  for (let i = 0; i < n; i++) { const a = (i / n) * Math.PI * 2 * (ccw ? 1 : -1); const r = r0 + (r1 - r0) * rnd(); pts.push(V(cx + Math.cos(a) * r, cy + Math.sin(a) * r)); }
  return pts;
};

// a rounded rectangle (quadratic corners) with a one-segment bevel, curveSegments 2
const roundedRect = (r, hw, hh, rr) => r.shape().M(-hw + rr, -hh).L(hw - rr, -hh).Q(hw, -hh, hw, -hh + rr).L(hw, hh - rr).Q(hw, hh, hw - rr, hh)
  .L(-hw + rr, hh).Q(-hw, hh, -hw, hh - rr).L(-hw, -hh + rr).Q(-hw, -hh, -hw + rr, -hh);
extrude('rounded_box_bevel', (r) => roundedRect(r, 0.9 - 0.012, 0.5 - 0.012, 0.2 - 0.012), { depth: 1.6 - 0.024, bevelEnabled: true, bevelThickness: 0.012, bevelSize: 0.012, bevelSegments: 1, curveSegments: 2 });
// a wedge closed with closePath, default curveSegments, no bevel
extrude('wedge_close_path', (r) => r.shape().M(-21, 0).L(21, 0).L(-21, 34).Z(), { depth: 42, bevelEnabled: false });
// quadratic sides with a two-segment bevel, and a wide bevel on a thin extrusion
const quad = (r) => r.shape().M(0, -26).Q(2.0, -26, 11, 24).L(-13, 24).Q(-2.5, -26, 0, -26);
extrude('quadratic_bevel', quad, { depth: 88, bevelEnabled: true, bevelThickness: 0.6, bevelSize: 0.6, bevelSegments: 2 });
extrude('quadratic_wide_bevel', quad, { depth: 2.8, bevelEnabled: true, bevelThickness: 0.8, bevelSize: 1.2, bevelSegments: 2 });
// an arch: absarc clockwise between lines, curveSegments 16
extrude('arch_absarc', (r) => r.shape().M(-8.5, 0).L(-4.4, 0).L(-4.4, 8.6).A(0, 8.6, 4.4, Math.PI, 0, true).L(4.4, 0).L(8.5, 0).L(8.5, 17.4).L(-8.5, 17.4).Z(), { depth: 4.4, bevelEnabled: false, curveSegments: 16 });
// a trapezoid with rounded top corners, bevelSize smaller than bevelThickness
extrude('trapezoid_bevel', (r) => r.shape().M(-0.3, 0).L(0.3, 0).L(0.26, 0.16 - 0.035).Q(0.26, 0.16, 0.26 - 0.035, 0.16).L(-0.26 + 0.035, 0.16).Q(-0.26, 0.16, -0.26, 0.16 - 0.035).L(-0.3, 0),
  { depth: 0.6 - 0.028, bevelEnabled: true, bevelThickness: 0.014, bevelSize: 0.01, bevelSegments: 2, curveSegments: 3 });
// a rounded rectangle without bevel
extrude('rounded_rect_flat', (r) => roundedRect(r, 0.95, 0.12, 0.108), { depth: 0.18, bevelEnabled: false, curveSegments: 2 });
// a shape and holes from points (curveSegments 1)
extrude('holes_from_points', (r) => { r.shape([V(0, 0), V(20, 0), V(20, 12), V(0, 12)]); r.hole([V(2, 2), V(6, 2), V(6, 6), V(2, 6)]); r.hole([V(10, 3), V(15, 8), V(17, 3)]); }, { depth: 7, bevelEnabled: false, curveSegments: 1 });
// three.js defaults (bevel 3 segments, curveSegments 12) on a shape with a bezier, an ellipse, a spline and a hole
extrude('defaults_mixed', (r) => { r.shape().M(0, 0).L(4, 0).C(5, 1, 5, 3, 4, 4).E(2, 4, 2, 1, 0, Math.PI, false, 0.3).S([V(-1, 3), V(-1.5, 1)]).Z(); r.hole().A(2, 1.6, 0.6, 0, Math.PI * 2, false); });
extrude('steps_offset', (r) => r.shape().M(0, 0).L(3, 0).R(0, 1, 1, -Math.PI / 2, Math.PI / 2, false).L(0, 2).Z(), { depth: 2, steps: 3, bevelEnabled: true, bevelThickness: 0.1, bevelSize: 0.15, bevelOffset: 0.05, bevelSegments: 4, curveSegments: 5 });
extrude('two_shapes_clockwise', (r) => { r.shape([V(0, 0), V(0, 3), V(3, 3), V(3, 0)]); r.hole([V(1, 1), V(2, 1), V(2, 2), V(1, 2)]); r.shape(ring(30, 10, 0, 2, 3)); }, { depth: 1, bevelEnabled: false });
extrude('big_ring_holes', (r) => { r.shape(ring(120, 0, 0, 40, 50)); r.hole(ring(20, -15, 0, 5, 8, false)); r.hole(ring(25, 15, 5, 6, 9)); r.hole(ring(3, 0, -20, 3, 4)); }, { depth: 3, bevelEnabled: true, bevelSegments: 2, bevelThickness: 0.5, bevelSize: 0.4, curveSegments: 1 });

shapeGeo('shapegeo_holes', (r) => { r.shape(ring(40, 0, 0, 8, 10)); r.hole(ring(12, 0, 0, 2, 3, false)); }, 12, false);
shapeGeo('shapegeo_array', (r) => { quad(r); r.shape().M(0, 0).L(1, 0).A(1, 1, 1, -Math.PI / 2, Math.PI, false); }, 6, true);

capsule('capsule_8_10', 0.045, 0.16, 8, 10);
capsule('capsule_defaults', 1, 1, 4, 8, 1);
capsule('capsule_tall', 0.5, 3, 3, 12, 4);


// ShapeUtils.triangulateShape on a long outline (hundreds of points: earcut's z-order hashed path)
tri('long_outline', ring(600, 0, 0, 900, 1000));
tri('ring_holes', ring(200, 0, 0, 90, 100), [ring(30, -40, 0, 10, 15, false), ring(30, 40, 0, 10, 15, false), ring(8, 0, 50, 5, 6, false)]);
tri('degenerate', [V(0, 0), V(5, 0), V(5, 0), V(10, 0), V(10, 10), V(5, 5), V(0, 10), V(0, 0)]);
tri('touching_holes', [V(0, 0), V(10, 0), V(10, 10), V(0, 10)], [[V(2, 2), V(2, 5), V(5, 5), V(5, 2)], [V(5, 5), V(5, 8), V(8, 8), V(8, 5)]]);

// ── run the native side ──
const dir = mkdtempSync(join(dirname(PROG), 'shapes-cases-'));
const file = join(dir, 'cases.txt');
writeFileSync(file, lines.join('\n') + '\n');
let out;
try { out = execFileSync(PROG, [file], { maxBuffer: 1 << 28 }).toString(); } finally { rmSync(dir, { recursive: true, force: true }); }
const native = new Map(out.trim().split('\n').map((l) => { const j = JSON.parse(l); return [j.name, j]; }));

// ── diff ──
let bad = 0, worst = 0;
const fail = (name, msg) => { bad++; console.log(`FAIL ${name}: ${msg}`); };
const control = !!process.env.T3_TEST_CONTROL;
for (let ci = 0; ci < cases.length; ci++) {
  // (the control: each three.c case against the three.js geometry of the next case of the same kind)
  const c0 = cases[ci], c = control ? cases.slice(ci + 1).concat(cases.slice(0, ci)).find((x) => !!x.faces === !!c0.faces) : c0;
  const n = native.get(c0.name);
  if (!n) { fail(c.name, 'missing from the native output'); continue; }
  if (c.faces) {
    if (c.faces.length !== n.faces.length || c.faces.some((v, i) => v !== n.faces[i])) fail(c.name, `faces differ (three.js ${c.faces.length / 3}, native ${n.faces.length / 3})`);
    else console.log(`ok   ${c.name}: ${c.faces.length / 3} triangles, identical`);
    continue;
  }
  const g = c.geo;
  let caseWorst = 0, ok = true;
  for (const a of ['position', 'normal', 'uv']) {
    const t = g.getAttribute(a)?.array, v = n[a];
    if (!t || !v) { if (!!t !== !!v) { fail(c.name, `${a} present in only one`); ok = false; } continue; }
    if (t.length !== v.length) { fail(c.name, `${a} length three.js ${t.length} native ${v.length}`); ok = false; continue; }
    for (let i = 0; i < t.length; i++) {
      const d = Math.abs(t[i] - v[i]) / Math.max(1, Math.abs(t[i]));
      if (d > caseWorst) caseWorst = d;
      if (d > TOL) { fail(c.name, `${a}[${i}] three.js ${t[i]} native ${v[i]}`); ok = false; break; }
    }
  }
  const ti = g.index, ni = n.index;
  if (!!ti !== !!ni) { fail(c.name, 'index present in only one'); ok = false; }
  else if (ti) {
    const type = ti.array instanceof Uint32Array ? 32 : 16;
    if (type !== ni.type) { fail(c.name, `index type three.js Uint${type} native Uint${ni.type}`); ok = false; }
    if (ti.array.length !== ni.array.length || ti.array.some((v, i) => v !== ni.array[i])) { fail(c.name, 'index arrays differ'); ok = false; }
  }
  const tg = g.groups.map((x) => [x.start, x.count, x.materialIndex]);
  if (JSON.stringify(tg) !== JSON.stringify(n.groups)) { fail(c.name, `groups three.js ${JSON.stringify(tg)} native ${JSON.stringify(n.groups)}`); ok = false; }
  if (caseWorst > worst) worst = caseWorst;
  if (ok) console.log(`ok   ${c.name}: ${g.getAttribute('position').count} vertices${ti ? `, ${ti.count / 3} triangles` : ''}, ${tg.length} groups, max diff ${caseWorst.toExponential(2)}`);
}
console.log(bad ? `${bad} differences` : `all ${cases.length} cases match three.js (tolerance ${TOL}, worst ${worst.toExponential(2)})`);
process.exit(bad ? 1 : 0);
