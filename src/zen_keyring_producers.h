/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef SRC_ZEN_KEYRING_PRODUCERS_H_
#define SRC_ZEN_KEYRING_PRODUCERS_H_

#include <zen_keyring_pool.h>

HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_create_key(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type);
HEDLEY_PRIVATE enum zen_keyring_result zen_keyring_create_from_source(
	zenroom_t *Z, const struct zen_keyring_identity *identity, const char *scope,
	enum zen_keyring_type type, const char *name, size_t index);

#endif  // SRC_ZEN_KEYRING_PRODUCERS_H_
