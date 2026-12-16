/*
 * Sends a hotspot guest's traffic to any address to the device, see catchall.c.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include "esp_netif.h"

/* After the hotspot's netif is up. */
void catchall_start(esp_netif_t *ap);
void catchall_stop(void);
