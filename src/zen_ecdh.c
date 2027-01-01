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

/// <h1>Elliptic Curve Diffie-Hellman (ECDH)</h1>
//
//  This module provides ECDH key agreement and ECDSA signatures.
//  Use @{AES} for symmetric encryption with a derived key. Pass the
//  expected authentication tag to the AES-GCM decryption method.
//
//  @module ECDH
//  @author Denis "Jaromil" Roio
//  @license AGPLv3
//  @copyright Dyne.org foundation 2017-2020

#include <ecdh_support.h>

#include <zen_error.h>
#include <zen_octet.h>
#include <randombytes.h>
#include <lua_functions.h>

#include <zenroom.h>
#include <zen_hash.h>
#include <zen_ecdh.h>
#include <zen_keyring_guard.h>
#include <zen_keyring_rng.h>
#include <ecdh_SECP256K1.h>
#include <zen_big_factory.h>

// #include <ecp_SECP256K1.h>
#include <zen_big.h>

// from zen_ecdh_factory.h to setup function pointers
extern void ecdh_init(lua_State *L, ecdh *e);

ecdh ECDH;

enum ecdh_guarded_mode {
	ECDH_GUARDED_PUBLIC, ECDH_GUARDED_SEAL, ECDH_GUARDED_OPEN, ECDH_GUARDED_RANDOM_SIGN, ECDH_GUARDED_DETERMINISTIC_SIGN
};

struct ecdh_guarded_operation {
	zenroom_t *vm;
	enum ecdh_guarded_mode mode;
	const octet *input, *message, *iv, *header, *tag;
	octet *first, *second;
	int sha, parity;
	bool hashed, auth_failed;
};

static bool ecdh_guarded_random_sign(struct ecdh_guarded_operation *args,
				     ECP_SECP256K1_private_workspace *work, const octet *hash) {
	BIG_256_28_fromBytesLen(work->hash, hash->val, hash->len > MODBYTES_256_28 ? MODBYTES_256_28 : hash->len);
	ECP_SECP256K1_generator(&work->generator);
	do {
		if(!zen_rng_secp_scalar(args->vm, work->nonce, work->order, work->reduce) ||
		   !zen_rng_secp_scalar(args->vm, work->mask, work->order, work->reduce)) return false;
#ifdef AES_S
		BIG_256_28_mod2m(work->nonce, 2 * AES_S);
#endif
		BIG_256_28_zero(work->s);
		if(BIG_256_28_iszilch(work->nonce) || BIG_256_28_iszilch(work->mask)) continue;
		ECP_SECP256K1_copy(&work->point, &work->generator);
		ECP_SECP256K1_mul_using(&work->point, work->nonce, &work->mul);
		ECP_SECP256K1_get(work->x, work->y, &work->point);
		BIG_256_28_copy(work->r, work->x);
		BIG_256_28_mod_workspace(work->r, work->order, work->arithmetic);
		if(BIG_256_28_iszilch(work->r)) continue;
		BIG_256_28_modmul_workspace(work->nonce, work->nonce, work->mask, work->order,
					    work->arithmetic, work->reduce);
		BIG_256_28_invmodp_workspace(work->nonce, work->nonce, work->order, work->arithmetic);
		BIG_256_28_modmul_workspace(work->s, work->secret, work->r, work->order,
					    work->arithmetic, work->reduce);
		BIG_256_28_add(work->s, work->hash, work->s);
		BIG_256_28_modmul_workspace(work->s, work->s, work->mask, work->order,
					    work->arithmetic, work->reduce);
		BIG_256_28_modmul_workspace(work->s, work->nonce, work->s, work->order,
					    work->arithmetic, work->reduce);
	} while(BIG_256_28_iszilch(work->s));
	args->parity = BIG_256_28_parity(work->y);
	args->first->len = args->second->len = MODBYTES_256_28;
	BIG_256_28_toBytes_consume(args->first->val, work->r);
	BIG_256_28_toBytes_consume(args->second->val, work->s);
	return true;
}

struct ecdh_guarded_workspace {
	ECP_SECP256K1_private_workspace curve;
	gcm cipher;
	char session[SHA256], tag[16];
};

static bool ecdh_guarded_cipher(struct ecdh_guarded_operation *args,
				struct ecdh_guarded_workspace *work, const octet *key) {
	const bool decrypt = args->mode == ECDH_GUARDED_OPEN;
	GCM_init(&work->cipher, key->len, key->val, args->iv->len, args->iv->val);
	if(args->header && !GCM_add_header(&work->cipher, args->header->val, args->header->len)) return false;
	if(decrypt) {
		/* Authenticate the ciphertext before creating plaintext anywhere. */
		if(!AMCL_(GCM_AUTH_CIPHERTEXT)(&work->cipher, args->message->val, args->message->len)) return false;
		GCM_finish(&work->cipher, work->tag);
		octet expected = *args->tag;
		octet calculated = { .len = sizeof work->tag, .max = sizeof work->tag, .val = work->tag };
		if(!OCT_ncomp(&calculated, &expected, sizeof work->tag)) {
			args->auth_failed = true;
			return false;
		}
		GCM_init(&work->cipher, key->len, key->val, args->iv->len, args->iv->val);
		if(args->header && !GCM_add_header(&work->cipher, args->header->val, args->header->len)) return false;
		return GCM_add_cipher(&work->cipher, args->first->val, args->message->val, args->message->len);
	}
	if(!GCM_add_plain(&work->cipher, args->first->val, args->message->val, args->message->len)) return false;
	GCM_finish(&work->cipher, args->second->val);
	return true;
}

static bool ecdh_guarded_run(void *context, const unsigned char *key, size_t length,
			     const unsigned char *second, size_t second_len, unsigned char *scratch) {
	struct ecdh_guarded_operation *args = context;
	const size_t alignment = _Alignof(struct ecdh_guarded_workspace);
	struct ecdh_guarded_workspace *workspace = (struct ecdh_guarded_workspace *)
		(((uintptr_t)scratch + alignment - 1) & ~(uintptr_t)(alignment - 1));
	ECP_SECP256K1_private_workspace *work = &workspace->curve;
	(void)second;
	if(!length || length > MODBYTES_256_28 || second_len || ECDH.fieldsize != MODBYTES_256_28)
		return false;
	octet secret = { .len = (int)length, .max = (int)length, .val = (char *)key };
	BIG_256_28_fromBytesLen(work->secret, secret.val, secret.len);
	BIG_256_28_rcopy(work->order, CURVE_Order_SECP256K1);
	BIG_256_28_mod_workspace(work->secret, work->order, work->arithmetic);
	if(BIG_256_28_iszilch(work->secret)) return false;
	if(args->mode == ECDH_GUARDED_PUBLIC) {
#ifdef AES_S
		BIG_256_28_mod2m(work->secret, 2 * AES_S);
#endif
		ECP_SECP256K1_generator(&work->point);
		ECP_SECP256K1_mul_using(&work->point, work->secret, &work->mul);
		ECP_SECP256K1_toOctet(args->first, &work->point, false);
		return true;
	}
	if(args->mode == ECDH_GUARDED_SEAL || args->mode == ECDH_GUARDED_OPEN) {
		octet peer = *args->input;
		if(ECP_SECP256K1_PUBLIC_KEY_VALIDATE(&peer) || !ECP_SECP256K1_fromOctet(&work->point, &peer))
			return false;
		ECP_SECP256K1_mul_using(&work->point, work->secret, &work->mul);
		if(ECP_SECP256K1_isinf(&work->point)) return false;
		ECP_SECP256K1_get(work->x, work->x, &work->point);
		octet shared = { .len = MODBYTES_256_28, .max = sizeof(work->secret_octets),
				 .val = work->secret_octets };
		BIG_256_28_toBytes_consume(shared.val, work->x);
		octet session = { .max = sizeof workspace->session, .val = workspace->session };
		AMCL_(ehashit_workspace)(SHA256, &shared, 1, NULL, &session, 0, &work->hmac.hash);
		return ecdh_guarded_cipher(args, workspace, &session);
	}
	octet digest = { .max = sizeof(work->digest), .val = work->digest };
	octet input = *args->input;
	if(args->hashed) digest = input;
	else AMCL_(ehashit_workspace)(args->sha, &input, -1, NULL, &digest, args->sha, &work->hmac.hash);
	if(args->mode == ECDH_GUARDED_DETERMINISTIC_SIGN)
		return ECP_SECP256K1_SP_DSA_DET_USING(args->sha, &secret, &digest, args->first, args->second,
						   &args->parity, work) == 0;
	return ecdh_guarded_random_sign(args, work, &digest);
}

static enum zen_keyring_result ecdh_guarded_use(lua_State *L, int index,
					       struct ecdh_guarded_operation *args) {
	unsigned int types = 1U << ZEN_KEYRING_ECDH;
	if(args->mode == ECDH_GUARDED_PUBLIC || args->hashed)
		types |= (1U << ZEN_KEYRING_ETHEREUM) | (1U << ZEN_KEYRING_BITCOIN) | (1U << ZEN_KEYRING_TESTNET);
	const struct zen_keyring_operation operation = {
		types, ZEN_KEYRING_VALUE,
		sizeof(struct ecdh_guarded_workspace) + _Alignof(struct ecdh_guarded_workspace) - 1,
		ecdh_guarded_run
	};
	return args->mode == ECDH_GUARDED_PUBLIC ?
	       zen_keyring_ref_run_public(L, index, &operation, args) :
	       zen_keyring_ref_run(L, index, &operation, args);
}

static int ecdh_is_guarded_key(lua_State *L) {
	lua_pushboolean(L, zen_keyring_is_ref(L, 1));
	return 1;
}

static int ecdh_guarded_public(lua_State *L) {
	struct ecdh_guarded_operation args = {
		.mode = ECDH_GUARDED_PUBLIC, .first = o_new(L, 2 * MODBYTES_256_28 + 1)
	};
	if(!args.first || ecdh_guarded_use(L, 1, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded ECDH public key operation failed");
	return 1;
}

static const octet *ecdh_public_octet(lua_State *L, int index) {
	const octet *value = luaL_checkudata(L, index, "zenroom.octet");
	if(lua_rawlen(L, index) != sizeof(*value) || !value->val || value->len < 0 ||
	   value->len > value->max || value->len > MAX_OCTET) luaL_argerror(L, index, "invalid octet");
	return value;
}

static int ecdh_guarded_message(lua_State *L, bool decrypt) {
	struct ecdh_guarded_operation args = {
		.mode = decrypt ? ECDH_GUARDED_OPEN : ECDH_GUARDED_SEAL,
		.input = ecdh_public_octet(L, 2), .message = ecdh_public_octet(L, 3),
		.iv = ecdh_public_octet(L, 4)
	};
	if(args.iv->len < 12) return luaL_error(L, "ECDH GCM IV must be at least 12 bytes");
	if(decrypt) {
		args.tag = ecdh_public_octet(L, 5);
		if(args.tag->len != 16) return luaL_error(L, "ECDH GCM tag must be 16 bytes");
	}
	const int header_index = decrypt ? 6 : 5;
	if(!lua_isnoneornil(L, header_index)) args.header = ecdh_public_octet(L, header_index);
	args.first = o_new(L, args.message->len);
	if(!decrypt) args.second = o_new(L, 16);
	if(!args.first || (!decrypt && !args.second) || ecdh_guarded_use(L, 1, &args) != ZEN_KEYRING_OK) {
		o_free(L, args.first);
		o_free(L, args.second);
		return luaL_error(L, args.auth_failed ? "AES-GCM authentication failed" :
				  "Guarded ECDH message operation failed");
	}
	args.first->len = args.message->len;
	if(args.second) args.second->len = 16;
	return decrypt ? 1 : 2;
}

static int ecdh_guarded_seal(lua_State *L) { return ecdh_guarded_message(L, false); }
static int ecdh_guarded_open(lua_State *L) { return ecdh_guarded_message(L, true); }

static int ecdh_guarded_sign(lua_State *L, bool hashed, bool deterministic) {
	const bool sha_arg = hashed || deterministic;
	const int sha = sha_arg ? (int)luaL_checkinteger(L, 3) : SHA512;
	if(sha != SHA256 && sha != SHA384 && sha != SHA512)
		return luaL_error(L, "Guarded ECDH signing expects SHA-256, SHA-384 or SHA-512");
	if(!lua_isnoneornil(L, sha_arg ? 4 : 3))
		return luaL_error(L, "Guarded ECDH signing does not accept a supplied nonce");
	struct ecdh_guarded_operation args = {
		.vm = zen_get_context(L), .mode = deterministic ? ECDH_GUARDED_DETERMINISTIC_SIGN :
							 ECDH_GUARDED_RANDOM_SIGN, .sha = sha, .hashed = hashed
	};
	args.input = o_arg(L, 2);
	if(!args.input) return luaL_error(L, "Missing guarded ECDH signing input");
	if(hashed && args.input->len != sha) {
		o_free(L, args.input);
		return luaL_error(L, "Guarded ECDH digest length does not match hash");
	}
	lua_createtable(L, 0, 2);
	args.first = o_new(L, MODBYTES_256_28);
	lua_setfield(L, -2, "r");
	args.second = o_new(L, MODBYTES_256_28);
	lua_setfield(L, -2, "s");
	enum zen_keyring_result result = ZEN_KEYRING_UNAVAILABLE;
	if(args.first && args.second) result = ecdh_guarded_use(L, 1, &args);
	o_free(L, args.input);
	if(result != ZEN_KEYRING_OK) return luaL_error(L, "Guarded ECDH signing failed (%d)", result);
	if(hashed) {
		lua_pushboolean(L, args.parity);
		return 2;
	}
	return 1;
}

/// Instance Methods
// @type keyring

/**
   Generate an ECDH public/private key pair for a keyring

   Keys generated are both returned and stored inside the keyring
   table as public and private properties.

   @function keyring:keygen()
   @treturn[1] OCTET public key
   @treturn[1] OCTET private key
*/
static int ecdh_keygen(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	// return a table
	lua_createtable(L, 0, 2);
	octet *pk = o_new(L,ECDH.fieldsize*2 +1); SAFE_GOTO(pk, "Could not create public key");
	lua_setfield(L, -2, "public");
	octet *sk = o_new(L,ECDH.fieldsize); SAFE_GOTO(sk, "Could not create secret key");
	lua_setfield(L, -2, "private");
	zenroom_t *Z = zen_get_context(L);
	(*ECDH.ECP__KEY_PAIR_GENERATE)(Z->random_generator,sk,pk);
end:
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}


/**
   Generate an ECDH public key from a secret key

   Public key is returned.

   @function keyring:pubgen()
   @return OCTET public key
*/
static int ecdh_pubgen(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return ecdh_guarded_public(L);
	BEGIN();
	char *failed_msg = NULL;
	octet *tmp = NULL;
	luaL_checkany(L, 1);
	/* Allocate the result before acquiring a conversion of the key. */
	octet *pk = o_new(L,ECDH.fieldsize*2 +1); SAFE(pk, "Could not create public key");
	const octet *sk = o_arg(L, 1); SAFE_GOTO(sk, "Could not allocate secret key");
	SAFE_GOTO(sk->len <= ECDH.fieldsize, "Invalid argument, ECDH secret key must me at most 32 bytes");
	tmp = o_alloc(L, ECDH.fieldsize); SAFE_GOTO(tmp, "Could not create copy of secret key");
	OCT_copy(tmp, (octet*)sk);
	OCT_pad(tmp, ECDH.fieldsize);
	// If RNG is NULL then the private key is provided externally in S
	// otherwise it is generated randomly internally
	(*ECDH.ECP__KEY_PAIR_GENERATE)(NULL,tmp,pk);
end:
	o_free(L, tmp);
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}


/*
   Validate an ECDH public key.
   This is done by:
   1. Checking that it is not the point at infinity
   2. Validating that it is on the correct group.

   @param key the input public key octet to be validated
   @function keyring:checkpub(key)
   @return true if public key is OK, or false if not.
*/

static int ecdh_pubcheck(lua_State *L) {
	BEGIN();
	const octet *pk = o_arg(L, 1); SAFE(pk, "Could not allocate public key");
	lua_pushboolean(L, (*ECDH.ECP__PUBLIC_KEY_VALIDATE)((octet*)pk)==0);
	o_free(L, pk);
	END(1);
}

/*
   Derive a Diffie-Hellman session key with KDF2 and SHA-256.

   @param private_key private key octet
   @param public_key peer public key octet
   @function ECDH.session(private_key, public_key)
   @treturn[1] octet derived session key for an AES object
   @treturn[1] octet shared secret before key derivation
*/
static int ecdh_session(lua_State *L) {
	if(zen_keyring_is_ref(L, 1) || zen_keyring_is_ref(L, 2))
		return luaL_error(L, "Guarded ECDH requires a native message operation");
	BEGIN();
	char *failed_msg = NULL;
	const octet *f = NULL, *s = NULL;
	f = o_arg(L, 1); SAFE_GOTO(f, "Could not allocate session key");
	s = o_arg(L, 2); SAFE_GOTO(s, "Could not allocate session key");
	// ECDH_OK is 0 in milagro's ecdh.h.in
	const octet *pk = (*ECDH.ECP__PUBLIC_KEY_VALIDATE)((octet*)s)== 0 ? s : NULL;
	if(!pk) pk = (*ECDH.ECP__PUBLIC_KEY_VALIDATE)((octet*)f)== 0 ? f : NULL;
	SAFE_GOTO(pk, "Invalid argument, public key not as parameter");
	const octet *sk = (pk == s) ? f : s;
	octet *kdf = o_new(L, SHA256); SAFE_GOTO(kdf, "Could not create KDF");
	octet *ses = o_new(L, 64); SAFE_GOTO(ses, "Could not create session key");
	(*ECDH.ECP__SVDP_DH)((octet*)sk,(octet*)pk,ses);
	// NULL would be used internally by KDF2 as 'p' in the hash
	// function ehashit(sha,z,counter,p,&H,0);
	KDF2(SHA256,ses,NULL,SHA256,kdf);
end:
	o_free(L, s);
	o_free(L, f);
	if(failed_msg) {
		THROW(failed_msg);
		lua_pushnil(L);
	}
	END(2);
}


/**
   Returns X and Y coordinates of a public key

   @function ECDH.xy(public_key)
   @treturn[1] OCTET coordinate X of public key
   @treturn[1] OCTET coordinate Y of public key

*/
static int ecdh_pub_xy(lua_State *L) {
	BEGIN();
	int res = 1;
	char *failed_msg = NULL;
	const octet *pk = o_arg(L, 1); SAFE_GOTO(pk, "Could not allocate public key");
	SAFE_GOTO((*ECDH.ECP__PUBLIC_KEY_VALIDATE)((octet*)pk)==0, "Invalid argument, public key expected as first parameter");
	// Export public key to octet.  This is like o_dup but skips
	// first byte since that is used internally by Milagro as a
	// prefix for Montgomery (2) or non-Montgomery curves (4)
	register int i;
	octet *x = o_new(L, ECDH.fieldsize+1); SAFE_GOTO(x, "Could not create x coordinate");
	for(i=0; i < ECDH.fieldsize; i++)
		x->val[i] = pk->val[i+1]; // +1 skips first byte
	x->val[ECDH.fieldsize+1] = 0x0;
	x->len = ECDH.fieldsize;
	// make sure y is there:
	// could be omitted in montgomery notation
	if(pk->len > ECDH.fieldsize<<1) {
		octet *y = o_new(L, ECDH.fieldsize+1); SAFE_GOTO(y, "Could not create y coordinate");
		for(i=0; i < ECDH.fieldsize; i++)
			y->val[i] = pk->val[ECDH.fieldsize+i+1]; // +1 skips first byte
		y->val[ECDH.fieldsize+1] = 0x0;
		y->len = ECDH.fieldsize;
		res = 2;
	}
end:
	o_free(L, pk);
	if(failed_msg) {
		THROW(failed_msg);
		lua_pushnil(L);
	}
	END(res);
}


/**
   Elliptic Curve Digital Signature Algorithm (ECDSA) signing
   function. This method uses the private key inside a keyring to sign
   a message, returning a signature to be used in @{keyring:verify}.

   @param kp.private @{OCTET} of a public key
   @param message string or @{OCTET} message to sign
   @function ECDH.sign(kp.private, message)
   @return table containing signature parameters octets (r,s)
   @usage
   kp = ECDH.keygen() -- generate keys or import them
   m = "Message to be signed"
   signature = ECDH.sign(kp.private, m)
   assert( ECDH.verify(kp.public, m, signature) )
*/

static int ecdh_dsa_sign(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return ecdh_guarded_sign(L, false, false);
	BEGIN();
	char *failed_msg = NULL;
	octet *k = NULL;
	const octet *sk = NULL, *m = NULL;
	sk = o_arg(L,1); SAFE_GOTO(sk, "Could not allocate secret key");
	m = o_arg(L,2); SAFE_GOTO(m, "Could not allocate message");
	// IEEE ECDSA Signature, R and S are signature on F using private
	// key S. One can either pass an RNG or have K already
	// provide. For a correct K's generation see also RFC6979, however
	// this argument is provided here mostly for testing purposes with
	// pre-calculated vectors.
	int max_size = 64;
	if(lua_isnoneornil(L, 3)) {
		// return a table
		lua_createtable(L, 0, 2);
		octet *r = o_new(L,max_size); SAFE_GOTO(r, "Could not create signture.r");
		lua_setfield(L, -2, "r");
		octet *s = o_new(L,max_size); SAFE_GOTO(s, "Could not create signature.s");
		lua_setfield(L, -2, "s");
		zenroom_t *Z = zen_get_context(L);
		(*ECDH.ECP__SP_DSA)( max_size, Z->random_generator, NULL,
							 (octet*)sk, (octet*)m, r, s);
	} else {
		k = (octet*)o_arg(L, 3); SAFE_GOTO(k, "Could not allocate ephemeral key");
		// return a table
		lua_createtable(L, 0, 2);
		octet *r = o_new(L,max_size); SAFE_GOTO(r, "Could not create signture.r");
		lua_setfield(L, -2, "r");
		octet *s = o_new(L,max_size); SAFE_GOTO(s, "Could not create signature.s");
		lua_setfield(L, -2, "s");
		(*ECDH.ECP__SP_DSA)( max_size, NULL,
							 k, (octet*)sk, (octet*)m, r, s );
	}
end:
	o_free(L, k);
	o_free(L, m);
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/**
   Elliptic Curve Digital Signature Algorithm (ECDSA) signing
   function with deterministic generation of k (see RFC6979 https://www.rfc-editor.org/rfc/rfc6979).
   This method uses the private key inside a keyring to sign
   a message, returning a signature to be used in @{keyring:verify_deterministic}.

   @param kp.private @{OCTET} of a public key
   @param message string or @{OCTET} message to sign
   @param sha int length in bytes of the digest of the SHA function
   @function ECDH.sign_deterministic(kp.private, message, sha)
   @return table containing signature parameters octets and k (r,s,k)
   @usage
   kp = ECDH.keygen() -- generate keys or import them
   m = "Message to be signed"
   sha = 32 -- This is SHA256. Also 48 = SHA384 or 64 = SHA512 may be used.
   signature = ECDH.sign_deterministic(kp.private, m, sha)
   assert( ECDH.verify_determinitsic(kp.public, m, signature, sha) )
*/
static int ecdh_dsa_sign_det(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return ecdh_guarded_sign(L, false, true);
	BEGIN();
	char *failed_msg = NULL;
	const octet *sk = NULL, *m = NULL;
	sk = o_arg(L,1); SAFE_GOTO(sk, "Could not allocate secret key");
	m = o_arg(L,2); SAFE_GOTO(m, "Could not allocate message");
	int max_size = 0;
	lua_Integer n = lua_tointegerx(L, 3, &max_size); SAFE_GOTO(max_size, "Invalid argument, number expected as third parameter");
	SAFE_GOTO(n == 32 || n == 48 || n == 64, "Invalid argument, sha input must be 32, 48 or 64");
	// return a table
	lua_createtable(L, 0, 2);
	octet *r = o_new(L, (int) n); SAFE_GOTO(r, "Could not create signautre.r");
	lua_setfield(L, -2, "r");
	octet *s = o_new(L,(int) n); SAFE_GOTO(s, "Could not create signautre.s");
	lua_setfield(L, -2, "s");
	octet *k = o_new(L, (int) n); SAFE_GOTO(k, "Could not create deterministic ephemeral key");
	(*ECDH.ECP__SP_DSA_DET)( (int) n, (octet*)sk, (octet*)m, r, s, k);
end:
	o_free(L, m);
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(2);
}

/* Same as ecdha_dsa_sign_det but input message is already hashed.
For the generation of the k parameter we use HMAC with the SHA function of corresponding length.
 */
static int ecdh_dsa_sign_det_hashed(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return ecdh_guarded_sign(L, true, true);
	BEGIN();
	char *failed_msg = NULL;
	const octet *sk = NULL, *m = NULL;
	sk = o_arg(L, 1); SAFE_GOTO(sk, "Could not allocate secret key");
	m = o_arg(L, 2); SAFE_GOTO(m, "Could not allocate message");
	int max_size;
	int parity;
	lua_Integer n = lua_tointegerx(L, 3, &max_size); SAFE_GOTO(max_size, "Invalid argument, number expected as thrid parameter");
	SAFE_GOTO(m->len == (int)n, "Invalid argument, size of input message does not match choosen sha");
	// return a table
	lua_createtable(L, 0, 2);
	octet *r = o_new(L, (int)n); SAFE_GOTO(r, "Could not create signautre.r");
	lua_setfield(L, -2, "r");
	octet *s = o_new(L, (int)n); SAFE_GOTO(s, "Could not create signautre.s");
	lua_setfield(L, -2, "s");
	// Size of a big256 used with SECP256k1
	(*ECDH.ECP__SP_DSA_DET_NOHASH)
		((int)n, (octet*)sk, (octet*)m, r, s, &parity);
	lua_pushboolean(L, parity);
end:
	o_free(L, m);
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
		lua_pushnil(L);
	}
	END(2);
}

/**
 * Sign a message directly, without taking the hash (the input in an hashed message
 * that is it is already hashed)
 * @param sk private key
 * @param m hashed message
 * @param n size of the message
 * @param k ephemeral private key (not mandatory)
 * @return[1] table with r and s (r is the x of the ephemeral public key)
 * @return[2] y of the ephemeral public key
 */
static int ecdh_dsa_sign_hashed(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return ecdh_guarded_sign(L, true, false);
	BEGIN();
	char *failed_msg = NULL;
	const octet *sk = NULL, *m = NULL, *k = NULL;
	sk = o_arg(L, 1); SAFE_GOTO(sk, "Could not allocate secret key");
	m = o_arg(L, 2); SAFE_GOTO(m, "Could not allocate message");
	// IEEE ECDSA Signature, R and S are signature on F using private
	// key S. One can either pass an RNG or have K already
	// provide. For a correct K's generation see also RFC6979, however
	// this argument is provided here mostly for testing purposes with
	// pre-calculated vectors.
	int max_size;
	int parity;
	lua_Integer n = lua_tointegerx(L, 3, &max_size); SAFE_GOTO(max_size, "Invalid argument, number expected as third parameter");
	SAFE_GOTO(m->len == (int)n, "Invalid argument, size of input message does not match choosen sha");
	if(lua_isnoneornil(L, 4)) {
		// return a table
		lua_createtable(L, 0, 2);
		octet *r = o_new(L, (int)n); SAFE_GOTO(r, "Could not create signautre.r");
		lua_setfield(L, -2, "r");
		octet *s = o_new(L, (int)n); SAFE_GOTO(s, "Could not create signautre.s");
		lua_setfield(L, -2, "s");
		// Size of a big256 used with SECP256k1
		zenroom_t *Z = zen_get_context(L);
		(*ECDH.ECP__SP_DSA_NOHASH)
			((int)n, Z->random_generator, NULL,
			 (octet*)sk, (octet*)m, r, s, &parity);
	} else {
		k = (octet*)o_arg(L, 4); SAFE_GOTO(k, "Could not allocate ephemeral key");
		// return a table
		lua_createtable(L, 0, 2);
		octet *r = o_new(L, (int)n); SAFE_GOTO(r, "Could not create signautre.r");
		lua_setfield(L, -2, "r");
		octet *s = o_new(L, (int)n); SAFE_GOTO(s, "Could not create signautre.s");
		lua_setfield(L, -2, "s");
		// Size of a big256 used with SECP256k1
		(*ECDH.ECP__SP_DSA_NOHASH)
			((int)n, NULL, (octet*)k, (octet*)sk, (octet*)m, r, s, &parity);
	}
	lua_pushboolean(L, parity);
end:
	o_free(L, k);
	o_free(L, m);
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
		lua_pushnil(L);
	}
	END(2);
}

// Internal function: sometimes signatures come into a serialized form
// while r and s may be each 31 bytes long, so we end up with 63 byte
// sized signatures and more seldomly with 62 (at least theoretical,
// never seen one) so we try all possible combinations since the
// serialization does not say where one ends and the other continues.
HEDLEY_WARN_UNUSED_RESULT
HEDLEY_NON_NULL(1, 2, 3)
int verify64_with_partition_attempts
	(const octet *pk, const octet *m,
	 const octet* input, octet* left, octet* right) {
    // validate input size (62-64 bytes)
    if (!input || input->len < 62 || input->len > 64)
        return 0;
    // possible partition combinations to try (left, right)
    const int splits[][2] = {
        {32, 32}, {31, 33}, {33, 31},  // For 64-byte input
		{31, 32}, {32, 31},            // For 63-byte input
        {31, 31}, {30, 32}, {32, 30}   // For 62-byte input
    };
    for (size_t i = 0; i < sizeof(splits)/sizeof(splits[0]); i++) {
        int l = splits[i][0];
        int r = splits[i][1];
        // skip impossible splits for current input size
        if (l + r != input->len) continue;
        // validate partition sizes (30-32 bytes)
        if ((l >= 30 && l <= 32) && (r >= 30 && r <= 32)) {
            memcpy(left->val, input->val, l);
            memcpy(right->val, input->val + l, r);
            left->len = l;
            right->len = r;
			int res = (*ECDH.ECP__VP_DSA)
				(64, (octet*)pk, (octet*)m, left, right);
			if(res>=0) return 1;
        }
    }
    return 0;
}

/**
   Elliptic Curve Digital Signature Algorithm (ECDSA) verification
   function. This method uses the public key inside a keyring to verify
   a message, returning true or false. The signature parameters are
   returned as 'r' and 's' in this same order by @{keyring:sign}.

   @param message the message whose signature has to be verified
   @param signature the signature table returned by @{keyring:sign}
   @function ECDH.verify(kp.public, message,signature)
   @return true if the signature is OK, or false if not.
   @see ECDH.sign
*/
static int ecdh_dsa_verify(lua_State *L) {
	BEGIN();
	// IEEE1363 ECDSA Signature Verification. Signature C and D on F
	// is verified using public key W
	char *failed_msg = NULL;
	octet *left = NULL, *right = NULL, *r = NULL, *s = NULL;
	const octet *pk = NULL, *m=NULL;
	pk = o_arg(L, 1); SAFE_GOTO(pk, "Could not allocate public key");
	m = o_arg(L, 2); SAFE_GOTO(m, "Could not allocate message");
	if(lua_type(L, 3) == LUA_TUSERDATA) {
		r = (octet *)o_arg(L, 3); SAFE_GOTO(r, "Could not allocate signature");
		SAFE_GOTO(r->len >= 62 && r->len <= 64, "Invalid argument, concatenated signature must be 62, 63 or 64 bytes long")
		left = o_alloc(L, 32); SAFE_GOTO(left, "Could not allocate first part of signautre");
		right = o_alloc(L, 32); SAFE_GOTO(left, "Could not allocate second part of signautre");
		int res = verify64_with_partition_attempts(pk, m, r, left, right);
		if(res) lua_pushboolean(L, 1);
		else    lua_pushboolean(L, 0);
		goto end;
	} else if(lua_type(L, 3) == LUA_TTABLE) {
		lua_getfield(L, 3, "r");
		lua_getfield(L, 3, "s"); // -2 stack
		r = (octet *)o_arg(L, -2); SAFE_GOTO(r, "Could not allocate signature.r");
		s = (octet *)o_arg(L, -1); SAFE_GOTO(s, "Could not allocate signautre.s");
	} else {
		failed_msg = "signature argument invalid";
		goto end;
	}
	int max_size = 64;
	int res = (*ECDH.ECP__VP_DSA)(max_size, (octet*)pk, (octet*)m, r, s);
	if(res <0) // ECDH_INVALID in milagro/include/ecdh.h.in (!?!)
		// TODO: maybe suggest fixing since there seems to be
		// no criteria between ERROR (used in the first check
		// in VP_SDA) and INVALID (in the following two
		// checks...)
		lua_pushboolean(L, 0);
	else
		lua_pushboolean(L, 1);
end:
	o_free(L, left);
	o_free(L, right);
	o_free(L, s);
	o_free(L, r);
	o_free(L, m);
	o_free(L, pk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/**
   Elliptic Curve Digital Signature Algorithm (ECDSA) verification
   function. The main difference between ecdh_dsa_verify and this function
   is that here we also consider the input parameter sha int.
   This method uses the public key inside a keyring to verify
   a message, returning true or false. The signature parameters are
   returned as 'r' and 's' in this same order by @{keyring:sign_deterministic}.

   @param message the message whose signature has to be verified
   @param signature the signature table returned by @{keyring:sign_deterministic}
   @param sha int length in bytes of the digest of the SHA function
   @function ECDH.verify_deterministic(kp.public, message, signature, sha)
   @return true if the signature is OK, or false if not.
   @see ECDH.sign_deterministic
*/
static int ecdh_dsa_verify_det(lua_State *L) {
	BEGIN();
	// IEEE1363 ECDSA Signature Verification. Signature C and D on F
	// is verified using public key W
	char *failed_msg = NULL;
	octet *r = NULL, *s = NULL;
	const octet *pk = NULL, *m = NULL;
	pk = o_arg(L, 1); SAFE_GOTO(pk, "Could not allocate public key");
	m = o_arg(L, 2); SAFE_GOTO(m, "Could not allocate message");
	if(lua_type(L, 3) == LUA_TTABLE) {
		lua_getfield(L, 3, "r");
		lua_getfield(L, 3, "s"); // -2 stack
		r = (octet*)o_arg(L, -2); SAFE_GOTO(r, "Could not allocate signature.r");
		s = (octet*)o_arg(L, -1); SAFE_GOTO(s, "Could not allocate signautre.s");
	} else {
		failed_msg = "signature argument invalid: not a table";
		goto end;
	}
	int max_size = 0;
	lua_Integer n = lua_tointegerx(L, 4, &max_size); SAFE_GOTO(max_size, "Invalid argument, expected number as fourth input");
	int res = (*ECDH.ECP__VP_DSA)((int) n, (octet*)pk, (octet*)m, r, s);
	if(res <0) // ECDH_INVALID in milagro/include/ecdh.h.in (!?!)
		// TODO: maybe suggest fixing since there seems to be
		// no criteria between ERROR (used in the first check
		// in VP_SDA) and INVALID (in the following two
		// checks...)
		lua_pushboolean(L, 0);
	else
		lua_pushboolean(L, 1);
end:
	o_free(L, s);
	o_free(L, r);
	o_free(L, m);
	o_free(L, pk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

static int ecdh_dsa_verify_hashed(lua_State *L) {
	BEGIN();
	// IEEE1363 ECDSA Signature Verification. Signature C and D on F
	// is verified using public key W
	char *failed_msg = NULL;
	octet *r = NULL, *s = NULL;
	const octet *pk = NULL, *m = NULL;
	pk = o_arg(L, 1); SAFE_GOTO(pk, "Could not allocate public key");
	m = o_arg(L, 2); SAFE_GOTO(m, "Could not allocate message");
	if(lua_type(L, 3) == LUA_TTABLE) {
		lua_getfield(L, 3, "r");
		lua_getfield(L, 3, "s"); // -2 stack
		r = (octet*)o_arg(L, -2); SAFE_GOTO(r, "Could not allocate signautre.r");
		s = (octet*)o_arg(L, -1); SAFE_GOTO(s, "Could not allocate signautre.s");
	} else {
		failed_msg = "signature argument invalid: not a table";
		goto end;
	}
	int max_size = 0;
	lua_Integer n = lua_tointegerx(L, 4, &max_size); SAFE_GOTO(max_size, "Invalid argument, number expected as third parameter");
	SAFE_GOTO(m->len == (int)n, "Invalid argument, size of input message does not match the choosen sha");
	int res = (*ECDH.ECP__VP_DSA_NOHASH)
		((int)n, (octet*)pk, (octet*)m, r, s);
	if(res <0) // ECDH_INVALID in milagro/include/ecdh.h.in (!?!)
		// TODO: maybe suggest fixing since there seems to be
		// no criteria between ERROR (used in the first check
		// in VP_SDA) and INVALID (in the following two
		// checks...)
		lua_pushboolean(L, 0);
	else
		lua_pushboolean(L, 1);
end:
	o_free(L, s);
	o_free(L, r);
	o_free(L, m);
	o_free(L, pk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/**
   Order of the curve underlying the ECDH implementation


   @function ECDH.order()
   @return BIG with the order
*/
static int ecdh_order(lua_State *L) {
	BEGIN();
	SAFE(ECDH.order && ECDH.mod_size > 0, "ECDH order not implemented");
	big *o = big_new(L); SAFE(o, CREATE_BIG_ERR);
	big_init(L,o);
	BIG_fromBytesLen(o->val, ECDH.order, ECDH.mod_size);
	END(1);
}

/**
   Modulus of the curve underlying the ECDH implementation

   @function ECDH.prime()
   @return BIG with the modulus
*/
static int ecdh_prime(lua_State *L) {
	BEGIN();
	SAFE(ECDH.prime && ECDH.mod_size > 0, "ECDH modulus not implemented");
	big *p = big_new(L); SAFE(p, CREATE_BIG_ERR);
	big_init(L,p);
	BIG_fromBytesLen(p->val, ECDH.prime, ECDH.mod_size);
	END(1);
}

/**
   Cofactor of the curve underlying the ECDH implementation

   @function ECDH.cofactor()
   @return int with the cofactor
*/
static int ecdh_cofactor(lua_State *L) {
	BEGIN();
	SAFE(ECDH.cofactor, "ECDH cofactor not implemented");
	lua_pushinteger(L, ECDH.cofactor);
	END(1);
}

/**
   Elliptic Curve Digital Signature Algorithm (ECDSA) recovery function.
   This method is intended to be used over all the possible point (x,y)
   that create the ephemeral public key of the signature, i.e.
   x can be equal to r+j*n where j is in [0,..,h] (h cofactor of the curve),
   n is the order of the curve and r is the first component of the signature.
   While y is uniquely identified by its parity.
   This method, if it exists, will output a public key Q for which (r, s)
   is a valid signature on the hashed message m.

   @param x the x coordinate of the ephemeral public key
   @param y_parity parity of y coordinate of the ephemeral public key
   @param m hashed message
   @param sig the signature (r,s)
   @return[1] the recoverd public key in a compressed form
   @return[2] 1 if the above public key is valid, 0 otherwise
*/
static int ecdh_dsa_recovery(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	octet *r = NULL, *s = NULL;
	const octet *x = NULL, *m = NULL;
	x = o_arg(L, 1); SAFE_GOTO(x, "Could not allocate x-coordinate");
	int i;
	lua_Integer y = lua_tointegerx(L, 2, &i); SAFE_GOTO(i, "Invalid argument, parity of y coordinate has to be a integer");
	m = o_arg(L, 3); SAFE_GOTO(m, "Could not allocate message");
	if(lua_type(L, 4) == LUA_TTABLE) {
		lua_getfield(L, 4, "r");
		lua_getfield(L, 4, "s");
		r = (octet*) o_arg(L, -2); SAFE_GOTO(r, "Could not allocate signautre.r");
		s = (octet*) o_arg(L, -1); SAFE_GOTO(s, "Could not allocate signautre.s");
	} else {
		failed_msg = "Invalid argument, signature must be a table";
		goto end;
	}
	octet *pk = o_new(L, ECDH.fieldsize*2 +1); SAFE_GOTO(pk, "Could not create public key");
	lua_pushboolean(L, !(*ECDH.ECP__PUBLIC_KEY_RECOVERY)
					((octet*)x, (int)y, (octet*)m, r, s, pk));
end:
	o_free(L, s);
	o_free(L, r);
	o_free(L, m);
	o_free(L, x);
	if(failed_msg) {
		THROW(failed_msg);
		lua_pushnil(L);
	}
	END(2);
}

extern int ecdh_add(lua_State *L);

int luaopen_ecdh(lua_State *L) {
	(void)L;
	const struct luaL_Reg ecdh_class[] = {
		{"keygen",ecdh_keygen},
		{"pubgen",ecdh_pubgen},
		{"is_guarded_key",ecdh_is_guarded_key},
		{"order",ecdh_order},
		{"prime",ecdh_prime},
		{"cofactor",ecdh_cofactor},
		{"session", ecdh_session},
		{"seal", ecdh_guarded_seal}, {"open", ecdh_guarded_open},
		{"checkpub", ecdh_pubcheck},
		{"pubcheck", ecdh_pubcheck},
		{"validate", ecdh_pubcheck},
		{"sign", ecdh_dsa_sign},
		{"verify", ecdh_dsa_verify},
		{"sign_deterministic", ecdh_dsa_sign_det},
		{"sign_det_hashed", ecdh_dsa_sign_det_hashed},
		{"verify_deterministic", ecdh_dsa_verify_det},
		{"sign_hashed", ecdh_dsa_sign_hashed},
		{"verify_hashed", ecdh_dsa_verify_hashed},
		{"recovery", ecdh_dsa_recovery},
		{"public_xy", ecdh_pub_xy},
		{"pubxy", ecdh_pub_xy},
		{"add", ecdh_add},
		{NULL,NULL}};
	const struct luaL_Reg ecdh_methods[] = {
		{NULL,NULL}
	 };

	ecdh_init(L, &ECDH);

	zen_add_class(L, "ecdh", ecdh_class, ecdh_methods);
	return 1;
}
