--[[
--This file is part of zenroom
--
--Copyright (C) 2021-2026 Dyne.org foundation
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
--on Thursday, 26th September 2024
--]]

local W3C = require_once "crypto_w3c"

--for reference on JSON Web Key see RFC7517
-- TODO: implement jwk for other private/public keys
local function import_jwk(obj)
    zencode_assert(obj.kty, "The input is not a valid JSON Web Key, missing kty")
    -- zencode_assert(obj.kty == "EC", "kty must be EC, given is "..obj.kty)
    -- zencode_assert(obj.crv, "The input is not a valid JSON Web Key, missing crv")
    -- zencode_assert(obj.crv == "P-256", "crv must be P-256, given is "..obj.crv)
    
    if obj.kty == 'RSA' then
        zencode_assert(obj.n, "RSA JWK missing modulus n")
        zencode_assert(obj.e, "RSA JWK missing exponent e")
        local res = {
            kty = O.from_string(obj.kty),
            n = O.from_url64(obj.n),
            e = O.from_url64(obj.e)
        }
        if obj.d then
            res.d = O.from_url64(obj.d)
        end
        if obj.alg then
            res.alg = O.from_string(obj.alg)
        end
        if obj.use then
            zencode_assert(obj.use == "sig", "use must be sig, given is "..obj.use)
            res.use = O.from_string(obj.use)
        end
        if obj.kid then
            res.kid = O.from_url64(obj.kid)
        end
        return res
    end
    
    zencode_assert(obj.x, "The input is not a valid JSON Web Key, missing x")
    zencode_assert(#O.from_url64(obj.x) == 32, "Wrong length in field 'x', expected 32 given is ".. #O.from_url64(obj.x))
    zencode_assert(obj.y, "The input is not a valid JSON Web Key, missing y")
    zencode_assert(#O.from_url64(obj.y) == 32, "Wrong length in field 'y', expected 32 given is ".. #O.from_url64(obj.y))

    local res = {
        kty = O.from_string(obj.kty),
        crv = O.from_string(obj.crv),
        x = O.from_url64(obj.x),
        y = O.from_url64(obj.y)
    }
    if obj.alg then
        -- zencode_assert(obj.alg == "ES256", "alg must be ES256, given is "..obj.alg)
        res.alg = O.from_string(obj.alg)
    end
    if obj.use then
        zencode_assert(obj.use == "sig", "use must be sig, given is "..obj.use)
        res.use = O.from_string(obj.use)
    end
    if obj.kid then
        res.kid = O.from_url64(obj.kid)
    end
    return res
end

local function export_jwk(obj)
    local key = { }
    if obj.d   then key.d =   O.to_string(obj.d) end
    if obj.kty then key.kty = O.to_string(obj.kty) end
    if obj.crv then key.crv = O.to_string(obj.crv) end
    if obj.x   then key.x =   O.to_string(obj.x) end
    if obj.y   then key.y =   O.to_string(obj.y) end
    if obj.use then key.use = O.to_string(obj.use) end
    if obj.alg then key.alg = O.to_string(obj.alg) end
    if obj.kid then key.kid = O.to_string(obj.kid) end
    -- RSA specific fields
    if obj.n   then key.n =   O.to_string(obj.n) end
    if obj.e   then key.e =   O.to_string(obj.e) end
    if obj.p   then key.p =   O.to_string(obj.p) end
    if obj.q   then key.q =   O.to_string(obj.q) end
    if obj.dp  then key.dp =  O.to_string(obj.dp) end
    if obj.dq  then key.dq =  O.to_string(obj.dq) end
    if obj.qi  then key.qi =  O.to_string(obj.qi) end
    return key
end

ZEN:add_schema(
    {
        jwk = {
            import = import_jwk,
            export = export_jwk
        }
    }
)

local function _create_jwk(alg, sk_flag, pk, statement)
    empty 'jwk'
    local public_jwk = W3C.create_string_jwk(alg, false, pk)
    local object = deepmap(O.from_string, public_jwk)
    if sk_flag then
        assert(statement, 'Guarded private JWK requires an executed private JWK statement')
        ZEN.keyring_record_private_jwk(statement, object, public_jwk, WHO and uscore(WHO))
    end
    ACK.jwk = object
    new_codec('jwk')
end

When("create jwk of p256 public key", function() _create_jwk('ES256') end)
When("create jwk of es256 public key", function() _create_jwk('ES256') end)
When("create jwk of secp256r1 public key", function() _create_jwk('ES256') end)
When("create jwk of p256 public key with private key", function(statement) _create_jwk('ES256', true, nil, statement) end)
When("create jwk of es256 public key with private key", function(statement) _create_jwk('ES256', true, nil, statement) end)
When("create jwk of secp256r1 public key with private key", function(statement) _create_jwk('ES256', true, nil, statement) end)
When("create jwk of p256 public key ''", function(pk) _create_jwk('ES256', false, pk) end)
When("create jwk of es256 public key ''", function(pk) _create_jwk('ES256', false, pk) end)
When("create jwk of secp256r1 public key ''", function(pk) _create_jwk('ES256', false, pk) end)

When("create jwk of ecdh public key", function() _create_jwk('ES256K') end)
When("create jwk of es256k public key", function() _create_jwk('ES256K') end)
When("create jwk of secp256k1 public key", function() _create_jwk('ES256K') end)
When("create jwk of ecdh public key with private key", function(statement) _create_jwk('ES256K', true, nil, statement) end)
When("create jwk of es256k public key with private key", function(statement) _create_jwk('ES256K', true, nil, statement) end)
When("create jwk of secp256k1 public key with private key", function(statement) _create_jwk('ES256K', true, nil, statement) end)
When("create jwk of ecdh public key ''", function(pk) _create_jwk('ES256K', false, pk) end)
When("create jwk of es256k public key ''", function(pk) _create_jwk('ES256K', false, pk) end)
When("create jwk of secp256k1 public key ''", function(pk) _create_jwk('ES256K', false, pk) end)

When("create jwk of rsa public key", function() _create_jwk('RS256') end)
When("create jwk of rsa public key with private key", function(statement) _create_jwk('RS256', true, nil, statement) end)
When("create jwk of rsa public key ''", function(pk) _create_jwk('RS256', false, pk) end)
When("create jwk of rs256 public key", function() _create_jwk('RS256') end)
When("create jwk of rs256 public key with private key", function(statement) _create_jwk('RS256', true, nil, statement) end)
When("create jwk of rs256 public key ''", function(pk) _create_jwk('RS256', false, pk) end)
