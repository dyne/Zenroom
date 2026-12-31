/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <zen_keyring_producers.h>
#include <zen_keyring_ingress.h>

#ifndef ARCH_CORTEX
#include <ed25519.h>
#include <p256-m.h>
#include <pqclean/fips202.h>
#include <pqclean/dilithium2/api.h>
#include <pqclean/kyber512/api.h>
#include <pqclean/ml-dsa-44/api.h>
#include <pqclean/sntrup761/api.h>
#include <zen_ecp_factory.h>
#include <zen_keyring_rng.h>

extern size_t mlkem512_keypair_workspace_bytes(void);
extern int mlkem512_keypair_workspace(uint8_t *pk, uint8_t *sk, const uint8_t *coins,
				      void *workspace);

struct random_key {
	zenroom_t *vm;
	size_t length;
	enum zen_keyring_type type;
};

static bool write_random_key(void *context, unsigned char *first, unsigned char *second,
			     unsigned char *scratch) {
	const struct random_key *random = context;
	(void)second;
	(void)scratch;
	return zen_rng_fill(random->vm, first, random->length) == 0;
}

static bool write_es256_key(void *context, unsigned char *first, unsigned char *second,
			    unsigned char *scratch) {
	const struct random_key *random = context;
	(void)second;
	return p256_gen_private(random->vm, first, (struct p256_private_work *)scratch) == P256_SUCCESS;
}

static bool write_schnorr_key(void *context, unsigned char *first, unsigned char *second,
			      unsigned char *scratch) {
	const struct random_key *random = context;
	BIG_256_28 *value = (BIG_256_28 *)scratch;
	(void)second;
	do {
		if(zen_rng_fill(random->vm, first, random->length) != 0) return false;
		BIG_256_28_fromBytesLen(*value, (char *)first, MODBYTES_256_28);
	} while(BIG_256_28_iszilch(*value) ||
		BIG_256_28_comp(*value, (chunk *)CURVE_Order_SECP256K1) >= 0);
	return true;
}

static bool write_fsp_key(void *context, unsigned char *first, unsigned char *second,
			  unsigned char *scratch) {
	const struct random_key *random = context;
	BIG *value = (BIG *)scratch;
	(void)second;
	do {
		if(zen_rng_fill(random->vm, first, random->length) != 0) return false;
		BIG_fromBytesLen(*value, (char *)first, (int)random->length);
	} while(BIG_iszilch(*value) || BIG_comp(*value, (chunk *)CURVE_Order) >= 0);
	return true;
}

struct secp_key_workspace {
	BIG_256_28 value;
	DBIG_256_28 work[3];
};

static bool write_ecdh_key(void *context, unsigned char *first, unsigned char *second,
			   unsigned char *scratch) {
	const struct random_key *random = context;
	struct secp_key_workspace *state = (struct secp_key_workspace *)scratch;
	BIG_256_28 order;
	(void)second;
	BIG_256_28_rcopy(order, CURVE_Order_SECP256K1);
	if(!zen_rng_secp_scalar(random->vm, state->value, order, state->work)) return false;
#ifdef AES_S
	BIG_256_28_mod2m(state->value, 2 * AES_S);
#endif
	BIG_256_28_toBytes_consume((char *)first, state->value);
	return true;
}

struct big_key_workspace {
	BIG value;
	DBIG work[3];
};

static bool write_big_key(void *context, unsigned char *first, unsigned char *second,
			  unsigned char *scratch) {
	const struct random_key *random = context;
	struct big_key_workspace *state = (struct big_key_workspace *)scratch;
	BIG order;
	BIG_rcopy(order, CURVE_Order);
	if(!zen_rng_curve_scalar(random->vm, state->value, order, state->work)) return false;
	BIG_toBytes_consume((char *)first, state->value);
	if(second) {
		if(!zen_rng_curve_scalar(random->vm, state->value, order, state->work)) return false;
		BIG_toBytes_consume((char *)second, state->value);
	}
	return true;
}

enum { BBS_SEED_BYTES = 32, BBS_EXPAND_BYTES = 48, DILITHIUM_SEED_BYTES = 32,
       KYBER_SEED_BYTES = 64, MLDSA_SEED_BYTES = 32, MLKEM_SEED_BYTES = 64,
       MLKEM512_PUBLIC_BYTES = 800, MLKEM512_PRIVATE_BYTES = 1632, SHA256_BYTES = 32,
       SHA256_BLOCK_BYTES = 64 };

struct bbs_key_workspace {
	struct big_key_workspace scalar;
	union {
		hash256 sha256;
		uint64_t shake256[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
	} hash;
	unsigned char seed[BBS_SEED_BYTES];
	unsigned char expanded[2 * SHA256_BYTES];
	unsigned char b0[SHA256_BYTES];
};

static void bbs_xmd_suffix(hash256 *hash, unsigned char block, const char *dst, size_t dst_len) {
	HASH256_process(hash, block);
	for(size_t i = 0; i < dst_len; i++) HASH256_process(hash, (unsigned char)dst[i]);
	HASH256_process(hash, (unsigned char)dst_len);
}

static void expand_bbs_xmd(struct bbs_key_workspace *state) {
	/* BBS uses XMD with a 48-byte output and an empty key_info. */
	static const char dst[] = "BBS_BLS12381G1_XMD:SHA-256_SSWU_RO_KEYGEN_DST_";
	hash256 *hash = &state->hash.sha256;
	HASH256_init(hash);
	for(size_t i = 0; i < SHA256_BLOCK_BYTES; i++) HASH256_process(hash, 0);
	for(size_t i = 0; i < BBS_SEED_BYTES; i++) HASH256_process(hash, state->seed[i]);
	HASH256_process(hash, 0);
	HASH256_process(hash, 0);
	HASH256_process(hash, 0);
	HASH256_process(hash, BBS_EXPAND_BYTES);
	bbs_xmd_suffix(hash, 0, dst, sizeof(dst) - 1);
	HASH256_hash(hash, (char *)state->b0);

	for(size_t i = 0; i < SHA256_BYTES; i++) HASH256_process(hash, state->b0[i]);
	bbs_xmd_suffix(hash, 1, dst, sizeof(dst) - 1);
	HASH256_hash(hash, (char *)state->expanded);

	for(size_t i = 0; i < SHA256_BYTES; i++)
		HASH256_process(hash, state->b0[i] ^ state->expanded[i]);
	bbs_xmd_suffix(hash, 2, dst, sizeof(dst) - 1);
	HASH256_hash(hash, (char *)state->expanded + SHA256_BYTES);
}

static void expand_bbs_xof(struct bbs_key_workspace *state) {
	static const unsigned char dst[] = "BBS_BLS12381G1_XOF:SHAKE-256_SSWU_RO_KEYGEN_DST_";
	static const unsigned char lengths[] = { 0, 0, 0, BBS_EXPAND_BYTES };
	static const unsigned char dst_len = sizeof(dst) - 1;
	shake256incctx hash = { .ctx = state->hash.shake256 };
	shake256_inc_ctx_reset(&hash);
	shake256_inc_absorb(&hash, state->seed, sizeof(state->seed));
	shake256_inc_absorb(&hash, lengths, sizeof(lengths));
	shake256_inc_absorb(&hash, dst, dst_len);
	shake256_inc_absorb(&hash, &dst_len, 1);
	shake256_inc_finalize(&hash);
	shake256_inc_squeeze(state->expanded, BBS_EXPAND_BYTES, &hash);
}

static bool write_bbs_key(void *context, unsigned char *first, unsigned char *second,
			  unsigned char *scratch) {
	const struct random_key *random = context;
	struct bbs_key_workspace *state = (struct bbs_key_workspace *)scratch;
	BIG order;
	(void)second;
	if(zen_rng_fill(random->vm, state->seed, sizeof(state->seed)) != 0) return false;
	if(random->type == ZEN_KEYRING_BBS_SHAKE) expand_bbs_xof(state);
	else expand_bbs_xmd(state);
	BIG_rcopy(order, CURVE_Order);
	BIG_dfromBytesLen(state->scalar.work[0], (char *)state->expanded, BBS_EXPAND_BYTES);
	BIG_dmod_workspace(state->scalar.value, state->scalar.work[0], order,
			   state->scalar.work[1], state->scalar.work[2]);
	BIG_toBytes_consume((char *)first, state->scalar.value);
	return true;
}

static bool write_dilithium_key(void *context, unsigned char *first, unsigned char *second,
				unsigned char *scratch) {
	const struct random_key *random = context;
	unsigned char public[PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_PUBLICKEYBYTES];
	(void)second;
	return zen_rng_fill(random->vm, scratch, DILITHIUM_SEED_BYTES) == 0 &&
	       PQCLEAN_DILITHIUM2_CLEAN_crypto_sign_keypair_workspace(public, first, scratch,
								     scratch + DILITHIUM_SEED_BYTES) == 0;
}

static bool write_kyber_key(void *context, unsigned char *first, unsigned char *second,
			    unsigned char *scratch) {
	const struct random_key *random = context;
	unsigned char public[PQCLEAN_KYBER512_CLEAN_CRYPTO_PUBLICKEYBYTES];
	(void)second;
	return zen_rng_fill(random->vm, scratch, KYBER_SEED_BYTES) == 0 &&
	       PQCLEAN_KYBER512_CLEAN_crypto_kem_keypair_workspace(public, first, scratch,
								 scratch + KYBER_SEED_BYTES) == 0;
}

static bool write_mldsa_key(void *context, unsigned char *first, unsigned char *second,
			    unsigned char *scratch) {
	const struct random_key *random = context;
	unsigned char public[pqcrystals_dilithium2_PUBLICKEYBYTES];
	(void)second;
	return zen_rng_fill(random->vm, scratch, MLDSA_SEED_BYTES) == 0 &&
	       pqcrystals_ml_dsa_44_zen_keypair_workspace(public, first, scratch,
							     scratch + MLDSA_SEED_BYTES) == 0;
}

static bool write_ntrup_key(void *context, unsigned char *first, unsigned char *second,
			    unsigned char *scratch) {
	const struct random_key *random = context;
	unsigned char public[PQCLEAN_SNTRUP761_CLEAN_CRYPTO_PUBLICKEYBYTES];
	(void)second;
	return PQCLEAN_SNTRUP761_CLEAN_crypto_kem_keypair_workspace(public, first,
			zen_rng_callback_fill, random->vm, scratch) == 0;
}

static bool write_mlkem_key(void *context, unsigned char *first, unsigned char *second,
			    unsigned char *scratch) {
	const struct random_key *random = context;
	unsigned char public[MLKEM512_PUBLIC_BYTES];
	(void)second;
	return zen_rng_fill(random->vm, scratch, MLKEM_SEED_BYTES) == 0 &&
	       mlkem512_keypair_workspace(public, first, scratch, scratch + MLKEM_SEED_BYTES) == 0;
}

enum { RSA_COMPONENT_BYTES = MODBYTES_512_29 * HFLEN_4096 };

struct rsa_key_workspace {
	rsa_private_key_4096 private;
	RSA_4096_key_workspace arithmetic;
};

static bool write_rsa_key(void *context, unsigned char *first, unsigned char *second,
			  unsigned char *scratch) {
	const struct random_key *random = context;
	const size_t alignment = _Alignof(struct rsa_key_workspace);
	const uintptr_t aligned = ((uintptr_t)scratch + alignment - 1) & ~(uintptr_t)(alignment - 1);
	struct rsa_key_workspace *work = (struct rsa_key_workspace *)aligned;
	rsa_public_key_4096 public;
	(void)second;
	if(!zen_rng_rsa_keypair(random->vm, &work->private, &public, &work->arithmetic)) return false;
	BIG_512_29 *components[] = { work->private.p, work->private.q, work->private.dp,
				    work->private.dq, work->private.c };
	octet output = { .max = RSA_COMPONENT_BYTES, .val = (char *)first };
	for(size_t i = 0; i < sizeof(components) / sizeof(*components); i++) {
		FF_4096_toOctet_consume(&output, components[i], HFLEN_4096);
		output.val += RSA_COMPONENT_BYTES;
	}
	return true;
}

static const struct zen_keyring_generator generators[ZEN_KEYRING_TYPE_COUNT] = {
	[ZEN_KEYRING_ECDH] = { ZEN_KEYRING_ECDH, MODBYTES_256_28, 0,
			      sizeof(struct secp_key_workspace), write_ecdh_key },
	[ZEN_KEYRING_ES256] = { ZEN_KEYRING_ES256, 32, 0, sizeof(struct p256_private_work),
			       write_es256_key },
	[ZEN_KEYRING_CREDENTIAL] = { ZEN_KEYRING_CREDENTIAL, MODBYTES, 0,
				   sizeof(struct big_key_workspace), write_big_key },
	[ZEN_KEYRING_ISSUER] = { ZEN_KEYRING_ISSUER, MODBYTES, MODBYTES,
				sizeof(struct big_key_workspace), write_big_key },
	[ZEN_KEYRING_BBS] = { ZEN_KEYRING_BBS, MODBYTES, 0, sizeof(struct bbs_key_workspace),
			     write_bbs_key },
	[ZEN_KEYRING_BBS_SHAKE] = { ZEN_KEYRING_BBS_SHAKE, MODBYTES, 0,
				   sizeof(struct bbs_key_workspace), write_bbs_key },
	[ZEN_KEYRING_PVSS] = { ZEN_KEYRING_PVSS, MODBYTES, 0,
			      sizeof(struct big_key_workspace), write_big_key },
	[ZEN_KEYRING_REFLOW] = { ZEN_KEYRING_REFLOW, MODBYTES, 0,
				sizeof(struct big_key_workspace), write_big_key },
	[ZEN_KEYRING_BITCOIN] = { ZEN_KEYRING_BITCOIN, MODBYTES_256_28, 0,
				 sizeof(struct secp_key_workspace), write_ecdh_key },
	[ZEN_KEYRING_TESTNET] = { ZEN_KEYRING_TESTNET, MODBYTES_256_28, 0,
				 sizeof(struct secp_key_workspace), write_ecdh_key },
	[ZEN_KEYRING_ETHEREUM] = { ZEN_KEYRING_ETHEREUM, MODBYTES_256_28, 0,
				  sizeof(struct secp_key_workspace), write_ecdh_key },
	[ZEN_KEYRING_DILITHIUM] = { ZEN_KEYRING_DILITHIUM, PQCLEAN_DILITHIUM2_CLEAN_CRYPTO_SECRETKEYBYTES,
				   0, 0, write_dilithium_key },
	[ZEN_KEYRING_EDDSA] = { ZEN_KEYRING_EDDSA, sizeof(ed25519_secret_key), 0, 0,
			       write_random_key },
	[ZEN_KEYRING_MAYO] = { ZEN_KEYRING_MAYO, 40, 0, 0, write_random_key },
	[ZEN_KEYRING_MLDSA44] = { ZEN_KEYRING_MLDSA44, pqcrystals_dilithium2_SECRETKEYBYTES,
				  0, 0, write_mldsa_key },
	[ZEN_KEYRING_SCHNORR] = { ZEN_KEYRING_SCHNORR, MODBYTES_256_28, 0, sizeof(BIG_256_28),
				 write_schnorr_key },
	[ZEN_KEYRING_KYBER] = { ZEN_KEYRING_KYBER, PQCLEAN_KYBER512_CLEAN_CRYPTO_SECRETKEYBYTES,
			       0, 0, write_kyber_key },
	[ZEN_KEYRING_MLKEM512] = { ZEN_KEYRING_MLKEM512, MLKEM512_PRIVATE_BYTES, 0, 0, write_mlkem_key },
	[ZEN_KEYRING_RSA] = { ZEN_KEYRING_RSA, 5 * RSA_COMPONENT_BYTES, 0,
			      sizeof(struct rsa_key_workspace) + _Alignof(struct rsa_key_workspace) - 1,
			      write_rsa_key },
	[ZEN_KEYRING_NTRUP] = { ZEN_KEYRING_NTRUP, PQCLEAN_SNTRUP761_CLEAN_CRYPTO_SECRETKEYBYTES,
			       0, 0, write_ntrup_key },
	[ZEN_KEYRING_FSP] = { ZEN_KEYRING_FSP, 32, 0, sizeof(BIG), write_fsp_key },
};

struct source_key {
	enum zen_keyring_type type;
	enum zen_keyring_source_encoding encoding;
	struct zen_keyring_wire wire;
	size_t written;
};

static bool write_source_key(void *context, unsigned char *first, unsigned char *second,
			      unsigned char *scratch) {
	struct source_key *source = context;
	(void)second;
	size_t length = zen_keyring_decode_source(source->encoding, source->wire, first);
	if(!length) return false;
	switch(source->type) {
	case ZEN_KEYRING_ECDH:
	case ZEN_KEYRING_ETHEREUM:
		if(length > MODBYTES_256_28) return false;
		break;
	case ZEN_KEYRING_ES256:
		if(length != 32 || p256_check_private(first, (struct p256_private_work *)scratch) != P256_SUCCESS)
			return false;
		break;
	case ZEN_KEYRING_BITCOIN:
	case ZEN_KEYRING_TESTNET:
		if(!zen_keyring_import_wallet(first, length, scratch)) return false;
		length = 32;
		break;
	case ZEN_KEYRING_BBS:
	case ZEN_KEYRING_BBS_SHAKE: {
		BIG *value = (BIG *)scratch;
		if(source->encoding != ZEN_SOURCE_INTEGER || length > MODBYTES) return false;
		BIG_fromBytesLen(*value, (char *)first, (int)length);
		if(BIG_comp(*value, (chunk *)CURVE_Order) >= 0) return false;
		break;
	}
	case ZEN_KEYRING_CREDENTIAL:
	case ZEN_KEYRING_REFLOW:
		if(length > 2 * MODBYTES) return false;
		break;
	case ZEN_KEYRING_FSP:
	case ZEN_KEYRING_SCHNORR:
	case ZEN_KEYRING_MAYO:
	case ZEN_KEYRING_EDDSA:
		if(length != generators[source->type].first) return false;
		break;
	default:
		return false;
	}
	source->written = length;
	return true;
}
#endif

enum zen_keyring_result zen_keyring_create_key(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type) {
#ifdef ARCH_CORTEX
	(void)Z;
	(void)identity;
	(void)scope;
	(void)type;
	return ZEN_KEYRING_UNAVAILABLE;
#else
	if((unsigned int)type >= ZEN_KEYRING_TYPE_COUNT) return ZEN_KEYRING_INVALID;
	struct zen_keyring_generator generator = generators[type];
	if(!generator.write) return ZEN_KEYRING_UNAVAILABLE;
	if(type == ZEN_KEYRING_DILITHIUM)
		generator.scratch = DILITHIUM_SEED_BYTES +
				    PQCLEAN_DILITHIUM2_CLEAN_keypair_workspace_bytes();
	if(type == ZEN_KEYRING_KYBER)
		generator.scratch = KYBER_SEED_BYTES + PQCLEAN_KYBER512_CLEAN_keypair_workspace_bytes();
	if(type == ZEN_KEYRING_MLDSA44)
		generator.scratch = MLDSA_SEED_BYTES + pqcrystals_ml_dsa_44_zen_keypair_workspace_bytes();
	if(type == ZEN_KEYRING_NTRUP)
		generator.scratch = PQCLEAN_SNTRUP761_CLEAN_keypair_workspace_bytes();
	if(type == ZEN_KEYRING_MLKEM512)
		generator.scratch = MLKEM_SEED_BYTES + mlkem512_keypair_workspace_bytes();
	struct random_key context = { Z, generator.first, type };
	return zen_keyring_generate(Z, identity, scope, &generator, &context);
#endif
}

enum zen_keyring_result zen_keyring_create_from_source(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type, const char *name, size_t index) {
#ifdef ARCH_CORTEX
	(void)Z;
	(void)identity;
	(void)scope;
	(void)type;
	(void)name;
	(void)index;
	return ZEN_KEYRING_UNAVAILABLE;
#else
	if((unsigned int)type >= ZEN_KEYRING_TYPE_COUNT) return ZEN_KEYRING_INVALID;
	const struct zen_keyring_binding *binding = zen_keyring_resolve_source(Z, identity, name, scope);
	if(!binding) return ZEN_KEYRING_MISSING;
	struct source_key context = { .type = type, .encoding = binding->source };
	enum zen_keyring_result result = zen_keyring_source_wire(binding, index, &context.wire);
	if(result != ZEN_KEYRING_OK) return result;

	struct zen_keyring_generator generator = {
		.type = type, .first = context.wire.capacity, .write = write_source_key
	};
	if(type == ZEN_KEYRING_ES256) generator.scratch = sizeof(struct p256_private_work);
	if(type == ZEN_KEYRING_BITCOIN || type == ZEN_KEYRING_TESTNET)
		generator.scratch = zen_keyring_wallet_workspace();
	if(type == ZEN_KEYRING_BBS || type == ZEN_KEYRING_BBS_SHAKE) generator.scratch = sizeof(BIG);
	result = zen_keyring_generate_sized(Z, identity, scope, &generator, &context.written, &context);
	if(result == ZEN_KEYRING_OK && !index) zen_keyring_note_source_use(Z, identity, binding, scope, type);
	return result;
#endif
}
