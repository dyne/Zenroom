/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef ZEN_KEYRING_GUARD_H
#define ZEN_KEYRING_GUARD_H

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

#endif
