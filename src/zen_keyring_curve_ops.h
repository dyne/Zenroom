/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef ZEN_KEYRING_CURVE_OPS_H
#define ZEN_KEYRING_CURVE_OPS_H

#include <lua.h>
#include <hedley.h>

HEDLEY_PRIVATE int zen_keyring_credential_request(lua_State *L);
HEDLEY_PRIVATE int zen_keyring_credential_proof(lua_State *L);
HEDLEY_PRIVATE int zen_keyring_credential_tally(lua_State *L);
HEDLEY_PRIVATE int zen_keyring_pvss_share(lua_State *L);
HEDLEY_PRIVATE int zen_keyring_bbs_signature(lua_State *L);

#endif
