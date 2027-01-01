// Run with Node and the path to the Emscripten build's zenroom.js.
const assert = require('node:assert/strict')
const crypto = require('node:crypto')
const { readFileSync } = require('node:fs')
const path = require('node:path')

const modulePath = path.resolve(process.argv[2])
const bundled = /base64Decode\("([A-Za-z0-9+/=]+)"\)/.exec(readFileSync(modulePath, 'utf8'))
assert.ok(bundled, 'Expected a single-file embedded WASM module')
const embedded = Buffer.from(bundled[1], 'base64').toString('latin1')
assert.ok(embedded.includes('function ZEN:keyring_input_plan()'))
assert.doesNotMatch(embedded, /\b(?:IN|ACK|OUT|CACHE|CODEC)\s*(?:\.\s*keyring\b|\[\s*['"]keyring['"])|\b(?:rawget|rawset)\s*\(\s*(?:IN|ACK|OUT|CACHE|CODEC)\s*,\s*['"]keyring['"]/)
const factory = require(modulePath)
const realFill = crypto.randomFillSync
const seed = Buffer.from(Array.from({ length: 64 }, (_, i) => i)).toString('hex')
const conf = `rngseed=hex:${seed},MEMBLOCKNUM = 02, memblocksize = 64 ,verbose=0`
const expected = 'ae5a0eeaccdb66df8d547d3fcbec6c3d'
const calls = []
let deny = 0
let activeModule

crypto.randomFillSync = (buf, offset, size) => {
  calls.push({ offset, size, extent: buf.byteLength, inWasm: buf.buffer === activeModule?.HEAPU8.buffer })
  if (calls.length === deny) throw new Error('test entropy failure')
  return realFill(buf, offset, size)
}

async function main () {
  const stdout = []
  const stderr = []
  const vm = await factory({ print: value => stdout.push(value), printErr: value => stderr.push(value) })
  activeModule = vm
  vm.exec_ok = () => {}
  vm.exec_error = () => {}
  vm.onAbort = () => {}
  const execute = (settings = conf, script = 'print(O.random(16):hex())') => vm.ccall('zenroom_exec', 'number',
    ['string', 'string', 'number', 'number', 'number', 'number'],
    [script, settings, 0, 0, 0, 0])

  for (const settings of [
    'memblocksize=', 'memblocknum=,verbose=0', 'memblocksize=64 128',
    'memblocknum==2', 'memblocksize 64', 'memblocknum',
    'MEMBLOCKNUM=1,memblocknum=2', 'memblocksize=64,memblocksize=128',
    'verbose=0 memblocknum=2', 'memblocksize=64verbose=0', 'memblocknum=0',
    'memblocknum=2147483648', 'memblocksize=4294971392',
    'memblocknum=99999999999999999999999999999999'
  ]) {
    stderr.length = 0
    assert.notEqual(execute(settings), 0)
    assert.equal(stdout.length, 0)
    assert.equal(calls.length, 0)
    assert.ok(stderr.some(message => message.includes('Invalid keyring pool configuration')))
  }
  console.log('Node keyring pool: malformed decimal assignments rejected')

  const field = 'memblocksize=64'
  const prefix = `rngseed=hex:${seed},verbose=0,memblocknum=2,`
  const boundaryConfig = length => prefix.padEnd(length - field.length) + field
  for (const settings of [
    boundaryConfig(512) + ' ',
    'verbose=0,'.padEnd(512) + 'memblocksize=0',
    'memblocksize=64,verbose=0,'.padEnd(512) + 'memblocksize=128'
  ]) {
    stderr.length = 0
    assert.notEqual(execute(settings), 0)
    assert.equal(stdout.length, 0)
    assert.equal(calls.length, 0)
    assert.ok(stderr.some(message => message.includes('Configuration exceeds 512 bytes')))
    assert.ok(!stderr.some(message => message.includes('memblocksize=')))
  }
  for (const length of [511, 512]) {
    stdout.length = 0
    calls.length = 0
    assert.equal(execute(boundaryConfig(length)), 0)
    assert.equal(stdout.join('').trim(), expected)
    assert.deepEqual(calls.map(call => call.size), [1, 140, 140])
  }
  console.log('Node keyring pool: configuration length boundaries passed')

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
  stderr.length = 0
  assert.notEqual(execute(conf, ''), 0)
  assert.equal(stdout.length, 0)
  assert.ok(stderr.some(message => message.includes('Empty string as script argument')))
  assert.deepEqual(calls.map(call => call.size), [1, 140, 140])
  assert.equal(calls[1].offset, calls[2].offset)
  console.log('Node keyring pool: aborted request wiped its arena')

  const guarded = "Scenario ecdh\nGiven I have a 'keyring'\nWhen I create the ecdh public key\n"
  const keys = '{"keyring":{"ecdh":"QUJD"}}'
  const contract = (script, settings = "verbose=0", input = keys) => {
    stdout.length = 0
    stderr.length = 0
    return vm.ccall('zencode_exec', 'number',
      ['string', 'string', 'string', 'number', 'number', 'number'],
      [script, settings, input, 0, 0, 0])
  }
  assert.equal(contract(guarded + "Then print 'keyring'"), 0)
  assert.deepEqual(JSON.parse(stdout.join('')), JSON.parse(keys))
  assert.equal(contract(guarded + "Then print data"), 0)
  assert.ok(JSON.parse(stdout.join('')).ecdh_public_key)
  assert.ok(!stdout.join('').includes('QUJD'))
  assert.notEqual(contract(guarded + "Then print 'keyring'", "verbose=0,keyringexport=off"), 0)
  assert.equal(stdout.length, 0)
  assert.ok(!stderr.join('').includes('QUJD'))
  assert.notEqual(contract(guarded + "Then print 'keyring'", "verbose=0",
    '{"keyring":{"ecdh":"QUJD","ecdh":"REVG"}}'), 0)
  assert.equal(stdout.length, 0)
  assert.ok(!stderr.join('').includes('QUJD'))
  stdout.length = 0
  stderr.length = 0
  assert.equal(vm.ccall('zencode_valid_input', 'number',
    ['string', 'string', 'string', 'number', 'number'],
    ["Given I have a 'keyring'", "verbose=0", keys, 0, 0]), 0)
  assert.equal(JSON.parse(stdout.join('')).CODEC.keyring.encoding, 'complex')
  assert.ok(!(stdout.join('') + stderr.join('')).includes('QUJD'))
  assert.equal(execute(conf, "local alias = ACK; rawset(alias, 'keyring', 42); " +
    "assert(alias.keyring == 42); rawset(alias, 'keyring', nil)"), 0)
  console.log('Node Zencode cutover: protected ingress, output, generic print and host denial passed')

  calls.length = 0
  assert.equal(execute('memblocknum=2,memblocksize=64,verbose=0', 'assert(#O.random(16) == 16)'), 0)
  assert.ok(calls.some(({ offset, size, extent, inWasm }) =>
    offset === 0 && size === 64 && extent === 64 && inWasm))
  console.log('Node ordinary entropy: filled the owned seed span in WASM directly')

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
