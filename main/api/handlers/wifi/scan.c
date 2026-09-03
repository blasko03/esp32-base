#include "api/handlers/wifi/scan.h"
#include "api/http.h"
#include "network/wifi/wifi.h"
#include "esp_http_server.h"
#include <esp_log.h>
#include "esp_wifi.h"
#include "esp_err.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <stdbool.h>

static const char *TAG = "WIFI_SCAN";

static const char *authmode_to_str(wifi_auth_mode_t mode)
{
    switch (mode) {
    case WIFI_AUTH_OPEN:                return "OPEN";
    case WIFI_AUTH_WEP:                 return "WEP";
    case WIFI_AUTH_WPA_PSK:             return "WPA_PSK";
    case WIFI_AUTH_WPA2_PSK:            return "WPA2_PSK";
    case WIFI_AUTH_WPA_WPA2_PSK:        return "WPA_WPA2_PSK";
    case WIFI_AUTH_ENTERPRISE:          return "ENTERPRISE";
    case WIFI_AUTH_WPA3_PSK:            return "WPA3_PSK";
    case WIFI_AUTH_WPA2_WPA3_PSK:       return "WPA2_WPA3_PSK";
    case WIFI_AUTH_WAPI_PSK:            return "WAPI_PSK";
    case WIFI_AUTH_OWE:                 return "OWE";
    case WIFI_AUTH_WPA3_ENT_192:        return "WPA3_ENT_192";
    case WIFI_AUTH_DPP:                 return "DPP";
    default:                            return "UNKNOWN";
    }
}

static const char *cipher_to_str(wifi_cipher_type_t cipher)
{
    switch (cipher) {
    case WIFI_CIPHER_TYPE_NONE:         return "NONE";
    case WIFI_CIPHER_TYPE_WEP40:        return "WEP40";
    case WIFI_CIPHER_TYPE_WEP104:       return "WEP104";
    case WIFI_CIPHER_TYPE_TKIP:         return "TKIP";
    case WIFI_CIPHER_TYPE_CCMP:         return "CCMP";
    case WIFI_CIPHER_TYPE_TKIP_CCMP:    return "TKIP_CCMP";
    case WIFI_CIPHER_TYPE_AES_CMAC128:  return "AES_CMAC128";
    case WIFI_CIPHER_TYPE_SMS4:         return "SMS4";
    case WIFI_CIPHER_TYPE_GCMP:         return "GCMP";
    case WIFI_CIPHER_TYPE_GCMP256:      return "GCMP256";
    default:                            return "UNKNOWN";
    }
}

static const char *second_chan_to_str(wifi_second_chan_t second)
{
    switch (second) {
    case WIFI_SECOND_CHAN_NONE:  return "NONE";
    case WIFI_SECOND_CHAN_ABOVE: return "ABOVE";
    case WIFI_SECOND_CHAN_BELOW: return "BELOW";
    default:                     return "UNKNOWN";
    }
}

static esp_err_t wifi_scan_handler(httpd_req_t *req)
{
    wifi_ap_record_t *list = NULL;
    uint16_t count = 0;
    esp_err_t err = wifi_scan(&list, &count, false);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi_scan failed: %s", esp_err_to_name(err));
        if (err == ESP_ERR_NO_MEM) {
            return send_json_error(req, "500 Internal Server Error", "out_of_memory");
        }
        return send_json_error(req, "500 Internal Server Error", "scan_failed");
    }

    cJSON *root = cJSON_CreateObject();
    cJSON *networks = NULL;
    if (root == NULL) {
        free(list);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    cJSON_AddNumberToObject(root, "count", count);
    networks = cJSON_AddArrayToObject(root, "networks");
    if (networks == NULL) {
        cJSON_Delete(root);
        free(list);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    for (uint16_t i = 0; i < count; i++) {
        wifi_ap_record_t *ap = &list[i];
        cJSON *ap_obj = cJSON_CreateObject();
        if (ap_obj == NULL) {
            continue;
        }
        cJSON_AddItemToArray(networks, ap_obj);

        // SSID is not guaranteed to be NUL-terminated, copy safely.
        char ssid[33];
        memcpy(ssid, ap->ssid, sizeof(ssid) - 1);
        ssid[sizeof(ssid) - 1] = '\0';
        cJSON_AddStringToObject(ap_obj, "ssid", ssid);

        char bssid[18];
        snprintf(bssid, sizeof(bssid), "%02x:%02x:%02x:%02x:%02x:%02x",
                 ap->bssid[0], ap->bssid[1], ap->bssid[2],
                 ap->bssid[3], ap->bssid[4], ap->bssid[5]);
        cJSON_AddStringToObject(ap_obj, "bssid", bssid);

        cJSON_AddNumberToObject(ap_obj, "rssi", ap->rssi);
        cJSON_AddNumberToObject(ap_obj, "channel", ap->primary);
        cJSON_AddStringToObject(ap_obj, "secondary_channel", second_chan_to_str(ap->second));

        cJSON_AddStringToObject(ap_obj, "authmode", authmode_to_str(ap->authmode));
        cJSON_AddNumberToObject(ap_obj, "authmode_code", ap->authmode);
        cJSON_AddStringToObject(ap_obj, "pairwise_cipher", cipher_to_str(ap->pairwise_cipher));
        cJSON_AddStringToObject(ap_obj, "group_cipher", cipher_to_str(ap->group_cipher));

        cJSON *phy = cJSON_CreateObject();
        if (phy != NULL) {
            cJSON_AddBoolToObject(phy, "11b", ap->phy_11b ? true : false);
            cJSON_AddBoolToObject(phy, "11g", ap->phy_11g ? true : false);
            cJSON_AddBoolToObject(phy, "11n", ap->phy_11n ? true : false);
            cJSON_AddBoolToObject(phy, "lr", ap->phy_lr ? true : false);
            cJSON_AddBoolToObject(phy, "11a", ap->phy_11a ? true : false);
            cJSON_AddBoolToObject(phy, "11ac", ap->phy_11ac ? true : false);
            cJSON_AddBoolToObject(phy, "11ax", ap->phy_11ax ? true : false);
            cJSON_AddItemToObject(ap_obj, "phy", phy);
        }

        cJSON_AddBoolToObject(ap_obj, "wps", ap->wps ? true : false);
        cJSON_AddBoolToObject(ap_obj, "ftm_responder", ap->ftm_responder ? true : false);
        cJSON_AddBoolToObject(ap_obj, "ftm_initiator", ap->ftm_initiator ? true : false);

        cJSON_AddNumberToObject(ap_obj, "bandwidth", ap->bandwidth);

        // Country code, only if the AP advertises one.
        if (ap->country.cc[0] != '\0') {
            char cc[4];
            memcpy(cc, ap->country.cc, 3);
            cc[3] = '\0';
            cJSON_AddStringToObject(ap_obj, "country", cc);
        }
    }
    free(list);

    char *out = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (out == NULL) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }

    httpd_resp_set_type(req, "application/json");
    esp_err_t r = httpd_resp_send(req, out, HTTPD_RESP_USE_STRLEN);
    cJSON_free(out);
    return r;
}

const httpd_uri_t wifi_scan_uri = {
    .uri      = "/wifi/scan",
    .method   = HTTP_GET,
    .handler  = wifi_scan_handler,
    .user_ctx = NULL
};
