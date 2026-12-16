/*
 * Sends a hotspot guest's traffic to any address to the device, see catchall.c.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdint.h>
#include "esp_netif.h"

/* After the hotspot's netif is up. */
void catchall_start(esp_netif_t *ap);
void catchall_stop(void);
/* An address the hotspot's DHCP server gave a guest (network order): ARP
 * for it is left to the guest. */
void catchall_guest(uint32_t addr);
