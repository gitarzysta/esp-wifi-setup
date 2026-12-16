/*
 * Joins the saved network, or opens the hotspot "Demo 10.10.X.Y" with the
 * setup page, which also asks for a device name.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include "esp_log.h"
#include "nvs_flash.h"
#include "wifi_setup.h"

static char s_name[32] = "demo";

static void name_get(char *out, size_t len, void *ctx)
{
    strlcpy(out, s_name, len);
}

static void name_set(const char *value, void *ctx)
{
    strlcpy(s_name, value, sizeof(s_name));
    ESP_LOGI("example", "device name now %s", s_name);
}

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());

    static const wifi_setup_field_t fields[] = {
        { .key = "name", .label = "Device name", .placeholder = "demo", .max_len = 31,
          .get = name_get, .set = name_set },
    };
    wifi_setup_config_t cfg = WIFI_SETUP_CONFIG_DEFAULT();
    cfg.hotspot_name = "Demo";
    cfg.title = "Demo setup";
    cfg.fields = fields;
    cfg.n_fields = 1;
    ESP_ERROR_CHECK(wifi_setup_start(&cfg));

    while (!wifi_setup_wait_ip(60000)) {
        ESP_LOGI("example", "no network yet%s%s", wifi_setup_hotspot_active() ? ", hotspot " : "",
                 wifi_setup_hotspot_name());
    }
    char ip[16];
    wifi_setup_sta_ip(ip, sizeof(ip));
    ESP_LOGI("example", "online at %s", ip);
}
