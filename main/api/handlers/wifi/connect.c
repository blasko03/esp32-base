#include "api/handlers/wifi/connect.h"
#include "api/http.h"
#include "network/wifi/wifi.h"
#include "esp_http_server.h"
#include <esp_log.h>
#include "esp_err.h"
#include "cJSON.h"
#include <string.h>
#include <stdlib.h>

static const char *TAG = "WIFI_CONNECT";

#define WIFI_CONNECT_MAX_BODY 512
#define WIFI_CONNECT_TIMEOUT_MS 15000

static esp_err_t send_json_ok(httpd_req_t *req, const char *ssid)
{
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    cJSON_AddStringToObject(root, "status", "connected");
    cJSON_AddStringToObject(root, "ssid", ssid);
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

static esp_err_t wifi_connect_handler(httpd_req_t *req)
{
    if (req->content_len <= 0 || req->content_len > WIFI_CONNECT_MAX_BODY) {
        return send_json_error(req, "400 Bad Request", "invalid_body");
    }

    char *buf = malloc(req->content_len + 1);
    if (buf == NULL) {
        return send_json_error(req, "500 Internal Server Error", "out_of_memory");
    }

    size_t received = 0;
    while (received < (size_t)req->content_len) {
        int ret = httpd_req_recv(req, buf + received, req->content_len - received);
        if (ret <= 0) {
            free(buf);
            return send_json_error(req, "400 Bad Request", "invalid_body");
        }
        received += ret;
    }
    buf[req->content_len] = '\0';

    cJSON *root = cJSON_Parse(buf);
    free(buf);
    if (root == NULL) {
        return send_json_error(req, "400 Bad Request", "invalid_json");
    }

    const cJSON *ssid_item = cJSON_GetObjectItemCaseSensitive(root, "ssid");
    const cJSON *pass_item = cJSON_GetObjectItemCaseSensitive(root, "password");

    if (!cJSON_IsString(ssid_item) || ssid_item->valuestring == NULL ||
        ssid_item->valuestring[0] == '\0' || strlen(ssid_item->valuestring) > 32) {
        cJSON_Delete(root);
        return send_json_error(req, "400 Bad Request", "missing_ssid");
    }
    const char *ssid = ssid_item->valuestring;

    const char *password = "";
    if (pass_item != NULL) {
        if (!cJSON_IsString(pass_item) || pass_item->valuestring == NULL ||
            strlen(pass_item->valuestring) > 64) {
            cJSON_Delete(root);
            return send_json_error(req, "400 Bad Request", "invalid_password");
        }
        password = pass_item->valuestring;
    }

    // Copy out: root is deleted before the blocking wifi_connect call
    // so the response can safely reference the values afterwards.
    char ssid_copy[33];
    char pass_copy[65];
    strncpy(ssid_copy, ssid, sizeof(ssid_copy) - 1);
    ssid_copy[sizeof(ssid_copy) - 1] = '\0';
    strncpy(pass_copy, password, sizeof(pass_copy) - 1);
    pass_copy[sizeof(pass_copy) - 1] = '\0';
    cJSON_Delete(root);

    ESP_LOGI(TAG, "connect request ssid:%s", ssid_copy);
    esp_err_t err = wifi_connect(ssid_copy, pass_copy, WIFI_CONNECT_TIMEOUT_MS);
    if (err == ESP_ERR_INVALID_ARG) {
        return send_json_error(req, "400 Bad Request", "invalid_request");
    }
    if (err == ESP_ERR_TIMEOUT) {
        return send_json_error(req, "504 Gateway Timeout", "connect_timeout");
    }
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "wifi_connect failed: %s", esp_err_to_name(err));
        return send_json_error(req, "500 Internal Server Error", "connect_failed");
    }

    esp_err_t r = send_json_ok(req, ssid_copy);
    // Best effort: take down the setup AP now that STA is provisioned.
    // The client already has its response at this point.
    if (wifi_close_setup_ap() != ESP_OK) {
        ESP_LOGW(TAG, "failed to close setup AP");
    }
    return r;
}

const httpd_uri_t wifi_connect_uri = {
    .uri      = "/wifi/connect",
    .method   = HTTP_PUT,
    .handler  = wifi_connect_handler,
    .user_ctx = NULL
};
