/*
 * The setup hotspot: an open access point, a DNS server that answers every
 * name with the device's address, and the setup page.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include "wifi_setup.h"

/* Wi-Fi must be started. cfg stays valid while the hotspot is used. */
void portal_open(const wifi_setup_config_t *cfg);
void portal_close(void);
bool portal_active(void);
const char *portal_ssid(void);
/* What the page shows: "" while waiting for a network to be picked, then
 * "Connecting to X...", "Wrong password for X?", "Connected to X: ...". */
void portal_set_status(const char *text, bool failed);
