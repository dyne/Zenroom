/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SRC_ZEN_KEYRING_GUARD_H_
#define SRC_ZEN_KEYRING_GUARD_H_

#include <lua.h>
#include <zen_keyring_pool.h>

HEDLEY_PRIVATE int zen_guarded_pcall(lua_State *L, int nargs, int nresults);

/* These entry points are called by trusted C code. The reference itself has
 * no authority to choose a slot, run a native operation or export a secret.
 */
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_push_ref(zenroom_t *Z, lua_State *L);
HEDLEY_PRIVATE void zen_keyring_wrap_zencode(lua_State *L);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_ref_check(
	zenroom_t *Z, lua_State *L, int index, const struct zen_keyring_authority *authority,
	enum zen_keyring_type type, enum zen_keyring_part part);

HEDLEY_PRIVATE bool zen_keyring_is_ref(lua_State *L, int index);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_ref_run(
	lua_State *L, int index, const struct zen_keyring_operation *operation, void *context);

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_ref_run_public(
	lua_State *L, int index, const struct zen_keyring_operation *operation, void *context);

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_ref_run_fsp(
	lua_State *L, int index, int session, const struct zen_keyring_fsp_operation *operation, void *context);

struct zen_keyring_kem_operation;
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_ref_run_kem(
	lua_State *L, int index, const struct zen_keyring_kem_operation *operation, void *context);
HEDLEY_PRIVATE int zen_keyring_kem_equal(lua_State *L);

HEDLEY_PRIVATE void zen_keyring_bind_output_dispatch(lua_State *L, int input);
HEDLEY_PRIVATE void zen_keyring_bind_jwk_steps(lua_State *L, int ast);
HEDLEY_PRIVATE void zen_keyring_clear_jwk_state(lua_State *L);

#endif  // SRC_ZEN_KEYRING_GUARD_H_
