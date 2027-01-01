-- SPDX-License-Identifier: AGPL-3.0-or-later
-- SPDX-FileCopyrightText: 2026 Dyne.org foundation

local gcm <const> = AES.new('AES-GCM')
local fresh_iv <const> = AES.gcm_iv
local output_names <const> = {'iv', 'ciphertext', 'tag'}

return function(key, plaintext, header)
    for _, name in ipairs(output_names) do
        if ACK[name] ~= nil or CODEC[name] ~= nil then
            error('Cannot overwrite existing object: ' .. name, 2)
        end
        empty(name)
    end

    local iv = fresh_iv()
    local ciphertext, tag = gcm:encrypt(key, plaintext, iv, header)
    ACK.iv, ACK.ciphertext, ACK.tag = iv, ciphertext, tag
    for _, name in ipairs(output_names) do
        new_codec(name)
    end
end
