--[[
--This file is part of zenroom
--
--Copyright (C) 2022-2025 Dyne.org foundation
--designed, written and maintained by Denis Roio <jaromil@dyne.org>
--
--This program is free software: you can redistribute it and/or modify
--it under the terms of the GNU Affero General Public License as
--published by the Free Software Foundation, either version 3 of the
--License, or (at your option) any later version.
--
--This program is distributed in the hope that it will be useful,
--but WITHOUT ANY WARRANTY; without even the implied warranty of
--MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
--GNU Affero General Public License for more details.
--
--You should have received a copy of the GNU Affero General Public License 
--along with this program.  If not, see <https://www.gnu.org/licenses/>.
--
--Last modified by Matteo Cristino
--on Monday, 22th December 2025
--]]

FSP = require'crypto_fsp'
-- FSP.encode_message
-- FSP.decode_message
-- FSP.encode_response
-- FSP.decode_response

-- length of k and p must be at least 32 bytes
local function fsp_ciphertext_f(obj)
    local res = {}
    res.p = schema_get(obj, 'p')
	local pl = #res.p
    zencode_assert(pl == FSP.RSK_length,
				   "Fsp ciphertext component p must be "..FSP.RSK_length.." bytes long")
    res.k = schema_get(obj, 'k')
	local kl = #res.k
    zencode_assert(kl == FSP.RSK_length,
				   "Fsp ciphertext component k must be "..FSP.RSK_length.." bytes long")
    res.n = schema_get(obj, 'n')
    zencode_assert(#res.n < FSP.RSK_length,
				   "Fsp ciphertext component n must be smaller than 256 bytes")
    zencode_assert(pl == kl,
				   "Fsp ciphertext component p length must be equal to k")
    return res
end

local function fsp_256_bound(obj, name)
    local res = schema_get(obj, '.')
    zencode_assert(#res == 256, "FSP " .. name .. " must be at least 256 bytes long")
    return res
end

ZEN:add_schema(
    {
        fsp_ciphertext = fsp_ciphertext_f,
        fsp_response = function(obj) return fsp_256_bound(obj, "response") end,
        fsp_session = function(obj) return fsp_256_bound(obj, "session") end
    }
)

-- generate the private key
When("create fsp key",function()
         createkey'fsp'
end)

local function _fsp_key_from_secret(sec)
    createkey('fsp', sec)
end

When("create fsp key with secret key ''",
	 _fsp_key_from_secret
)
When("create fsp key with secret ''",
     _fsp_key_from_secret
)


-- create fsp cleartext of ''
-- ACK.fsp_cleartext
-- create fsp response of '' to ''
-- create fsp clear response of ''

-- create AES GCM ciphertext of ''
-- ACK.AES GCM_ciphertext
-- create AES GCM cleartext of ''
-- ACK.AES GCM_cleartext

-- Guarded message and response operations retain the recovered session in
-- its owning keyring arena. The compatibility Lua module still accepts
-- ordinary keys and returns an ordinary session for those callers.
local function fsp_tag()
    return FSP:probhash()
end

When("create fsp ciphertext of ''",function(msg)
    local SS = havekey'fsp'
    local message = have(msg)
    local session = ZEN.keyring_fsp_session(WHO and uscore(WHO))
    local nonce = mayhave'fsp nonce' or FSP:makenonce()
    local payload, transfer = AES.fsp(SS, 'encode message', nonce, fsp_tag(), message,
                                      nil, nil, nil, not session)
    ACK.fsp_ciphertext = { n = nonce, k = transfer, p = payload }
    new_codec'fsp ciphertext'
end)

When("create fsp cleartext of ''",function(ctxt)
    local SS = havekey'fsp'
    local ciphertext = have(ctxt)
    local nonce = mayhave'fsp nonce' or ciphertext.n
    ACK.fsp_cleartext = AES.fsp(SS, 'decode message', nonce, fsp_tag(), ciphertext.p, ciphertext.k)
    new_codec'fsp cleartext'
    new_cache('fsp nonce', nonce)
end)

When("create fsp response with ''",function(msg)
    local SS = havekey'fsp'
    local response = have(msg)
    local session = ZEN.keyring_fsp_session(WHO and uscore(WHO))
    local nonce = mayhave'fsp nonce' or CACHE.fsp_nonce or error("FSP nonce not found")
    ACK.fsp_response = AES.fsp(SS, 'encode response', nonce, fsp_tag(), response, nil, nil, session)
    new_codec'fsp response'
end)

When("create fsp response of '' with ''",function(ctxt, msg)
    local SS = havekey'fsp'
    local ciphertext = have(ctxt)
    local response = have(msg)
    local nonce = ciphertext.n or mayhave'fsp nonce' or CACHE.fsp_nonce or FSP:makenonce()
    ACK.fsp_response = AES.fsp(SS, 'encode response', nonce, fsp_tag(), response,
                               ciphertext.k, ciphertext.p)
    new_codec'fsp response'
end)

When("create fsp cleartext of response ''",function(ctxt)
    local SS = havekey'fsp'
    local ciphertext = have(ctxt)
    local session = ZEN.keyring_fsp_session(WHO and uscore(WHO))
    local nonce = mayhave'fsp nonce' or CACHE.fsp_nonce or error("FSP nonce not found")
    ACK.fsp_cleartext = AES.fsp(SS, 'decode response', nonce, fsp_tag(), ciphertext, nil, nil, session)
    new_codec'fsp cleartext'
end)

When("create fsp cleartext of response '' to ''",function(cres, cmsg)
    local SS = havekey'fsp'
    local response = have(cres)
    local message = have(cmsg)
    local nonce = message.n or mayhave'fsp nonce' or CACHE.fsp_nonce or FSP:makenonce()
    ACK.fsp_cleartext = AES.fsp(SS, 'decode response', nonce, fsp_tag(), response,
                                message.k, message.p)
    new_codec'fsp cleartext'
end)
