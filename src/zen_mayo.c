#include <zenroom.h>
#include <zen_error.h>
#include <zen_memory.h>
#include <lua_functions.h>
#include <zen_octet.h>
#include <zen_keyring_guard.h>

// MAYO parameters and build configuration
#define MAYO_VARIANT MAYO_5
#define MAYO_BUILD_TYPE_REF 1

#include "api.h"
#include "mayo.h"

struct mayo_guarded_key {
	zenroom_t *vm;
	const octet *message;
	octet *output;
	bool appended;
};

static bool mayo_use_guarded_key(void *context, const unsigned char *key, size_t length,
				 const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct mayo_guarded_key *args = context;
	(void)second;
	if(length != CRYPTO_SECRETKEYBYTES || second_len) return false;
	unsigned char *output = (unsigned char *)args->output->val;
	if(!args->message) {
		if(mayo_derive_cpk_workspace(NULL, output, key, scratch) != MAYO_OK) return false;
		args->output->len = CRYPTO_PUBLICKEYBYTES;
		return true;
	}
	if(zen_rng_fill(args->vm, scratch, PARAM_salt_bytes(NULL)) != 0) return false;
	size_t written = 0;
	const unsigned char *message = (const unsigned char *)args->message->val;
	const size_t mlen = args->message->len;
	if(mayo_sign_workspace(NULL, output, &written, message, mlen, key, scratch,
				scratch + SALT_BYTES_MAX) != MAYO_OK || written != CRYPTO_BYTES) return false;
	if(args->appended) {
		memcpy(output + written, message, mlen);
		written += mlen;
	}
	args->output->len = written;
	return true;
}

static int mayo_guarded_operation(lua_State *L, bool sign, bool appended) {
	octet *message = sign ? o_arg(L, 2) : NULL;
	if(sign && !message) return luaL_error(L, "Could not read the MAYO signing message");
	size_t size = sign ? CRYPTO_BYTES : CRYPTO_PUBLICKEYBYTES;
	if(appended) size += message->len;
	octet *output = size <= MAX_OCTET ? o_new(L, size) : NULL;
	const struct zen_keyring_operation operation = {
		1U << ZEN_KEYRING_MAYO, ZEN_KEYRING_VALUE,
		sign ? mayo_sign_workspace_bytes() + SALT_BYTES_MAX : mayo_public_workspace_bytes(),
		mayo_use_guarded_key
	};
	enum zen_keyring_result result = ZEN_KEYRING_UNAVAILABLE;
	if(output) {
		struct mayo_guarded_key args = { zen_get_context(L), message, output, appended };
		result = sign ? zen_keyring_ref_run(L, 1, &operation, &args) :
				zen_keyring_ref_run_public(L, 1, &operation, &args);
	}
	o_free(L, message);
	if(result != ZEN_KEYRING_OK) return luaL_error(L, "Guarded MAYO operation failed (%d)", result);
	return 1;
}

static int zen_mayo_secgen(lua_State *L) {
	BEGIN();
	zenroom_t *Z = zen_get_context(L);
	register const size_t sksize = CRYPTO_SECRETKEYBYTES; 
	octet *sk = o_new(L, sksize); SAFE(sk, "Could not create secret key");
	SAFE(zen_rng_fill(Z, sk->val, sksize) == 0, "Random generator unavailable");
	sk->len = sksize;
	END(1);
}

static int zen_mayo_pubgen(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return mayo_guarded_operation(L, false, false);
	BEGIN();
	char *failed_msg = NULL;
	octet *pk = NULL;
	const octet *sk = NULL;
	sk = o_arg(L, 1); SAFE_GOTO(sk, "Could not allocate secret key");
	SAFE_GOTO(sk->len == CRYPTO_SECRETKEYBYTES, "Invalid size for MAYO_5 secret key");
	pk = o_new(L, CRYPTO_PUBLICKEYBYTES); SAFE_GOTO(pk, "Could not create public key");
	pk->len = CRYPTO_PUBLICKEYBYTES;

	// params = NULL if compiling with ENABLE_PARAMS_DYNAMIC off (static)
	mayo_derive_cpk(NULL, (unsigned char*)pk->val, (const unsigned char*)sk->val);
end:
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

// For generating directly the keypair (as in Dilithium)
// static int zen_mayo_keygen(lua_State *L) {
//     BEGIN();
//     char *failed_msg = NULL;
//     lua_createtable(L, 0, 2);
	
//     int sk_len = CRYPTO_SECRETKEYBYTES; 
//     int pk_len = CRYPTO_PUBLICKEYBYTES;

//     octet *private = o_new(L, sk_len); SAFE_GOTO(private, "Could not create private key");
//     lua_setfield(L, -2, "private");
//     octet *public = o_new(L, pk_len); SAFE_GOTO(public, "Could not create public key");
//     lua_setfield(L, -2, "public");

//     crypto_sign_keypair((unsigned char*)public->val, (unsigned char*)private->val);
//     public->len = pk_len;
//     private->len = sk_len;

// end:
//     if(failed_msg) {
//         THROW(failed_msg);
//     }
//     END(1);
// }

static int zen_mayo_sign(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return mayo_guarded_operation(L, true, false);
	BEGIN();
	char *failed_msg = NULL;
	const octet *sk = NULL, *m = NULL;
	sk = o_arg(L, 1); SAFE_GOTO(sk, "Could not allocate secret key");
	SAFE_GOTO(sk->len == CRYPTO_SECRETKEYBYTES, "Invalid size for MAYO_5 secret key");
	m = o_arg(L, 2); SAFE_GOTO(m, "Could not allocate message");
	octet *sig = o_new(L, CRYPTO_BYTES); SAFE_GOTO(sig, "Could not create signature");
	unsigned char randomizer[SALT_BYTES_MAX];
	zenroom_t *Z = zen_get_context(L);
	SAFE_GOTO(zen_rng_fill(Z, randomizer, PARAM_salt_bytes(NULL)) == 0, "Random generator unavailable");
	SAFE_GOTO(
		!mayo_sign_signature_with_randomizer(NULL,
			(unsigned char*)sig->val,
			(size_t*)&sig->len,
			(unsigned char*)m->val, m->len,
			(unsigned char*)sk->val, randomizer
		) || sig->len <= 0,
		"Could not sign the message"
	);
end:
	zen_memory_zero(randomizer, sizeof(randomizer));
	o_free(L, m);
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

static int zen_mayo_signature_pubcheck(lua_State *L) {
	BEGIN();
	const octet *pk = o_arg(L, 1); SAFE(pk, "Could not allocate public key");
	if(pk->len == CRYPTO_PUBLICKEYBYTES)
		lua_pushboolean(L, 1);
	else
		lua_pushboolean(L, 0);
	o_free(L, pk);
	END(1);
}

static int zen_mayo_signed_message(lua_State *L) {
	if(zen_keyring_is_ref(L, 1)) return mayo_guarded_operation(L, true, true);
	BEGIN();
	char *failed_msg = NULL;
	const octet *sk = NULL, *m = NULL;
	sk = o_arg(L, 1); SAFE_GOTO(sk, "Could not allocate secret key");
	SAFE_GOTO(sk->len == CRYPTO_SECRETKEYBYTES, "Invalid size for MAYO_5 secret key");
	m = o_arg(L, 2); SAFE_GOTO(m, "Could not allocate message");
	octet *sig = o_new(L, CRYPTO_BYTES + m->len); SAFE_GOTO(sig, "Could not create signature");
	unsigned char randomizer[SALT_BYTES_MAX];
	zenroom_t *Z = zen_get_context(L);
	SAFE_GOTO(zen_rng_fill(Z, randomizer, PARAM_salt_bytes(NULL)) == 0, "Random generator unavailable");
	SAFE_GOTO(
		!mayo_sign_signature_with_randomizer(NULL,
			(unsigned char*)sig->val,
			(size_t*)&sig->len,
			(unsigned char*)m->val, m->len,
			(unsigned char*)sk->val, randomizer
		) || sig->len <= 0,
		"Could not sign the message"
	);
	SAFE_GOTO(sig->len == CRYPTO_BYTES, "Invalid MAYO signature size");
	memcpy(sig->val + sig->len, m->val, m->len);
	sig->len += m->len;
end:
	zen_memory_zero(randomizer, sizeof(randomizer));
	o_free(L, m);
	o_free(L, sk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

static int zen_mayo_verified_message(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const octet *pk = NULL, *sm = NULL;
	pk = o_arg(L, 1); SAFE_GOTO(pk, "Could not allocate public key");
	SAFE_GOTO(pk->len == CRYPTO_PUBLICKEYBYTES, "Invalid size for MAYO_5 public key");
	sm = o_arg(L, 2); SAFE_GOTO(sm, "Could not allocate signed message");
	octet *msg = o_new(L, sm->len); SAFE_GOTO(msg, "Could not create message");
	int result = crypto_sign_open(
		(unsigned char*)msg->val,
		(size_t*)&msg->len,
		(unsigned char*)sm->val, sm->len,
		(unsigned char*)pk->val) == 0
		&& msg->len > 0;
	if(!result) {
		lua_pushboolean(L, 0);
	}
end:
	o_free(L, sm);
	o_free(L, pk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

static int zen_mayo_verify(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const octet *pk = NULL, *sig = NULL, *m = NULL;
	pk = o_arg(L, 1); SAFE_GOTO(pk, "Could not allocate public key");
	SAFE_GOTO(pk->len == CRYPTO_PUBLICKEYBYTES, "Invalid size for MAYO_5 public key");
	sig = o_arg(L, 2); SAFE_GOTO(sig, "Could not allocate signature");
	m = o_arg(L, 3); SAFE_GOTO(m, "Could not allocate message");
	int result = crypto_sign_verify(
		(unsigned char*)sig->val,
		(size_t)sig->len,
		(unsigned char*)m->val, m->len,
		(unsigned char*)pk->val
	);
	lua_pushboolean(L, result == 0);
end:
	o_free(L, m);
	o_free(L, sig);
	o_free(L, pk);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

static int zen_mayo_signature_len(lua_State *L){
	BEGIN();
	lua_pushinteger(L, CRYPTO_BYTES);
	END(1);
}

static int zen_mayo_signature_check(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const octet *sign = o_arg(L, 1); SAFE_GOTO(sign, "Could not allocate signature");
	if(sign->len == CRYPTO_BYTES)
		lua_pushboolean(L, 1);
	else
		lua_pushboolean(L, 0);
end:
	o_free(L, sign);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

int luaopen_mayo(lua_State *L) {
	const struct luaL_Reg mayo_class[] = {
		{"keygen", zen_mayo_secgen},
		{"secgen", zen_mayo_secgen},
		{"pubgen", zen_mayo_pubgen},
		{"pubcheck", zen_mayo_signature_pubcheck},
		{"checkpub", zen_mayo_signature_pubcheck},
		{"sign", zen_mayo_sign},
		{"verify", zen_mayo_verify},
		{"signed_msg", zen_mayo_signed_message},
		{"verified_msg", zen_mayo_verified_message},
		{"signature_len", zen_mayo_signature_len},
		{"signature_check", zen_mayo_signature_check},
		{NULL, NULL}
	};
	
	const struct luaL_Reg mayo_methods[] = {
		{NULL, NULL}
	};

	zen_add_class(L, "mayo", mayo_class, mayo_methods);
	return 1;
}
