// CPU-only. Check identical shaders, manifests, generated tables and log order.
import assert from 'node:assert/strict';
import { spawnSync } from 'node:child_process';
import { mkdtempSync, readdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { tmpdir } from 'node:os';

const root = resolve(import.meta.dirname, '..');
const base = mkdtempSync(join(tmpdir(), 't3-jobs-'));
const states = join(base, 'states.txt');
function generate(name, jobs, expected = 0, extra = []) {
  const out = join(base, name);
  const r = spawnSync(process.execPath, [join(root, 'tools/gen-project-table.mjs'),
    '--name', 'fixture', '--states', states, '--out', out, '--check', ...extra],
    {encoding:'utf8', env:{...process.env, T3_CAPTURE_JOBS:String(jobs)}, timeout:120000});
  assert.equal(r.status, expected, r.stdout + r.stderr);
  return (r.stdout + r.stderr).replaceAll(out, '<out>');
}
try {
  writeFileSync(states, 'basic\ndepth+instbig\nphysical+cc+ccn+c1ccn\nstandard+map+l1000+xtint\n');
  const serial = generate('serial', 1);
  const parallel = generate('parallel', 4);
  assert.equal(parallel, serial);
  assert.doesNotMatch(generate('parallel', 4), /capturing/);
  const files = name => readdirSync(join(base, name), {recursive:true,withFileTypes:true})
    .filter(e => e.isFile()).map(e => join(e.parentPath, e.name).slice(join(base,name).length + 1)).sort();
  assert.deepEqual(files('serial'), files('parallel'));
  for (const file of files('serial'))
    assert.deepEqual(readFileSync(join(base,'serial',file)),readFileSync(join(base,'parallel',file)),file);
  // Make the independent check capture produce a different shader.
  const extension = join(base, 'vary.mjs');
  writeFileSync(extension, `
    import { basename } from 'node:path';
    export const name = 'vary';
    export function apply({mat, TSL}) {
      const checking = basename(process.argv[process.argv.indexOf('--out') + 1]) === 'check';
      mat.colorNode = TSL.materialColor.mul(checking ? 0.5 : 1.0);
    }
  `);
  writeFileSync(states, 'basic\nstandard+xvary\n');
  const bad = generate('unstable', 4, 1, ['--extend',extension]);
  assert.match(bad, /NONDETERMINISTIC standard\+xvary/);
  assert(!files('unstable').some(f => /\.(json|vert|frag|c)$/.test(f)));
  writeFileSync(states, 'basic\n');
  assert.match(generate('unstable', 1), /capturing 1 state/);
  assert.match(generate('invalid', 0, 1), /T3_CAPTURE_JOBS/);
  console.log('ok   parallel capture matches serial, rejects drift and retries failed batches');
} finally {
  rmSync(base, {recursive:true,force:true});
}
