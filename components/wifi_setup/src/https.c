/*
 * The setup page over https (CONFIG_WIFI_SETUP_HTTPS), with a self-signed
 * certificate for the hotspot's address. Each device makes its own key and
 * certificate on first use and keeps them in NVS (namespace "wifi_setup").
 *
 * SPDX-License-Identifier: MIT
 */
#include "sdkconfig.h"
#if CONFIG_WIFI_SETUP_HTTPS

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_https_server.h"
#include "esp_log.h"
#include "esp_random.h"
#include "nvs.h"
#include "mbedtls/pk.h"
#include "mbedtls/ecp.h"
#include "mbedtls/x509_crt.h"
#include "https.h"

static const char *TAG = "wifi_setup";

#define NS          "wifi_setup"
#define DER_MAX     1024
#define NOT_BEFORE  "20250101000000"
#define NOT_AFTER   "20551231235959"    /* 30 years from 2025 */

static int rng(void *ctx, unsigned char *buf, size_t len)
{
    esp_fill_random(buf, len);
    return 0;
}

/* DER key and certificate for ip, written at the end of key/cert like
 * mbedtls does; their lengths in *klen, *clen. */
static esp_err_t make_cert(uint32_t ip, uint8_t *key, int *klen, uint8_t *cert, int *clen)
{
    mbedtls_pk_context pk;
    mbedtls_x509write_cert crt;
    mbedtls_pk_init(&pk);
    mbedtls_x509write_crt_init(&crt);
    esp_err_t err = ESP_FAIL;
    char cn[32];
    const uint8_t *b = (const uint8_t *)&ip;
    snprintf(cn, sizeof(cn), "CN=%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
    uint8_t serial[16];
    esp_fill_random(serial, sizeof(serial));
    serial[0] &= 0x7f;                      /* positive */
    mbedtls_x509_san_list san = {
        .node = { .type = MBEDTLS_X509_SAN_IP_ADDRESS,
                  .san.unstructured_name = { .p = (unsigned char *)&ip, .len = 4 } },
    };
    if (mbedtls_pk_setup(&pk, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY)) ||
        mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(pk), rng, NULL)) {
        goto out;
    }
    mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
    mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
    mbedtls_x509write_crt_set_subject_key(&crt, &pk);
    mbedtls_x509write_crt_set_issuer_key(&crt, &pk);
    if (mbedtls_x509write_crt_set_subject_name(&crt, cn) ||
        mbedtls_x509write_crt_set_issuer_name(&crt, cn) ||
        mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial)) ||
        mbedtls_x509write_crt_set_validity(&crt, NOT_BEFORE, NOT_AFTER) ||
        mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1) ||
        mbedtls_x509write_crt_set_subject_alternative_name(&crt, &san)) {
        goto out;
    }
    *clen = mbedtls_x509write_crt_der(&crt, cert, DER_MAX, rng, NULL);
    *klen = mbedtls_pk_write_key_der(&pk, key, DER_MAX);
    if (*clen > 0 && *klen > 0) {
        err = ESP_OK;
    }
out:
    mbedtls_x509write_crt_free(&crt);
    mbedtls_pk_free(&pk);
    return err;
}

/* Loads the stored key and certificate for ip, or makes and stores them. */
static esp_err_t get_cert(uint32_t ip, uint8_t **key, size_t *klen, uint8_t **cert, size_t *clen)
{
    nvs_handle_t h;
    uint32_t stored_ip = 0;
    *key = malloc(DER_MAX);
    *cert = malloc(DER_MAX);
    if (!*key || !*cert) {
        return ESP_ERR_NO_MEM;
    }
    *klen = *clen = DER_MAX;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) {
        return ESP_FAIL;
    }
    if (nvs_get_u32(h, "cert_ip", &stored_ip) == ESP_OK && stored_ip == ip &&
        nvs_get_blob(h, "key", *key, klen) == ESP_OK && nvs_get_blob(h, "cert", *cert, clen) == ESP_OK) {
        nvs_close(h);
        return ESP_OK;
    }
    uint8_t *kbuf = malloc(DER_MAX), *cbuf = malloc(DER_MAX);
    int kl = 0, cl = 0;
    esp_err_t err = kbuf && cbuf ? make_cert(ip, kbuf, &kl, cbuf, &cl) : ESP_ERR_NO_MEM;
    if (err == ESP_OK) {
        memcpy(*key, kbuf + DER_MAX - kl, kl);
        memcpy(*cert, cbuf + DER_MAX - cl, cl);
        *klen = kl;
        *clen = cl;
        nvs_set_blob(h, "key", *key, kl);
        nvs_set_blob(h, "cert", *cert, cl);
        nvs_set_u32(h, "cert_ip", ip);
        nvs_commit(h);
        ESP_LOGI(TAG, "made a certificate for the hotspot address, valid until 2055");
    }
    free(kbuf);
    free(cbuf);
    nvs_close(h);
    return err;
}

esp_err_t https_start(uint32_t ip, httpd_handle_t *out)
{
    uint8_t *key = NULL, *cert = NULL;
    size_t klen, clen;
    esp_err_t err = get_cert(ip, &key, &klen, &cert, &clen);
    if (err == ESP_OK) {
        httpd_ssl_config_t c = HTTPD_SSL_CONFIG_DEFAULT();
        c.httpd.uri_match_fn = httpd_uri_match_wildcard;
        c.httpd.stack_size = 8192;
        c.httpd.max_open_sockets = 2;
        c.httpd.lru_purge_enable = true;
        c.httpd.ctrl_port = 32770;
        c.servercert = cert;
        c.servercert_len = clen;
        c.prvtkey_pem = key;
        c.prvtkey_len = klen;
        err = httpd_ssl_start(out, &c);     /* copies the certificate and key */
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "no https server: %s", esp_err_to_name(err));
    }
    free(key);
    free(cert);
    return err;
}

void https_stop(httpd_handle_t h)
{
    httpd_ssl_stop(h);
}

#endif
