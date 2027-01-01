// Exercise multiple project-table generators sharing a clean build/.
// Repack the local r187 files used by test_capture_jobs. No network or GPU.
import assert from 'node:assert/strict';
import { execFile, execFileSync } from 'node:child_process';
import { cpSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { join, resolve } from 'node:path';
import { tmpdir } from 'node:os';
import { promisify } from 'node:util';

const run = promisify(execFile);
const root = resolve(import.meta.dirname, '..');
const base = mkdtempSync(join(tmpdir(), 't3-installs-'));
const cache = join(base, 'build/three-r187');
const tools = join(base, 'tools');
try {
  cpSync(join(root, 'tools'), tools, { recursive: true });
  execFileSync('tar', ['-czf', join(base, 'fixture.tgz'), 'package'],
    { cwd: join(root, 'build/three-r187') });
  // Hold the first pack until all three processes need the package.
  // An overlapping pack in the same directory would race tar on the
  // same archive. Refuse that case deterministically.
  writeFileSync(join(base, 'npm'), `#!/bin/sh
set -eu
[ "$1" = pack ]
mkdir "$BARRIER/$WORKER"
mkdir writing
if [ "$WORKER" = broken ]; then
  echo truncated >three-0.187.0.tgz
else
  n=0
  until [ -d "$BARRIER/a" ] && [ -d "$BARRIER/b" ] && [ -d "$BARRIER/c" ]; do
    n=$((n+1)); [ "$n" -lt 160 ] || exit 1
    sleep .05
  done
  cp "$BARRIER/fixture.tgz" three-0.187.0.tgz
fi
`, { mode: 0o755 });
  const generate = worker => run(process.execPath,
    [join(tools, 'gen-programs.mjs'), '--states', 'basic', '--mock-gpu', join(tools, 'gpu-answers.json'),
      '--out', join(base, 'out-' + worker)], { timeout: 60000,
      env: { ...process.env, PATH: base + ':' + process.env.PATH, BARRIER: base, WORKER: worker } });
  await assert.rejects(generate('broken'), /tar/);
  assert.deepEqual(readdirSync(cache), [], 'a failed unpack must leave no partial cache');
  const results = await Promise.allSettled(['a', 'b', 'c'].map(generate));
  for (const result of results) if (result.status === 'rejected') throw result.reason;
  assert.deepEqual(readdirSync(cache), ['package']);
  await generate('warm');
  assert(!readdirSync(base).includes('warm'), 'warm cache invoked npm');
  for (const backend of ['gl', 'wgpu']) {
    for (const ext of ['vert', 'frag', 'json']) {
      const contents = worker => readFileSync(join(base, 'out-' + worker, 'basic.' + backend + '.' + ext));
      for (const worker of ['a', 'b', 'c']) assert.deepEqual(contents(worker), contents('warm'));
    }
  }
  console.log('ok   concurrent first captures and retry after failed three.js extraction');
} finally {
  rmSync(base, { recursive: true, force: true });
}
