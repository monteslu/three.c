// A project table of thousands of states (a racing game's 3,582) goes through tools/gen-project-table.mjs: the state
// lists reach tools/gen-programs.mjs and tools/emit-programs.mjs in files, not as one comma-joined argument, which
// Linux caps at 128 KiB (spawn failed with E2BIG and the table's regeneration ended with exit 1 and no message).
//
//   node test/test_long_state_list.mjs <work dir>
//
// 1. one real capture (standard+map, on the mock GPU) linked under 8,000 state names (about 150 KB joined): the
//    table is written with all 8,000 states, the last one in it;
// 2. the capture leg: the same 8,000 names with no captures and a bad name last: gen-programs.mjs reads the whole list
//    (it rejects the last name) and gen-project-table names the step that failed;
// CONTROL that must fail: T3_TEST_STATES_ARGV=1 (the old comma-joined argument) on (1): no table, and the failure
// says why (E2BIG), where it used to exit 1 with no message.
import { spawnSync } from 'node:child_process';
import { existsSync, linkSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const ROOT = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const WORK = resolve(process.argv[2] || join(ROOT, 'build', 'test', 'longlist'));
const GEN = join(ROOT, 'tools', 'gen-project-table.mjs');
const N = 8000;
rmSync(WORK, { recursive: true, force: true });
mkdirSync(WORK, { recursive: true });
let failed = 0;
const fail = (m) => { failed++; console.log(`FAIL ${m}`); };
const ok = (m) => console.log(`ok   ${m}`);
const gen = (args, env = {}) => spawnSync(process.execPath, [GEN, ...args], { encoding: 'utf8', env: { ...process.env, ...env }, maxBuffer: 64 << 20 });
const tail = (r) => `${r.stdout || ''}${r.stderr || ''}`.trim().split('\n').slice(-3).join(' | ');

// the one real capture
const src = join(WORK, 'src');
mkdirSync(src);
writeFileSync(join(src, 'states.txt'), 'standard+map\n');
const s0 = gen(['--name', 'longsrc', '--out', src, '--states', join(src, 'states.txt'), '--cache', join(src, 'cache')]);
if (s0.status !== 0) { console.log(`FAIL capturing standard+map: ${tail(s0)}`); process.exit(1); }

const names = Array.from({ length: N }, (_, i) => `standard+map+l${String(i).padStart(4, '0')}`);
const joined = names.join(',').length;
if (joined <= 128 * 1024) { console.log(`FAIL the list is ${joined} bytes joined, not past the 128 KiB argument cap`); process.exit(1); }
const table = (dir) => {
  const cache = join(dir, 'cache');
  mkdirSync(cache, { recursive: true });
  for (const n of names) for (const be of ['gl', 'wgpu']) for (const ext of ['json', 'vert', 'frag'])
    linkSync(join(src, 'cache', `standard+map.${be}.${ext}`), join(cache, `${n}.${be}.${ext}`));
  writeFileSync(join(dir, 'states.txt'), names.join('\n') + '\n');
  return ['--name', 'longtab', '--out', dir, '--states', join(dir, 'states.txt'), '--cache', cache];
};

// 1. the table of 8,000 states
const one = join(WORK, 'table');
const r1 = gen(table(one));
const c = existsSync(join(one, 'longtab_gl.c')) ? readFileSync(join(one, 'longtab_gl.c'), 'utf8') : '';
if (r1.status === 0 && c.includes(`"${names.at(-1)}"`) && /8000 states/.test(r1.stdout)) ok(`a table of ${N} states (${joined} bytes joined) is written, its last state in it`);
else fail(`a table of ${N} states: exit ${r1.status}: ${tail(r1)}`);

// 2. the capture leg reads the whole list
const two = join(WORK, 'capture');
mkdirSync(two);
writeFileSync(join(two, 'states.txt'), [...names, 'standard+notafeature'].join('\n') + '\n');
const r2 = gen(['--name', 'longcap', '--out', two, '--states', join(two, 'states.txt'), '--cache', join(two, 'cache')]);
const out2 = `${r2.stdout}${r2.stderr}`;
if (r2.status !== 0 && /standard\+notafeature: unknown feature notafeature/.test(out2) && /tools\/gen-programs\.mjs \(8001 state\(s\)\) failed \(exit 1\)/.test(out2))
  ok('the capture leg gets all 8,001 states (it rejects the last) and the failure names its step');
else fail(`the capture leg: exit ${r2.status}: ${tail(r2)}`);

// CONTROL: the old comma-joined argument
const three = join(WORK, 'control');
const r3 = gen(table(three), { T3_TEST_STATES_ARGV: '1' });
if (r3.status !== 0 && !existsSync(join(three, 'longtab_gl.c')) && /emit-programs\.mjs \(8000 state\(s\)\) failed \(could not run: E2BIG/.test(r3.stderr))
  ok(`control: one comma-joined argument fails, and says why (${r3.stderr.trim().split('\n').at(-1)})`);
else fail(`CONTROL PASSED or said nothing: T3_TEST_STATES_ARGV=1: exit ${r3.status}: ${tail(r3)}`);

rmSync(WORK, { recursive: true, force: true });
process.exit(failed ? 1 : 0);
