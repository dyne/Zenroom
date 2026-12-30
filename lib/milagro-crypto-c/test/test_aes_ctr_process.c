/*
    Licensed to the Apache Software Foundation (ASF) under one
    or more contributor license agreements.  See the NOTICE file
    distributed with this work for additional information
    regarding copyright ownership.  The ASF licenses this file
    to you under the Apache License, Version 2.0 (the
    "License"); you may not use this file except in compliance
    with the License.  You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

    Unless required by applicable law or agreed to in writing,
    software distributed under the License is distributed on an
    "AS IS" BASIS, WITHOUT WARRANTIES OR CONDITIONS OF ANY
    KIND, either express or implied.  See the License for the
    specific language governing permissions and limitations
    under the License.
*/

#include "amcl.h"
#include "utils.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* NIST SP 800-38A, F.5.1–2 and F.5.5–6 (CTR-AES128 and CTR-AES256). */
static const char counter_hex[] = "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff";
static const char plaintext_hex[] =
    "6bc1bee22e409f96e93d7e117393172a"
    "ae2d8a571e03ac9c9eb76fac45af8e51"
    "30c81c46a35ce411e5fbc1191a0a52ef"
    "f69f2445df4f9b17ad2b417be66c3710";

static const struct
{
    const char *key_hex;
    const char *ciphertext_hex;
} vectors[] = {
    {
        "2b7e151628aed2a6abf7158809cf4f3c",
        "874d6191b620e3261bef6864990db6ce"
        "9806f66b7970fdff8617187bb9fffdff"
        "5ae4df3edbd5d35e5b4f09020db03eab"
        "1e031dda2fbe03d1792170a0f3009cee"
    },
    {
        "603deb1015ca71be2b73aef0857d7781"
        "1f352c073b6108d72d9810a30914dff4",
        "601ec313775789a5b7a7f504bbf3d228"
        "f443e3ca4d62b59aca84e990cacaf5c5"
        "2b0930daa23de94ce87017ba2d84988d"
        "dfc9c58db67aada613c2dd08457941a6"
    }
};

static int same_octet(const octet *left, const octet *right)
{
    return left->len == right->len && left->max == right->max
           && left->val == right->val && left->ref == right->ref;
}

static int check_prefix(octet key, octet counter, int length,
                        const char *input_bytes, const char *expected, const char *direction)
{
    char source_buffer[64], guarded[66], sentinels[66];
    char *source = source_buffer + sizeof source_buffer - length;
    char key_before[32], counter_before[16];
    const octet saved_key = key, saved_counter = counter;
    octet input = {.len = length, .max = length, .val = source, .ref = 1};
    octet output = {.len = length != 0, .max = length, .val = guarded + 1, .ref = 1};
    const octet saved_input = input;
    const octet expected_output = {.len = length, .max = length, .val = guarded + 1, .ref = 1};

    memcpy(source, input_bytes, length);
    memcpy(key_before, key.val, key.max);
    memcpy(counter_before, counter.val, counter.max);
    memset(sentinels, 0x5a, sizeof sentinels);
    memcpy(guarded, sentinels, sizeof guarded);

    if (AMCL_(AES_CTR_PROCESS)(&key, &counter, &input, &output) != 1
        || !same_octet(&output, &expected_output)
        || memcmp(guarded + 1, expected, length) != 0
        || guarded[0] != sentinels[0]
        || memcmp(guarded + 1 + length, sentinels, sizeof guarded - 1 - length) != 0
        || !same_octet(&key, &saved_key) || !same_octet(&counter, &saved_counter)
        || !same_octet(&input, &saved_input)
        || memcmp(key.val, key_before, key.max) != 0
        || memcmp(counter.val, counter_before, counter.max) != 0
        || memcmp(source, input_bytes, length) != 0)
    {
        fprintf(stderr, "CTR-AES%d %s failed at %d bytes\n",
                saved_key.len * 8, direction, length);
        return 0;
    }
    return 1;
}

enum { KEY, COUNTER, INPUT, OUTPUT, ARGUMENTS };

static int check_rejected(const char *label, octet *args[ARGUMENTS],
                          const char *guarded, const char *original, size_t size)
{
    octet saved[ARGUMENTS];
    for (int i = 0; i < ARGUMENTS; i++)
        if (args[i] != NULL)
            saved[i] = *args[i];

    if (AMCL_(AES_CTR_PROCESS)(args[KEY], args[COUNTER], args[INPUT], args[OUTPUT]) != 0
        || memcmp(guarded, original, size) != 0)
    {
        fprintf(stderr, "CTR failed to reject %s without writing output\n", label);
        return 0;
    }

    for (int i = 0; i < ARGUMENTS; i++)
    {
        if (args[i] != NULL && !same_octet(args[i], &saved[i]))
        {
            fprintf(stderr, "CTR changed argument %d while rejecting %s\n", i, label);
            return 0;
        }
    }
    return 1;
}

static int check_boundaries(void)
{
    char key_bytes[32] = {0}, counter_bytes[17], message[64] = {0}, guarded[66];
    char original[sizeof guarded], last_blocks[32];
    octet key = {.len = 16, .max = sizeof key_bytes, .val = key_bytes};
    octet counter = {.len = 16, .max = 16, .val = counter_bytes};
    octet input = {.len = 33, .max = sizeof message, .val = message};
    octet output = {.len = 1, .max = sizeof message, .val = guarded + 1, .ref = 1};
    octet *args[] = {&key, &counter, &input, &output};
    const struct
    {
        const char *name;
        int argument;
        octet value;
    } invalid[] = {
        {"AES-192 key", KEY, {.len = 24, .max = sizeof key_bytes, .val = key_bytes}},
        {"short key", KEY, {.len = 15, .max = sizeof key_bytes, .val = key_bytes}},
        {"key length above capacity", KEY, {.len = 16, .max = 15, .val = key_bytes}},
        {"null key storage", KEY, {.len = 16, .max = 16}},
        {"short counter", COUNTER, {.len = 15, .max = 16, .val = counter_bytes}},
        {"long counter", COUNTER, {.len = 17, .max = sizeof counter_bytes, .val = counter_bytes}},
        {"null counter storage", COUNTER, {.len = 16, .max = 16}},
        {"negative input length", INPUT, {.len = -1, .max = sizeof message, .val = message}},
        {"input length above capacity", INPUT, {.len = 33, .max = 32, .val = message}},
        {"null input storage", INPUT, {.len = 1, .max = 1}},
        {"negative output length", OUTPUT, {.len = -1, .max = 64, .val = guarded + 1}},
        {"negative output capacity", OUTPUT, {.len = 0, .max = -1, .val = guarded + 1}},
        {"output length above capacity", OUTPUT, {.len = 33, .max = 32, .val = guarded + 1}},
        {"insufficient output capacity", OUTPUT, {.len = 2, .max = 32, .val = guarded + 1}},
        {"null output storage", OUTPUT, {.len = 0, .max = 64}}
    };

    amcl_hex2bin(vectors[0].key_hex, key_bytes, 32);
    amcl_hex2bin(counter_hex, counter_bytes, sizeof counter_hex - 1);
    counter_bytes[16] = 0;
    memset(guarded, 0x5a, sizeof guarded);
    memcpy(original, guarded, sizeof guarded);

    for (int i = 0; i < ARGUMENTS; i++)
    {
        octet *saved = args[i];
        args[i] = NULL;
        if (!check_rejected("null octet", args, guarded, original, sizeof guarded))
            return 0;
        args[i] = saved;
    }

    for (size_t i = 0; i < sizeof invalid / sizeof invalid[0]; i++)
    {
        int argument = invalid[i].argument;
        octet *saved = args[argument];
        octet bad = invalid[i].value;
        args[argument] = &bad;
        if (!check_rejected(invalid[i].name, args, guarded, original, sizeof guarded))
            return 0;
        args[argument] = saved;
    }

    /* OpenSSL AES-128-CTR known answer for 32 zero bytes at counter 2^128 - 2. */
    amcl_hex2bin("d1b714b6fbf5fff1289aee2a4c4eeda3"
                 "8af2860142f786f409307c1a3f7eaaac", last_blocks, 64);
    memset(counter_bytes, 0xff, sizeof counter_bytes);
    counter_bytes[15] = (char)0xfe;
    if (!check_prefix(key, counter, 32, message, last_blocks, "last two blocks")
        || !check_rejected("wrap after two blocks", args, guarded, original, sizeof guarded))
        return 0;

    counter_bytes[15] = (char)0xff;
    input.len = 17;
    if (!check_prefix(key, counter, 16, message, last_blocks + 16, "last block")
        || !check_prefix(key, counter, 1, message, last_blocks + 16, "last partial block")
        || !check_rejected("wrap after one block", args, guarded, original, sizeof guarded))
        return 0;

    const octet empty = {0};
    if (AMCL_(AES_CTR_PROCESS)(&key, &counter, &empty, &output) != 1
        || output.len != 0 || output.max != sizeof message || output.val != guarded + 1
        || output.ref != 1 || memcmp(guarded, original, sizeof guarded) != 0)
    {
        fprintf(stderr, "CTR failed to clear the output length for empty input\n");
        return 0;
    }

    octet empty_output = {0};
    if (AMCL_(AES_CTR_PROCESS)(&key, &counter, &empty, &empty_output) != 1
        || !same_octet(&empty_output, &empty))
    {
        fprintf(stderr, "CTR failed with zero-capacity octets\n");
        return 0;
    }
    return 1;
}

int main(void)
{
    static const int lengths[] = {0, 1, 15, 16, 17, 31, 32, 33, 52, 64};
    char counter_bytes[16];
    char plaintext[64];
    const octet counter = {
        .len = sizeof counter_bytes, .max = sizeof counter_bytes, .val = counter_bytes
    };

    amcl_hex2bin(counter_hex, counter_bytes, sizeof counter_hex - 1);
    amcl_hex2bin(plaintext_hex, plaintext, sizeof plaintext_hex - 1);

    for (size_t i = 0; i < sizeof vectors / sizeof vectors[0]; i++)
    {
        char key_bytes[32] = {0};
        char ciphertext[64];
        const int key_hex_len = strlen(vectors[i].key_hex);
        const octet key = {.len = key_hex_len / 2, .max = sizeof key_bytes, .val = key_bytes};

        amcl_hex2bin(vectors[i].key_hex, key_bytes, key_hex_len);
        amcl_hex2bin(vectors[i].ciphertext_hex, ciphertext, strlen(vectors[i].ciphertext_hex));

        for (size_t j = 0; j < sizeof lengths / sizeof lengths[0]; j++)
        {
            if (!check_prefix(key, counter, lengths[j], plaintext, ciphertext, "encrypt")
                || !check_prefix(key, counter, lengths[j], ciphertext, plaintext, "decrypt"))
                return EXIT_FAILURE;
        }
    }
    if (!check_boundaries())
        return EXIT_FAILURE;

    puts("40 NIST prefix/direction cases and 26 CTR boundary cases passed");
    return EXIT_SUCCESS;
}
