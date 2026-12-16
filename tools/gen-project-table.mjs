// A project's own table of r187 programs: the states it draws, captured from
// three.js (tools/gen-programs.mjs) and emitted as C (tools/emit-programs.mjs)
// under the project's name, for t3_register_program_table. Captures are
// cached, so a rerun only captures the states it has not seen.
//
//   node tools/gen-project-table.mjs --name mygame --out <dir> --states <file> [--missing <log> ...]
//        [--cache <dir>] [--check] [--extend <module.mjs> ...]
//
//   --states   the project's state list (one per line, # comments); created if absent
//   --missing  logs of states a run could not draw (T3_MISSING_LOG=<file> on a
//              native build, or t3_renderer_generated_missing): merged into
//              --states, so the list only grows
//   --cache    where captures live (default <out>/.t3-captures)
//   --check    capture each new state twice and fail if anything differs
//   --real-gpu capture on webgl-node / webgpu-node devices; by default the
//              capture runs on the mock GPU (tools/mock-gpu.mjs answering from
//              tools/gpu-answers.json), which gives the same bytes with no GPU
//   --extend   a generator extension module (export name, apply()) for the
//              project's x<name> states, as tools/gen-programs.mjs --extend;
//              a cached capture is not redone when the module changes:
//              delete its <state>.* files from the cache
//   --minimize rewrite --states without the states another listed state covers
//              (the renderer's rule: same kind, features and shadow casters,
//              at least as many lights of each type; the extra lights draw
//              inert), so adding a bigger light vector folds the smaller ones
//
// Then build the two files it writes (<out>/<name>_gl.c, <name>_wgpu.c) with
// three.c's src/ on the include path, call
//   t3_register_program_table(&mygame_gl, &mygame_wgpu);
// before the first render, and optionally build three.c with T3_TABLE=core.
import { readFileSync, writeFileSync, existsSync, mkdirSync, mkdtempSync, readdirSync, renameSync, rmSync } from 'node:fs';
import { join, resolve, dirname } from 'node:path';
import { fileURLToPath } from 'node:url';
import { spawnSync } from 'node:child_process';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const argv = process.argv.slice(2);
const one = (k) => { const i = argv.indexOf(k); return i >= 0 ? argv[i + 1] : null; };
const all = (k) => argv.flatMap((a, i) => (a === k ? [argv[i + 1]] : []));
const NAME = one('--name'), OUT = one('--out') && resolve(one('--out')), STATES = one('--states') && resolve(one('--states'));
if (!NAME || !OUT || !STATES) {
  console.error('usage: gen-project-table.mjs --name <c identifier> --out <dir> --states <file> [--missing <log> ...] [--cache <dir>] [--check] [--minimize] [--real-gpu] [--extend <module.mjs> ...]');
  process.exit(2);
}
if (!/^[A-Za-z_][A-Za-z0-9_]*$/.test(NAME)) throw new Error(`--name ${NAME}: not a C identifier`);
const CACHE = resolve(one('--cache') ?? join(OUT, '.t3-captures'));
mkdirSync(OUT, { recursive: true });
mkdirSync(CACHE, { recursive: true });

const read = (f) => (existsSync(f) ? readFileSync(f, 'utf8').split('\n').map((l) => l.replace(/#.*/, '').trim()).filter(Boolean) : []);
const listed = read(STATES);
const fromLogs = all('--missing').flatMap((f) => read(resolve(f)));
const added = [...new Set(fromLogs)].filter((s) => !listed.includes(s));
if (added.length) {
  const text = existsSync(STATES) ? readFileSync(STATES, 'utf8').replace(/\n?$/, '\n') : '# r187 program states this project draws (tools/gen-project-table.mjs)\n';
  writeFileSync(STATES, text + added.join('\n') + '\n');
  console.log(`${STATES}: +${added.length} from the missing logs`);
}
let states = [...new Set([...listed, ...added])];
if (!states.length) throw new Error(`${STATES}: no states`);

// a state name: kind+features+lDPSH+sDPS+x<ext> (tools/gen-programs.mjs parseState)
function parse(st) {
  const [kind, ...toks] = st.split('+');
  let lights = null, cast = null;
  const rest = [];
  for (const t of toks) {
    if (/^l\d{4}$/.test(t)) lights = [...t.slice(1)].map(Number);
    else if (/^s\d{3}$/.test(t)) cast = [...t.slice(1)].map(Number);
    else rest.push(t);
  }
  return { kind, key: rest.sort().join('+'), lights, cast };
}
function covers(a, b) {   // does state a's program serve state b's draws?
  if (a.kind !== b.kind || a.key !== b.key || !a.lights || !b.lights) return false;
  const shadow = b.key.split('+').includes('shadow');
  if (shadow && String(a.cast ?? [a.lights[0], a.lights[1], a.lights[2]]) !== String(b.cast ?? [b.lights[0], b.lights[1], b.lights[2]])) return false;
  return a.lights.every((n, k) => n >= b.lights[k]);
}
if (argv.includes('--minimize')) {
  const ps = states.map((st) => ({ st, p: parse(st) }));
  const keep = ps.filter(({ st, p }) => !ps.some((o) => o.st !== st && covers(o.p, p) && !(covers(p, o.p) && o.st > st)));
  const dropped = ps.filter((x) => !keep.includes(x)).map((x) => x.st);
  if (dropped.length) {
    const lines = readFileSync(STATES, 'utf8').split('\n').filter((l) => !dropped.includes(l.replace(/#.*/, '').trim()));
    writeFileSync(STATES, lines.join('\n'));
    console.log(`${STATES}: -${dropped.length} covered by other states (${dropped.join(' ')})`);
  }
  states = keep.map((x) => x.st);
}

// capture what the cache lacks (both backends, the same three.js as three.c's own tables)
const have = (s) => existsSync(join(CACHE, `${s}.gl.json`)) && existsSync(join(CACHE, `${s}.wgpu.json`));
const todo = states.filter((s) => !have(s));
const gen = join(ROOT, 'tools', 'gen-programs.mjs');
// the state lists go to the generators in files, never one comma-joined argument: Linux caps a single argument at
// 128 KiB (MAX_ARG_STRLEN), which a few thousand states pass (spawn then fails with E2BIG before the child runs)
// (T3_TEST_STATES_ARGV=1, test/test_long_state_list.mjs's control: one comma-joined argument again, as before)
const listFile = (tag, list) => {
  if (process.env.T3_TEST_STATES_ARGV === '1') return list.join(',');
  const f = join(CACHE, `.${NAME}.${tag}.txt`);
  writeFileSync(f, list.join('\n') + '\n');
  return f;
};
// a child that did not run, or ended without saying why, still says what happened (the caller sees only this process's exit)
const ran = (what, r) => {
  if (r.status === 0) return;
  const why = r.error ? `could not run: ${r.error.code || ''} ${r.error.message}`.trim() : r.signal ? `killed by ${r.signal}` : `exit ${r.status}`;
  console.error(`gen-project-table ${NAME}: ${what} failed (${why})`);
  process.exit(r.status || 1);
};
if (todo.length) {
  console.log(`capturing ${todo.length} state(s) into ${CACHE}`);
  // gen-programs --check already compares two independent captures. Stage
  // both backends until the entire batch passes to keep failed runs out of
  // the cache. The JSON files are the cache markers, so publish those last.
  const stage = mkdtempSync(join(CACHE, '.capture-'));
  const gpu = argv.includes('--real-gpu') ? [] : ['--mock-gpu', join(ROOT, 'tools', 'gpu-answers.json')];
  let r;
  try {
    r = spawnSync(process.execPath, [gen, '--states', listFile('capture', todo), '--out', stage, ...gpu,
      ...all('--extend').flatMap(f => ['--extend', resolve(f)]), ...(argv.includes('--check') ? ['--check'] : [])],
      { stdio: 'inherit' });
    if (r.status === 0) {
      const files = readdirSync(stage).sort((a, b) => Number(a.endsWith('.json')) - Number(b.endsWith('.json')));
      for (const file of files) renameSync(join(stage, file), join(CACHE, file));
    }
  } finally { rmSync(stage, { recursive: true, force: true }); }
  ran(`tools/gen-programs.mjs (${todo.length} state(s))`, r);
}
const r = spawnSync(process.execPath, [join(ROOT, 'tools', 'emit-programs.mjs'), '--in', CACHE, '--states', listFile('table', states), '--table', NAME, '--out', OUT], { stdio: 'inherit' });
ran(`tools/emit-programs.mjs (${states.length} state(s))`, r);
