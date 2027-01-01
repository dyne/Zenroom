/* SPDX-License-Identifier: AGPL-3.0-or-later */

#include <stdio.h>
#include <string.h>

#include <zenroom.h>

static int draws;
static int fail_entropy;
static int unexpected_draw;

/* Interpose only in this test executable. The configured VM seed bypasses
 * the startup entropy request, so every observed draw must be for GCM. */
int zen_entropy_fill(void *buffer, size_t length) {
	static const unsigned char iv[] = {
		0x12, 0x15, 0x35, 0x24, 0xc0, 0x89, 0x5e, 0x81, 0xb2, 0xc2, 0x84, 0x65
	};
	if(!buffer || length != sizeof(iv)) {
		unexpected_draw++;
		return -1;
	}
	draws++;
	if(fail_entropy) {
		((unsigned char *)buffer)[0] = 0xff;
		return -1;
	}
	memcpy(buffer, iv, sizeof(iv));
	return 0;
}

#define LUA_SETUP \
	"ZEN:begin()\n" \
	"local encrypt = require('aes_auto_iv')\n" \
	"local key = O.from_hex('AD7A2BD03EAC835A6F620FDCB506B345')\n" \
	"local msg = O.from_hex('08000F101112131415161718191A1B1C1D1E1F202122232425262728292A2B2C2D2E2F303132333435363738393A0002')\n" \
	"local header = O.from_hex('D609B1F056637A0D46DF998D88E52E00B2C2846512153524C0895E81')\n"

static const char seeded[] = LUA_SETUP
	"assert(not pcall(AES.gcm_iv, 12))\n"
	"for _, name in ipairs({'iv', 'ciphertext', 'tag'}) do\n"
	"  ACK[name] = false\n"
	"  local ok, err = pcall(encrypt, key, msg, header)\n"
	"  assert(not ok and err:find('Cannot overwrite existing object: '..name, 1, true))\n"
	"  assert(ACK[name] == false and next(CODEC) == nil)\n"
	"  ACK[name] = nil\n"
	"  CODEC[name] = {}\n"
	"  assert(not pcall(encrypt, key, msg, header))\n"
	"  assert(next(ACK) == nil and CODEC[name] ~= nil)\n"
	"  CODEC[name] = nil\n"
	"end\n"
	"local seed = O.from_hex('01020304')\n"
	"random_seed(seed)\n"
	"local expected_stream = O.random(16)\n"
	"random_seed(seed)\n"
	"encrypt(key, msg, header)\n"
	"assert(O.random(16) == expected_stream)\n"
	"assert(type(ACK.iv) == 'zenroom.octet' and #ACK.iv == 12)\n"
	"assert(ACK.iv == O.from_hex('12153524C0895E81B2C28465'))\n"
	/* IEEE 802.1 60-byte Packet Encryption Using GCM-AES-128. */
	"assert(ACK.ciphertext == O.from_hex('701AFA1CC039C0D765128A665DAB69243899BF7318CCDC81C9931DA17FBE8EDD7D17CB8B4C26FC81E3284F2B7FBA713D'))\n"
	"assert(ACK.tag == O.from_hex('4F8D55E7D3F06FD5A13C0C29B9D5B880'))\n"
	"assert(CODEC.iv.name == 'iv' and CODEC.ciphertext.name == 'ciphertext' and CODEC.tag.name == 'tag')\n";

static const char failed[] = LUA_SETUP
	"local ok, err = pcall(encrypt, key, msg, header)\n"
	"assert(not ok and err:find('AES-GCM automatic IV requires host entropy', 1, true))\n"
	"assert(next(ACK) == nil and next(CODEC) == nil)\n";

static const char seed_config[] = "rngseed=hex:"
	"000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f"
	"202122232425262728292a2b2c2d2e2f303132333435363738393a3b3c3d3e3f";

static int check(const char *script, const char *description) {
	char out[1024], err[4096];
	draws = unexpected_draw = 0;
	int status = zenroom_exec_tobuf(script, seed_config, NULL, NULL, NULL, NULL,
				       out, sizeof(out), err, sizeof(err));
	if(status || draws != 1 || unexpected_draw || out[0] != '\0') {
		fprintf(stderr, "%s: status=%d draws=%d unexpected=%d\n%s\n",
			description, status, draws, unexpected_draw, err);
		return 1;
	}
	puts(description);
	return 0;
}

static int check_failed_statement(void) {
	const char *script =
		"Scenario 'aes'\n"
		"Given I have a 'string' named 'key'\n"
		"Given I have a 'string' named 'message'\n"
		"When I encrypt 'message' with AES GCM using key 'key' and automatic IV\n"
		"Then print the 'iv' as 'hex'\n"
		"Then print the 'ciphertext' as 'hex'\n"
		"Then print the 'tag' as 'hex'\n";
	const char *inputs = "{\"key\":\"seeded-test-key!\",\"message\":\"private-test-text\"}";
	char out[1024], err[4096];
	draws = unexpected_draw = 0;
	int status = zencode_exec_tobuf(script, seed_config, NULL, inputs, NULL, NULL,
				       out, sizeof(out), err, sizeof(err));
	if(!status || draws != 1 || unexpected_draw || out[0] != '\0' ||
	   !strstr(err, "Operation failed") ||
	   strstr(err, "seeded-test-key!") || strstr(err, "private-test-text")) {
		fprintf(stderr, "Automatic IV denial: status=%d draws=%d unexpected=%d\n%s\n",
			status, draws, unexpected_draw, err);
		return 1;
	}
	puts("Automatic IV statement rejected failed entropy without exposing inputs");
	return 0;
}

int main(void) {
	if(check(seeded, "Seeded execution, name collisions and known answer passed"))
		return 1;
	fail_entropy = 1;
	return check(failed, "Partial entropy failure published no result") || check_failed_statement();
}
