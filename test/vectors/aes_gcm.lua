local gcm = AES.new('AES-GCM')

local function octets(value)
    if value == '' then return O.empty() end
    return O.from_hex(value)
end

local function unchanged(value, expected)
    assert(#value == #expected / 2)
    if #value ~= 0 then assert(value:hex() == expected:lower()) end
end

local function check_vector(t)
    local key, plaintext, iv = octets(t.key), octets(t.msg), octets(t.iv)
    local expected_ciphertext, expected_tag = octets(t.ciphermsg), octets(t.tag)
    local header = t.header ~= nil and octets(t.header) or nil
    local encrypted, decrypted
    if header then
        encrypted = table.pack(gcm:encrypt(key, plaintext, iv, header))
        decrypted = table.pack(gcm:decrypt(key, expected_ciphertext, iv, expected_tag, header))
        unchanged(header, t.header)
    else
        encrypted = table.pack(gcm:encrypt(key, plaintext, iv))
        decrypted = table.pack(gcm:decrypt(key, expected_ciphertext, iv, expected_tag))
    end
    assert(encrypted.n == 2, t.name .. ' encryption result count')
    assert(type(encrypted[1]) == 'zenroom.octet' and #encrypted[1] == #plaintext, t.name)
    assert(type(encrypted[2]) == 'zenroom.octet' and #encrypted[2] == 16, t.name)
    assert(encrypted[1] == expected_ciphertext and encrypted[2] == expected_tag, t.name)
    assert(decrypted.n == 1, t.name .. ' decryption result count')
    assert(type(decrypted[1]) == 'zenroom.octet' and #decrypted[1] == #expected_ciphertext, t.name)
    assert(decrypted[1] == plaintext, t.name)
    unchanged(key, t.key)
    unchanged(iv, t.iv)
    unchanged(plaintext, t.msg)
    unchanged(expected_ciphertext, t.ciphermsg)
    unchanged(expected_tag, t.tag)
end

-- MACsec GCM-AES Test Vectors - IEEE P802.1
-- http://www.ieee802.org/1/files/public/docs2011/bn-randall-test-vectors-0511-v1.pdf

check_vector{
    name = '60-Byte Packet Encryption Using GCM-AES-128',
    key = 'AD7A2BD03EAC835A6F620FDCB506B345',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A0002',
    header = 'D609B1F056637A0D46DF998D88E52E00B2C2846512153524C0895E81',
    iv = '12153524C0895E81B2C28465',
    tag = '4F8D55E7D3F06FD5A13C0C29B9D5B880',
    ciphermsg = '701AFA1CC039C0D765128A665DAB69243899BF7318CCDC81C9931DA17FBE8EDD7D17CB8B4C26FC81E3284F2B7FBA713D'
}
check_vector{
    name = '60-byte Packet Encryption Using GCM-AES-256',
    key = 'E3C08A8F06C6E3AD95A70557B23F75483CE33021A9C72B7025666204C69C0B72',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A0002',
    header = 'D609B1F056637A0D46DF998D88E52E00B2C2846512153524C0895E81',
    iv = '12153524C0895E81B2C28465',
    tag = '5CA597CDBB3EDB8D1A1151EA0AF7B436',
    ciphermsg = 'E2006EB42F5277022D9B19925BC419D7A592666C925FE2EF718EB4E308EFEAA7C5273B394118860A5BE2A97F56AB7836'
}
check_vector{
    name = '54-byte Packet Encryption Using GCM-AES-128',
    key = '071B113B0CA743FECCCF3D051F737382',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F30313233340004',
    header = 'E20106D7CD0DF0761E8DCD3D88E54C2A76D457ED',
    iv = 'F0761E8DCD3D000176D457ED',
    tag = 'D6A5284F4A6D3FE22A5D6C2B960494C3',
    ciphermsg = '13B4C72B389DC5018E72A171DD85A5D3752274D3A019FBCAED09A425CD9B2E1C9B72EEE7C9DE7D52B3F3'
}
check_vector{
    name = '54-byte Packet Encryption Using GCM-AES-256',
    key = '691D3EE909D7F54167FD1CA0B5D769081F2BDE1AEE655FDBAB80BD5295AE6BE7',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F30313233340004',
    header = 'E20106D7CD0DF0761E8DCD3D88E54C2A76D457ED',
    iv = 'F0761E8DCD3D000176D457ED',
    tag = '12AF39C2D1FDC2051F8B7B3C9D397EF2',
    ciphermsg = 'C1623F55730C93533097ADDAD25664966125352B43ADACBD61C5EF3AC90B5BEE929CE4630EA79F6CE519'
}
check_vector{
    name = '61-byte Packet Encryption Using GCM-AES-128',
    key = '013FE00B5F11BE7F866D0CBBC55A7A90',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A3B0006',
    header = '84C5D513D2AAF6E5BBD2727788E52F008932D6127CFDE9F9E33724C6',
    iv = '7CFDE9F9E33724C68932D612',
    tag = 'BFD310A4837C816CCFA5AC23AB003988',
    ciphermsg = '3A4DE6FA32191014DBB303D92EE3A9E8A1B599C14D22FB080096E13811816A3C9C9BCF7C1B9B96DA809204E29D0E2A7642'
}
check_vector{
    name = '61-byte Packet Encryption Using GCM-AES-256',
    key = '83C093B58DE7FFE1C0DA926AC43FB3609AC1C80FEE1B624497EF942E2F79A823',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A3B0006',
    header = '84C5D513D2AAF6E5BBD2727788E52F008932D6127CFDE9F9E33724C6',
    iv = '7CFDE9F9E33724C68932D612',
    tag = 'A10F4E05139C23DF00B3AADC71F0596A',
    ciphermsg = '110222FF8050CBECE66A813AD09A73ED7A9A089C106B959389168ED6E8698EA902EB1277DBEC2E68E473155A15A7DAEED4'
}
check_vector{
    name = '75-byte Packet Encryption Using GCM-AES-128',
    key = '88EE087FD95DA9FBF6725AA9D757B0CD',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A3B3C3D3E3F404142434445464748490008',
    header = '68F2E77696CE7AE8E2CA4EC588E54D002E58495C',
    iv = '7AE8E2CA4EC500012E58495C',
    tag = '88F8757ADB8AA788D8F65AD668BE70E7',
    ciphermsg = 'C31F53D99E5687F7365119B832D2AAE70741D593F1F9E2AB3455779B078EB8FEACDFEC1F8E3E5277F8180B43361F6512ADB16D2E38548A2C719DBA7228D840'
}
check_vector{
    name = '75-byte Packet Encryption Using GCM-AES-256',
    key = '4C973DBC7364621674F8B5B89E5C15511FCED9216490FB1C1A2CAA0FFE0407E5',
    msg = '08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A3B3C3D3E3F404142434445464748490008',
    header = '68F2E77696CE7AE8E2CA4EC588E54D002E58495C',
    iv = '7AE8E2CA4EC500012E58495C',
    tag = '2611CD7DAA01D61C5C886DC1A8170107',
    ciphermsg = 'BA8AE31BC506486D6873E4FCE460E7DC57591FF00611F31C3834FE1C04AD80B66803AFCF5B27E6333FA67C99DA47C2F0CED68D531BD741A943CFF7A6713BD0'
}

-- Additional fixed vectors cross-checked with Node's OpenSSL AES-GCM backend.
check_vector{
    name = 'AES-128 omitted AAD',
    key = ('00'):rep(16),
    msg = ('00'):rep(16),
    iv = ('00'):rep(12),
    ciphermsg = '0388dace60b6a392f328c2b971b2fe78',
    tag = 'ab6e47d42cec13bdf53a67b21257bddf'
}
local empty = {
    name = 'AES-128 empty plaintext',
    key = ('00'):rep(16),
    msg = '',
    iv = ('00'):rep(12),
    ciphermsg = '',
    tag = '58e2fccefa7e3061367f1d57a4e7455a'
}
check_vector(empty)
empty.header = ''
check_vector(empty)

local binary = {
    name = 'AES-192 binary AAD and 32-byte IV',
    key = '000102030405060708090a0b0c0d0e0f1011121314151617',
    msg = '000102707269766174652d6165732d67636d2d6669787475726500ff',
    header = '00ff0001020a0003fe00',
    iv = '00112233445566778899aabbccddeeffffeeddccbbaa99887766554433221100',
    ciphermsg = '140e552e0aa8af790eafbb3494f2aa0d7968879641162e383cc71807',
    tag = '4d2a184302473e593fc6133514907cec'
}
check_vector(binary)
check_vector{
    name = 'AES-192 empty plaintext with binary AAD',
    key = binary.key,
    msg = '',
    header = binary.header,
    iv = '100102030405060708090a0b',
    ciphermsg = '',
    tag = '9fe5e5999d8e4bd043c39cbe02de12f6'
}

local key, ciphertext, iv, tag, header = octets(binary.key), octets(binary.ciphermsg),
    octets(binary.iv), octets(binary.tag), octets(binary.header)

local function flipped(value, byte)
    local hex = value:hex()
    local start = byte * 2 - 1
    local changed = (tonumber(hex:sub(start, start + 1), 16) ~ 1)
    return octets(hex:sub(1, start - 1) .. ('%02x'):format(changed) .. hex:sub(start + 2))
end

local function rejects(reason, method, ...)
    local result = table.pack(pcall(method, gcm, ...))
    assert(result.n == 2 and result[1] == false and type(result[2]) == 'string')
    assert(result[2]:sub(-#reason) == reason, result[2])
    assert(not result[2]:find('private-aes-gcm-fixture', 1, true))
end

local auth_error = 'AES-GCM authentication failed'
for _, invalid in ipairs({
    {flipped(key, 1), ciphertext, iv, tag, header},
    {key, flipped(ciphertext, 1), iv, tag, header},
    {key, ciphertext, flipped(iv, 1), tag, header},
    {key, ciphertext, iv, flipped(tag, 1), header},
    {key, ciphertext, iv, flipped(tag, 16), header},
    {key, ciphertext, iv, tag, flipped(header, 1)}
}) do
    rejects(auth_error, gcm.decrypt, table.unpack(invalid))
    assert(gcm:decrypt(key, ciphertext, iv, tag, header) == octets(binary.msg))
end
rejects(auth_error, gcm.decrypt, key, ciphertext, iv, tag)
rejects(auth_error, gcm.decrypt, octets(empty.key), O.empty(), octets(empty.iv), flipped(octets(empty.tag), 16))
rejects('AES-GCM tag must be 16 bytes', gcm.decrypt, key, ciphertext, iv, tag:sub(1, 15), header)
rejects('AES-GCM tag must be 16 bytes', gcm.decrypt, key, ciphertext, iv, tag .. octets('00'), header)
rejects('AES-GCM key must be 16, 24 or 32 bytes', gcm.encrypt, key:sub(1, 17), octets(binary.msg), iv)
rejects('AES-GCM IV must be at least 12 bytes', gcm.decrypt, key, ciphertext, iv:sub(1, 11), tag, header)
rejects('AES-GCM decrypt expects a key, ciphertext, IV, tag and optional header', gcm.decrypt, key, ciphertext, iv)
rejects('AES header must be an octet', gcm.decrypt, key, ciphertext, iv, tag, 'header')
unchanged(key, binary.key)
unchanged(ciphertext, binary.ciphermsg)
unchanged(iv, binary.iv)
unchanged(tag, binary.tag)
unchanged(header, binary.header)

-- Interleave both modes and recheck GCM after failures.
local ctr = AES.new('AES-CTR')
local ctr_key = octets('2b7e151628aed2a6abf7158809cf4f3c')
local ctr_counter = octets('f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff')
local ctr_plaintext = octets('6bc1bee22e409f96e93d7e117393172a')
local ctr_ciphertext = octets('874d6191b620e3261bef6864990db6ce')
assert(ctr:encrypt(ctr_key, ctr_plaintext, ctr_counter) == ctr_ciphertext)
check_vector(binary)
assert(ctr:decrypt(ctr_key, ctr_ciphertext, ctr_counter) == ctr_plaintext)
collectgarbage('collect')
print('AES-GCM vectors passed')
