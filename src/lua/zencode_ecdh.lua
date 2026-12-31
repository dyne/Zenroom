--[[
--This file is part of zenroom
--
--Copyright (C) 2018-2026 Dyne.org foundation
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
--Last modified by Denis Roio
--on Saturday, 9th April 2022
--]]

ECDH = require_once'zenroom_ecdh'
local gcm <const> = AES.new('AES-GCM')

-- defined outside because reused across different schemas
local function public_key_f(o)
	local res = CONF.input.encoding.fun(o)
	zencode_assert(
		ECDH.pubcheck(res),
		'Public key is not a valid point on curve'
	)
	return res
end

local function signature_f(o)
   return {
      r = schema_get(o, 'r'),
      s = schema_get(o, 's')
   }
end

ZEN:add_schema(
	{
		-- keypair (ECDH)
		public_key = {
		   import = public_key_f
		},
		ecdh_public_key = {
		   import = public_key_f
		},
		secret_message = {
		   import = function(obj)
			  return {
				 checksum = schema_get(obj, 'checksum'),
				 header = schema_get(obj, 'header'),
				 iv = schema_get(obj, 'iv'),
				 text = schema_get(obj, 'text')
			  }
		   end
		},
		signature = {
		   import = signature_f
		},
		ecdh_signature = {
		   import = signature_f
		}
	}
)

When("create ecdh key",function()
		createkey'ecdh'
end)
When("create ecdh public key",function()
		empty'ecdh public key'
		local sk = havekey'ecdh'
		ACK.ecdh_public_key = ECDH.pubgen(sk)
		new_codec('ecdh public key')
	end
)

local function _ecdh_key_from_secret(sec)
	createkey('ecdh', sec)
end

When("create ecdh key with secret key ''",
     _ecdh_key_from_secret
)
When("create ecdh key with secret ''",
    _ecdh_key_from_secret
)

local function encrypt_secret_message(key, text, peer)
	local header = ACK.header or OCTET.from_string('DefaultHeader')
	local iv = O.random(32)
	local ciphertext, tag
	if peer then
		ciphertext, tag = ECDH.seal(key, peer, text, iv, header)
	else
		ciphertext, tag = gcm:encrypt(key, text, iv, header)
	end
	ACK.secret_message = {header = header, iv = iv, text = ciphertext, checksum = tag}
	new_codec('secret message')
end

local function decrypt_secret_message(key, message, peer)
	empty'text'
	empty'checksum'
	zencode_assert(message.checksum, 'Missing checksum in secret message')
	local plaintext
	if peer then
		plaintext = ECDH.open(key, peer, message.text, message.iv, message.checksum, message.header)
	else
		plaintext = gcm:decrypt(key, message.text, message.iv, message.checksum, message.header)
	end
	ACK.text = plaintext
	ACK.checksum = message.checksum
	new_codec'text'
	new_codec'checksum'
end

-- encrypt with a header and secret
When("encrypt secret message '' with ''",function(msg, sec)
		local text = have(msg)
		local sk = have(sec)
		empty'secret message'
		-- KDF2 sha256 on all secrets
		encrypt_secret_message(KDF(sk), text)
end)

-- decrypt with a secret
When("decrypt text of '' with ''",function(msg, sec)
		local sk = have(sec)
		local message = have(msg)
		decrypt_secret_message(KDF(sk), message)
end)

-- check various locations to find the public key
local function _pubkey_compat(_key)
	local pubkey = ACK[_key]
	if not pubkey then
		local pubkey_arr
		pubkey_arr = ACK.public_key or ACK.public_key_session or ACK.ecdh_public_key
		if luatype(pubkey_arr) == 'table' then
		   pubkey = pubkey_arr[_key]
		else
		   pubkey = pubkey_arr
		end
		zencode_assert(pubkey, 'Public key not found for: ' .. _key)
	end
	return pubkey
end

-- encrypt to a single public key
When("encrypt secret message of '' for ''",function(msg, _key)
		local sk = havekey'ecdh'
		local text = have(msg)
		local pk = _pubkey_compat(_key)
		empty'secret message'
		encrypt_secret_message(sk, text, pk)
end)

When("decrypt text of '' from ''",function(secret, _key)
		local sk = havekey'ecdh'
		local messages = have(secret)
		local pk = _pubkey_compat(_key)
		local message = messages[_key] or messages
		decrypt_secret_message(sk, message, pk)
end)

-- sign a message and verify
local function _signing(msg, var)
   local sk = havekey'ecdh'
   empty(var)
   local obj = have(msg)
   ACK[var] = ECDH.sign(sk, zencode_serialize(obj))
   new_codec(var)
end

local function _verifying(msg, sig, by)
   local pk = _pubkey_compat(by)
   local obj = have(msg)
   local s = have(sig)
   zencode_assert(
      ECDH.verify(pk, zencode_serialize(obj), s),
      'The ecdh signature by ' .. by .. ' is not authentic'
   )
end

When("create signature of ''",function(msg)
   _signing(msg, 'signature')
end)

When("create ecdh signature of ''",function(msg)
   _signing(msg, 'ecdh_signature')
end)

-- The deterministic ecdsa/ecdh uses the default SHA512 to sign and verify.
local function _signing_det(msg, var)
    local sk = havekey'ecdh'
    empty(var)
    local obj = have(msg)
    -- 64 here means to use SHA512.
    ACK[var] = ECDH.sign_deterministic(sk, zencode_serialize(obj), 64)
    new_codec(var)
end

When("create ecdh deterministic signature of ''",function(msg)
    _signing_det(msg, "ecdh_deterministic_signature")
end)

-- The deterministic ecdsa/ecdh above uses the default SHA512 to sign and verify.
-- If one wnats to use another hash, the ECDH.verify_deterministic should be
-- called with the correct integer input.
IfWhen("verify '' has a ecdh deterministic signature in '' by ''",_verifying)

When("create ecdsa deterministic signature of ''",function(msg)
    _signing_det(msg, "ecdsa_deterministic_signature")
end)

IfWhen("verify '' has a ecdsa deterministic signature in '' by ''",_verifying)

IfWhen("verify '' has a signature in '' by ''",_verifying)

IfWhen("verify '' has a ecdh signature in '' by ''",_verifying)
