/* ── triangle culling before rasterisation (included by gen_wgpu.c) ─────────────────────────────────────────────────
 *
 * A compute pass, before a render's pass, writes for each large mesh draw the index list of its triangles the
 * rasteriser would draw: a triangle is left out only when it can draw no sample. A Vulkan driver that culls no
 * triangles in its vertex stage (RADV on RDNA3, where radeonsi does) otherwise runs every back-facing, off-screen and
 * sample-less triangle through primitive setup. The draw then reads its compacted list with drawIndexedIndirect.
 *
 * Only triangles that draw nothing are left out, so the picture is the same to the bit:
 *  - outside one clip plane (x, y against w, z against 0 and w): clipped away whole;
 *  - facing away under the pipeline's cull mode (front face counter-clockwise with clip y up, as the pipelines are
 *    made: a flip_y target negates y and swaps the winding, which cancels);
 *  - covering no sample: no sample column (or row) of the pass's sample pattern between its extremes (one sample at
 *    the pixel centre, or the standard four at 1/8, 3/8, 5/8 and 7/8).
 * Each test keeps a margin for what the compute and the vertex program may see differently: the clip position here
 * is the product of a model-view-projection matrix made in double, the vertex program's of float matrices in its
 * own order (u: a bound on that difference in clip space, from the translations and the geometry's extent), and the
 * rasteriser snaps vertices to its sub-pixel grid (at most 1/32 pixel off for a 4-bit grid; every desktop GPU has
 * 8). A triangle within the margin of a test is drawn. Edge-on and zero-area triangles are drawn (they draw nothing
 * either way). The kept triangles stay in their order (a stable compaction: count, scan, write), with the same
 * three indices in the same order, so the provoking vertex, the vertex indices and the draw order are unchanged.
 *
 * Three dispatches a render: cull (a workgroup of 128 triangles: a bit each, and the tile's count), scan (a
 * workgroup a draw: the tiles' offsets, and the draw's indirect arguments) and write. The draws' parameters and
 * each dispatch group's are in the frame's uniform stream; the masks, counts and offsets in one storage buffer;
 * at most 4 storage buffers a stage (WebGPU compatibility mode). */

#define CULL_MAX_JOBS 512
extern int t3__tricull_mode;
#define CULL_JOB_BYTES 112
#define CULL_TILE 128u   /* triangles a workgroup (WebGPU compatibility mode: at most 128 invocations) */
#define CULL_MAX_GROUPS 32

static const char cull_common_wgsl[] =
  "struct Job { m0: vec4f, m1: vec4f, m2: vec4f, m3: vec4f, a: vec4u, b: vec4u, c: vec4u };\n"
  "struct Jobs { j: array<vec4u> };\n"
  "struct Grp { a: vec4u, b: vec4u, c: vec4f, d: vec4u };\n"
  "@group(0) @binding(0) var<uniform> G: Grp;\n"
  "@group(0) @binding(1) var<storage, read> J: Jobs;\n"
  "fn job_at(i: u32) -> Job {\n"
  "  let k = 7u*i;\n"
  "  return Job(bitcast<vec4f>(J.j[k]),bitcast<vec4f>(J.j[k+1u]),bitcast<vec4f>(J.j[k+2u]),bitcast<vec4f>(J.j[k+3u]),J.j[k+4u],J.j[k+5u],J.j[k+6u]);\n"
  "}\n";

/* a: (first, triangles, vertex base, variable meshlet count or zero); b: (position's float offset, flags, first tile, first
 * output index); c: (u as f32 bits, base vertex, -, -). flags: 1 cull back, 2 cull front, 4 16-bit indices, 8 not
 * indexed, 256 test Hi-Z (c.w points to the old transform in vec4s). G.a: (first job, jobs, first tile, tiles); G.b: (index window start in elements, vertex window start in
 * floats, the render's tiles, Hi-Z dilation); G.c: the viewport (x, y, w, h);
 * G.d: samples, first depth word << 5 | moving << 4 | mip, grid width, grid height */
static const char cull_tri_wgsl[] =
  "@group(0) @binding(2) var<storage, read> idx: array<u32>;\n"
  "fn find_job(tile: u32) -> u32 {\n"
  "  var lo = G.a.x; var hi = G.a.x + G.a.y - 1u;\n"
  "  loop { if (lo >= hi) { break; } let mid = (lo + hi + 1u) / 2u; if (J.j[7u*mid+5u].z <= tile) { lo = mid; } else { hi = mid - 1u; } }\n"
  "  return lo;\n"
  "}\n"
  "fn index_at(f: u32, e: u32) -> u32 {\n"
  "  if ((f & 8u) != 0u) { return e; }\n"
  "  let ee = e - G.b.x;\n"
  "  if ((f & 4u) != 0u) { let w = idx[ee >> 1u]; return select(w & 0xffffu, w >> 16u, (ee & 1u) == 1u); }\n"
  "  return idx[ee];\n"
  "}\n";

static const char cull_pass_wgsl[] =
  "@group(0) @binding(3) var<storage, read> vtx: array<vec4f>;\n"
  "@group(0) @binding(4) var<storage, read_write> scr: array<u32>;\n"
  "var<workgroup> wm: array<atomic<u32>, 4>;\n"
  "fn clip_of(j: Job, v: u32) -> vec4f {\n"
  "  let p = vtx[j.a.z + v - G.b.y];\n"
  "  return j.m0 * p.x + j.m1 * p.y + j.m2 * p.z + j.m3;\n"
  "}\n"
  "fn err_of(u: f32, c: vec4f) -> f32 { return u + 4e-7 * (abs(c.x) + abs(c.y) + abs(c.z) + abs(c.w)); }\n"
  "fn outside(a: vec3f, e: vec3f) -> bool { return a.x > e.x && a.y > e.y && a.z > e.z; }\n"
  "fn culled(j: Job, c0: vec4f, c1: vec4f, c2: vec4f) -> bool {\n"
  "  if ((j.b.y & 16u) != 0u) { return false; }\n"
  "  let u = bitcast<f32>(j.c.x);\n"
  "  let e = vec3f(err_of(u, c0), err_of(u, c1), err_of(u, c2));\n"
  "  let x = vec3f(c0.x, c1.x, c2.x); let y = vec3f(c0.y, c1.y, c2.y); let z = vec3f(c0.z, c1.z, c2.z); let w = vec3f(c0.w, c1.w, c2.w);\n"
  "  if (outside(x - w, e) || outside(-x - w, e) || outside(y - w, e) || outside(-y - w, e) || outside(z - w, e) || outside(-z, e)) { return true; }\n"
  "  if (!(w.x > 4.0 * e.x && w.y > 4.0 * e.y && w.z > 4.0 * e.z)) { return false; }\n"
  "  let hw = 0.5 * G.c.z; let hh = 0.5 * G.c.w;\n"
  "  let nx = x / w; let ny = y / w;\n"
  "  let px = G.c.x + (nx + 1.0) * hw; let pu = (ny + 1.0) * hh;\n"
  "  let r = vec3f(0.04) + 1.5 * e / w * max((1.0 + abs(nx)) * hw, (1.0 + abs(ny)) * hh);\n"
  "  let cm = j.b.y & 3u;\n"
  "  if (cm != 0u) {\n"
  "    let a = (px.y - px.x) * (pu.z - pu.x) - (px.z - px.x) * (pu.y - pu.x);\n"
  "    let rs = r.x + r.y + r.z;\n"
  "    let m = r.x * (abs(px.y - px.z) + abs(pu.y - pu.z)) + r.y * (abs(px.z - px.x) + abs(pu.z - pu.x)) + r.z * (abs(px.x - px.y) + abs(pu.x - pu.y)) + 2.0 * rs * rs;\n"
  "    if (cm == 1u && a < -m) { return true; }\n"
  "    if (cm == 2u && a > m) { return true; }\n"
  "  }\n"
  "  let rm = max(r.x, max(r.y, r.z));\n"
  "  let py = G.c.y + G.c.w - pu;\n"
  "  let x0 = min(px.x, min(px.y, px.z)) - rm; let x1 = max(px.x, max(px.y, px.z)) + rm;\n"
  "  let y0 = min(py.x, min(py.y, py.z)) - rm; let y1 = max(py.x, max(py.y, py.z)) + rm;\n"
  "  if (G.d.x > 1u) {\n"
  "    if (floor((x1 - 0.125) * 4.0) < ceil((x0 - 0.125) * 4.0) || floor((y1 - 0.125) * 4.0) < ceil((y0 - 0.125) * 4.0)) { return true; }\n"
  "  } else {\n"
  "    if (floor(x1 - 0.5) < ceil(x0 - 0.5) || floor(y1 - 0.5) < ceil(y0 - 0.5)) { return true; }\n"
  "  }\n"
  "  return false;\n"
  "}\n"
  /* the tile's vertices: when its indices span at most 512 vertices (a mesh's triangles mostly use vertices near each
   * other) each is read and placed once, side by side in the workgroup's memory, instead of three times a triangle */
  "var<workgroup> vmin: atomic<u32>;\n"
  "var<workgroup> vmax: atomic<u32>;\n"
  "var<workgroup> vclip: array<vec4f, 512>;\n"
  "var<workgroup> span_lo: u32;\n"
  "var<workgroup> skip_w: u32;\n"
  /* a tile whose sphere is wholly outside a clip plane: none of its triangles is read */
  "fn plane_out(v: f32, n: vec3f, r: f32, e: f32) -> bool { return v > r * length(n) + e; }\n"
  "fn depth_at(first: u32, dim: vec2u, p: vec2u) -> f32 {\n"
  "  let i = first + p.y * dim.x + p.x;\n"
  "  return bitcast<f32>(J.j[i >> 2u][i & 3u]);\n"
  "}\n"
  "fn hidden(j: Job, s: vec4f) -> bool {\n"
  "  let i = j.c.w;\n"
  "  let a = bitcast<vec4f>(J.j[i]); let b = bitcast<vec4f>(J.j[i+1u]);\n"
  "  let c = bitcast<vec4f>(J.j[i+2u]); let d = bitcast<vec4f>(J.j[i+3u]);\n"
  "  let expand = bitcast<vec4f>(J.j[i+4u]);\n"
  "  let center = (a*s.x + b*s.y + c*s.z + d).xyw;\n"
  "  let extent = sqrt(a.xyw*a.xyw + b.xyw*b.xyw + c.xyw*c.xyw) * s.w + expand.xyz;\n"
  "  let nearZ = center.z - extent.z;\n"
  "  if (!(nearZ > 0.0)) { return false; }\n"
  "  let ndc = center.xy / center.z;\n"
  "  let radius = (extent.xy + abs(ndc)*extent.z) / nearZ;\n"
  "  let dims = G.d.zw;\n"
  "  let xy = (ndc * vec2f(0.5,-0.5) + 0.5) * vec2f(dims);\n"
  "  let radius_px = radius * 0.5 * vec2f(dims) + 0.001;\n"
  "  var dilation = bitcast<f32>(G.b.w);\n"
  "  let moving = (G.d.y & 16u) != 0u;\n"
  "  let k = G.d.y & 15u;\n"
  "  let start = G.d.y >> 5u;\n"
  "  var sweep = 0.0;\n"
  "  if (moving) { sweep = depth_at(start-1u, vec2u(1u), vec2u(0u)); }\n"
  "  for (var attempt = 0u; attempt < 2u; attempt++) {\n"
  "    let pad = radius_px + dilation;\n"
  "    if (any(xy-pad < vec2f(0.0)) || any(xy+pad >= vec2f(dims))) { return false; }\n"
  "    let low = vec2u(xy-pad); let high = vec2u(xy+pad);\n"
  "    if ((high.x-low.x+1u)*(high.y-low.y+1u) > dims.x*dims.y/4u) { return false; }\n"
  "    var first = start;\n"
  "    var dim = ((dims-1u) >> vec2u(k)) + 1u;\n"
  "    var lo = low >> vec2u(k); var hi = high >> vec2u(k);\n"
  "    loop {\n"
  "      if (all(hi-lo <= vec2u(select(1u,3u,moving)))) { break; }\n"
  "      first += dim.x*dim.y*select(1u,2u,moving);\n"
  "      dim = (dim+1u)/2u;\n"
  "      lo = lo >> vec2u(1u); hi = hi >> vec2u(1u);\n"
  "    }\n"
  "    var mn = 1e30;\n"
  "    let base = first + dim.x*dim.y;\n"
  "    for (var y = lo.y; y <= hi.y; y++) {\n"
  "      for (var x = lo.x; x <= hi.x; x++) {\n"
  "        let p = vec2u(x,y);\n"
  "        if (!(depth_at(first,dim,p) * expand.w < nearZ)) { return false; }\n"
  "        if (moving && attempt == 0u) { mn = min(mn,depth_at(base,dim,p)); }\n"
  "      }\n"
  "    }\n"
  "    if (!moving || attempt == 1u) { return true; }\n"
  "    let required = ceil(sweep / max(0.5,mn));\n"
  "    if (required <= dilation) { return true; }\n"
  "    dilation = required;\n"
  "  }\n"
  "  return false;\n"
  "}\n"
  "fn sphere_out(j: Job, s: vec4f) -> bool {\n"
  "  if ((j.b.y & 256u) != 0u && hidden(j,s)) { return true; }\n"
  "  let c = j.m0 * s.x + j.m1 * s.y + j.m2 * s.z + j.m3;\n"
  "  let e = 2.0 * err_of(bitcast<f32>(j.c.x), c);\n"
  "  let rx = vec3f(j.m0.x, j.m1.x, j.m2.x); let ry = vec3f(j.m0.y, j.m1.y, j.m2.y); let rz = vec3f(j.m0.z, j.m1.z, j.m2.z); let rw = vec3f(j.m0.w, j.m1.w, j.m2.w);\n"
  "  return plane_out(c.x - c.w, rx - rw, s.w, e) || plane_out(-c.x - c.w, -rx - rw, s.w, e) || plane_out(c.y - c.w, ry - rw, s.w, e) ||\n"
  "         plane_out(-c.y - c.w, -ry - rw, s.w, e) || plane_out(c.z - c.w, rz - rw, s.w, e) || plane_out(-c.z, rz, s.w, e);\n"
  "}\n"
  "var<workgroup> span_hi: u32;\n"
  "@compute @workgroup_size(128)\n"
  "fn main(@builtin(workgroup_id) wid: vec3u, @builtin(local_invocation_index) lid: u32) {\n"
  "  let lt = wid.x + wid.y * 65535u;\n"
  "  if (lt >= G.a.w) { return; }\n"
  "  let tile = G.a.z + lt;\n"
  "  if (lid < 4u) { atomicStore(&wm[lid], 0u); }\n"
  "  if (lid == 0u) { atomicStore(&vmin, 0xffffffffu); atomicStore(&vmax, 0u); }\n"
  "  workgroupBarrier();\n"
  "  let j = job_at(find_job(tile));\n"
  "  let local = tile - j.b.z;\n"
  "  var begin = local * 128u;\n"
  "  var size = 128u;\n"
  "  if (j.a.w != 0u) {\n"
  "    let span = vtx[j.c.z + j.a.w + local - G.b.y];\n"
  "    begin = u32(span.x) + (u32(span.y) << 16u);\n"
  "    size = u32(span.z);\n"
  "    if (lid == 0u) { scr[G.b.z * 6u + tile] = begin; }\n"
  "  }\n"
  "  let t = begin + lid;\n"
  /* (the job's tile spans the geometry's tiles g0 and g1, its triangles in one or the other: skipped when both are out) */
  "  if (lid == 0u) {\n"
  "    var sk = 0u;\n"
  "    if (j.c.z != 0xffffffffu && (j.b.y & 16u) == 0u) {\n"
  "      let f0 = j.c.w + (tile - j.b.z) * 128u; let f1 = j.c.w + min((tile - j.b.z) * 128u + 127u, j.a.y - 1u);\n"
  "      let g0 = select(f0 / 128u, local, j.a.w != 0u); let g1 = select(f1 / 128u, local, j.a.w != 0u);\n"
  "      if (sphere_out(j, vtx[j.c.z + g0 - G.b.y]) && (g1 == g0 || sphere_out(j, vtx[j.c.z + g1 - G.b.y]))) { sk = 1u; }\n"
  "    }\n"
  "    skip_w = sk;\n"
  "  }\n"
  "  if (workgroupUniformLoad(&skip_w) != 0u) {\n"
  "    if (lid < 4u) { scr[tile * 4u + lid] = 0u; }\n"
  "    if (lid == 0u) { scr[G.b.z * 4u + tile] = 0u; }\n"
  "    return;\n"
  "  }\n"
  "  let f = j.b.y; let e = j.a.x + 3u * t;\n"
  "  let live = lid < size && t < j.a.y;\n"
  "  var i0 = 0u; var i1 = 0u; var i2 = 0u;\n"
  "  if (live) {\n"
  "    i0 = index_at(f, e); i1 = index_at(f, e + 1u); i2 = index_at(f, e + 2u);\n"
  "    atomicMin(&vmin, min(i0, min(i1, i2))); atomicMax(&vmax, max(i0, max(i1, i2)));\n"
  "  }\n"
  "  workgroupBarrier();\n"
  "  if (lid == 0u) { span_lo = atomicLoad(&vmin); span_hi = atomicLoad(&vmax); }\n"
  "  let lo = workgroupUniformLoad(&span_lo); let hi = workgroupUniformLoad(&span_hi);\n"
  "  let near = lo <= hi && hi - lo < 512u;\n"
  "  if (near) {\n"
  "    for (var k = lid; k <= hi - lo; k += 128u) { vclip[k] = clip_of(j, lo + k); }\n"
  "  }\n"
  "  workgroupBarrier();\n"
  "  if (live) {\n"
  "    var c0: vec4f; var c1: vec4f; var c2: vec4f;\n"
  "    if (near) { c0 = vclip[i0 - lo]; c1 = vclip[i1 - lo]; c2 = vclip[i2 - lo]; }\n"
  "    else { c0 = clip_of(j, i0); c1 = clip_of(j, i1); c2 = clip_of(j, i2); }\n"
  "    if ((f & 64u) != 0u) { if (c0.x + c1.y + c2.w != 12345.0) { atomicOr(&wm[lid >> 5u], 1u << (lid & 31u)); } }\n"
  "    else if ((f & 32u) != 0u || !culled(j, c0, c1, c2)) { atomicOr(&wm[lid >> 5u], 1u << (lid & 31u)); }\n"
  "  }\n"
  "  workgroupBarrier();\n"
  "  if (lid < 4u) { scr[tile * 4u + lid] = atomicLoad(&wm[lid]); }\n"
  "  if (lid == 0u) {\n"
  "    var n = 0u;\n"
  "    for (var k = 0u; k < 4u; k++) { n += countOneBits(atomicLoad(&wm[k])); }\n"
  "    scr[G.b.z * 4u + tile] = n;\n"
  "  }\n"
  "}\n";

static const char cull_scan_wgsl[] =
  "@group(0) @binding(4) var<storage, read_write> scr: array<u32>;\n"
  "@group(0) @binding(5) var<storage, read_write> ind: array<u32>;\n"
  "var<workgroup> sh: array<u32, 256>;\n"
  "var<workgroup> ntw: u32;\n"
  "@compute @workgroup_size(128)\n"
  "fn main(@builtin(workgroup_id) wid: vec3u, @builtin(local_invocation_index) lid: u32) {\n"
  "  let jn = wid.x + wid.y * 65535u;\n"
  "  if (jn >= G.a.y) { return; }\n"
  "  let j = job_at(jn);\n"
  "  if (lid == 0u) { ntw = select((j.a.y + 127u) / 128u, j.a.w, j.a.w != 0u); }\n"
  "  let nt = workgroupUniformLoad(&ntw);\n"
  "  let T = G.b.z;\n"
  "  var run = 0u;\n"
  "  // Each lane scans four consecutive tile counts in registers. Alternate\n"
  "  // shared banks so every step reads a stable prior sum with one barrier.\n"
  "  for (var b = 0u; b < nt; b += 512u) {\n"
  "    let i = b + 4u*lid;\n"
  "    var counts = vec4u(0u);\n"
  "    for (var k = 0u; k < 4u; k++) {\n"
  "      if (i+k < nt) { counts[k] = scr[T * 4u + j.b.z + i+k]; }\n"
  "    }\n"
  "    let sums = vec4u(0u, counts.x, counts.x + counts.y, counts.x + counts.y + counts.z);\n"
  "    let total = sums.w + counts.w;\n"
  "    sh[lid] = total;\n"
  "    workgroupBarrier();\n"
  "    var bank = 0u;\n"
  "    for (var o = 1u; o < 128u; o = o << 1u) {\n"
  "      var v = sh[bank + lid];\n"
  "      if (lid >= o) { v += sh[bank + lid - o]; }\n"
  "      bank = bank ^ 128u;\n"
  "      sh[bank + lid] = v;\n"
  "      workgroupBarrier();\n"
  "    }\n"
  "    let start = run + sh[bank + lid] - total;\n"
  "    for (var k = 0u; k < 4u; k++) {\n"
  "      if (i+k < nt) { scr[T * 5u + j.b.z + i+k] = start + sums[k]; }\n"
  "    }\n"
  "    run += sh[bank + 127u];\n"
  "    workgroupBarrier();\n"
  "  }\n"
  "  if (lid == 0u) {\n"
  "    ind[jn * 5u] = run * 3u; ind[jn * 5u + 1u] = 1u; ind[jn * 5u + 2u] = select(j.b.w, j.a.x, (j.b.y & 128u) != 0u); ind[jn * 5u + 3u] = j.c.y; ind[jn * 5u + 4u] = 0u;\n"
  "  }\n"
  "}\n";

static const char cull_emit_wgsl[] =
  "@group(0) @binding(4) var<storage, read_write> scr: array<u32>;\n"
  "@group(0) @binding(6) var<storage, read_write> outi: array<u32>;\n"
  "@compute @workgroup_size(128)\n"
  "fn main(@builtin(workgroup_id) wid: vec3u, @builtin(local_invocation_index) lid: u32) {\n"
  "  let lt = wid.x + wid.y * 65535u;\n"
  "  if (lt >= G.a.w) { return; }\n"
  "  let tile = G.a.z + lt;\n"
  "  let j = job_at(find_job(tile));\n"
  "  var t = (tile - j.b.z) * 128u + lid;\n"
  "  if (j.a.w != 0u) { t = scr[G.b.z * 6u + tile] + lid; }\n"
  "  if (t >= j.a.y) { return; }\n"
  "  let wrd = lid >> 5u;\n"
  "  let m = scr[tile * 4u + wrd];\n"
  "  if (((m >> (lid & 31u)) & 1u) == 0u) { return; }\n"
  "  var rank = countOneBits(m & ((1u << (lid & 31u)) - 1u));\n"
  "  for (var k = 0u; k < wrd; k++) { rank += countOneBits(scr[tile * 4u + k]); }\n"
  "  let o = j.b.w + (scr[G.b.z * 5u + tile] + rank) * 3u;\n"
  "  let f = j.b.y; let e = j.a.x + 3u * t;\n"
  "  outi[o] = index_at(f, e); outi[o + 1u] = index_at(f, e + 1u); outi[o + 2u] = index_at(f, e + 2u);\n"
  "}\n";

struct cull_job {
  t3_wgpu_cull_job in;
  uint32_t vwin_b, iwin_b;   /* (the job's byte ranges: vertex, index) */
  uint64_t vlo, vhi, ilo, ihi;
};
struct cull_bg { WGPUBuffer stream, ib, vb, scr, out, ind; uint64_t ioff, isz, voff, vsz; uint32_t stream_gen; WGPUBindGroup g[3]; uint32_t frame; bool used; };
struct t3_wgpu_cull {
  bool failed;
  WGPUBindGroupLayout lay[3];
  WGPUComputePipeline pipe[3];
  struct cull_job *jobs; int n, cap;
  int *slot;                 /* job id -> its place in the sorted table */
  WGPUBuffer scr, out, ind;  /* scratch (masks, counts, offsets), indices out, indirect arguments */
  uint64_t scr_size, out_size, ind_size;
  uint64_t max_binding;
  struct cull_bg bgs[16];
  uint32_t frame;
  WGPUBuffer dummy;
  bool ran;
  int last_n; uint64_t last_tested; uint32_t last_tiles;   /* (the last run's jobs, triangles and tiles: t3_wgpu_cull_kept) */
  unsigned stats[4];         /* jobs run, triangles tested, draws made indirect, - */
};

static void cull_layouts(t3_wgpu *w, struct t3_wgpu_cull *c) {
  /* 0 G, 1 J (uniform, dynamic offsets), 2 indices, 3 vertices, 4 scratch, 5 indirect, 6 indices out */
  static const int used[3][5] = { { 2, 3, 4, -1, -1 }, { 4, 5, -1, -1, -1 }, { 2, 4, 6, -1, -1 } };
  static const char *const src[3][3] = { { cull_tri_wgsl, cull_pass_wgsl, "" }, { cull_scan_wgsl, "", "" }, { cull_tri_wgsl, cull_emit_wgsl, "" } };
  for (int p = 0; p < 3; p++) {
    WGPUBindGroupLayoutEntry e[8];
    memset(e, 0, sizeof e);
    int n = 0;
    for (int b = 0; b < 2; b++) {
      e[n].binding = (uint32_t)b; e[n].visibility = WGPUShaderStage_Compute;
      e[n].buffer.type = b ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Uniform; e[n].buffer.hasDynamicOffset = 1;
      e[n].buffer.minBindingSize = b ? CULL_MAX_JOBS * CULL_JOB_BYTES : 64;
      n++;
    }
    for (int k = 0; k < 5 && used[p][k] >= 0; k++) {
      int b = used[p][k];
      e[n].binding = (uint32_t)b; e[n].visibility = WGPUShaderStage_Compute;
      e[n].buffer.type = b == 2 || b == 3 ? WGPUBufferBindingType_ReadOnlyStorage : WGPUBufferBindingType_Storage;
      n++;
    }
    WGPUBindGroupLayoutDescriptor ld = { .entryCount = (size_t)n, .entries = e };
    c->lay[p] = wgpuDeviceCreateBindGroupLayout(w->dev, &ld);
    WGPUPipelineLayoutDescriptor pd = { .bindGroupLayoutCount = 1, .bindGroupLayouts = &c->lay[p] };
    WGPUPipelineLayout pl = wgpuDeviceCreatePipelineLayout(w->dev, &pd);
    size_t len = strlen(cull_common_wgsl) + strlen(src[p][0]) + strlen(src[p][1]) + 1;
    char *code = malloc(len);
    T3_CHECK_ALLOC(code);
    snprintf(code, len, "%s%s%s", cull_common_wgsl, src[p][0], src[p][1]);
    WGPUShaderModule m = module(w, code);
    free(code);
    WGPUComputePipelineDescriptor cd = { .layout = pl, .compute = { .module = m, .entryPoint = SV("main") } };
    c->pipe[p] = wgpuDeviceCreateComputePipeline(w->dev, &cd);
    wgpuShaderModuleRelease(m);
    wgpuPipelineLayoutRelease(pl);
    if (!c->pipe[p]) c->failed = true;
  }
  WGPULimits lim = { 0 };
  c->max_binding = wgpuDeviceGetLimits(w->dev, &lim) == WGPUStatus_Success && lim.maxStorageBufferBindingSize ? lim.maxStorageBufferBindingSize : 134217728u;
  if (c->max_binding > ((uint64_t)1 << 30)) c->max_binding = (uint64_t)1 << 30;
  WGPUBufferDescriptor d = { .usage = WGPUBufferUsage_Storage, .size = 256 };
  c->dummy = wgpuDeviceCreateBuffer(w->dev, &d);
}

/* T3_TEST_TILES_VERSION=1 (a test's control): an index's tiles kept by its version and the positions' alone, as before
 * 0.187.70 */
static bool tiles_old(void) {
  static int v = -1;
  if (v < 0) v = getenv("T3_TEST_TILES_VERSION") != NULL;
  return v;
}
/* the spheres of a geometry's tiles of 128 triangles, counted from its first triangle (whatever a draw's range): kept on
 * the index attribute (the positions' when not indexed) while it and the positions are the same, so a draw range that
 * moves (a chunk's level of detail) finds them made. Geometries may share an index (a terrain's chunks) or positions:
 * one whose index holds another's tiles keeps its own on its positions; neither free this render, it has none. */
uint32_t t3_wgpu_cull_tiles(t3_wgpu *w, t3_attribute *index, t3_attribute *pos, int *budget, WGPUBuffer *buf, uint32_t *meshlets) {
  *buf = NULL;
  if (!pos->array || pos->type != T3_FLOAT32 || pos->item_size != 3 || arenas_off()) return UINT32_MAX;
  if (index && (!index->array || (index->type != T3_UINT16 && index->type != T3_UINT32))) return UINT32_MAX;
  uint32_t iver = index ? index->version : 0, iid = index ? index->id : 0;
  t3_attribute *on[2] = { index ? index : pos, pos };
  struct vbuf *v = NULL;
  struct rarena *A;
  int best = 0;   /* where to make them: 3 this geometry's of earlier versions, 2 an empty place, 1 one not read this render */
  for (int k = 0; k < (index ? 2 : 1); k++) {
    struct vbuf *q = on[k]->_wgpu;
    if (!q) { q = calloc(1, sizeof *q); T3_CHECK_ALLOC(q); on[k]->_wgpu = q; }
    A = q->tw == w && q->tmade ? arena_by_gen(w, q->tgen) : NULL;
    bool mine = q->tmesh == (meshlets != NULL) && ((q->tiid == iid && q->tpid == pos->id) || tiles_old());
    if (A && mine && q->tiver == iver && q->tpver == pos->version) { if (meshlets) *meshlets = q->tn / 2; q->tepoch = memo_epoch; *buf = A->vb->current->b; return q->tbase; }
    int s = A && mine ? 3 : !A ? 2 : q->tepoch != memo_epoch ? 1 : 0;
    if (s > best) best = s, v = q;
    if (tiles_old()) break;
  }
  if (!v) return UINT32_MAX;
  uint32_t ntri = (uint32_t)((index ? index->count : pos->count) / 3);
  if (!ntri || *budget < (int)ntri) return UINT32_MAX;
  *budget -= (int)ntri;
  if (v->tgen) arena_leave(v->tw, v->tgen, v->tn);
  v->tgen = 0; v->tmade = false;
  uint32_t nt = (ntri + CULL_TILE - 1) / CULL_TILE;
  A = arena_of(w, 16, false);
  if (!A) return UINT32_MAX;
  t3_meshlet_set *set = NULL;
  if (meshlets) {
    t3_geometry geometry = { .index = index };
    geometry.attributes[T3_ATTR_POSITION] = pos;
    set = t3_meshlets_build(&geometry, 0, (int)(3 * ntri));
    if (!set) return UINT32_MAX;
    nt = set->meshlet_count * 2;
  }
  uint32_t at = arena_take(w, A, nt);
  if (at == UINT32_MAX) { t3_meshlets_free(set); return UINT32_MAX; }
  float *d = malloc((size_t)nt * 16);
  T3_CHECK_ALLOC(d);
  const float *P = pos->array;
  for (uint32_t k = 0; k < (set ? set->meshlet_count : nt); k++) {
    double lo[3] = { 1e300, 1e300, 1e300 }, hi[3] = { -1e300, -1e300, -1e300 };
    uint32_t t0 = k * CULL_TILE, t1 = t0 + CULL_TILE < ntri ? t0 + CULL_TILE : ntri;
    if (set) {
      t0 = set->meshlets[k].first / 3;
      t1 = t0 + set->meshlets[k].count / 3;
      /* Two exactly representable halves avoid NaN canonicalization of bitcast indices. */
      float *range = d + 4 * (set->meshlet_count + k);
      range[0] = (float)(t0 & 65535); range[1] = (float)(t0 >> 16);
      range[2] = (float)(t1 - t0); range[3] = 0;
    }
    for (uint32_t e3 = 3 * t0; e3 < 3 * t1; e3++) {
      uint32_t vi = !index ? e3 : index->type == T3_UINT16 ? ((const uint16_t *)index->array)[e3] : ((const uint32_t *)index->array)[e3];
      if (vi >= (uint32_t)pos->count) vi = 0;
      for (int a = 0; a < 3; a++) { double q = P[(size_t)vi * 3 + a]; if (q < lo[a]) lo[a] = q; if (q > hi[a]) hi[a] = q; }
    }
    double cx = (lo[0] + hi[0]) * 0.5, cy = (lo[1] + hi[1]) * 0.5, cz = (lo[2] + hi[2]) * 0.5, r2 = 0;
    for (uint32_t e3 = 3 * t0; e3 < 3 * t1; e3++) {
      uint32_t vi = !index ? e3 : index->type == T3_UINT16 ? ((const uint16_t *)index->array)[e3] : ((const uint32_t *)index->array)[e3];
      if (vi >= (uint32_t)pos->count) vi = 0;
      double dx = P[(size_t)vi * 3] - cx, dy = P[(size_t)vi * 3 + 1] - cy, dz = P[(size_t)vi * 3 + 2] - cz, q = dx * dx + dy * dy + dz * dz;
      if (q > r2) r2 = q;
    }
    /* (the sphere a little larger than its vertices: its centre is rounded to float) */
    double rad = sqrt(r2) * 1.0001 + 1e-6 * (fabs(cx) + fabs(cy) + fabs(cz)) + 1e-6;
    d[k * 4] = (float)cx; d[k * 4 + 1] = (float)cy; d[k * 4 + 2] = (float)cz; d[k * 4 + 3] = (float)rad;
  }
  t3_write_buffer(w->q, A->vb->current->b, (uint64_t)at * 16, d, (size_t)nt * 16);
  free(d);
  v->tmesh = set != NULL;
  if (set) { *meshlets = set->meshlet_count; t3_meshlets_free(set); }
  v->tw = w; v->tgen = A->gen; v->tbase = at; v->tn = nt; v->tiver = iver; v->tpver = pos->version; v->tmade = true;
  v->tiid = iid; v->tpid = pos->id; v->tepoch = memo_epoch;
  *buf = A->vb->current->b;
  return at;
}
void t3_wgpu_cull_begin(t3_wgpu *w) {
  if (!w->cull) { w->cull = calloc(1, sizeof *w->cull); T3_CHECK_ALLOC(w->cull); }
  w->cull->n = 0;
  w->cull->ran = false;
}
int t3_wgpu_cull_add(t3_wgpu *w, const t3_wgpu_cull_job *j) {
  struct t3_wgpu_cull *c = w->cull;
  if (!c || c->failed || c->n >= CULL_MAX_JOBS || !j->ntri) return -1;
  /* (the buffers are arenas', made with Storage usage: t3_wgpu_cull_positions, t3_wgpu_index_in_arena) */
  if (c->n == c->cap) {
    c->cap = c->cap ? c->cap * 2 : 64;
    c->jobs = realloc(c->jobs, sizeof *c->jobs * (size_t)c->cap);
    c->slot = realloc(c->slot, sizeof *c->slot * (size_t)c->cap);
    T3_CHECK_ALLOC(c->jobs); T3_CHECK_ALLOC(c->slot);
  }
  struct cull_job *J = &c->jobs[c->n];
  J->in = *j;
  J->vlo = (uint64_t)j->vbase * 16;
  J->vhi = J->vlo + (uint64_t)j->nverts * 16;
  if (j->tbase != UINT32_MAX) {
    uint64_t tlo = (uint64_t)(j->tbase + j->ttile0 / CULL_TILE) * 16, thi = (uint64_t)(j->tbase + (j->ttile0 + j->ntri - 1) / CULL_TILE + 1) * 16;
    if (j->meshlets) thi = tlo + 32ull * j->meshlets;
    if (tlo < J->vlo) J->vlo = tlo;
    if (thi > J->vhi) J->vhi = thi;
  }
  if (j->ibuf) {
    uint32_t unit = j->u16 ? 2 : 4;
    J->ilo = (uint64_t)j->first * unit;
    J->ihi = ((uint64_t)(j->first + 3 * j->ntri) * unit + 3) & ~(uint64_t)3;
  } else J->ilo = J->ihi = 0;
  return c->n++;
}
static int cull_cmp(const void *a, const void *b) {
  const struct cull_job *x = a, *y = b;
  if (x->in.vbuf != y->in.vbuf) return (uintptr_t)x->in.vbuf < (uintptr_t)y->in.vbuf ? -1 : 1;
  if (x->in.ibuf != y->in.ibuf) return (uintptr_t)x->in.ibuf < (uintptr_t)y->in.ibuf ? -1 : 1;
  if (x->vlo != y->vlo) return x->vlo < y->vlo ? -1 : 1;
  return x->ilo < y->ilo ? -1 : x->ilo > y->ilo;
}
static bool cull_grow(t3_wgpu *w, WGPUBuffer *b, uint64_t *size, uint64_t need, WGPUBufferUsage usage) {
  if (*b && *size >= need) return true;
  uint64_t s = *size ? *size : 65536;
  while (s < need) s += s / 2;
  s = (s + 255) & ~(uint64_t)255;
  if (s > w->cull->max_binding) return false;
  if (*b) release_buffer(*b);
  WGPUBufferDescriptor d = { .usage = usage, .size = s };
  *b = wgpuDeviceCreateBuffer(w->dev, &d);
  *size = s;
  return *b != NULL;
}
/* a cached bind group holds a reference to each buffer of its key, so no buffer of a key is freed while the entry
 * lives and its handle cannot come back as another buffer (a wasm cart's handles are addresses in its own memory,
 * reused as soon as the last reference to an object goes: a released scratch buffer's handle given to the next one
 * found the old buffer's bind group, and the draws read indirect arguments the compute never wrote) */
/* (tests: T3_TEST_TRICULL_REGROW=1 makes the scratch buffers again at every run, so a cart hands their handles out
 * again; T3_TEST_TRICULL_UNHELD=1, the control, holds no buffer as before 0.187.49) */
static int cull_env(const char *name) { const char *e = getenv(name); return e && atoi(e) == 1; }
static void cull_bg_hold(struct cull_bg *e, bool hold) {
  static int unheld = -1;
  if (unheld < 0) unheld = cull_env("T3_TEST_TRICULL_UNHELD");
  if (unheld) return;
  WGPUBuffer b[6] = { e->stream, e->ib, e->vb, e->scr, e->out, e->ind };
  for (int k = 0; k < 6; k++) if (b[k]) { if (hold) wgpuBufferAddRef(b[k]); else wgpuBufferRelease(b[k]); }
}
static void cull_bg_drop(struct cull_bg *e) {
  for (int q = 0; q < 3; q++) if (e->g[q]) wgpuBindGroupRelease(e->g[q]);
  if (e->used) cull_bg_hold(e, false);
  memset(e, 0, sizeof *e);
}
static WGPUBindGroup cull_bind(t3_wgpu *w, int p, WGPUBuffer ib, uint64_t ioff, uint64_t isz, WGPUBuffer vb, uint64_t voff, uint64_t vsz) {
  struct t3_wgpu_cull *c = w->cull;
  struct cull_bg key = { .stream = w->stream, .stream_gen = w->stream_gen, .scr = c->scr, .out = c->out, .ind = c->ind,
                         .ib = ib, .ioff = ioff, .isz = isz, .vb = vb, .voff = voff, .vsz = vsz };
#define CULL_SAME(e) ((e)->stream == key.stream && (e)->stream_gen == key.stream_gen && (e)->scr == key.scr && (e)->out == key.out && \
                      (e)->ind == key.ind && (e)->ib == key.ib && (e)->ioff == key.ioff && (e)->isz == key.isz && (e)->vb == key.vb && \
                      (e)->voff == key.voff && (e)->vsz == key.vsz)
  struct cull_bg *e = NULL;
  for (int k = 0; k < 16 && !e; k++) if (c->bgs[k].used && CULL_SAME(&c->bgs[k])) e = &c->bgs[k];
  if (e && e->g[p]) { e->frame = c->frame; return e->g[p]; }
  if (!e) {
    for (int k = 0; k < 16 && !e; k++) if (!c->bgs[k].used) e = &c->bgs[k];
    if (!e) { e = &c->bgs[0]; for (int k = 1; k < 16; k++) if (c->bgs[k].frame < e->frame) e = &c->bgs[k]; }
    cull_bg_drop(e);
    *e = key;
    e->used = true;
    cull_bg_hold(e, true);
  }
#undef CULL_SAME
  e->frame = c->frame;
  WGPUBindGroupEntry be[7];
  memset(be, 0, sizeof be);
  int n = 0;
  be[n].binding = 0; be[n].buffer = w->stream; be[n].offset = 0; be[n].size = 64; n++;
  be[n].binding = 1; be[n].buffer = w->stream; be[n].offset = 0; be[n].size = CULL_MAX_JOBS * CULL_JOB_BYTES; n++;
  if (p != 1) { be[n].binding = 2; be[n].buffer = ib; be[n].offset = ioff; be[n].size = isz; n++; }
  if (p == 0) { be[n].binding = 3; be[n].buffer = vb; be[n].offset = voff; be[n].size = vsz; n++; }
  be[n].binding = 4; be[n].buffer = c->scr; be[n].offset = 0; be[n].size = c->scr_size; n++;
  if (p == 1) { be[n].binding = 5; be[n].buffer = c->ind; be[n].offset = 0; be[n].size = c->ind_size; n++; }
  if (p == 2) { be[n].binding = 6; be[n].buffer = c->out; be[n].offset = 0; be[n].size = c->out_size; n++; }
  WGPUBindGroupDescriptor d = { .layout = c->lay[p], .entryCount = (size_t)n, .entries = be };
  e->g[p] = wgpuDeviceCreateBindGroup(w->dev, &d);
  return e->g[p];
}

/* the jobs added since t3_wgpu_cull_begin, culled for a pass of that viewport and sample count: recorded on the
 * frame's encoder now, before the pass begins; false when nothing was recorded (every job then draws as before) */
bool t3_wgpu_cull_run(t3_wgpu *w, float vx, float vy, float vw, float vh, int samples, t3_wgpu_hiz *hz) {
  struct t3_wgpu_cull *c = w->cull;
  if (!c || !c->n || !w->enc || w->pass) return false;
  if (!c->pipe[0] && !c->failed) cull_layouts(w, c);
  if (c->failed) return false;
  c->frame++;
  /* bind groups not used for a while let go of their buffers (an arena that has moved on) */
  for (int k = 0; k < 16; k++) {
    struct cull_bg *e = &c->bgs[k];
    if (e->used && c->frame - e->frame > 8) cull_bg_drop(e);
  }
  /* the jobs grouped by their buffers (one dispatch a group), each group's ranges within one binding */
  int n = c->n;
  for (int i = 0; i < n; i++) c->jobs[i].in.id_ = i;
  qsort(c->jobs, (size_t)n, sizeof *c->jobs, cull_cmp);
  for (int i = 0; i < n; i++) c->slot[c->jobs[i].in.id_] = i;
  uint32_t storage[CULL_MAX_JOBS * CULL_JOB_BYTES / 4];
  uint8_t *jb = (uint8_t *)storage;
  memset(jb, 0, (size_t)n * CULL_JOB_BYTES);
  struct { int j0, nj; uint32_t t0, nt; uint64_t ilo, ihi, vlo, vhi; WGPUBuffer ib, vb; } grp[CULL_MAX_GROUPS];
  int ng = 0;
  uint32_t tiles = 0, outn = 0, words = 6;
  bool brk = false;   /* (a job left out: the next one starts a group, so a group's jobs are consecutive) */
  for (int i = 0; i < n; i++) {
    struct cull_job *J = &c->jobs[i];
    bool join = !brk && ng > 0 && grp[ng - 1].vb == J->in.vbuf && grp[ng - 1].ib == J->in.ibuf;
    brk = false;
    if (join) {
      uint64_t vlo = grp[ng - 1].vlo, vhi = J->vhi > grp[ng - 1].vhi ? J->vhi : grp[ng - 1].vhi;
      uint64_t ilo = grp[ng - 1].ilo < J->ilo ? grp[ng - 1].ilo : J->ilo, ihi = J->ihi > grp[ng - 1].ihi ? J->ihi : grp[ng - 1].ihi;
      join = vhi - (vlo & ~(uint64_t)255) <= c->max_binding && ihi - (ilo & ~(uint64_t)255) <= c->max_binding && J->vlo >= vlo;
      if (join) { grp[ng - 1].vhi = vhi; grp[ng - 1].ilo = ilo; grp[ng - 1].ihi = ihi; }
    }
    if (!join) {
      if (ng == CULL_MAX_GROUPS || J->vhi - (J->vlo & ~(uint64_t)255) > c->max_binding || J->ihi - (J->ilo & ~(uint64_t)255) > c->max_binding) {
        c->slot[J->in.id_] = -1;
        brk = true;
        continue;
      }
      grp[ng].j0 = i; grp[ng].nj = 0; grp[ng].t0 = tiles; grp[ng].nt = 0;
      grp[ng].vb = J->in.vbuf; grp[ng].ib = J->in.ibuf; grp[ng].vlo = J->vlo; grp[ng].vhi = J->vhi; grp[ng].ilo = J->ilo; grp[ng].ihi = J->ihi;
      ng++;
    }
    uint32_t nt = (J->in.ntri + CULL_TILE - 1) / CULL_TILE;
    if (J->in.meshlets) { nt = J->in.meshlets; words = 7; }
    grp[ng - 1].nj++; grp[ng - 1].nt += nt;
    float *f = (float *)(jb + (size_t)i * CULL_JOB_BYTES);
    uint32_t *u = (uint32_t *)f;
    memcpy(f, J->in.mvp, 64);
    u[16] = J->in.first;
    u[17] = J->in.ntri; u[18] = J->in.vbase; u[19] = J->in.meshlets;
    u[20] = 0; u[21] = (uint32_t)J->in.cull | (J->in.ibuf && J->in.u16 ? 4u : 0u) | (J->in.ibuf ? 0u : 8u) | (t3__tricull_mode == 2 || t3__tricull_mode == 7 || t3__tricull_mode == 8 ? 16u : 0u) | (t3__tricull_mode == 8 ? 128u : 0u) | (t3__tricull_mode == 4 ? 32u : 0u) | (t3__tricull_mode == 5 ? 64u : 0u);
    u[22] = tiles; u[23] = outn;
    memcpy(&u[24], &J->in.u, 4);
    memcpy(&u[25], &J->in.base_vertex, 4);
    u[26] = J->in.tbase == UINT32_MAX ? 0xffffffffu : J->in.tbase;
    u[27] = J->in.ttile0;   /* (the draw's first triangle in the geometry's tiles: tile i spans two of them) */
    J->in.out0_ = outn;
    tiles += nt;
    outn += 3 * J->in.ntri;
  }
  /* jobs left out of every group (a range past the binding limit) keep their place in the table with nothing to cull:
   * the scan skips them by the dispatch's job count being for the whole table; they are drawn as before */
  if (!ng || !tiles) return false;
  static int regrow = -1;
  if (regrow < 0) regrow = cull_env("T3_TEST_TRICULL_REGROW");
  if (regrow) {
    WGPUBuffer *bs[3] = { &c->scr, &c->out, &c->ind };
    uint64_t *ss[3] = { &c->scr_size, &c->out_size, &c->ind_size };
    for (int k = 2; k >= 0; k--) if (*bs[k]) { release_buffer(*bs[k]); *bs[k] = NULL; *ss[k] = 0; }   /* (last made, first let go: a cart's allocator hands each handle back to its own buffer) */
  }
  if (!cull_grow(w, &c->scr, &c->scr_size, (uint64_t)tiles * words * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_CopySrc)) return false;
  if (!cull_grow(w, &c->out, &c->out_size, (uint64_t)outn * 4, WGPUBufferUsage_Storage | WGPUBufferUsage_Index)) return false;
  if (!cull_grow(w, &c->ind, &c->ind_size, (uint64_t)n * 20, WGPUBufferUsage_Storage | WGPUBufferUsage_Indirect | WGPUBufferUsage_CopySrc)) return false;
  /* the job table and the groups' parameters in the frame's uniform stream (the table's binding reads its whole
   * size from its offset: room for it is checked) */
  size_t short_before = w->stream_short;
  /* Reuse the job binding's unused tail: no extra storage binding on
   * compatibility devices. Keep only whole levels that fit, coarsening
   * before disabling the test. Never displace an indirect draw. */
  uint32_t used = (uint32_t)n * CULL_JOB_BYTES / 4, pyramid = 0;
  if (hz->levels) {
    uint32_t *data = (uint32_t *)jb, matrices = 0;
    for (int i = 0; i < n; i++) if (c->slot[c->jobs[i].in.id_] >= 0 && c->jobs[i].in.hiz[19] > 0) matrices++;
    size_t room = sizeof storage / 4;
    /* For a moving camera each maximum level is followed by minima.
     * As with object culling, find the nearest depth over a superset
     * of the projected box, then test the farthest in the swept box. */
    bool moving = hz->sweep > 0;
    uint32_t head = used + matrices * 20 + (moving ? 1 : 0);
    int first = hz->levels + 1;
    size_t pixels = 0;
    for (int l = hz->levels; matrices && l >= 1; l--) {
      size_t add = (size_t)(((hz->w-1) >> l)+1) * (((hz->h-1) >> l)+1);
      if (moving) add *= 2;
      if (head + pixels + add + 3 > room) break;
      pixels += add;
      first = l;
    }
    if (first <= hz->levels) {
      for (int i = 0; i < n; i++) {
        if (c->slot[c->jobs[i].in.id_] < 0 || !(c->jobs[i].in.hiz[19] > 0)) continue;
        hz->submitted += c->jobs[i].in.meshlets;
        data[28*i+21] |= 256u;
        data[28*i+27] = used / 4;
        memcpy(data + used, c->jobs[i].in.hiz, 80);
        used += 20;
      }
      if (moving) { memcpy(data + used, &hz->sweep, 4); used++; }
      pyramid = (used << 5) | (moving ? 16u : 0u) | (uint32_t)first;
      for (int l = first; l <= hz->levels; l++) {
        uint32_t count = (uint32_t)(((hz->w-1) >> l)+1) * (((hz->h-1) >> l)+1);
        memcpy(data + used, hz->max_depth[l], count * 4);
        used += count;
        if (moving) {
          memcpy(data + used, hz->min_depth[l], count * 4);
          used += count;
        }
      }
      while (used % 4) data[used++] = 0;
    }
  }
  uint32_t joff = t3_wgpu_stream(w, jb, used * 4);
  if (w->stream_short != short_before || (uint64_t)joff + CULL_MAX_JOBS * CULL_JOB_BYTES > w->stream_size) return false;
  uint32_t goff[CULL_MAX_GROUPS + 1];
  for (int g = 0; g <= ng; g++) {
    uint32_t G[16] = { 0 };
    float *Gf = (float *)G;
    if (g < ng) {
      G[0] = (uint32_t)grp[g].j0; G[1] = (uint32_t)grp[g].nj; G[2] = grp[g].t0; G[3] = grp[g].nt;
      G[4] = grp[g].ib ? (uint32_t)((grp[g].ilo & ~(uint64_t)255) / (c->jobs[grp[g].j0].in.u16 ? 2 : 4)) : 0;
      G[5] = (uint32_t)((grp[g].vlo & ~(uint64_t)255) / 16);
    } else { G[0] = 0; G[1] = (uint32_t)n; }
    G[6] = tiles;
    Gf[7] = hz->dilation;
    G[13] = pyramid; G[14] = (uint32_t)hz->w; G[15] = (uint32_t)hz->h;
    Gf[8] = vx; Gf[9] = vy; Gf[10] = vw; Gf[11] = vh;
    G[12] = (uint32_t)samples;
    goff[g] = t3_wgpu_stream(w, G, 64);
  }
  if (w->stream_short != short_before) return false;
  WGPUComputePassDescriptor pd = { .label = SV("three.c triangle culling") };
  WGPUComputePassEncoder cp = wgpuCommandEncoderBeginComputePass(w->enc, &pd);
  for (int p = 0; p < (t3__tricull_mode >= 3 && t3__tricull_mode <= 5 ? 1 : 3); p++) {
    wgpuComputePassEncoderSetPipeline(cp, c->pipe[p]);
    for (int g = 0; g < (p == 1 ? 1 : ng); g++) {
      WGPUBuffer ib = p == 1 ? NULL : grp[g].ib ? grp[g].ib : c->dummy;
      uint64_t ioff = 0, isz = 256, voff = 0, vsz = 256;
      if (p != 1 && grp[g].ib) { ioff = grp[g].ilo & ~(uint64_t)255; isz = grp[g].ihi - ioff; }
      if (p == 0) { voff = grp[g].vlo & ~(uint64_t)255; vsz = ((grp[g].vhi - voff) + 3) & ~(uint64_t)3; }
      WGPUBindGroup bg = cull_bind(w, p, ib, ioff, isz, p == 0 ? grp[g].vb : NULL, voff, vsz);
      if (!bg) { wgpuComputePassEncoderEnd(cp); wgpuComputePassEncoderRelease(cp); c->failed = true; return false; }
      uint32_t offs[2] = { goff[p == 1 ? ng : g], joff };
      wgpuComputePassEncoderSetBindGroup(cp, 0, bg, 2, offs);
      uint32_t count = p == 1 ? (uint32_t)n : grp[g].nt;
      uint32_t x = count < 65535 ? count : 65535, y = (count + 65534) / 65535;
      wgpuComputePassEncoderDispatchWorkgroups(cp, x, y, 1);
      if (p == 0) { vb_note_use(w, grp[g].vb); if (grp[g].ib) vb_note_use(w, grp[g].ib); }
    }
  }
  wgpuComputePassEncoderEnd(cp);
  wgpuComputePassEncoderRelease(cp);
  c->ran = true;
  c->last_n = n; c->last_tested = outn / 3; c->last_tiles = tiles;
  c->stats[0] += (unsigned)n;
  c->stats[1] += outn / 3;
  return true;
}
/* draw job id's kept triangles in the open pass (its index buffer: the compacted list, 32-bit); false: draw as before */
bool t3_wgpu_cull_draw(t3_wgpu *w, int id) {
  struct t3_wgpu_cull *c = w->cull;
  if (!c || !c->ran || id < 0 || id >= c->n || c->slot[id] < 0 || !w->pass || t3__tricull_mode == 1 || (t3__tricull_mode >= 3 && t3__tricull_mode <= 5)) return false;
  int s = c->slot[id];
  const struct cull_job *J = &c->jobs[s];
  if (t3__tricull_mode == 7) {   /* (timing: the compacted list drawn directly, every triangle kept) */
    t3_wgpu_set_index_buffer(w, c->out, WGPUIndexFormat_Uint32);
    wgpuRenderPassEncoderDrawIndexed(w->pass, 3 * J->in.ntri, 1, J->in.out0_, J->in.base_vertex, 0);
  } else if (t3__tricull_mode == 8) {   /* (timing: indirect arguments from the compute, the original indices) */
    if (!J->in.ibuf) return false;
    t3_wgpu_set_index_buffer(w, J->in.ibuf, J->in.u16 ? WGPUIndexFormat_Uint16 : WGPUIndexFormat_Uint32);
    wgpuRenderPassEncoderDrawIndexedIndirect(w->pass, c->ind, (uint64_t)s * 20);
  } else {
    t3_wgpu_set_index_buffer(w, c->out, WGPUIndexFormat_Uint32);
    wgpuRenderPassEncoderDrawIndexedIndirect(w->pass, c->ind, (uint64_t)s * 20);
  }
  c->stats[2]++;
  return true;
}
/* the base vertex a job was made with (the draw must use the same) */
int32_t t3_wgpu_cull_base_vertex(t3_wgpu *w, int id) {
  struct t3_wgpu_cull *c = w->cull;
  if (!c || id < 0 || id >= c->n || c->slot[id] < 0) return -1;
  return c->jobs[c->slot[id]].in.base_vertex;
}
void t3_wgpu_cull_end(t3_wgpu *w) { if (w->cull) { w->cull->ran = false; w->cull->n = 0; } }
void t3_wgpu_cull_stats(const t3_wgpu *w, unsigned out[3]) {
  out[0] = out[1] = out[2] = 0;
  if (w->cull) for (int k = 0; k < 3; k++) out[k] = w->cull->stats[k];
}
/* checks and diagnostics: the triangles the last run kept and tested, read back from its indirect arguments
 * (blocking; native only) */
bool t3_wgpu_cull_kept(t3_wgpu *w, uint64_t *kept, uint64_t *tested, uint32_t tiles[2]) {
#if defined(__EMSCRIPTEN__) || defined(T3_WASMCART)
  (void)w; (void)kept; (void)tested; (void)tiles;
  return false;
#else
  struct t3_wgpu_cull *c = w->cull;
  *kept = *tested = 0;
  if (tiles) tiles[0] = tiles[1] = 0;
  if (!c || !c->last_n || !c->ind) return false;
  uint64_t bytes = (uint64_t)c->last_n * 20, tb = (uint64_t)c->last_tiles * 4;
  WGPUBufferDescriptor bd = { .usage = WGPUBufferUsage_MapRead | WGPUBufferUsage_CopyDst, .size = ((bytes + 3) & ~(uint64_t)3) + tb };
  WGPUBuffer buf = wgpuDeviceCreateBuffer(w->dev, &bd);
  WGPUCommandEncoder enc = wgpuDeviceCreateCommandEncoder(w->dev, NULL);
  wgpuCommandEncoderCopyBufferToBuffer(enc, c->ind, 0, buf, 0, (bytes + 3) & ~(uint64_t)3);
  wgpuCommandEncoderCopyBufferToBuffer(enc, c->scr, (uint64_t)c->last_tiles * 16, buf, (bytes + 3) & ~(uint64_t)3, tb);
  WGPUCommandBuffer cb = wgpuCommandEncoderFinish(enc, NULL);
  wgpuQueueSubmit(w->q, 1, &cb);
  wgpuCommandBufferRelease(cb);
  wgpuCommandEncoderRelease(enc);
  int done = 0;
  WGPUBufferMapCallbackInfo ci = { .mode = WGPUCallbackMode_AllowProcessEvents, .callback = map_done, .userdata1 = &done };
  wgpuBufferMapAsync(buf, WGPUMapMode_Read, 0, (size_t)bd.size, ci);
  WGPUInstance inst = wgpuAdapterGetInstance(wgpuDeviceGetAdapter(w->dev));
  while (!done) wgpuInstanceProcessEvents(inst);
  if (done > 0) {
    const uint32_t *p = wgpuBufferGetConstMappedRange(buf, 0, (size_t)bd.size);
    for (int k = 0; k < c->last_n; k++) *kept += p[k * 5] / 3;
    const uint32_t *t = p + ((bytes + 3) & ~(uint64_t)3) / 4;
    if (tiles) { tiles[1] = c->last_tiles; for (uint32_t k = 0; k < c->last_tiles; k++) tiles[0] += !t[k]; }
    wgpuBufferUnmap(buf);
  }
  wgpuBufferRelease(buf);
  *tested = c->last_tested;
  return done > 0;
#endif
}
static void cull_free(t3_wgpu *w) {
  struct t3_wgpu_cull *c = w->cull;
  if (!c) return;
  for (int k = 0; k < 16; k++) cull_bg_drop(&c->bgs[k]);
  for (int p = 0; p < 3; p++) {
    if (c->pipe[p]) wgpuComputePipelineRelease(c->pipe[p]);
    if (c->lay[p]) wgpuBindGroupLayoutRelease(c->lay[p]);
  }
  if (c->scr) release_buffer(c->scr);
  if (c->out) release_buffer(c->out);
  if (c->ind) release_buffer(c->ind);
  if (c->dummy) wgpuBufferRelease(c->dummy);
  free(c->jobs); free(c->slot);
  free(c);
  w->cull = NULL;
}
