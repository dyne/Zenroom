-- SPDX-FileCopyrightText: 2026 Dyne.org foundation
-- SPDX-License-Identifier: AGPL-3.0-or-later

local secret = 'private-aes-test-input'
local function rejects(message, call, ...)
    local ok, err = pcall(call, ...)
    assert(not ok and type(err) == 'string')
    assert(err:find(message, 1, true), err)
    assert(not err:find(secret, 1, true), 'AES error exposed input')
end

assert(AES == require('aes'))
assert(AES == require('AES'))
assert(AES == require('zenroom_aes'))

local retired = {'ctr_encrypt', 'ctr_decrypt', 'gcm_encrypt', 'gcm_decrypt'}
for _, name in ipairs(retired) do
    assert(AES[name] == nil, 'Retired AES function is available: ' .. name)
end

local ctr = AES.new('AES-CTR')
local gcm = AES.new('aes-gcm')
local ctr_lower = AES.new('aes-ctr')
local gcm_upper = AES.new('AES-GCM')
assert(ctr ~= ctr_lower and gcm ~= gcm_upper)

for _, descriptor in ipairs({ctr, gcm, ctr_lower, gcm_upper}) do
    assert(luatype(descriptor) == 'userdata')
    assert(type(descriptor) == 'zenroom.aes')
    assert(type(descriptor.encrypt) == 'function')
    assert(type(descriptor.decrypt) == 'function')
    for _, name in ipairs(retired) do
        assert(descriptor[name] == nil, 'Retired AES method is available: ' .. name)
    end
    assert(descriptor.mode == nil)
    assert(descriptor.__index == nil and not getmetatable(descriptor))
    assert(not pcall(function() descriptor.mode = 'AES-GCM' end))
    assert(not pcall(function() descriptor.encrypt = false end))
end

rejects('expects one mode name', AES.new)
rejects('expects one mode name', AES.new, nil)
rejects('expects one mode name', AES.new, 123)
rejects('expects one mode name', AES.new, 'AES-CTR', secret)
rejects('Unsupported AES mode', AES.new, secret)
rejects('Unsupported AES mode', AES.new, 'AES-CTR\0')

local key = O.from_string(('K'):rep(16))
local key192 = O.from_string(('K'):rep(24))
local message = O.from_string(secret)
local counter = O.from_string(('C'):rep(16))
local short = O.from_string('short')

rejects('requires an AES object', ctr.encrypt)
rejects('requires an AES object', ctr.encrypt, {}, key, message, counter)
rejects('requires an AES object', gcm.decrypt, key, key, message, counter, counter)

rejects('expects a key, message and counter', ctr.encrypt, ctr, key, message)
rejects('expects a key, message and counter', ctr.decrypt, ctr, key, message, counter, short)
rejects('expects a key, message, IV and optional header', gcm.encrypt, gcm, key, message)
rejects('expects a key, ciphertext, IV, tag and optional header', gcm.decrypt, gcm, key, message, counter)
rejects('expects a key, ciphertext, IV, tag and optional header',
    gcm.decrypt, gcm, key, message, counter, counter, short, short)

rejects('key must be an octet', ctr.encrypt, ctr, secret, message, counter)
rejects('message must be an octet', ctr.encrypt, ctr, key, secret, counter)
rejects('counter must be an octet', ctr.decrypt, ctr, key, message, secret)
rejects('IV must be an octet', gcm.encrypt, gcm, key, message, secret)
rejects('tag must be an octet', gcm.decrypt, gcm, key, message, counter, secret)
rejects('header must be an octet', gcm.encrypt, gcm, key, message, counter, secret)
rejects('header must be an octet', gcm.decrypt, gcm, key, message, counter, counter, nil)
rejects('tag must be 16 bytes', gcm.decrypt, gcm, key, message, counter, short)

-- Each receiver retains its own mode across interleaved calls and errors.
rejects('AES-CTR key must be 16 or 32 bytes', ctr.encrypt, ctr, key192, message, short)
rejects('AES-GCM IV must be at least 12 bytes', gcm.encrypt, gcm, key192, message, short)
rejects('AES-CTR counter must be 16 bytes', ctr_lower.decrypt, ctr_lower, key, message, short)
rejects('AES-GCM IV must be at least 12 bytes', gcm_upper.decrypt, gcm_upper, key192, message, short, counter)
rejects('AES-CTR key must be 16 or 32 bytes', ctr.encrypt, ctr, key192, message, short)
rejects('AES-GCM IV must be at least 12 bytes', gcm.encrypt, gcm, key192, message, short)

print('AES descriptor checks passed in ' .. CONF.exec.scope .. ' scope')
