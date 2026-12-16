/*
 * Wi-Fi station with a setup hotspot, for ESP-IDF.
 *
 * - The network is kept by the Wi-Fi driver in the default NVS partition
 *   (WIFI_STORAGE_FLASH). Firmware that keeps it there too (and the NVS
 *   partition at the same place) leaves it for this one, and the other way
 *   round.
 * - With no network saved, when the saved one is not joined within
 *   setup_after_ms, when the BOOT key is held for boot_hold_ms, or on
 *   wifi_setup_open(), the device opens an open hotspot named after its
 *   address, e.g. "Radio 10.10.X.Y", next to its station. The address
 *   is 10.10.X.Y/24 by default, X.Y from the end of its MAC (see
 *   hotspot_ip and hotspot_mac_octets). On
 *   it, any name or address typed in a browser leads to the setup page (DNS
 *   answers every name with the device; TCP and UDP to other addresses are
 *   redirected to it): it lists the networks around, joins the one picked while
 *   the hotspot stays up and shows the device's new address, or why the
 *   network did not take (and the network saved before is put back). The
 *   page can carry the application's own fields too.
 * - The hotspot, its DNS server and its web server are the only listening
 *   sockets, and exist only while the hotspot is open; it closes
 *   close_after_ms after the device joined a network.
 *
 * SPDX-License-Identifier: MIT
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/* An extra field on the setup page, e.g. a server address. */
typedef struct {
    const char *key;            /* form field name */
    const char *label;
    const char *placeholder;    /* may be NULL */
    int         max_len;
    void      (*get)(char *out, size_t len, void *ctx);
    void      (*set)(const char *value, void *ctx);   /* called when saved non-empty */
    void       *ctx;
} wifi_setup_field_t;

typedef struct {
    const char *hotspot_name;       /* the SSID is "<name> <address>", e.g. "Radio 10.10.X.Y";
                                       NULL = "Setup"; up to 16 characters are used */
    uint8_t     hotspot_ip[4];      /* the device's address on the hotspot, whose /24 is the
                                       hotspot's network; all zero = { 10, 10, 0, 1 } */
    uint8_t     hotspot_mac_octets; /* how many of the address's last octets come from the end
                                       of the device's MAC: 0, 1 or 2 */
    const char *title;              /* the page's heading; NULL = "Wi-Fi setup" */
    uint32_t    setup_after_ms;     /* open the hotspot if not joined by then; 0 = 30000, UINT32_MAX = never */
    uint32_t    close_after_ms;     /* close it this long after joining; 0 = 60000 */
    int         boot_gpio;          /* key that opens the hotspot when held, active low; -1 = none */
    uint32_t    boot_hold_ms;       /* 0 = 3000 */
    const char *fallback_ssid;      /* joined while nothing is saved; NULL or "" = none */
    const char *fallback_password;
    const wifi_setup_field_t *fields;
    int         n_fields;
} wifi_setup_config_t;

/* BOOT is GPIO0 on the ESP32, ESP32-S2 and ESP32-S3; set boot_gpio for others. */
#define WIFI_SETUP_CONFIG_DEFAULT() { .boot_gpio = 0, .hotspot_mac_octets = 2 }

/*
 * Initialises netif, the default event loop (either may exist already),
 * Wi-Fi in station mode, and joins the saved network or opens the hotspot.
 * nvs_flash_init() must have been called. cfg is copied; fields must stay valid.
 */
esp_err_t wifi_setup_start(const wifi_setup_config_t *cfg);

/* Waits up to ms for an IP address on the station; true when there is one. */
bool wifi_setup_wait_ip(int ms);
/* Saves a network and joins it; progress shows on the setup page and in the log. */
void wifi_setup_join(const char *ssid, const char *password);
/* The network saved now, "" with none. */
void wifi_setup_saved_ssid(char *out, size_t len);
/* The station's address, "" while it has none. */
void wifi_setup_sta_ip(char *out, size_t len);
/* Opens the setup hotspot now. */
void wifi_setup_open(void);
bool wifi_setup_hotspot_active(void);
/* The hotspot's name (SSID), "" before it was first opened. */
const char *wifi_setup_hotspot_name(void);

#ifdef __cplusplus
}
#endif
