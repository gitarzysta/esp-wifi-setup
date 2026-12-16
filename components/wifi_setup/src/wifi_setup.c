/*
 * Wi-Fi station with the setup hotspot as fallback, see wifi_setup.h.
 *
 * SPDX-License-Identifier: MIT
 */
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "driver/gpio.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "portal.h"
#include "wifi_setup.h"

static const char *TAG = "wifi_setup";

#define GOT_IP       BIT0
#define TRIES        3              /* failed joins of a picked network before giving up on it */
#define RETRY_US     2000000

static wifi_setup_config_t s_cfg;
static EventGroupHandle_t s_events;
static esp_netif_t *s_sta;
static esp_timer_handle_t s_retry, s_fallback, s_close;
static wifi_config_t s_before;      /* the network saved before one picked in setup */
static bool s_picked;               /* joining a network just picked, not yet joined */
static int s_fails;
static char s_fail_text[96];       /* why the last picked network did not take */

void wifi_setup_saved_ssid(char *out, size_t len)
{
    wifi_config_t c = { 0 };
    esp_wifi_get_config(WIFI_IF_STA, &c);
    strlcpy(out, (const char *)c.sta.ssid, MIN(len, sizeof(c.sta.ssid) + 1));
}

void wifi_setup_sta_ip(char *out, size_t len)
{
    esp_netif_ip_info_t ip;
    if ((xEventGroupGetBits(s_events) & GOT_IP) && esp_netif_get_ip_info(s_sta, &ip) == ESP_OK) {
        snprintf(out, len, IPSTR, IP2STR(&ip.ip));
    } else if (len) {
        out[0] = 0;
    }
}

bool wifi_setup_wait_ip(int ms)
{
    return xEventGroupWaitBits(s_events, GOT_IP, pdFALSE, pdTRUE, pdMS_TO_TICKS(ms)) & GOT_IP;
}

static void connect_later(int64_t us)
{
    esp_timer_stop(s_retry);
    esp_timer_start_once(s_retry, us);
}

static void retry(void *arg)
{
    char ssid[33];
    wifi_setup_saved_ssid(ssid, sizeof(ssid));
    if (ssid[0]) {
        esp_wifi_connect();
    }
}

void wifi_setup_open(void)
{
    if (portal_active()) {
        return;
    }
    esp_timer_stop(s_close);
    portal_open(&s_cfg);
    char ssid[33];
    wifi_setup_saved_ssid(ssid, sizeof(ssid));
    bool up = xEventGroupGetBits(s_events) & GOT_IP;
    ESP_LOGI(TAG, "setup hotspot %s open%s%s", portal_ssid(), ssid[0] ? (up ? ", on " : ", still trying ") : "", ssid);
}

bool wifi_setup_hotspot_active(void)
{
    return portal_active();
}

const char *wifi_setup_hotspot_name(void)
{
    return portal_ssid();
}

static void close_setup(void *arg)
{
    portal_close();
}

/* No address yet some time after start: the saved network is out of reach. */
static void fallback(void *arg)
{
    if (!(xEventGroupGetBits(s_events) & GOT_IP)) {
        wifi_setup_open();
    }
}

void wifi_setup_join(const char *ssid, const char *password)
{
    wifi_config_t c = { 0 };
    if (!s_picked) {
        memset(&s_before, 0, sizeof(s_before));
        esp_wifi_get_config(WIFI_IF_STA, &s_before);
    }
    strlcpy((char *)c.sta.ssid, ssid, sizeof(c.sta.ssid));
    strlcpy((char *)c.sta.password, password, sizeof(c.sta.password));
    c.sta.scan_method = WIFI_ALL_CHANNEL_SCAN;
    c.sta.sort_method = WIFI_CONNECT_AP_BY_SIGNAL;
    s_picked = true;
    s_fails = 0;
    s_fail_text[0] = 0;
    esp_timer_stop(s_close);
    char text[96];
    snprintf(text, sizeof(text), "Connecting to %s...", ssid);
    portal_set_status(text, false);
    ESP_LOGI(TAG, "%s", text);
    xEventGroupClearBits(s_events, GOT_IP);
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &c);   /* saved by the driver */
    connect_later(100000);
}

static void picked_failed(const char *ssid, int reason)
{
    char text[96];
    switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
    case WIFI_REASON_NO_AP_FOUND_W_COMPATIBLE_SECURITY:
    case WIFI_REASON_NO_AP_FOUND_IN_AUTHMODE_THRESHOLD:
    case WIFI_REASON_NO_AP_FOUND_IN_RSSI_THRESHOLD:
        snprintf(text, sizeof(text), "%s not found", ssid);
        break;
    case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_AUTH_FAIL:
    case WIFI_REASON_AUTH_EXPIRE:
    case WIFI_REASON_MIC_FAILURE:
        snprintf(text, sizeof(text), "Wrong password for %s?", ssid);
        break;
    default:
        snprintf(text, sizeof(text), "Couldn't join %s (reason %d)", ssid, reason);
        break;
    }
    ESP_LOGW(TAG, "%s", text);
    portal_set_status(text, true);
    strlcpy(s_fail_text, text, sizeof(s_fail_text));
    s_picked = false;
    /* Put back what worked before, so a typo does not replace it. */
    if (s_before.sta.ssid[0]) {
        esp_wifi_set_config(WIFI_IF_STA, &s_before);
    }
}

static void on_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        char ssid[33];
        wifi_setup_saved_ssid(ssid, sizeof(ssid));
        if (ssid[0]) {
            ESP_LOGI(TAG, "joining %s", ssid);
            esp_wifi_connect();
            if (s_cfg.setup_after_ms != UINT32_MAX) {
                esp_timer_start_once(s_fallback, (int64_t)s_cfg.setup_after_ms * 1000);
            }
        } else {
            ESP_LOGI(TAG, "no network saved");
            wifi_setup_open();
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *e = data;
        xEventGroupClearBits(s_events, GOT_IP);
        if (s_picked && ++s_fails >= TRIES) {
            char ssid[33] = { 0 };
            memcpy(ssid, e->ssid, MIN(e->ssid_len, 32));
            picked_failed(ssid, e->reason);
        }
        connect_later(s_picked ? 1000000 : RETRY_US);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = data;
        char ssid[33], text[200];
        wifi_setup_saved_ssid(ssid, sizeof(ssid));
        if (s_fail_text[0]) {
            snprintf(text, sizeof(text), "%s Back on %s: " IPSTR, s_fail_text, ssid, IP2STR(&e->ip_info.ip));
        } else {
            snprintf(text, sizeof(text), "Connected to %s: " IPSTR, ssid, IP2STR(&e->ip_info.ip));
        }
        ESP_LOGI(TAG, "%s", text);
        bool failed = s_fail_text[0];
        s_fail_text[0] = 0;
        s_picked = false;
        s_fails = 0;
        xEventGroupSetBits(s_events, GOT_IP);
        if (portal_active()) {
            portal_set_status(text, failed);
            if (!failed) {
                esp_timer_stop(s_close);
                esp_timer_start_once(s_close, (int64_t)s_cfg.close_after_ms * 1000);
            }
        }
    }
}

/* Holding BOOT opens the hotspot. */
static void boot_task(void *arg)
{
    gpio_config_t io = {
        .pin_bit_mask = 1ULL << s_cfg.boot_gpio,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&io);
    int held = 0;
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(100));
        held = gpio_get_level(s_cfg.boot_gpio) == 0 ? held + 100 : 0;
        if (held == (int)(s_cfg.boot_hold_ms / 100 * 100)) {
            ESP_LOGI(TAG, "BOOT held");
            wifi_setup_open();
        }
    }
}

esp_err_t wifi_setup_start(const wifi_setup_config_t *cfg)
{
    if (s_events) {
        return ESP_ERR_INVALID_STATE;
    }
    s_cfg = *cfg;
    if (!s_cfg.hotspot_name) s_cfg.hotspot_name = "Setup";
    if (!(s_cfg.hotspot_ip[0] | s_cfg.hotspot_ip[1] | s_cfg.hotspot_ip[2] | s_cfg.hotspot_ip[3])) {
        static const uint8_t def[4] = { 10, 10, 0, 1 };
        memcpy(s_cfg.hotspot_ip, def, 4);
    }
    if (s_cfg.hotspot_mac_octets > 2) s_cfg.hotspot_mac_octets = 2;
    if (!s_cfg.title) s_cfg.title = "Wi-Fi setup";
    if (!s_cfg.setup_after_ms) s_cfg.setup_after_ms = 30000;
    if (!s_cfg.close_after_ms) s_cfg.close_after_ms = 60000;
    if (!s_cfg.boot_hold_ms) s_cfg.boot_hold_ms = 3000;
    s_events = xEventGroupCreate();
    esp_err_t err = esp_netif_init();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    err = esp_event_loop_create_default();
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        return err;
    }
    s_sta = esp_netif_create_default_wifi_sta();
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wcfg), TAG, "esp_wifi_init");
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_event, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_event, NULL));
    const esp_timer_create_args_t t1 = { .callback = retry, .name = "wifi_retry" };
    const esp_timer_create_args_t t2 = { .callback = fallback, .name = "wifi_setup" };
    const esp_timer_create_args_t t3 = { .callback = close_setup, .name = "wifi_close" };
    esp_timer_create(&t1, &s_retry);
    esp_timer_create(&t2, &s_fallback);
    esp_timer_create(&t3, &s_close);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    char ssid[33];
    wifi_setup_saved_ssid(ssid, sizeof(ssid));
    if (!ssid[0] && s_cfg.fallback_ssid && s_cfg.fallback_ssid[0]) {
        wifi_config_t c = { 0 };
        strlcpy((char *)c.sta.ssid, s_cfg.fallback_ssid, sizeof(c.sta.ssid));
        strlcpy((char *)c.sta.password, s_cfg.fallback_password ? s_cfg.fallback_password : "",
                sizeof(c.sta.password));
        esp_wifi_set_config(WIFI_IF_STA, &c);
    }
    ESP_ERROR_CHECK(esp_wifi_set_ps(WIFI_PS_NONE));
    ESP_ERROR_CHECK(esp_wifi_start());
    if (s_cfg.boot_gpio >= 0) {
        xTaskCreate(boot_task, "boot_key", 2048, NULL, 2, NULL);
    }
    return ESP_OK;
}
