/*
 * This file is part of zenroom
 * 
 * Copyright (C) 2017-2026 Dyne.org foundation
 * designed, written and maintained by Denis Roio <jaromil@dyne.org>
 * 
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License v3.0
 * 
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 * 
 * Along with this program you should have received a copy of the
 * GNU Affero General Public License v3.0
 * If not, see http://www.gnu.org/licenses/agpl.txt
 * 
 * Last modified by Denis Roio
 * on Monday, 9th August 2021
 */


/// <h1>Elliptic Curve Point Arithmetic (ECP)</h1>
//
//  Base arithmetical operations on elliptic curve point coordinates.
//
//  ECP arithmetic operations are provided to implement existing and
//  new encryption schemes: they are elliptic curve cryptographic
//  primitives and work the same across different curves.
//
//  It is possible to create ECP points instances using the @{new}
//  method. The values of each coordinate can be imported using @{BIG}
//  methods `BIG.hex()` or `BIG.base64()`.
//
//  Once ECP numbers are created in this way, the arithmetic operations
//  of addition, subtraction and multiplication can be executed
//  normally using overloaded operators (+ - *).
//
//  @module ECP
//  @author Denis "Jaromil" Roio
//  @license AGPLv3
//  @copyright Dyne.org foundation 2017-2019


#include <zen_keyring_guard.h>
#include <zenroom.h>

#include <zen_error.h>
#include <zen_ecp.h>
#include <zen_ecp_factory.h>

#include <zen_big.h>
#include <zen_fp12.h>
#include <lua_functions.h>

extern int _octet_to_big(lua_State *L, big *dst, const octet *src);

static const char* _ecp_from_octet(ecp *e, const octet *o) {
	// protect well this entrypoint since parsing any input is at
	// risk: Milagro's _fromOctet() uses ECP_BLS_set(ECP_BLS *P,
	// BIG x) then converts the BIG to an FP modulo using
	// FP_BLS_nres.
	const char *err_octsmall =
		"ECP total length too small to contain Octet";
	const char *err_invalid =
		"Octet is not a valid ECP (point is not on this curve)";
	const char *err_notfound =
		"Octet doesn't contains a valid ECP";
	if(o->len > e->totlen) // buffer safety not checked by Milagro
		return err_octsmall;
	if(o->len == 2 && o->val[0] == SCHAR_MAX
	   && o->val[1] == SCHAR_MAX) {
		ECP_inf(&e->val);
		return NULL; } // tolerated as ECP Infinity
	if(ECP_validate((octet*)o) < 0)
		// test in Milagro's ecdh_*.h ECP_*_PUBLIC_KEY_VALIDATE
		return err_invalid;
	if(! ECP_fromOctet(&e->val, (octet*)o) )
		return err_notfound;
	// success
	return NULL;
}

ecp* ecp_new(lua_State *L) {
	ecp *e = (ecp *)lua_newuserdata(L, sizeof(ecp));
	if(HEDLEY_UNLIKELY(e==NULL)) {
		zerror(L, "Error allocating new ecp in %s", __func__);
		return NULL; }
	e->halflen = sizeof(BIG);
	e->totlen = (MODBYTES*2)+1; // length of ECP.new(rng:modbig(o), 0):octet()
	luaL_getmetatable(L, "zenroom.ecp");
	lua_setmetatable(L, -2);
	e->ref = 1;
	return(e);
}

void ecp_clone_free(lua_State *L, const ecp* e) {
	(void)L;
	if(HEDLEY_UNLIKELY(e==NULL)) return;
	free((void*)e);
}

const ecp* ecp_arg(lua_State *L, int n) {
	zenroom_t *Z = zen_get_context(L);
	ecp *res;
	void *ud = luaL_testudata(L, n, "zenroom.ecp");
	if(ud) {
		res = malloc(sizeof(ecp));
		if (res == NULL) {
			zerror(L, "Error allocating ecp clone in %s", __func__);
			return NULL;
		}
		*res = *(ecp*)ud;
		return(res);
	}
	// octet first class citizen
	const octet *o = o_arg(L,n);
	if(o) {
		// check if input is zcash compressed
		unsigned char m_byte = o->val[0] & 0xE0;
		if(m_byte == 0x20 || m_byte == 0x60 || m_byte == 0xE0) {
			zerror(L, "ECP arg %u is zcash compressed",n);
			o_free(L,o);
			return NULL;
		}
		res = malloc(sizeof(ecp));
		if (res == NULL) {
			zerror(L, "Error allocating ecp clone in %s", __func__);
			o_free(L, o);
			return NULL;
		}
		res->totlen = (MODBYTES*2)+1;
		_ecp_from_octet(res, o);
		res->ref = 1;
		o_free(L,o);
		return(res);
	}
	zerror(L, "invalid ECP in argument");
	return NULL;
}

ecp* ecp_dup(lua_State *L, const ecp* in) {
	ecp *e = ecp_new(L);
	if(e == NULL) {
		zerror(L, "Error duplicating ECP in %s", __func__);
		return NULL;
	}
	ECP_copy(&e->val, (ECP*)&in->val);
	return(e);
}

int ecp_destroy(lua_State *L) {
	(void)L;
	return 0;
}

int _fp_to_big(big *dst, FP *src) {
	FP_redc(dst->val, src);
	return 1;
}
/***
    Create a new ECP point from an @{OCTET} argument containing its coordinates.

	@function ECP.new
    @param[@{OCTET}] coordinates of the point on the elliptic curve
    @return a new ECP point on the curve
    @see ECP:octet
*/
static int lua_new_ecp(lua_State *L) {
	BEGIN();
	// unsafe parsing into BIG, only necessary for tests
	// deactivate when not running tests
	const char *failed_msg = NULL;
	const octet *o = NULL;
	void *tx = luaL_testudata(L, 1, "zenroom.big");
	void *ty = luaL_testudata(L, 2, "zenroom.big");
	if(tx && ty) {
		ecp *e = ecp_new(L); SAFE_GOTO(e, CREATE_ECP_ERR);
		big *x = NULL, *y = NULL;
		if(!e) {
			failed_msg = "Could not create ECP";
			goto end_big_big;
		}
		x = big_arg(L, 1);
		y = big_arg(L, 2);
		if(!x || !y) {
			failed_msg = "Could not create BIGs";
			goto end_big_big;
		}
		if(!ECP_set(&e->val, x->val, y->val))
			warning(L, "new ECP value out of curve (points to infinity)");
end_big_big:
		big_free(L,y);
		big_free(L,x);
		goto end;
	}
#ifdef DEBUG
	// If x is on the curve then y is calculated from the curve equation.
	int tn;
	lua_Number n = lua_tonumberx(L, 2, &tn);
	if(tx && tn) {
		big *x = NULL;
		ecp *e = ecp_new(L); SAFE_GOTO(e, CREATE_ECP_ERR);
		if(!e) {
			failed_msg = "Could not create ECP";
			goto end_big_number;
		}
		x = big_arg(L, 1);
		if(!x) {
			failed_msg = "Could not create BIG";
			goto end_big_number;
		}
		if(!ECP_setx(&e->val, x->val, (int)n))
			warning(L, "new ECP value out of curve (points to infinity)");
end_big_number:
		big_free(L,x);
		goto end;
	}
#endif
	tx = luaL_testudata(L, 1, "zenroom.big");
	if(tx) {
		ecp *e = ecp_new(L); SAFE_GOTO(e, CREATE_ECP_ERR);
		big *x = NULL;
		x = big_arg(L, 1);
		if(!x) {
			failed_msg = "Could not create BIG";
			goto end_big;
		}
		if(!ECP_setx(&e->val, x->val, 0))
			warning(L, "new ECP value out of curve (points to infinity)");
end_big:
		big_free(L,x);
		goto end;
	}
	// We protect well this entrypoint since parsing any input is at risk
	// Milagro's _fromOctet() uses ECP_BLS_set(ECP_BLS *P, BIG x)
	// then converts the BIG to an FP modulo using FP_BLS_nres.
	o = o_arg(L, 1); SAFE_GOTO(o, ALLOCATE_OCT_ERR);
	ecp *e = ecp_new(L); SAFE_GOTO(e, CREATE_ECP_ERR);
	if(o->len > e->totlen) { // double safety
		lua_pop(L, 1);
		zerror(L, "%s: octet length %u instead of %u bytes", __func__, o->len, e->totlen);
		goto end;
	}
	failed_msg = _ecp_from_octet(e, o);
	if(failed_msg) {
		lua_pop(L, 1);
	}
end:
	o_free(L,o);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Return the generator of the curve: an ECP point that is multiplied by any @{BIG} number 
	*to obtain a correspondent point on the curve.

    @function ECP.generator
    @return ECP point of the curve's generator
	@usage 
	-- Print the generator of ECP BLS381 in hexadecimal notation
	gen = ECP.G():octet():hex()			--.G() is the same of .generator() 
	print(gen)
	-- Output: 0317f1d3a73197d7942695638c4fa9ac0fc3688c4f9774b905a14e3a3f171bac586c55e83ff97a1aeffb3af00adb22c6bb
*/
static int ecp_generator(lua_State *L) {
	BEGIN();
	ecp *e = ecp_new(L); SAFE(e, CREATE_ECP_ERR);
/*     if(!ECP_set(&e->val,
       (chunk*)CURVE_Gx, (chunk*)CURVE_Gy)) {
              lerror(L, "ECP generator value out of curve (stack corruption)");
              return 0; }
*/
	ECP_generator(&e->val);
	END(1);
}

/***
    Return a new ECP infinity point that is definitely not on the curve.

    @function ECP.infinity
    @return ECP point to infinity (out of the curve).
	@usage
	--Print the infinity point of ECP BLS381 in hexadecimal notation
	inf = ECP.infinity():octet():hex()
	print(inf)
	-- Output: 7f7f

*/
static int ecp_get_infinity(lua_State *L) {
	BEGIN();
	ecp *e = ecp_new(L); SAFE(e, CREATE_ECP_ERR);
	ECP_inf(&e->val);
	END(1);
}


/***
    Give the order of the curve, a @{BIG} number contained in an octet.

    @function ECP.order
    @return a @{BIG} number containing the curve's order

	@usage
	--Print the order of in hexadecimal notation
	ord = ECP.order():octet():hex()
	print(ord)
	-- Output: 73eda753299d7d483339d80809a1d80553bda402fffe5bfeffffffff00000001

*/
static int ecp_order(lua_State *L) {
	BEGIN();
	big *res = big_new(L); SAFE(res, CREATE_BIG_ERR);
	big_init(L,res);
	// BIG is an array of int32_t on chunk 32 (see rom_curve)
	// curve order is ready-only so we need a copy for norm() to work
	BIG_copy(res->val, (chunk*)CURVE_Order);
	END(1);
}


/***
    Map an @{OCTET} of exactly 64 bytes length to a point on the curve: 
	*the OCTET should be the output of an hash function.

    @param OCTET resulting from an hash function
    @function ECP.mapit
    @return an ECP that is univocally linked to the input OCTET
	@usage
	oct = OCTET.new(5)          -- generate an octet oct of length 5 bytes
	h = hash.new("sha512")      -- call the hash function SHA512
	hash_oct = h:process(oct)   -- applie the hash to the octet oct
	EC = ECP.mapit(hash_oct)    -- define the ellipitic curve associated to the octet
*/
static int ecp_mapit(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const octet *o = o_arg(L, 1); SAFE_GOTO(o, ALLOCATE_OCT_ERR);
	SAFE_GOTO(o->len == 64, "Invalid argument, octet must be 64 bytes");
	ecp *e = ecp_new(L); SAFE_GOTO(e, CREATE_ECP_ERR);
	func(L, "mapit on o->len %u", o->len);
	ECP_mapit(&e->val, (octet*)o);
end:
	o_free(L, o);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Verify that an @{OCTET} really corresponds to an ECP point on the curve.

    @param OCTET point to be validated
    @function validate
    @return boolean value: true if valid, false if invalid
	@usage
	oct = OCTET.new(64)         -- generate an octet oct of length 64 bytes
	bool = ECP.validate(oct)
	if boll then 
    	print("true")
	else 
    	print("false")
	end
*/
static int ecp_validate(lua_State *L) {
	BEGIN();
	const octet *o = o_arg(L, 1); SAFE(o, ALLOCATE_OCT_ERR);
	int res = ECP_validate((octet*)o);
	lua_pushboolean(L, res>=0);
	o_free(L, o);
	END(1);
}

/*** This function allows to obatain the prime number q used to define an elliptic curve over a finite filed GF(q).

	@function ECP.prime
	@return the prime number q
	@usage
	--In this case the curve is BLS381
	q = ECP.prime() 	--returned as @BIG number
	print(q:decimal()) 	--printed as integer
	--Output: 4002409555221667393417789825735904156556882819939007885332058136124031650490837864442687629129015664037894272559787
*/

static int ecp_prime(lua_State *L) {
	BEGIN();
	big *p = big_new(L); SAFE(p, CREATE_BIG_ERR);
	big_init(L,p);
	BIG_rcopy(p->val, CURVE_Prime);
	END(1);
}

/***
 This function transforms a serial number in octet notation in a point of an elliptic curve, if associated to.
 @function ECP.from_zcash
 @param y an octet
 @return a point on an elliptic curve in octet notation
 @usage
 gen = ECP.generator()
 y = gen:to_zcash() --serial number associated to the point gen
 point = ECP.from_zcash(y):octet() --point associated to the previous serial number 
 print(point:hex()) -- the point printed in hexadecimal notation
 --Output: 0317f1d3a73197d7942695638c4fa9ac0fc3688c4f9774b905a14e3a3f171bac586c55e83ff97a1aeffb3af00adb22c6bb
 -- It can be checked the previous one is the hexadecimal notation fo the point gen

 */

// See the generalised version commented inside zen_octet.c
static int ecp_zcash_import(lua_State *L){
	BEGIN();
	char *failed_msg = NULL;
	ecp *e = NULL;
	octet *ot = NULL;
	const octet *o = o_arg(L, 1); SAFE_GOTO(o, ALLOCATE_OCT_ERR);
	unsigned char m_byte = 0;
	bool c_bit;
	bool i_bit;
	bool s_bit;
	SAFE_GOTO(o->len > 0, "Invalid octet length");
	m_byte = o->val[0] & 0xE0;
	SAFE_GOTO((m_byte & 0x80) == 0x80, "Invalid octet header");
	c_bit = ((m_byte & 0x80) == 0x80);
	i_bit = ((m_byte & 0x40) == 0x40);
	s_bit = ((m_byte & 0x20) == 0x20);

	if(c_bit) {
		SAFE_GOTO(o->len == 48, "Invalid octet length for compressed point");
	} else {
		SAFE_GOTO(o->len == 96, "Invalid octet length for uncompressed point");
	}
	e = ecp_new(L); SAFE_GOTO(e, CREATE_ECP_ERR);

	if(i_bit) {
		// TODO: check o->val is all 0
		ECP_inf(&e->val);
		goto end;
	} else if(c_bit) {
		BIG xpoint, ypoint;
		big* bigx = big_new(L); SAFE_GOTO(bigx, CREATE_BIG_ERR);
		// temp octet to write first byte
		ot = o_alloc(L,48); SAFE_GOTO(ot, ALLOCATE_OCT_ERR);
		memcpy(ot->val, o->val, 48);
		ot->val[0] = ot->val[0] & 0x1F;
		ot->len = 48;
		SAFE_GOTO(_octet_to_big(L, bigx, ot), "Could not create BIG from OCTET");
		SAFE_GOTO(ECP_setx(&e->val, bigx->val, 0) == 1, "Invalid input octet: not a point on the curve");

		ECP_get(xpoint, ypoint, &e->val);
		if(gf_sign(ypoint) != s_bit)
			ECP_neg(&e->val);
		lua_pop(L,1); // big_new bigx
	} else {
		failed_msg = "Not yet implemented";
		goto end;
	}
end:
	o_free(L, ot);
	o_free(L, o);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/*** Allow to calculate the right side of the equation Y^2 = X^3 + 4, the elliptic curve BSL381, as a @{BIG} number.
 
 @function ECP.rhs
	@param x as @{BIG} number
	@return Y^2 from the previous equation
 @usage
x = BIG.from_decimal("2")
y_square = ECP.rhs(x) -- Y^2 from Y^2 = X^3 + 4
print(y_square:decimal())
--Output: 12

 */

static int ecp_rhs(lua_State *L){
	BEGIN();
	char *failed_msg = NULL;
	big *rhs = NULL;
	big *x = big_arg(L, 1); SAFE_GOTO(x, ALLOCATE_BIG_ERR);
	FP X, Y;
	FP_nres(&X , x->val);
	ECP_rhs(&Y, &X);
	rhs = big_new(L); SAFE_GOTO(rhs, CREATE_BIG_ERR);
	big_init(L,rhs);
	_fp_to_big(rhs, &Y);
end:
	big_free(L,x);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}


/// Object Methods
// @type ECP

/***
    Make an existing ECP point affine with its curve
    @function affine
    @return ECP point made affine
*/
static int ecp_affine(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	ecp *out = NULL;
	const ecp *in = ecp_arg(L, 1); SAFE_GOTO(in, ALLOCATE_ECP_ERR);
	out = ecp_dup(L, in); SAFE_GOTO(out, DUPLICATE_ECP_ERR);
	ECP_affine(&out->val);
end:
	ecp_clone_free(L, in);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}
/***
    Check if a given elliptic curve point is the point at infinity.

    @function isinf
    @return true if it is the point at infinity, false otherwise
*/
static int ecp_isinf(lua_State *L) {
	BEGIN();
	const ecp *e = ecp_arg(L, 1); SAFE(e, ALLOCATE_ECP_ERR);
	lua_pushboolean(L, ECP_isinf((ECP*)&e->val));
	ecp_clone_free(L,e);
	END(1);
}

/***
    Add an ECP point to another (commutative and associative operation). 
	*Can be made using the overloaded operator + between two ECP objects just like the would be numbers.

    @param num number to be summed
    @function add
    @return sum resulting from the addition

	@usage
	gen = ECP.generator()
	inf = ECP.infinity()
	sum =gen:add(inf)
	if sum == gen then print("true")
	else print("false")
	end
	-- Output: true
*/
static int ecp_add(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *e = ecp_arg(L, 1);
	const ecp *q = ecp_arg(L, 2);
	SAFE_GOTO(e && q, ALLOCATE_ECP_ERR);
	ecp *p = ecp_dup(L, e); SAFE_GOTO(p, DUPLICATE_ECP_ERR);
	ECP_add(&p->val, (ECP*)&q->val);
end:
	ecp_clone_free(L, q);
	ecp_clone_free(L, e);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Subtract an ECP point from another (commutative and associative operation). Can be made using the overloaded operator - between two ECP objects just like the would be numbers.

    @param num number to subtract
    @function sub
    @return new ECP point resulting from the subtraction
*/
static int ecp_sub(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *e = ecp_arg(L, 1);
	const ecp *q = ecp_arg(L, 2);
	SAFE_GOTO(e && q, ALLOCATE_ECP_ERR);
	ecp *p = ecp_dup(L, e); SAFE_GOTO(p, DUPLICATE_ECP_ERR);
	ECP_sub(&p->val, (ECP*)&q->val);
end:
	ecp_clone_free(L, q);
	ecp_clone_free(L, e);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Transforms an ECP point into its equivalent negative point on the elliptic curve.

    @function negative
	@return the equivalent negative point

	@usage
	gen = ECP.generator()
	inf = ECP.infinity()
	inv = gen:negative()
	if gen:add(inv) == inf then print("true")	
	else print("false")
	end
	--Output: true
*/
static int ecp_negative(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	ecp *out = NULL;
	const ecp *in = ecp_arg(L, 1); SAFE_GOTO(in, ALLOCATE_ECP_ERR);
	out = ecp_dup(L, in); SAFE_GOTO(out, DUPLICATE_ECP_ERR);
	ECP_neg(&out->val);
end:
	ecp_clone_free(L, in);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    This method transforms an ECP point into the double of its value, multiplying it by two. 

    @function double

	@usage
	sum = gen:add(gen)	--adding a point (the generator in this case) itself
	double = gen:double()	--doubling the value of gen
	if sum == double then print("true")
	else print("false")
	end
	--Output: true
*/
static int ecp_double(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	ecp *out = NULL;
	const ecp *in = ecp_arg(L, 1); SAFE_GOTO(in, ALLOCATE_ECP_ERR);
	out = ecp_dup(L, in); SAFE_GOTO(out, DUPLICATE_ECP_ERR);
	ECP_dbl(&out->val);
end:
	ecp_clone_free(L, in);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Multiply an ECP point by a @{BIG} number. Can be made using the overloaded operator `*`

    @function mul
    @param number indicating how many times it should be multiplied
    @return new ecp point resulting from the multiplication

	@usage
	gen = ECP.generator()
	num = BIG.from_decimal("5")
	mult = gen:mul(num)
	sum = gen:add(inf)
	for i = 1,4,1 do
    	sum = sum:add(gen)
	end
	if sum == mult then print("true")
	else print("false")
	end

*/

struct g1_keyring_workspace {
	BIG order, scalar, other, work[6];
	ECP point, addend, issuer_first, issuer_second;
	ECP_BLS381_mul_workspace multiplication;
};

struct g1_keyring_operation {
	const ecp *first, *second, *third;
	ecp *output, *other;
	bool inverse;
};

static bool keyring_g1_point(struct g1_keyring_workspace *work, ECP *out,
			      const ECP *point, BIG scalar) {
	ECP_copy(&work->point, (ECP *)point);
	ECP_BLS381_mul_using(&work->point, work->order, &work->multiplication);
	if(!ECP_isinf(&work->point)) return false;
	ECP_copy(&work->point, (ECP *)point);
	ECP_BLS381_mul_using(&work->point, scalar, &work->multiplication);
	ECP_copy(out, &work->point);
	return true;
}

static bool keyring_g1_multiply(void *context, const unsigned char *key, size_t length,
			       const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct g1_keyring_operation *args = context;
	const size_t alignment = _Alignof(struct g1_keyring_workspace);
	struct g1_keyring_workspace *work = (struct g1_keyring_workspace *)
		(((uintptr_t)scratch + alignment - 1) & ~(uintptr_t)(alignment - 1));
	(void)second;
	if(!length || length > MODBYTES || second_len) return false;
	BIG_rcopy(work->order, CURVE_Order);
	BIG_fromBytesLen(work->scalar, (char *)key, (int)length);
	BIG_384_29_mod_workspace(work->scalar, work->order, work->work);
	if(args->inverse) {
		if(BIG_iszilch(work->scalar)) return false;
		BIG_384_29_invmodp_workspace(work->scalar, work->scalar, work->order, work->work);
	}
	return keyring_g1_point(work, &args->output->val, &args->first->val, work->scalar);
}

static bool keyring_g1_issuer(void *context, const unsigned char *key, size_t length,
			     const unsigned char *second, size_t second_len, unsigned char *scratch) {
	const struct g1_keyring_operation *args = context;
	const size_t alignment = _Alignof(struct g1_keyring_workspace);
	struct g1_keyring_workspace *work = (struct g1_keyring_workspace *)
		(((uintptr_t)scratch + alignment - 1) & ~(uintptr_t)(alignment - 1));
	if(!length || length > MODBYTES || !second_len || second_len > MODBYTES) return false;
	BIG_rcopy(work->order, CURVE_Order);
	BIG_fromBytesLen(work->scalar, (char *)key, (int)length);
	BIG_fromBytesLen(work->other, (char *)second, (int)second_len);
	BIG_384_29_mod_workspace(work->scalar, work->order, work->work);
	BIG_384_29_mod_workspace(work->other, work->order, work->work);
	if(!keyring_g1_point(work, &work->issuer_first, &args->first->val, work->other) ||
	   !keyring_g1_point(work, &work->issuer_second, &args->second->val, work->scalar) ||
	   !keyring_g1_point(work, &work->addend, &args->third->val, work->other)) return false;
	ECP_add(&work->issuer_second, &work->addend);
	ECP_copy(&args->output->val, &work->issuer_first);
	ECP_copy(&args->other->val, &work->issuer_second);
	return true;
}

static int ecp_guarded_multiply(lua_State *L) {
	if(!zen_keyring_is_ref(L, 2)) {
		lua_pushnil(L);
		return 1;
	}
	const bool inverse = lua_toboolean(L, 3);
	const unsigned int allowed = inverse ? (1U << ZEN_KEYRING_PVSS) :
		((1U << ZEN_KEYRING_PVSS) | (1U << ZEN_KEYRING_CREDENTIAL) | (1U << ZEN_KEYRING_REFLOW));
	const struct zen_keyring_operation operation = {
		allowed, ZEN_KEYRING_VALUE,
		sizeof(struct g1_keyring_workspace) + _Alignof(struct g1_keyring_workspace) - 1, keyring_g1_multiply
	};
	const ecp *point = luaL_checkudata(L, 1, "zenroom.ecp");
	struct g1_keyring_operation args = { .first = point, .output = ecp_new(L), .inverse = inverse };
	if(zen_keyring_ref_run(L, 2, &operation, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded G1 multiplication failed");
	return 1;
}

static int ecp_guarded_issuer(lua_State *L) {
	if(!zen_keyring_is_ref(L, 1)) {
		lua_pushnil(L);
		return 1;
	}
	static const struct zen_keyring_operation operation = {
		1U << ZEN_KEYRING_ISSUER, ZEN_KEYRING_ISSUER_PAIR,
		sizeof(struct g1_keyring_workspace) + _Alignof(struct g1_keyring_workspace) - 1, keyring_g1_issuer
	};
	struct g1_keyring_operation args = {
		.first = luaL_checkudata(L, 2, "zenroom.ecp"),
		.second = luaL_checkudata(L, 3, "zenroom.ecp"),
		.third = luaL_checkudata(L, 4, "zenroom.ecp")
	};
	args.output = ecp_new(L);
	args.other = ecp_new(L);
	if(zen_keyring_ref_run(L, 1, &operation, &args) != ZEN_KEYRING_OK)
		return luaL_error(L, "Guarded issuer signing operation failed");
	return 2;
}

static int ecp_mul(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *e = NULL;
	const big *b = NULL;
	uint8_t ecpos, bigpos = 0;
	ecpos = luaL_testudata(L, 1, "zenroom.ecp") ? 1 : 0;
	if(!ecpos) ecpos = luaL_testudata(L, 2, "zenroom.ecp") ? 2 : 0;
	SAFE_GOTO(ecpos, "ECP not found among multiplication arguments");
	bigpos = luaL_testudata(L, 1, "zenroom.big") ? 1 : 0;
	if(!bigpos) bigpos = luaL_testudata(L, 2, "zenroom.big") ? 2 : 0;
	SAFE_GOTO(bigpos, "BIG not found among multiplication arguments");
	e = ecp_arg(L, ecpos); SAFE_GOTO(e, ALLOCATE_ECP_ERR);
	b = big_arg(L, bigpos); SAFE_GOTO(b, ALLOCATE_BIG_ERR);
	SAFE_GOTO(!(b->doublesize), "Invalid argument: ECP multiplication not supported with double BIG numbers");
	ecp *out = ecp_dup(L, e); SAFE_GOTO(out, DUPLICATE_ECP_ERR);
	PAIR_G1mul(&out->val, b->val);
end:
	ecp_clone_free(L, e);
	big_free(L, b);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Compares two ECP objects and returns true if they indicate the same point on the curve (they are equal) or false otherwise. It can also be executed by using the `==` overloaded operator.

    @param point ecp point to be compared
    @function eq
    @return bool value: true if equal, false if not equal
*/
static int ecp_eq(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *p = ecp_arg(L, 1);
	const ecp *q = ecp_arg(L, 2);
	SAFE_GOTO(p && q, ALLOCATE_ECP_ERR);
	// TODO: is affine rly needed?
	ECP_affine((ECP*)&p->val);
	ECP_affine((ECP*)&q->val);
	lua_pushboolean(L, ECP_equals((ECP*)&p->val, (ECP*)&q->val));
end:
	ecp_clone_free(L, p);
	ecp_clone_free(L, q);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}


// use shared internally with octet o_arg()
int _ecp_to_octet(octet *o, const ecp *e) {
	if (ECP_isinf((ECP*)&e->val)) { // Infinity
		o->val[0] = SCHAR_MAX; o->val[1] = SCHAR_MAX;
		o->val[3] = 0x0; o->len = 2;
	} else
		ECP_toOctet(o, (ECP*)&e->val, 1);
	return(1);
}
/***
    Return an octet containing the coordinate of an ECP point on the curve. 
	*It can be used to export the value of an ECP point into a string, using @{OCTET:hex} or @{OCTET:base64} encapsulation. 
	*It can be decoded back to an ECP point using @{ECP:new}.

    @function octet
    @return the ECP point as an OCTET sequence

	@usage
	num = BIG.from_decimal("3")
	mult = gen:mul(num)
	sum = gen:add(inf)
	to_octet = mult:octet():hex()
	-- returns the hexadecimal notation of mult after having been trasmormed it in an octet
*/
static int ecp_octet(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *e = ecp_arg(L, 1); SAFE_GOTO(e, ALLOCATE_ECP_ERR);
	octet *o = o_new(L, e->totlen + 0x0f); SAFE_GOTO(o, CREATE_OCT_ERR);
	_ecp_to_octet(o, e);
end:
	ecp_clone_free(L, e);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Give the X coordinate of the ECP point as a single @{BIG} number.

    @function x
    @return a BIG number indicating the X coordinate of the point on curve.

	@usage

	--In the following, the method decimal() is used to transfomr in integert the x coordinate of gen
	gen = ECP.generator()
	x = gen:x()
	print(x:decimal())
	--Output: 3685416753713387016781088315183077757961620795782546409894578378688607592378376318836054947676345821548104185464507
*/
static int ecp_get_x(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *e = ecp_arg(L, 1); SAFE_GOTO(e, ALLOCATE_ECP_ERR);
	ECP_affine((ECP*)&e->val);
	big *x = big_new(L); SAFE_GOTO(x, CREATE_BIG_ERR);
	big_init(L,x);
	_fp_to_big(x, (FP*)&e->val.x);
end:
	ecp_clone_free(L, e);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

/***
    Give the Y coordinate of the ECP point as a single @{BIG} number.

    @function y
    @return a BIG number indicating the Y coordinate of the point on curve.

	@usage
	Equal to the previous one
*/
static int ecp_get_y(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *e = ecp_arg(L, 1); SAFE_GOTO(e, ALLOCATE_ECP_ERR);
	ECP_affine((ECP*)&e->val);
	big *y = big_new(L); SAFE_GOTO(y, CREATE_BIG_ERR);
	big_init(L,y);
	_fp_to_big(y, (FP*)&e->val.y);
end:
	ecp_clone_free(L, e);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}


/***
 Allow to change the notation of point of an ellipitc curve from octet in a common used hexadecimal notation. 
 If one tries to convert a point does not belong to the elliptic curve (as the point at infinity), the method returns nothing.
 @function __tostring
 @return a string or nothing

 @usage
 gen = ECP.generator()
 y = gen:__tostring()
 print(y) 
 --Output: 0317f1d3a73197d7942695638c4fa9ac0fc3688c4f9774b905a14e3a3f171bac586c55e83ff97a1aeffb3af00adb22c6bb
 --The hexadecimal notation of gen

 */

static int ecp_output(lua_State *L) {
	BEGIN();
	char *failed_msg = NULL;
	const ecp *e = ecp_arg(L, 1); SAFE_GOTO(e, ALLOCATE_ECP_ERR);
	if (ECP_isinf((ECP*)&e->val)) { // Infinity
		octet *o = o_new(L, 3); SAFE_GOTO(o, CREATE_OCT_ERR);
		o->val[0] = SCHAR_MAX; o->val[1] = SCHAR_MAX;
		o->val[3] = 0x0; o->len = 2;
		goto end;
	}
	octet *o = o_new(L, e->totlen + 0x0f); SAFE_GOTO(o, CREATE_OCT_ERR);
	_ecp_to_octet(o, e);
	SAFE_GOTO(push_octet_to_hex_string(L, o) == LUA_OK, MALLOC_ERROR);
end:
	ecp_clone_free(L, e);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}

char gf_sign(BIG y) {
	BIG p;
	BIG_rcopy(p, CURVE_Prime);
	BIG_dec(p, 1);
	BIG_norm(p);
	BIG_shr(p, 1);
	if(BIG_comp(y, p) == 1)
		return 1;
	else
		return 0;
}
/***
 It allows to convert a point from an elliptic curve in a serial number used in the context 
 of the cryptocurrency Zcash.
 @function to_zcash
 @return an octet associated to the point
 @usage
 gen = ECP.generator()
 y = gen:to_zcash()
 print(y:hex())				--printed the serial number in hexadecimal notation
 --Output: 97f1d3a73197d7942695638c4fa9ac0fc3688c4f9774b905a14e3a3f171bac586c55e83ff97a1aeffb3af00adb22c6bb

 */
static int ecp_zcash_export(lua_State *L) {
	BEGIN();
	const char *failed_msg = NULL;
	const ecp *e = ecp_arg(L, 1); SAFE_GOTO(e, ALLOCATE_ECP_ERR);
	// TODO: make this value adapt to ECP curve configured at build time
	octet *o = o_new(L, 48); SAFE_GOTO(o, CREATE_OCT_ERR);
	if(ECP_isinf((ECP*)&e->val)) {
		o->len = 48; // TODO
		o->val[0] = (char)0xc0;
		memset(o->val+1, 0, 47); // TODO
	} else {
		BIG x, y;
		const char c_bit = 1;
		const char i_bit = 0;

		ECP_get(x, y, (ECP*)&e->val);

		const char s_bit = gf_sign(y);
		char m_byte = (char)((c_bit << 7)+(i_bit << 6)+(s_bit << 5));

		BIG_toBytes(o->val, x);
		o->len = 48; // TODO

		o->val[0] |= m_byte;
	}

end:
	ecp_clone_free(L, e);
	if(failed_msg) {
		THROW(failed_msg);
	}
	END(1);
}


int luaopen_ecp(lua_State *L) {
	(void)L;
	const struct luaL_Reg ecp_class[] = {
		{"new", lua_new_ecp},
		{"inf", ecp_get_infinity},
		{"infinity", ecp_get_infinity},
		{"isinf", ecp_isinf},
		{"order", ecp_order},
		{"mapit", ecp_mapit},
		{"guarded_multiply", ecp_guarded_multiply},
		{"guarded_issuer", ecp_guarded_issuer},
		{"generator", ecp_generator},
		{"G", ecp_generator},
		{"add", ecp_add},
		{"sub", ecp_sub},
		{"mul", ecp_mul},
		{"validate", ecp_validate},
		{"prime", ecp_prime},
		{"rhs", ecp_rhs},
		{"to_zcash", ecp_zcash_export},
		{"from_zcash", ecp_zcash_import},
		{NULL, NULL}};
	const struct luaL_Reg ecp_methods[] = {
		{"affine", ecp_affine},
		{"negative", ecp_negative},
		{"double", ecp_double},
		{"isinf", ecp_isinf},
		{"isinfinity", ecp_isinf},
		{"octet", ecp_octet},
		{"add", ecp_add},
		{"x", ecp_get_x},
		{"y", ecp_get_y},
		{"__add", ecp_add},
		{"sub", ecp_sub},
		{"__sub", ecp_sub},
		{"mul", ecp_mul},
		{"__mul", ecp_mul},
        {"eq", ecp_eq},
		{"__eq", ecp_eq},
		{"__gc", ecp_destroy},
		{"__tostring", ecp_output},
		{"to_zcash", ecp_zcash_export},
		{NULL, NULL}
	};
	zen_add_class(L, "ecp", ecp_class, ecp_methods);
	
	act(L, "ECP curve is %s", ECP_CURVE_NAME);

	return 1;
}
