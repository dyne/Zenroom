// SPDX-License-Identifier: AGPL-3.0-or-later
const assert = require('node:assert/strict')
const { spawnSync } = require('node:child_process')

for (const pass of [1, 2]) {
  const result = spawnSync(process.execPath, [process.argv[2], String(pass)], { encoding: 'utf8' })
  assert.ifError(result.error)
  assert.equal(result.status, 1)
  assert.ok(result.stdout.includes('keyring lifetime: injected block pass ' + pass))
  assert.ok(!result.stdout.includes('before reuse passed'))
  assert.match(result.stderr, /RuntimeError: (?:unreachable|Aborted)/)
}
console.log('keyring lifetime: either incomplete block overwrite stopped execution')
