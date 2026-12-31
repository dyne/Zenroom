local ctr = AES.new('AES-CTR')
local hex = O.from_hex

local function check_vector(label, key_hex, counter_hex, plaintext_hex, ciphertext_hex)
    local key, counter = hex(key_hex), hex(counter_hex)
    local plaintext, ciphertext = hex(plaintext_hex), hex(ciphertext_hex)
    local encrypted = ctr:encrypt(key, plaintext, counter)
    assert(type(encrypted) == 'zenroom.octet' and #encrypted == #plaintext, label .. ' encrypt length')
    assert(encrypted == ciphertext, label .. ' encrypt bytes')
    assert(plaintext:hex() == plaintext_hex, label .. ' changed plaintext')

    local decrypted = ctr:decrypt(key, ciphertext, counter)
    assert(type(decrypted) == 'zenroom.octet' and #decrypted == #ciphertext, label .. ' decrypt length')
    assert(decrypted == plaintext, label .. ' decrypt bytes')
    assert(ciphertext:hex() == ciphertext_hex, label .. ' changed ciphertext')
    assert(key:hex() == key_hex and counter:hex() == counter_hex, label .. ' changed key or counter')
end

-- NIST SP 800-38A, F.5.1–2 and F.5.5–6.
local key128 = '2b7e151628aed2a6abf7158809cf4f3c'
local key256 = '603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4'
local initial_counter = 'f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff'
local plaintext = '6bc1bee22e409f96e93d7e117393172a'
    .. 'ae2d8a571e03ac9c9eb76fac45af8e51'
    .. '30c81c46a35ce411e5fbc1191a0a52ef'
    .. 'f69f2445df4f9b17ad2b417be66c3710'
local ciphertext128 = '874d6191b620e3261bef6864990db6ce'
    .. '9806f66b7970fdff8617187bb9fffdff'
    .. '5ae4df3edbd5d35e5b4f09020db03eab'
    .. '1e031dda2fbe03d1792170a0f3009cee'
local ciphertext256 = '601ec313775789a5b7a7f504bbf3d228'
    .. 'f443e3ca4d62b59aca84e990cacaf5c5'
    .. '2b0930daa23de94ce87017ba2d84988d'
    .. 'dfc9c58db67aada613c2dd08457941a6'

check_vector('CTR-AES128 whole message', key128, initial_counter, plaintext, ciphertext128)
check_vector('CTR-AES256 whole message', key256, initial_counter, plaintext, ciphertext256)
check_vector('CTR-AES128 block 1', key128, initial_counter, plaintext:sub(1, 32), ciphertext128:sub(1, 32))
check_vector('CTR-AES128 block 2', key128, 'f0f1f2f3f4f5f6f7f8f9fafbfcfdff00',
    plaintext:sub(33, 64), ciphertext128:sub(33, 64))

-- The first 52 bytes of the NIST vector include three blocks and a partial block.
local plaintext52 = '6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51'
    .. '30c81c46a35ce411e5fbc1191a0a52eff69f2445'
local ciphertext52 = '874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff'
    .. '5ae4df3edbd5d35e5b4f09020db03eab1e031dda'
check_vector('CTR-AES128 52 bytes', key128, initial_counter, plaintext52, ciphertext52)

-- OpenSSL AES-128-CTR known answers with zero bytes and the final counter block.
local zero_block = ('00'):rep(16)
local final_counter = ('ff'):rep(16)
check_vector('CTR-AES128 17 bytes with zeros', zero_block, zero_block,
    '000102000405060008090a000c0d0e0000', '66e849d4eb8f2a3b8045f059c639252e58')
check_vector('CTR-AES128 final counter block', zero_block, final_counter,
    zero_block, '3f5b8cc9ea855a0afa7347d23e8d664e')

local key, counter, message = hex(key128), hex(initial_counter), hex(plaintext52)
assert(#message == 52)
local function rejects(method, expected, k, input, start)
    local ok, err, extra = pcall(method, ctr, k, input, start)
    assert(not ok and type(err) == 'string' and err:find(expected, 1, true) and extra == nil)
end

for _, direction in ipairs({ctr.encrypt, ctr.decrypt}) do
    local empty = O.empty()
    local empty_result = direction(ctr, key, empty, hex(final_counter))
    assert(type(empty_result) == 'zenroom.octet' and #empty_result == 0 and #empty == 0)

    rejects(direction, 'key must be 16 or 32 bytes', hex(key128 .. ('00'):rep(8)), message, counter)
    rejects(direction, 'counter must be 16 bytes', key, message, hex(initial_counter:sub(1, 30)))
    rejects(direction, 'counter must be 16 bytes', key, message, hex(initial_counter .. '00'))

    local last = hex(final_counter)
    rejects(direction, 'AES-CTR operation failed', key, message, last)
    assert(last:hex() == final_counter and key:hex() == key128 and message:hex() == plaintext52)
end

-- A descriptor stays reusable after both validation and backend rejection.
check_vector('CTR-AES128 repeated 52 bytes', key128, initial_counter, plaintext52, ciphertext52)
print('AES-CTR vectors passed')
