/* This file is part of Zenroom (https://zenroom.dyne.org)
 * SPDX-License-Identifier: AGPL-3.0-or-later
 */
#ifndef ZEN_KEYRING_POOL_H
#define ZEN_KEYRING_POOL_H

#include <stdbool.h>
#include <hedley.h>
#include <zenroom.h>

/* Cortex can start a VM without a pool because it has no OS entropy source. */
HEDLEY_PRIVATE bool zen_keyring_pool_setup(zenroom_t *Z);
HEDLEY_PRIVATE void zen_keyring_pool_release(zenroom_t *Z);

#endif
