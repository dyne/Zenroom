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
--]]


-- DESCRIPTION: Special keys schema has optional members common to
-- multiple scenarios, it provides a common interface to create keys,
-- verifiers and check their existance. It does not use the keys, that's
-- up to the specific scenarios. One single scenario may require and use
-- the same key types (one or more) as others do, for instance reflow
-- uses bls and credential, petition uses credential and ecdh.

-- The native input plan handles this schema before ordinary decoding.
-- Its descriptor remains available for discovery and schema selection.
local function private_schema()
    error('The keyring schema requires guarded input or explicit output', 2)
end

ZEN:add_schema({ keyring = { import = private_schema, export = private_schema } })

When("create keyring", function()
    ZEN.keyring_init(nil, WHO and uscore(WHO), true)
end)

-- UTILS global functions

-- check various locations to find the public key
-- algo can be one of dilithium, keyber, eddsa
--  Given I have a 's' from 't'            --> ACK.s[t]
function load_pubkey_compat(_key, algo)
    local pubkey = ACK[_key]
    if pubkey then return pubkey end
    pubkey = ACK[algo..'_public_key']
    if luatype(pubkey) == 'table' then
        pubkey = pubkey[_key]
    end
    if not pubkey then
        error('Public key not found for: ' .. _key, 2)
    end
    return pubkey
end

function havekey(ktype)
    return ZEN.keyring_lookup(uscore(ktype), WHO and uscore(WHO))
end

function mayhavekey(ktype)
    return ZEN.keyring_lookup(uscore(ktype), WHO and uscore(WHO), true)
end

function initkeyring(ktype)
    ZEN.keyring_init(ktype and uscore(ktype), WHO and uscore(WHO))
end

function sourcekey(ktype, source)
    local name, index = ZEN:keyring_cursor(uscore(source))
    return ZEN.keyring_source_ref(uscore(ktype), WHO and uscore(WHO), name, index)
end

function createkey(ktype, source)
    if source then
        local name, index = ZEN:keyring_cursor(uscore(source))
        return ZEN.keyring_create(uscore(ktype), WHO and uscore(WHO), name, index)
    end
    return ZEN.keyring_create(uscore(ktype), WHO and uscore(WHO))
end
