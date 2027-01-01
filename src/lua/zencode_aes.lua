-- SPDX-License-Identifier: AGPL-3.0-or-later
-- SPDX-FileCopyrightText: 2026 Dyne.org foundation

local gcm <const> = AES.new('AES-GCM')
local encrypt_auto_iv <const> = require_once('aes_auto_iv')

local function optional_header(name)
    if not name then return O.empty() end
    local header = mayhave(name)
    zencode_assert(header, 'Cannot find object: ' .. name)
    return header
end

local function encrypt(plaintext_name, key_name, iv_name, header_name)
    local plaintext = have(plaintext_name)
    local key = have(key_name)
    local iv = have(iv_name)
    local header = optional_header(header_name)
    empty'ciphertext'
    empty'tag'
    ACK.ciphertext, ACK.tag = gcm:encrypt(key, plaintext, iv, header)
    new_codec'ciphertext'
    new_codec'tag'
end

local function encrypt_automatic(plaintext_name, key_name, header_name)
    local plaintext = have(plaintext_name)
    local key = have(key_name)
    local header = optional_header(header_name)
    encrypt_auto_iv(key, plaintext, header)
end

local function decrypt(ciphertext_name, key_name, iv_name, tag_name, header_name)
    local ciphertext = have(ciphertext_name)
    local key = have(key_name)
    local iv = have(iv_name)
    local tag = have(tag_name)
    local header = optional_header(header_name)
    empty'plaintext'
    ACK.plaintext = gcm:decrypt(key, ciphertext, iv, tag, header)
    new_codec'plaintext'
end

When("encrypt '' with aes gcm using key '' and iv ''", encrypt)
When("encrypt '' with aes gcm using key '' and iv '' and header ''", encrypt)
When("encrypt '' with aes gcm using key '' and automatic iv", encrypt_automatic)
When("encrypt '' with aes gcm using key '' and automatic iv and header ''", encrypt_automatic)
When("decrypt '' with aes gcm using key '' and iv '' and tag ''", decrypt)
When("decrypt '' with aes gcm using key '' and iv '' and tag '' and header ''", decrypt)
