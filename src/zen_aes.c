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
#include <string.h>
#include <strings.h>

#include <zen_octet.h>
#include <zen_error.h>
#include <zen_memory.h>
#include <zen_keyring_guard.h>
#include <lua_functions.h>

#include <zenroom.h>

/// <h1>Advanced Encryption Standard (AES)</h1>
//
//  Create a reusable AES object with `AES.new('AES-CTR')` or
//  `AES.new('AES-GCM')`. Each object holds only its mode. All method
//  arguments and results are Zenroom octets.
//
//  CTR uses `ctr:encrypt(key, message, counter)` and
//  `ctr:decrypt(key, ciphertext, counter)`. It accepts a 16- or 32-byte
//  key and a 16-byte initial counter. Reserve a non-overlapping counter
//  range for every encryption with the same key. CTR provides no
//  authentication.
//
//  GCM uses `gcm:encrypt(key, message, iv, header)` and
//  `gcm:decrypt(key, ciphertext, iv, tag, header)`. It accepts a 16-,
//  24- or 32-byte key and an IV of at least 12 bytes. Use a fresh IV
//  for every encryption with the same key. Encryption returns the
//  ciphertext and a 16-byte tag. The header is optional. Decryption
//  raises an error on authentication failure and returns no plaintext.
//
//  See the [AES migration guide](../../../aes.md) for examples.
//
//  @module AES
//  @author Denis "Jaromil" Roio
//  @license AGPLv3
//  @copyright Dyne.org foundation 2017-2020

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

enum fsp_operation {
	FSP_ENCODE_MESSAGE, FSP_DECODE_MESSAGE, FSP_ENCODE_RESPONSE, FSP_DECODE_RESPONSE
};

enum { FSP_BLOCK_BYTES = 16, FSP_TAG_BYTES = 4, FSP_TEXT_BYTES = ZEN_FSP_SESSION_BYTES - FSP_TAG_BYTES - 1 };

struct fsp_workspace {
	unsigned char session[ZEN_FSP_SESSION_BYTES];
	unsigned char text[ZEN_FSP_SESSION_BYTES];
	unsigned char transfer[ZEN_FSP_SESSION_BYTES];
	char digest[32], stream[FSP_BLOCK_BYTES], counter[FSP_BLOCK_BYTES];
	hash256 hash;
	amcl_aes aes;
	unsign32 aes_work[8];
};

enum fsp_auth_failure { FSP_AUTH_OK, FSP_AUTH_MESSAGE, FSP_AUTH_RESPONSE };

struct fsp_arguments {
	zenroom_t *vm;
	enum fsp_operation operation;
	enum fsp_auth_failure auth_failure;
	const octet *nonce, *tag, *data, *transfer, *payload;
	bool supplied_session;
	octet *output, *output_transfer;
	bool discard_legacy_draw;
};

static void fsp_hash(struct fsp_workspace *work, const unsigned char *data, size_t length) {
	HASH256_init(&work->hash);
	for(size_t i = 0; i < length; i++) HASH256_process(&work->hash, data[i]);
	HASH256_hash(&work->hash, work->digest);
}

static bool fsp_transform(struct fsp_workspace *work, const unsigned char *key, size_t length,
			  unsigned char *data, size_t bytes) {
	fsp_hash(work, key, length);
	memcpy(work->stream, work->counter, sizeof work->stream);
	if(!AMCL_(AES_INIT_WORKSPACE)(&work->aes, ECB, sizeof work->digest, work->digest,
				      NULL, work->aes_work)) return false;
	AMCL_(AES_ECB_ENCRYPT_WORKSPACE)(&work->aes, (unsigned char *)work->stream, work->aes_work);
	for(size_t i = 0; i < bytes && i < sizeof work->stream; i++)
		data[i] ^= (unsigned char)work->stream[i];
	return true;
}

static bool fsp_decode_message(struct fsp_workspace *work, const struct fsp_arguments *args,
			       const unsigned char *key, const octet *ciphertext) {
	if(args->transfer->len != ZEN_FSP_SESSION_BYTES || ciphertext->len > ZEN_FSP_SESSION_BYTES)
		return false;
	for(size_t i = 0; i < sizeof work->transfer; i++)
		work->transfer[i] = (unsigned char)args->nonce->val[i % args->nonce->len];
	if(!fsp_transform(work, key, 32, work->transfer, sizeof work->transfer)) return false;
	for(size_t i = 0; i < sizeof work->session; i++)
		work->session[i] = work->transfer[i] ^ (unsigned char)args->transfer->val[i];
	if(!fsp_transform(work, key, 32, work->session, sizeof work->session)) return false;

	const size_t pad = sizeof work->text - (size_t)ciphertext->len;
	memset(work->text, 0, pad);
	memcpy(work->text + pad, ciphertext->val, ciphertext->len);
	for(size_t i = 0; i < sizeof work->text; i++) work->text[i] ^= work->session[i];
	return fsp_transform(work, work->session, sizeof work->session, work->text, sizeof work->text);
}

static bool fsp_check_tag(const struct fsp_workspace *work, const octet *tag) {
	unsigned int mismatch = 0;
	for(size_t i = 0; i < FSP_TAG_BYTES; i++) mismatch |= work->text[i] ^ (unsigned char)tag->val[i];
	return mismatch == 0;
}

static size_t fsp_cleartext_length(const unsigned char *text, size_t length) {
	const unsigned char *end = memchr(text, '\0', length);
	return end ? (size_t)(end - text) : length;
}

static bool fsp_prepare_text(struct fsp_workspace *work, const struct fsp_arguments *args,
			     size_t *length) {
	const size_t text_bytes = (size_t)args->data->len;
	if(text_bytes > FSP_TEXT_BYTES) return false;
	memcpy(work->text, args->tag->val, FSP_TAG_BYTES);
	memcpy(work->text + FSP_TAG_BYTES, args->data->val, text_bytes);
	*length = text_bytes + FSP_TAG_BYTES;
	if(text_bytes == FSP_TEXT_BYTES) return true;
	work->text[(*length)++] = 0;
	if(zen_rng_fill(args->vm, work->text + *length, sizeof work->text - *length) != 0) return false;
	*length = sizeof work->text;
	return true;
}

static bool fsp_process_key(void *context, const unsigned char *key, size_t key_length,
			    const unsigned char *cached, unsigned char *scratch) {
	struct fsp_arguments *args = context;
	struct fsp_workspace *work = (struct fsp_workspace *)scratch;
	if(key_length != 32 || args->nonce->len == 0 || args->tag->len != FSP_TAG_BYTES) return false;
	fsp_hash(work, (const unsigned char *)args->nonce->val, args->nonce->len);
	memcpy(work->counter, work->digest, sizeof work->counter);

	const unsigned char *session = cached;

	size_t length;
	switch(args->operation) {
	case FSP_ENCODE_MESSAGE:
		if(args->discard_legacy_draw && zen_rng_fill(args->vm, work->session, sizeof work->session) != 0)
			return false;
		if(!args->supplied_session) {
			if(zen_rng_fill(args->vm, work->session, sizeof work->session) != 0) return false;
			session = work->session;
		}
		memcpy(work->transfer, session, sizeof work->transfer);
		if(!fsp_transform(work, key, key_length, work->transfer, sizeof work->transfer)) return false;
		for(size_t i = 0; i < sizeof work->text; i++)
			work->text[i] = (unsigned char)args->nonce->val[i % args->nonce->len];
		if(!fsp_transform(work, key, key_length, work->text, sizeof work->text)) return false;
		for(size_t i = 0; i < sizeof work->text; i++)
			args->output_transfer->val[i] = (char)(work->transfer[i] ^ work->text[i]);
		args->output_transfer->len = sizeof work->transfer;
		if(!fsp_prepare_text(work, args, &length)) return false;
		for(size_t i = 0; i < length; i++) work->text[i] ^= session[i];
		if(!fsp_transform(work, session, sizeof work->session, work->text, length)) return false;
		break;
	case FSP_DECODE_MESSAGE:
		if(!fsp_decode_message(work, args, key, args->data)) return false;
		if(!fsp_check_tag(work, args->tag)) {
			args->auth_failure = FSP_AUTH_MESSAGE;
			return false;
		}
		length = fsp_cleartext_length(work->text + FSP_TAG_BYTES, sizeof work->text - FSP_TAG_BYTES);
		memcpy(args->output->val, work->text + FSP_TAG_BYTES, length);
		args->output->len = length;
		return true;
	case FSP_ENCODE_RESPONSE:
	case FSP_DECODE_RESPONSE:
		if(args->transfer) {
			if(!fsp_decode_message(work, args, key, args->payload)) return false;
			if(!fsp_check_tag(work, args->tag)) {
				args->auth_failure = FSP_AUTH_MESSAGE;
				return false;
			}
			session = work->session;
		}
		if(!session) return false;
		if(args->operation == FSP_ENCODE_RESPONSE) {
			if(!fsp_prepare_text(work, args, &length)) return false;
			for(size_t i = 0; i < length; i++) work->text[i] ^= session[i];
			if(!fsp_transform(work, key, key_length, work->text, length)) return false;
		} else {
			length = (size_t)args->data->len;
			if(length < FSP_TAG_BYTES || length > sizeof work->text) return false;
			for(size_t i = 0; i < length; i++) work->text[i] = session[i] ^ (unsigned char)args->data->val[i];
			if(!fsp_transform(work, key, key_length, work->text, length)) return false;
			length = fsp_cleartext_length(work->text, length);
			if(length < FSP_TAG_BYTES || !fsp_check_tag(work, args->tag)) {
				args->auth_failure = FSP_AUTH_RESPONSE;
				return false;
			}
			length -= FSP_TAG_BYTES;
			memmove(work->text, work->text + FSP_TAG_BYTES, length);
		}
		break;
	default:
		return false;
	}
	memcpy(args->output->val, work->text, length);
	args->output->len = length;
	return true;
}

static int aes_fsp_process(lua_State *L) {
	static const char *const names[] = { "encode message", "decode message", "encode response", "decode response", NULL };
	struct fsp_arguments args = {
		.vm = zen_get_context(L), .operation = (enum fsp_operation)luaL_checkoption(L, 2, NULL, names)
	};
	args.nonce = aes_octet_arg(L, 3, "FSP nonce");
	args.tag = aes_octet_arg(L, 4, "FSP tag");
	args.data = aes_octet_arg(L, 5, "FSP input");
	if(!lua_isnoneornil(L, 6)) args.transfer = aes_octet_arg(L, 6, "FSP key transfer");
	if(!lua_isnoneornil(L, 7)) args.payload = aes_octet_arg(L, 7, "FSP payload");
	args.supplied_session = !lua_isnoneornil(L, 8);
	args.discard_legacy_draw = lua_toboolean(L, 9);
	if(args.supplied_session && (args.operation == FSP_DECODE_MESSAGE || args.transfer))
		return luaL_error(L, "FSP operation does not accept a session");
	if((args.operation == FSP_DECODE_MESSAGE && !args.transfer) ||
	   (args.operation != FSP_DECODE_MESSAGE && args.transfer && !args.payload))
		return luaL_error(L, "FSP key transfer requires its matching message");
	lua_settop(L, 9); /* Keep optional borrowed arguments below any output userdata. */
	args.output = o_new(L, ZEN_FSP_SESSION_BYTES);
	if(!args.output) return luaL_error(L, "Could not allocate FSP output");
	if(args.operation == FSP_ENCODE_MESSAGE) {
		args.output_transfer = o_new(L, ZEN_FSP_SESSION_BYTES);
		if(!args.output_transfer) return luaL_error(L, "Could not allocate FSP key transfer");
	}
	const struct zen_keyring_fsp_operation operation = {
		sizeof(struct fsp_workspace), args.operation == FSP_DECODE_MESSAGE, fsp_process_key
	};
	if(zen_keyring_ref_run_fsp(L, 1, 8, &operation, &args) != ZEN_KEYRING_OK) {
		if(args.auth_failure == FSP_AUTH_MESSAGE) return luaL_error(L, "Invalid authentication of fsp ciphertext");
		if(args.auth_failure == FSP_AUTH_RESPONSE) return luaL_error(L, "Invalid authentication of fsp response");
		return luaL_error(L, "Guarded FSP operation failed");
	}
	return args.output_transfer ? 2 : 1;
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

	octet *output = o_new(L, input->len);
	if(!output)
		return luaL_error(L, "Could not allocate AES-CTR output");

	if(!AMCL_(AES_CTR_PROCESS)(key, counter, input, output)) {
		o_free(L, output);
		return luaL_error(L, "AES-CTR operation failed");
	}
	return 1;
}

enum { GCM_IV_BYTES = 12, GCM_TAG_BYTES = 16 };

static int aes_gcm_iv(lua_State *L) {
	if(lua_gettop(L) != 0)
		return luaL_error(L, "AES-GCM automatic IV takes no arguments");
#ifdef ARCH_CORTEX
	return luaL_error(L, "AES-GCM automatic IV requires host entropy");
#else
	/* Draw on demand so neither VM reseeding nor restoring VM state
	 * determines the next IV. This is separate from Sailfish release. */
	octet *iv = o_new(L, GCM_IV_BYTES);
	if(!iv)
		return luaL_error(L, "Could not allocate AES-GCM IV");
	if(zen_entropy_fill(iv->val, GCM_IV_BYTES) != 0) {
		o_free(L, iv);
		return luaL_error(L, "AES-GCM automatic IV requires host entropy");
	}
	iv->len = GCM_IV_BYTES;
	return 1;
#endif
}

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
	zen_memory_zero(&context, sizeof(context));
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
	if(iv->len < GCM_IV_BYTES)
		return luaL_error(L, "AES-GCM IV must be at least 12 bytes");
	const octet *tag = NULL;
	if(decrypt) {
		tag = aes_octet_arg(L, 5, "tag");
		if(tag->len != GCM_TAG_BYTES)
			return luaL_error(L, "AES-GCM tag must be 16 bytes");
	}
	const octet *header = argc > mandatory ? aes_octet_arg(L, mandatory + 1, "header") : NULL;

	// Allocate the Lua result before any provisional plaintext exists.
	octet *output = o_new(L, input->len);
	if(!output)
		return luaL_error(L, "Could not allocate AES-GCM output");
	if(!decrypt) {
		octet *output_tag = o_new(L, GCM_TAG_BYTES);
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
	zen_memory_zero(tag_bytes, sizeof(tag_bytes));
	zen_memory_zero(scratch, scratch_size);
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
		{"new", aes_new}, {"fsp", aes_fsp_process}, {"gcm_iv", aes_gcm_iv},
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
