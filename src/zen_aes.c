/* This file is part of Zenroom (https://zenroom.dyne.org)
 *
 * Copyright (C) 2017-2026 Dyne.org foundation
 * designed, written and maintained by Denis Roio <jaromil@dyne.org>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as
 * published by the Free Software Foundation, either version 3 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 *
 */

#include <stdbool.h>
#include <strings.h>

#include <ecdh_support.h>

#include <zen_error.h>
#include <zen_octet.h>
#include <randombytes.h>
#include <lua_functions.h>

#include <zenroom.h>

/// <h1>Advanced Encryption Standard (AES)</h1>
//
//  AES Block cipher in varoius modes.
//
//  AES encryption and decryption functionalities are provided by
//  this module.
//
//  @module AES
//  @author Denis "Jaromil" Roio
//  @license AGPLv3
//  @copyright Dyne.org foundation 2017-2020

// from milagro's pbc_support.h
extern void AES_GCM_ENCRYPT(octet *K, octet *IV, octet *H, octet *P, octet *C, octet *T);
extern void AES_GCM_DECRYPT(octet *K, octet *IV, octet *H, octet *C, octet *P, octet *T);

/*
   AES-GCM encrypt with Additional Data (AEAD) encrypts and
   authenticate a plaintext to a ciphtertext. Function compatible with
   IEEE P802.1 specification. Errors out if encryption fails, else
   returns the secret ciphertext and a SHA256 of the header to
   checksum the integrity of the accompanying plaintext, to be
   compared with the one obtained by @{aead_decrypt}.

   @param key AES key octet (must be 16, 24 or 32 bytes long)
   @param message input text in an octet
   @param iv initialization vector. If the key is reused several times,
          this param should be random, so the iv/key is different every time.
          Follow RFC5116, section 3.1 for recommendations
   @param header clear text, authenticated for integrity (checksum)
   @param tag the authenticated tag. As per RFC5116, this should be 16 bytes
          long
   @function gcm_encrypt(key, message, iv, h)
   @treturn[1] octet containing the output ciphertext
   @treturn[1] octet containing the authentication tag (checksum)
*/
static int gcm_encrypt(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	octet *k = NULL, *in = NULL, *iv = NULL, *h = NULL;
	k =  (octet *)o_arg(L, 1); SAFE_GOTO(k, "Could not allocate aes key");
	// AES key size nk can be 16, 24 or 32 bytes
	SAFE_GOTO(k->len == 16 || k->len == 24 || k->len == 32, "Invalid argument, AES-GCM key must be 16, 24 or 32 bytes");
	in = (octet *)o_arg(L, 2); SAFE_GOTO(in, "Could not allocate message text");
	iv = (octet *)o_arg(L, 3); SAFE_GOTO(iv, "Could not allocate iv");
	SAFE_GOTO(iv->len >= 12, "Invalid argument, IV must be at least 12 bytes");
	h =  (octet *)o_arg(L, 4); SAFE_GOTO(h, "Could not allocate header");
	// output is padded to next word
	octet *out = o_new(L, in->len+16); SAFE_GOTO(out, "Could not create output");
	octet *t = o_new(L, 16); SAFE_GOTO(t, "Could not create tag");
	AES_GCM_ENCRYPT(k, iv, h, in, out, t);
end:
	o_free(L, h);
	o_free(L, iv);
	o_free(L, in);
	o_free(L, k);
	if(failed_msg) {
		THROW(failed_msg);
		lua_pushnil(L);
	}
	END(2);
}

/*
   AES-GCM decrypt with Additional Data (AEAD) decrypts and
   authenticate a plaintext to a ciphtertext . Compatible with IEEE
   P802.1 specification.

   @param key AES key octet
   @param message input text in an octet
   @param iv initialization vector
   @param header the additional data
   @treturn[1] octet containing the output ciphertext
   @treturn[1] octet containing the authentication tag (checksum)
   @function gcm_decrypt(key, ciphertext, iv, h)
*/

static int gcm_decrypt(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	octet *k = NULL, *in = NULL, *iv = NULL, *h = NULL;
	k = (octet *)o_arg(L, 1); SAFE_GOTO(k, "Could not allocate aes key");
	SAFE_GOTO(k->len == 16 || k->len == 24 || k->len == 32, "Invalid argument, AES-GCM key must be 16, 24 or 32 bytes");
	in = (octet *)o_arg(L, 2); SAFE_GOTO(in, "Could not allocate message text");
	iv = (octet *)o_arg(L, 3); SAFE_GOTO(iv, "Could not allocate iv");
	SAFE_GOTO(iv->len >= 12, "Invalid argument, IV must be at least 12 bytes");
	h = (octet *)o_arg(L, 4); SAFE_GOTO(h, "Could not allocate header");
	// output is padded to next word
	octet *out = o_new(L, in->len+16); SAFE_GOTO(out, "Could not create output");
	octet *t = o_new(L, 16); SAFE_GOTO(t, "Could not create tag");
	AES_GCM_DECRYPT(k, iv, h, in, out, t);
end:
	o_free(L, h);
	o_free(L, iv);
	o_free(L, in);
	o_free(L, k);
	if(failed_msg) {
		THROW(failed_msg);
		lua_pushnil(L);
	}
	END(2);
}

static int ctr_encrypt(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	octet *k = NULL, *in = NULL, *iv = NULL;
	amcl_aes a;
	k = (octet *)o_arg(L, 1); SAFE_GOTO(k, "Could not allocate aes key");
	SAFE_GOTO(k->len == 16 || k->len == 32, "Invalid argument, AES-CTR key must be 16 or 32 bytes");
	in = (octet *)o_arg(L, 2); SAFE_GOTO(in, "Could not allocate message text");
	iv = (octet *)o_arg(L, 3); SAFE_GOTO(iv, "Could not allocate iv");
	SAFE_GOTO(iv->len >= 12, "Invalid argument, IV must be at least 12 bytes");
	AES_init(&a, CTR16, k->len, k->val, iv->val);
	octet *out = o_dup(L, in); SAFE_GOTO(out, "Could not create output");
	AMCL_(AES_encrypt)(&a, out->val);
	AES_end(&a);
end:
	o_free(L, iv);
	o_free(L, in);
	o_free(L, k);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

static int ctr_decrypt(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	octet *k = NULL, *in = NULL, *iv = NULL;
	amcl_aes a;
	k = (octet *)o_arg(L, 1); SAFE_GOTO(k, "Could not allocate aes key");
	SAFE_GOTO(k->len == 16 || k->len == 32, "Invalid argument, AES-CTR key must be 16 or 32 bytes");
	in = (octet *)o_arg(L, 2); SAFE_GOTO(in, "Could not allocate message text");
	iv = (octet *)o_arg(L, 3); SAFE_GOTO(iv, "Could not allocate iv");
	SAFE_GOTO(iv->len >= 12, "Invalid argument, IV must be at least 12 bytes");
	AES_init(&a, CTR16, k->len, k->val, iv->val);
	octet *out = o_dup(L, in); SAFE_GOTO(out, "Could not create output");
	AMCL_(AES_decrypt)(&a, out->val);
	AES_end(&a);
end:
	o_free(L, iv);
	o_free(L, in);
	o_free(L, k);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

#define AES_METATABLE "zenroom.aes"

typedef enum {
	AES_MODE_CTR,
	AES_MODE_GCM
} aes_mode;

static int aes_new(lua_State *L) {
	if(lua_gettop(L) != 1 || lua_type(L, 1) != LUA_TSTRING)
		return luaL_error(L, "AES.new expects one mode name");

	size_t len;
	const char *name = lua_tolstring(L, 1, &len);
	aes_mode mode;
	if(len == 7 && strncasecmp(name, "AES-CTR", len) == 0)
		mode = AES_MODE_CTR;
	else if(len == 7 && strncasecmp(name, "AES-GCM", len) == 0)
		mode = AES_MODE_GCM;
	else
		return luaL_error(L, "Unsupported AES mode");

	aes_mode *descriptor = lua_newuserdatauv(L, sizeof(*descriptor), 0);
	*descriptor = mode;
	luaL_setmetatable(L, AES_METATABLE);
	return 1;
}

// Arguments stay on the Lua stack for the lifetime of these borrows.
static const octet *aes_octet_arg(lua_State *L, int n, const char *name) {
	const octet *o = luaL_testudata(L, n, "zenroom.octet");
	if(!o || lua_rawlen(L, n) != sizeof(*o) || !o->val ||
	   o->len < 0 || o->len > o->max || o->len > MAX_OCTET) {
		luaL_error(L, "AES %s must be an octet", name);
		return NULL;
	}
	return o;
}

static octet *aes_new_output(lua_State *L, int size) {
	const int top = lua_gettop(L);
	octet *output = o_new(L, size);
	// A failed storage allocation may leave an octet without a valid refcount.
	if(!output && lua_gettop(L) > top && luaL_testudata(L, -1, "zenroom.octet")) {
		lua_pushnil(L);
		lua_setmetatable(L, -2);
	}
	return output;
}

static int aes_ctr_process(lua_State *L) {
	if(lua_gettop(L) != 4)
		return luaL_error(L, "AES-CTR expects a key, message and counter");

	const octet *key = aes_octet_arg(L, 2, "key");
	if(key->len != 16 && key->len != 32)
		return luaL_error(L, "AES-CTR key must be 16 or 32 bytes");
	const octet *input = aes_octet_arg(L, 3, "message");
	const octet *counter = aes_octet_arg(L, 4, "counter");
	if(counter->len != 16)
		return luaL_error(L, "AES-CTR counter must be 16 bytes");

	octet *output = aes_new_output(L, input->len);
	if(!output)
		return luaL_error(L, "Could not allocate AES-CTR output");

	if(!AMCL_(AES_CTR_PROCESS)(key, counter, input, output)) {
		o_free(L, output);
		return luaL_error(L, "AES-CTR operation failed");
	}
	return 1;
}

enum { GCM_TAG_BYTES = 16 };

static bool aes_gcm_run(const octet *key, const octet *iv, const octet *header,
			const octet *input, char *output, char *tag, bool decrypt) {
	gcm context;
	GCM_init(&context, key->len, key->val, iv->len, iv->val);
	bool success = !header || GCM_add_header(&context, header->val, header->len);
	if(success) {
		success = decrypt ? GCM_add_cipher(&context, output, input->val, input->len)
				  : GCM_add_plain(&context, output, input->val, input->len);
	}
	if(success)
		GCM_finish(&context, tag);
	sfutil_zero(&context, sizeof(context));
	return success;
}

static int aes_gcm_process(lua_State *L, bool decrypt) {
	const int mandatory = decrypt ? 5 : 4;
	const int argc = lua_gettop(L);
	if(argc < mandatory || argc > mandatory + 1)
		return luaL_error(L, decrypt ?
			"AES-GCM decrypt expects a key, ciphertext, IV, tag and optional header" :
			"AES-GCM encrypt expects a key, message, IV and optional header");

	const octet *key = aes_octet_arg(L, 2, "key");
	if(key->len != 16 && key->len != 24 && key->len != 32)
		return luaL_error(L, "AES-GCM key must be 16, 24 or 32 bytes");
	const octet *input = aes_octet_arg(L, 3, decrypt ? "ciphertext" : "message");
	const octet *iv = aes_octet_arg(L, 4, "IV");
	if(iv->len < 12)
		return luaL_error(L, "AES-GCM IV must be at least 12 bytes");
	const octet *tag = NULL;
	if(decrypt) {
		tag = aes_octet_arg(L, 5, "tag");
		if(tag->len != GCM_TAG_BYTES)
			return luaL_error(L, "AES-GCM tag must be 16 bytes");
	}
	const octet *header = argc > mandatory ? aes_octet_arg(L, mandatory + 1, "header") : NULL;

	// Allocate the Lua result before any provisional plaintext exists.
	octet *output = aes_new_output(L, input->len);
	if(!output)
		return luaL_error(L, "Could not allocate AES-GCM output");
	if(!decrypt) {
		octet *output_tag = aes_new_output(L, GCM_TAG_BYTES);
		if(!output_tag) {
			o_free(L, output);
			return luaL_error(L, "Could not allocate AES-GCM tag");
		}
		if(!aes_gcm_run(key, iv, header, input, output->val, output_tag->val, false)) {
			o_free(L, output_tag);
			o_free(L, output);
			return luaL_error(L, "AES-GCM encryption failed");
		}
		output->len = input->len;
		output_tag->len = GCM_TAG_BYTES;
		return 2;
	}

	const int scratch_size = input->len ? input->len : 1;
	char *scratch = zmalloc((size_t)scratch_size);
	if(!scratch) {
		o_free(L, output);
		return luaL_error(L, "Could not allocate AES-GCM decryption buffer");
	}

	char tag_bytes[GCM_TAG_BYTES];
	octet calculated_tag = {.len = GCM_TAG_BYTES, .max = GCM_TAG_BYTES, .val = tag_bytes};
	octet expected_tag = *tag;
	const bool verified = aes_gcm_run(key, iv, header, input, scratch, tag_bytes, true)
			      && OCT_ncomp(&calculated_tag, &expected_tag, GCM_TAG_BYTES);
	if(verified) {
		memcpy(output->val, scratch, (size_t)input->len);
		output->len = input->len;
	}
	sfutil_zero(tag_bytes, sizeof(tag_bytes));
	sfutil_zero(scratch, (uint32_t)scratch_size);
	zfree(scratch);
	if(!verified) {
		o_free(L, output);
		return luaL_error(L, "AES-GCM authentication failed");
	}
	return 1;
}

static int aes_process(lua_State *L, bool decrypt) {
	const aes_mode *mode = luaL_testudata(L, 1, AES_METATABLE);
	if(mode && lua_rawlen(L, 1) == sizeof(*mode)) {
		switch(*mode) {
		case AES_MODE_CTR: return aes_ctr_process(L);
		case AES_MODE_GCM: return aes_gcm_process(L, decrypt);
		}
	}
	return luaL_error(L, "AES method requires an AES object");
}

static int aes_encrypt(lua_State *L) {
	return aes_process(L, false);
}

static int aes_decrypt(lua_State *L) {
	return aes_process(L, true);
}

int luaopen_aes(lua_State *L) {
	const struct luaL_Reg aes_class[] = {
		{"new", aes_new},
		{"gcm_encrypt", gcm_encrypt},
		{"gcm_decrypt", gcm_decrypt},
		{"ctr_encrypt", ctr_encrypt},
		{"ctr_decrypt", ctr_decrypt},
		{NULL, NULL}
	};
	const struct luaL_Reg aes_methods[] = {
		{"encrypt", aes_encrypt},
		{"decrypt", aes_decrypt},
		{NULL, NULL}
	};

	zen_add_class(L, "aes", aes_class, aes_methods);
	// Keep the method table private while preserving Zenroom's type() name.
	luaL_getmetatable(L, AES_METATABLE);
	luaL_newlib(L, aes_methods);
	lua_pushliteral(L, AES_METATABLE);
	lua_setfield(L, -2, "__name");
	lua_setfield(L, -2, "__index");
	lua_pushboolean(L, 0);
	lua_setfield(L, -2, "__metatable");
	lua_pop(L, 1);
	return 1;
}
