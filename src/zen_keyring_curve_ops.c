/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#include <limits.h>
#include <lauxlib.h>
#include <zen_big.h>
#include <zen_ecp.h>
#include <zen_error.h>
#include <zen_keyring_curve_ops.h>
#include <zen_keyring_guard.h>
#include <zen_keyring_rng.h>
#include <pqclean/fips202.h>

enum { SCALAR_BYTES = 32, BBS_EXPAND_BYTES = 48 };

struct curve_work {
	BIG order, sk, attribute, r, k, wk, wm, wr, prime, challenge, product, check;
	BIG arithmetic[6], x, y, scalar_result;
	DBIG wide[3];
	ECP generator, salt, points[6], temporary, g1_result, wire_points[4];
	ECP2 generator2, points2[3], temporary2, g2_result, wire_g2;
	ECP_BLS381_mul_workspace g1;
	ECP2_BLS381_mul_workspace g2;
	hash256 hash;
	uint64_t shake[PQC_SHAKEINCCTX_BYTES / sizeof(uint64_t)];
	char encoded[4 * MODBYTES + 1], digest[64], b0[32], secret[MODBYTES];
};

static struct curve_work *curve_workspace(unsigned char *scratch) {
	const size_t alignment = _Alignof(struct curve_work);
	return (struct curve_work *)(((uintptr_t)scratch + alignment - 1) & ~(uintptr_t)(alignment - 1));
}

static bool curve_key(struct curve_work *work, const unsigned char *key, size_t length, size_t second_len) {
	if(!length || length > MODBYTES || second_len) return false;
	BIG_rcopy(work->order, CURVE_Order);
	BIG_fromBytesLen(work->sk, (char *)key, (int)length);
	return true;
}

static void curve_reduce(struct curve_work *work, BIG value) {
	BIG_384_29_mod_workspace(value, work->order, work->arithmetic);
}

static void curve_multiply(struct curve_work *work, BIG out, BIG a, BIG b) {
	BIG_384_29_modmul_workspace(out, a, b, work->order, work->arithmetic, work->wide);
}

static void curve_response(struct curve_work *work, BIG out, BIG witness, BIG secret) {
	curve_multiply(work, work->product, work->challenge, secret);
	BIG_add(work->scalar_result, witness, work->order);
	BIG_sub(work->scalar_result, work->scalar_result, work->product);
	curve_reduce(work, work->scalar_result);
	BIG_copy(out, work->scalar_result);
}

static void curve_g1(struct curve_work *work, ECP *out, const ECP *point, BIG scalar) {
	ECP_copy(&work->g1_result, (ECP *)point);
	ECP_BLS381_mul_using(&work->g1_result, scalar, &work->g1);
	ECP_copy(out, &work->g1_result);
}

static void curve_g2(struct curve_work *work, ECP2 *out, const ECP2 *point, BIG scalar) {
	if(BIG_iszilch(scalar)) ECP2_inf(out);
	else {
		ECP2_copy(&work->g2_result, (ECP2 *)point);
		ECP2_BLS381_mul_using(&work->g2_result, scalar, &work->g2);
		ECP2_copy(out, &work->g2_result);
	}
}

static bool curve_g1_member(struct curve_work *work, const ECP *point) {
	curve_g1(work, &work->temporary, point, work->order);
	return ECP_isinf(&work->temporary);
}

static bool curve_g2_member(struct curve_work *work, const ECP2 *point) {
	curve_g2(work, &work->temporary2, point, work->order);
	return ECP2_isinf(&work->temporary2);
}

static void curve_hash_update(struct curve_work *work, const char *input, size_t length) {
	for(size_t i = 0; i < length; i++) HASH256_process(&work->hash, (unsigned char)input[i]);
}

static void curve_hash_scalar(struct curve_work *work, BIG out) {
	HASH256_hash(&work->hash, work->digest);
	BIG_fromBytesLen(work->scalar_result, work->digest, SCALAR_BYTES);
	curve_reduce(work, work->scalar_result);
	BIG_copy(out, work->scalar_result);
}

static void curve_hash_g1(struct curve_work *work, ECP *point) {
	octet encoded = { .max = sizeof(work->encoded), .val = work->encoded };
	if(ECP_isinf(point)) {
		encoded.val[0] = encoded.val[1] = SCHAR_MAX;
		encoded.len = 2;
	} else ECP_toOctet(&encoded, point, true);
	curve_hash_update(work, encoded.val, encoded.len);
}

static void curve_hash_g2(struct curve_work *work, ECP2 *point) {
	octet encoded = { .max = sizeof(work->encoded), .val = work->encoded };
	ECP2_toOctet(&encoded, point);
	curve_hash_update(work, encoded.val, encoded.len);
}

static void curve_challenge_begin(struct curve_work *work, const ecp *salt) {
	HASH256_init(&work->hash);
	ECP_generator(&work->generator);
	ECP2_generator(&work->generator2);
	ECP_copy(&work->salt, (ECP *)&salt->val);
	curve_hash_g1(work, &work->generator);
	curve_hash_g2(work, &work->generator2);
	curve_hash_g1(work, &work->salt);
	HASH256_process(&work->hash, 0);
}

static void curve_challenge_finish(struct curve_work *work, const char *keys, BIG out) {
	curve_hash_update(work, keys, strlen(keys));
	curve_hash_scalar(work, out);
	BIG_copy(work->challenge, out);
}

static void credential_attribute(struct curve_work *work) {
	/* Match the legacy OCTET conversion of a BIG before hashing it. */
	BIG_copy(work->check, work->sk);
	BIG_384_29_toBytes_consume(work->secret, work->check);
	size_t first = 0;
	while(first + 1 < sizeof(work->secret) && !work->secret[first]) first++;
	HASH256_init(&work->hash);
	curve_hash_update(work, work->secret + first, sizeof(work->secret) - first);
	curve_hash_scalar(work, work->attribute);
}

static big *curve_big_output(lua_State *L) {
	big *out = big_new(L);
	if(!out) luaL_error(L, "Could not allocate guarded proof output");
	big_init(L, out);
	return out;
}

struct credential_request {
	zenroom_t *vm;
	const ecp *salt;
	ecp *public, *commit, *a, *b;
	big *challenge, *rk, *rm, *rr;
};

static bool credential_request(void *context, const unsigned char *key, size_t length,
			       const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct credential_request *args = context;
	struct curve_work *work = curve_workspace(scratch);
	(void)second;
	if(!curve_key(work, key, length, second_len) || !curve_g1_member(work, &args->salt->val))
		return false;
	credential_attribute(work);
	if(!zen_rng_curve_scalar(args->vm, work->r, work->order, work->wide) ||
	   !zen_rng_curve_scalar(args->vm, work->k, work->order, work->wide) ||
	   !zen_rng_curve_scalar(args->vm, work->wk, work->order, work->wide) ||
	   !zen_rng_curve_scalar(args->vm, work->wm, work->order, work->wide) ||
	   !zen_rng_curve_scalar(args->vm, work->wr, work->order, work->wide)) return false;
	ECP_generator(&work->generator);
	curve_reduce(work, work->sk);
	curve_g1(work, &work->wire_points[0], &work->generator, work->sk);
	curve_g1(work, &work->wire_points[1], &work->generator, work->r);
	curve_g1(work, &work->temporary, &args->salt->val, work->attribute);
	ECP_add(&work->wire_points[1], &work->temporary);
	curve_g1(work, &work->wire_points[2], &work->generator, work->k);
	curve_g1(work, &work->wire_points[3], &work->wire_points[0], work->k);
	curve_g1(work, &work->temporary, &work->wire_points[1], work->attribute);
	ECP_add(&work->wire_points[3], &work->temporary);

	curve_g1(work, &work->points[0], &work->generator, work->wk);
	curve_g1(work, &work->points[1], &work->wire_points[0], work->wk);
	curve_g1(work, &work->temporary, &work->wire_points[1], work->wm);
	ECP_add(&work->points[1], &work->temporary);
	curve_g1(work, &work->points[2], &work->generator, work->wr);
	curve_g1(work, &work->temporary, &args->salt->val, work->wm);
	ECP_add(&work->points[2], &work->temporary);
	curve_challenge_begin(work, args->salt);
	ECP_copy(&work->temporary, &work->wire_points[1]);
	curve_hash_g1(work, &work->temporary);
	for(size_t i = 0; i < 3; i++) curve_hash_g1(work, &work->points[i]);
	curve_challenge_finish(work, "K1234", args->challenge->val);
	curve_response(work, args->rk->val, work->wk, work->k);
	curve_response(work, args->rm->val, work->wm, work->attribute);
	curve_response(work, args->rr->val, work->wr, work->r);
	ECP_copy(&args->public->val, &work->wire_points[0]);
	ECP_copy(&args->commit->val, &work->wire_points[1]);
	ECP_copy(&args->a->val, &work->wire_points[2]);
	ECP_copy(&args->b->val, &work->wire_points[3]);
	return true;
}

int zen_keyring_credential_request(lua_State *L) {
	if(!zen_keyring_is_ref(L, 1)) return 0;
	luaL_checkstack(L, 8, "credential request outputs");
	struct credential_request args = {
		.vm = zen_get_context(L), .salt = luaL_checkudata(L, 2, "zenroom.ecp")
	};
	args.public = ecp_new(L);
	args.commit = ecp_new(L);
	args.a = ecp_new(L);
	args.b = ecp_new(L);
	args.challenge = curve_big_output(L);
	args.rk = curve_big_output(L);
	args.rm = curve_big_output(L);
	args.rr = curve_big_output(L);
	static const struct zen_keyring_operation operation = {
		1U << ZEN_KEYRING_CREDENTIAL, ZEN_KEYRING_VALUE,
		sizeof(struct curve_work) + _Alignof(struct curve_work) - 1, credential_request
	};
	if(zen_keyring_ref_run(L, 1, &operation, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded credential request failed");
	return 8;
}

struct credential_proof {
	zenroom_t *vm;
	const ecp2 *alpha, *beta;
	const ecp *salt, *h, *s, *uid;
	ecp2 *kappa;
	ecp *nu, *h_prime, *s_prime, *zeta;
	big *challenge, *rr, *rm;
};

static bool credential_proof(void *context, const unsigned char *key, size_t length,
			     const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct credential_proof *args = context;
	struct curve_work *work = curve_workspace(scratch);
	(void)second;
	if(!curve_key(work, key, length, second_len) || !curve_g2_member(work, &args->alpha->val) ||
	   !curve_g2_member(work, &args->beta->val) || !curve_g1_member(work, &args->h->val) ||
	   !curve_g1_member(work, &args->s->val) || (args->uid && !curve_g1_member(work, &args->uid->val)))
		return false;
	credential_attribute(work);
	if(!zen_rng_curve_scalar(args->vm, work->r, work->order, work->wide) ||
	   !zen_rng_curve_scalar(args->vm, work->prime, work->order, work->wide) ||
	   !zen_rng_curve_scalar(args->vm, work->wm, work->order, work->wide) ||
	   !zen_rng_curve_scalar(args->vm, work->wr, work->order, work->wide)) return false;
	ECP2_generator(&work->generator2);
	curve_g1(work, &work->wire_points[0], &args->h->val, work->prime);
	curve_g1(work, &work->wire_points[1], &args->s->val, work->prime);
	curve_g1(work, &work->wire_points[2], &work->wire_points[0], work->r);
	curve_g2(work, &work->wire_g2, &args->beta->val, work->attribute);
	curve_g2(work, &work->temporary2, &work->generator2, work->r);
	ECP2_add(&work->wire_g2, &work->temporary2);
	ECP2_add(&work->wire_g2, (ECP2 *)&args->alpha->val);
	if(args->uid) curve_g1(work, &work->wire_points[3], &args->uid->val, work->attribute);

	curve_g2(work, &work->points2[0], &work->generator2, work->wr);
	curve_g2(work, &work->temporary2, &args->beta->val, work->wm);
	ECP2_add(&work->points2[0], &work->temporary2);
	ECP2_add(&work->points2[0], (ECP2 *)&args->alpha->val);
	curve_g1(work, &work->points[0], &work->wire_points[0], work->wr);
	if(args->uid) curve_g1(work, &work->points[1], &args->uid->val, work->wm);
	curve_challenge_begin(work, args->salt);
	ECP2_copy(&work->temporary2, (ECP2 *)&args->alpha->val);
	curve_hash_g2(work, &work->temporary2);
	ECP2_copy(&work->temporary2, (ECP2 *)&args->beta->val);
	curve_hash_g2(work, &work->temporary2);
	curve_hash_g2(work, &work->points2[0]);
	curve_hash_g1(work, &work->points[0]);
	if(args->uid) curve_hash_g1(work, &work->points[1]);
	curve_challenge_finish(work, args->uid ? "K12345" : "K1234", args->challenge->val);
	curve_response(work, args->rr->val, work->wr, work->r);
	curve_response(work, args->rm->val, work->wm, work->attribute);
	ECP_copy(&args->h_prime->val, &work->wire_points[0]);
	ECP_copy(&args->s_prime->val, &work->wire_points[1]);
	ECP_copy(&args->nu->val, &work->wire_points[2]);
	if(args->uid) ECP_copy(&args->zeta->val, &work->wire_points[3]);
	ECP2_copy(&args->kappa->val, &work->wire_g2);
	return true;
}

int zen_keyring_credential_proof(lua_State *L) {
	if(!zen_keyring_is_ref(L, 1)) return 0;
	luaL_checkstack(L, 8, "credential proof outputs");
	struct credential_proof args = {
		.vm = zen_get_context(L), .salt = luaL_checkudata(L, 2, "zenroom.ecp"),
		.alpha = luaL_checkudata(L, 3, "zenroom.ecp2"), .beta = luaL_checkudata(L, 4, "zenroom.ecp2"),
		.h = luaL_checkudata(L, 5, "zenroom.ecp"), .s = luaL_checkudata(L, 6, "zenroom.ecp")
	};
	if(!lua_isnoneornil(L, 7)) args.uid = luaL_checkudata(L, 7, "zenroom.ecp");
	args.kappa = ecp2_new(L);
	args.nu = ecp_new(L);
	args.h_prime = ecp_new(L);
	args.s_prime = ecp_new(L);
	args.challenge = curve_big_output(L);
	args.rr = curve_big_output(L);
	args.rm = curve_big_output(L);
	if(args.uid) args.zeta = ecp_new(L);
	static const struct zen_keyring_operation operation = {
		1U << ZEN_KEYRING_CREDENTIAL, ZEN_KEYRING_VALUE,
		sizeof(struct curve_work) + _Alignof(struct curve_work) - 1, credential_proof
	};
	if(zen_keyring_ref_run(L, 1, &operation, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded credential proof failed");
	return args.uid ? 8 : 7;
}

struct credential_tally {
	zenroom_t *vm;
	const ecp *salt, *positive, *negative;
	ecp *dec_positive, *dec_negative;
	big *challenge, *response;
};

static bool credential_tally(void *context, const unsigned char *key, size_t length,
			     const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct credential_tally *args = context;
	struct curve_work *work = curve_workspace(scratch);
	(void)second;
	if(!curve_key(work, key, length, second_len) ||
	   !curve_g1_member(work, &args->positive->val) || !curve_g1_member(work, &args->negative->val))
		return false;
	if(!zen_rng_curve_scalar(args->vm, work->wk, work->order, work->wide)) return false;
	curve_reduce(work, work->sk);
	BIG_sub(work->wr, work->order, work->wk);
	curve_g1(work, &work->points[0], &args->positive->val, work->wr);
	curve_g1(work, &work->points[1], &args->negative->val, work->wr);
	curve_challenge_begin(work, args->salt);
	curve_hash_g1(work, &work->points[0]);
	curve_hash_g1(work, &work->points[1]);
	curve_challenge_finish(work, "K12", args->challenge->val);
	curve_response(work, args->response->val, work->wk, work->sk);
	BIG_sub(work->wr, work->order, work->sk);
	curve_g1(work, &args->dec_positive->val, &args->positive->val, work->wr);
	curve_g1(work, &args->dec_negative->val, &args->negative->val, work->wr);
	return true;
}

int zen_keyring_credential_tally(lua_State *L) {
	if(!zen_keyring_is_ref(L, 1)) return 0;
	luaL_checkstack(L, 4, "credential tally outputs");
	struct credential_tally args = {
		.vm = zen_get_context(L), .salt = luaL_checkudata(L, 2, "zenroom.ecp"),
		.positive = luaL_checkudata(L, 3, "zenroom.ecp"), .negative = luaL_checkudata(L, 4, "zenroom.ecp")
	};
	args.dec_positive = ecp_new(L);
	args.dec_negative = ecp_new(L);
	args.challenge = curve_big_output(L);
	args.response = curve_big_output(L);
	static const struct zen_keyring_operation operation = {
		1U << ZEN_KEYRING_CREDENTIAL, ZEN_KEYRING_VALUE,
		sizeof(struct curve_work) + _Alignof(struct curve_work) - 1, credential_tally
	};
	if(zen_keyring_ref_run(L, 1, &operation, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded credential tally failed");
	return 4;
}

static void curve_zcash(struct curve_work *work, ECP *point, char *out) {
	if(ECP_isinf(point)) {
		memset(out, 0, MODBYTES);
		out[0] = (char)0xc0;
	} else {
		ECP_get(work->x, work->y, point);
		char sign = gf_sign(work->y);
		BIG_384_29_toBytes_consume(out, work->x);
		out[0] |= (char)(0x80 | (sign << 5));
	}
}

struct pvss_share {
	zenroom_t *vm;
	const ecp *generator, *public, *encrypted;
	ecp *decrypted;
	big *challenge, *response;
};

static bool pvss_share(void *context, const unsigned char *key, size_t length,
		       const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct pvss_share *args = context;
	struct curve_work *work = curve_workspace(scratch);
	(void)second;
	if(!curve_key(work, key, length, second_len) ||
	   !curve_g1_member(work, &args->generator->val) || !curve_g1_member(work, &args->public->val) ||
	   !curve_g1_member(work, &args->encrypted->val)) return false;
	curve_reduce(work, work->sk);
	if(BIG_iszilch(work->sk)) return false;
	curve_g1(work, &work->points[0], &args->generator->val, work->sk);
	if(!ECP_equals(&work->points[0], (ECP *)&args->public->val)) return false;
	BIG_copy(work->prime, work->sk);
	BIG_384_29_invmodp_workspace(work->prime, work->prime, work->order, work->arithmetic);
	curve_g1(work, &work->wire_points[0], &args->encrypted->val, work->prime);
	if(!zen_rng_curve_scalar(args->vm, work->wk, work->order, work->wide)) return false;
	curve_g1(work, &work->points[2], &args->generator->val, work->wk);
	curve_g1(work, &work->points[3], &work->wire_points[0], work->wk);
	ECP_copy(&work->points[1], (ECP *)&args->encrypted->val);
	HASH256_init(&work->hash);
	for(size_t i = 0; i < 4; i++) {
		curve_zcash(work, &work->points[i], work->encoded);
		curve_hash_update(work, work->encoded, MODBYTES);
	}
	curve_hash_scalar(work, args->challenge->val);
	BIG_copy(work->challenge, args->challenge->val);
	curve_response(work, args->response->val, work->wk, work->sk);
	ECP_copy(&args->decrypted->val, &work->wire_points[0]);
	return true;
}

int zen_keyring_pvss_share(lua_State *L) {
	if(!zen_keyring_is_ref(L, 1)) return 0;
	if(!lua_isnoneornil(L, 5)) return luaL_error(L, "Guarded PVSS proof requires native randomness");
	luaL_checkstack(L, 3, "PVSS outputs");
	struct pvss_share args = {
		.vm = zen_get_context(L), .generator = luaL_checkudata(L, 2, "zenroom.ecp"),
		.public = luaL_checkudata(L, 3, "zenroom.ecp"), .encrypted = luaL_checkudata(L, 4, "zenroom.ecp")
	};
	args.decrypted = ecp_new(L);
	args.challenge = curve_big_output(L);
	args.response = curve_big_output(L);
	static const struct zen_keyring_operation operation = {
		1U << ZEN_KEYRING_PVSS, ZEN_KEYRING_VALUE,
		sizeof(struct curve_work) + _Alignof(struct curve_work) - 1, pvss_share
	};
	if(zen_keyring_ref_run(L, 1, &operation, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded PVSS share operation failed");
	return 3;
}

struct bbs_signature {
	const ecp *base;
	const octet *suffix;
	octet *output;
	bool shake;
};

static void bbs_xmd_suffix(struct curve_work *work, int block, const char *dst, size_t length) {
	HASH256_process(&work->hash, block);
	curve_hash_update(work, dst, length);
	HASH256_process(&work->hash, (int)length);
}

static void bbs_expand_xmd(struct curve_work *work, const octet *suffix) {
	static const char dst[] = "BBS_BLS12381G1_XMD:SHA-256_SSWU_RO_H2G_HM2S_H2S_";
	HASH256_init(&work->hash);
	for(size_t i = 0; i < 64; i++) HASH256_process(&work->hash, 0);
	curve_hash_update(work, work->secret + MODBYTES - SCALAR_BYTES, SCALAR_BYTES);
	curve_hash_update(work, suffix->val, suffix->len);
	HASH256_process(&work->hash, 0);
	HASH256_process(&work->hash, BBS_EXPAND_BYTES);
	bbs_xmd_suffix(work, 0, dst, sizeof(dst) - 1);
	HASH256_hash(&work->hash, work->b0);

	curve_hash_update(work, work->b0, sizeof work->b0);
	bbs_xmd_suffix(work, 1, dst, sizeof(dst) - 1);
	HASH256_hash(&work->hash, work->digest);
	for(size_t i = 0; i < sizeof work->b0; i++)
		HASH256_process(&work->hash, (unsigned char)work->b0[i] ^ (unsigned char)work->digest[i]);
	bbs_xmd_suffix(work, 2, dst, sizeof(dst) - 1);
	HASH256_hash(&work->hash, work->digest + sizeof work->b0);
}

static void bbs_expand_xof(struct curve_work *work, const octet *suffix) {
	static const uint8_t dst[] = "BBS_BLS12381G1_XOF:SHAKE-256_SSWU_RO_H2G_HM2S_H2S_";
	static const uint8_t bytes[] = { 0, BBS_EXPAND_BYTES }, length = sizeof(dst) - 1;
	shake256incctx hash = { .ctx = work->shake };
	shake256_inc_ctx_reset(&hash);
	shake256_inc_absorb(&hash, (uint8_t *)work->secret + MODBYTES - SCALAR_BYTES, SCALAR_BYTES);
	shake256_inc_absorb(&hash, (const uint8_t *)suffix->val, suffix->len);
	shake256_inc_absorb(&hash, bytes, sizeof bytes);
	shake256_inc_absorb(&hash, dst, length);
	shake256_inc_absorb(&hash, &length, 1);
	shake256_inc_finalize(&hash);
	shake256_inc_squeeze((uint8_t *)work->digest, BBS_EXPAND_BYTES, &hash);
}

static bool bbs_signature(void *context, const unsigned char *key, size_t length,
			  const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct bbs_signature *args = context;
	struct curve_work *work = curve_workspace(scratch);
	(void)second;
	if(!curve_key(work, key, length, second_len) || BIG_iszilch(work->sk) ||
	   BIG_comp(work->sk, work->order) >= 0 || !curve_g1_member(work, &args->base->val) ||
	   ECP_isinf((ECP *)&args->base->val)) return false;
	BIG_copy(work->check, work->sk);
	BIG_384_29_toBytes_consume(work->secret, work->check);
	if(args->shake) bbs_expand_xof(work, args->suffix);
	else bbs_expand_xmd(work, args->suffix);
	BIG_dfromBytesLen(work->wide[0], work->digest, BBS_EXPAND_BYTES);
	BIG_384_29_dmod_workspace(work->challenge, work->wide[0], work->order, work->wide[1], work->wide[2]);
	BIG_add(work->prime, work->sk, work->challenge);
	curve_reduce(work, work->prime);
	if(BIG_iszilch(work->prime)) return false;
	BIG_384_29_invmodp_workspace(work->prime, work->prime, work->order, work->arithmetic);
	curve_g1(work, &work->points[0], &args->base->val, work->prime);
	curve_zcash(work, &work->points[0], args->output->val);
	BIG_384_29_toBytes_consume(work->secret, work->challenge);
	memcpy(args->output->val + MODBYTES, work->secret + MODBYTES - SCALAR_BYTES, SCALAR_BYTES);
	args->output->len = MODBYTES + SCALAR_BYTES;
	return true;
}

int zen_keyring_bbs_signature(lua_State *L) {
	if(!zen_keyring_is_ref(L, 1)) return 0;
	const bool shake = lua_toboolean(L, 4);
	struct bbs_signature args = {
		.base = luaL_checkudata(L, 2, "zenroom.ecp"),
		.suffix = luaL_checkudata(L, 3, "zenroom.octet"), .shake = shake
	};
	args.output = o_new(L, MODBYTES + SCALAR_BYTES);
	const struct zen_keyring_operation operation = {
		1U << (shake ? ZEN_KEYRING_BBS_SHAKE : ZEN_KEYRING_BBS), ZEN_KEYRING_VALUE,
		sizeof(struct curve_work) + _Alignof(struct curve_work) - 1, bbs_signature
	};
	if(!args.output || zen_keyring_ref_run(L, 1, &operation, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded BBS signing failed");
	return 1;
}
