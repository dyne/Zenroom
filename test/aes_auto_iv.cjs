// SPDX-License-Identifier: AGPL-3.0-or-later
// Run with Node and the path to the packaged zenroom.js.
const assert = require('node:assert/strict')
const crypto = require('node:crypto')
const path = require('node:path')

const factory = require(path.resolve(process.argv[2]))
const realFill = crypto.randomFillSync
const seed = Buffer.from(Array.from({ length: 64 }, (_, i) => i)).toString('hex')
const config = `rngseed=hex:${seed},debug=3,logfmt=json`
const contract = `Scenario 'aes'
Given I have a 'hex' named 'key'
Given I have a 'hex' named 'message'
When I encrypt 'message' with AES GCM using key 'key' and automatic IV
Then print the 'iv' as 'hex'
Then print the 'ciphertext' as 'hex'
Then print the 'tag' as 'hex'`
const fixture = { key: '00'.repeat(16), message: '00'.repeat(16) }
let drawCount = 0
let failEntropy = false

crypto.randomFillSync = (buffer, offset, length) => {
  if (length !== 12) return realFill(buffer, offset, length)
  drawCount++
  if (failEntropy) {
    buffer[offset] = 0xff
    throw new Error('test entropy failure')
  }
  buffer.fill(0, offset, offset + length)
  return buffer
}

async function main () {
  const stdout = []
  const stderr = []
  const vm = await factory({ print: text => stdout.push(text), printErr: text => stderr.push(text) })
  vm.exec_ok = () => {}
  vm.exec_error = () => {}
  vm.onAbort = () => {}
  const run = (input) => vm.ccall('zencode_exec', 'number',
    ['string', 'string', 'string', 'string', 'number', 'number'],
    [contract, config, null, JSON.stringify(input), 0, 0])
  assert.equal(run(fixture), 0)
  assert.equal(drawCount, 1)
  assert.deepEqual(JSON.parse(stdout.join('')), {
    iv: '000000000000000000000000',
    ciphertext: '0388dace60b6a392f328c2b971b2fe78',
    tag: 'ab6e47d42cec13bdf53a67b21257bddf',
  })
  console.log('Node automatic IV: seeded execution matched the controlled known answer')

  stdout.length = stderr.length = 0
  failEntropy = true
  const canary = { key: '41'.repeat(16), message: '42'.repeat(16) }
  assert.notEqual(run(canary), 0)
  assert.equal(drawCount, 2)
  assert.deepEqual(stdout, [])
  const errors = stderr.join('')
  assert.match(errors, /Operation failed/)
  for (const value of Object.values(canary)) {
    assert.ok(!errors.includes(value) && !errors.includes(Buffer.from(value, 'hex').toString()))
  }
  console.log('Node automatic IV: failed entropy published no result or input values')
}

main().catch(error => {
  console.error(error)
  process.exitCode = 1
}).finally(() => { crypto.randomFillSync = realFill })
