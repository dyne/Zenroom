// Run with Node and the path to the Emscripten build's zenroom.js.
const assert = require('node:assert/strict')
const crypto = require('node:crypto')
const path = require('node:path')

const factory = require(path.resolve(process.argv[2]))
const realFill = crypto.randomFillSync
const seed = Buffer.from(Array.from({ length: 64 }, (_, i) => i)).toString('hex')
const conf = `rngseed=hex:${seed},memblocknum=2,memblocksize=64,verbose=0`
const expected = 'ae5a0eeaccdb66df8d547d3fcbec6c3d'
const calls = []
let deny = 0

crypto.randomFillSync = (buf, offset, size) => {
  calls.push({ offset, size })
  if (calls.length === deny) throw new Error('test entropy failure')
  return realFill(buf, offset, size)
}

async function main () {
  const stdout = []
  const stderr = []
  const vm = await factory({ print: value => stdout.push(value), printErr: value => stderr.push(value) })
  vm.exec_ok = () => {}
  vm.exec_error = () => {}
  vm.onAbort = () => {}
  const execute = () => vm.ccall('zenroom_exec', 'number',
    ['string', 'string', 'number', 'number', 'number', 'number'],
    ['print(O.random(16):hex())', conf, 0, 0, 0, 0])

  for (let i = 0; i < 2; i++) {
    calls.length = 0
    stdout.length = 0
    assert.equal(execute(), 0)
    assert.equal(stdout.join('').trim(), expected)
    assert.deepEqual(calls.map(call => call.size), [1, 140, 140])
    assert.equal(calls[1].offset, calls[2].offset)
  }
  console.log('Node keyring pool: replay and both teardown passes verified')

  calls.length = 0
  stdout.length = 0
  deny = 1
  assert.notEqual(execute(), 0)
  assert.equal(stdout.length, 0)
  assert.deepEqual(calls.map(call => call.size), [1])
  assert.ok(stderr.some(message => message.includes('keyring pool initialization failed')))
  console.log('Node keyring pool: startup entropy failure rejected')

  calls.length = 0
  deny = 3
  assert.throws(execute, WebAssembly.RuntimeError)
  assert.deepEqual(calls.map(call => call.size), [1, 140, 140])
  console.log('Node keyring pool: second overwrite failure aborted execution')
}

main().catch(error => {
  console.error(error)
  process.exitCode = 1
}).finally(() => { crypto.randomFillSync = realFill })
