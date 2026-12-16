/*
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdint.h>
#include "esp_http_server.h"

/* Starts the https server for the hotspot address ip (network order). */
esp_err_t https_start(uint32_t ip, httpd_handle_t *out);
void https_stop(httpd_handle_t h);
