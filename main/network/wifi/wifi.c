#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "nvs_flash.h"

#include "lwip/err.h"
#include "lwip/sys.h"


#define WIFI_MAXIMUM_RETRY  5

/* Open setup AP for provisioning when no STA profile is stored.
 * APSTA (not pure AP) is used so wifi_scan() and POST /wifi/connect
 * work without any mode switch while unprovisioned.
 */
#define WIFI_SETUP_AP_SSID_PREFIX "ESP32-Setup"
#define WIFI_SETUP_AP_CHANNEL     1
#define WIFI_SETUP_AP_MAX_CONN    4

/* FreeRTOS event group to signal when we are connected*/
static EventGroupHandle_t s_wifi_event_group;

/* The event group allows multiple bits for each event, but we only care about two events:
 * - we are connected to the AP with an IP
 * - we failed to connect after the maximum amount of retries */
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_FAIL_BIT      BIT1

static const char *TAG = "wifi station";

static int s_retry_num = 0;

static bool wifi_sta_is_configured(void)
{
    wifi_config_t cfg;
    if (esp_wifi_get_config(WIFI_IF_STA, &cfg) != ESP_OK) {
        return false;
    }
    return cfg.sta.ssid[0] != '\0';
}

static void wifi_build_setup_ssid(char *out, size_t out_len)
{
    uint8_t mac[6] = {0};
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
        snprintf(out, out_len, "%s", WIFI_SETUP_AP_SSID_PREFIX);
        return;
    }
    snprintf(out, out_len, "%s-%02X%02X%02X",
             WIFI_SETUP_AP_SSID_PREFIX, mac[3], mac[4], mac[5]);
}


static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        if (wifi_sta_is_configured()) {
            esp_wifi_connect();
        } else {
            ESP_LOGI(TAG, "no stored WiFi config, skipping connect");
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        if (!wifi_sta_is_configured()) {
            ESP_LOGI(TAG, "not configured, ignoring disconnect event");
            return;
        }
        if (s_retry_num < WIFI_MAXIMUM_RETRY) {
            esp_wifi_connect();
            s_retry_num++;
            ESP_LOGI(TAG, "retry to connect to the AP");
        } else {
            xEventGroupSetBits(s_wifi_event_group, WIFI_FAIL_BIT);
        }
        ESP_LOGI(TAG,"connect to the AP fail");
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        ESP_LOGI(TAG, "got ip:" IPSTR, IP2STR(&event->ip_info.ip));
        s_retry_num = 0;
        xEventGroupSetBits(s_wifi_event_group, WIFI_CONNECTED_BIT);
    }
}

static void wifi_start_sta(void)
{
    // NOTE: no esp_wifi_set_config(WIFI_IF_STA) here on purpose, so a
    // profile stored in NVS flash by POST /wifi/connect survives reboot.
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA) );
    ESP_ERROR_CHECK(esp_wifi_start());

    ESP_LOGI(TAG, "wifi_init finished (STA).");

    /* Waiting until either the connection is established (WIFI_CONNECTED_BIT) or connection failed for the maximum
     * number of re-tries (WIFI_FAIL_BIT). The bits are set by event_handler() (see above) */
    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
            WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
            pdFALSE,
            pdFALSE,
            portMAX_DELAY);

    /* xEventGroupWaitBits() returns the bits before the call returned, hence we can test which event actually
     * happened. */
    if (bits & WIFI_CONNECTED_BIT) {
        wifi_config_t connected_cfg;
        const char *ssid = "?";
        if (esp_wifi_get_config(WIFI_IF_STA, &connected_cfg) == ESP_OK) {
            connected_cfg.sta.ssid[sizeof(connected_cfg.sta.ssid) - 1] = '\0';
            ssid = (const char *)connected_cfg.sta.ssid;
        }
        ESP_LOGI(TAG, "connected to ap SSID:%s", ssid);
    } else if (bits & WIFI_FAIL_BIT) {
        ESP_LOGI(TAG, "Failed to connect to stored SSID");
    } else {
        ESP_LOGE(TAG, "UNEXPECTED EVENT");
    }
}

static void wifi_start_ap(void)
{
    // No stored profile: open setup AP for provisioning. APSTA keeps the
    // STA interface alive so /wifi/scan and /wifi/connect work as usual.
    char ap_ssid[32];
    wifi_build_setup_ssid(ap_ssid, sizeof(ap_ssid));

    wifi_config_t wifi_config = {
        .ap = {
            .channel = WIFI_SETUP_AP_CHANNEL,
            .max_connection = WIFI_SETUP_AP_MAX_CONN,
            .authmode = WIFI_AUTH_OPEN,
            .ssid_len = strlen(ap_ssid)
        }
    };
    strncpy((char *)wifi_config.ap.ssid, ap_ssid, sizeof(wifi_config.ap.ssid) - 1);

    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_APSTA) );
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &wifi_config) );
    ESP_ERROR_CHECK(esp_wifi_start() );

    ESP_LOGI(TAG, "wifi_init finished (setup AP).");
    ESP_LOGI(TAG, "setup AP started SSID:%s, open http://192.168.4.1 to provision", ap_ssid);
}

void wifi_init(void)
{
    s_wifi_event_group = xEventGroupCreate();

    ESP_ERROR_CHECK(esp_netif_init());

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();
    esp_netif_create_default_wifi_ap();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    ESP_ERROR_CHECK(esp_event_handler_instance_register(WIFI_EVENT,
                                                        ESP_EVENT_ANY_ID,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_any_id));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(IP_EVENT,
                                                        IP_EVENT_STA_GOT_IP,
                                                        &event_handler,
                                                        NULL,
                                                        &instance_got_ip));

    if (wifi_sta_is_configured()) {
        wifi_start_sta();
    } else {
        wifi_start_ap();
    }
}

void init_wifi(void)
{
    //Initialize NVS
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
      ESP_ERROR_CHECK(nvs_flash_erase());
      ret = nvs_flash_init();
    }
    ESP_ERROR_CHECK(ret);

    if (CONFIG_LOG_MAXIMUM_LEVEL > CONFIG_LOG_DEFAULT_LEVEL) {
        /* If you only want to open more logs in the wifi module, you need to make the max level greater than the default level,
         * and call esp_log_level_set() before esp_wifi_init() to improve the log level of the wifi module. */
        esp_log_level_set("wifi", CONFIG_LOG_MAXIMUM_LEVEL);
    }

    ESP_LOGI(TAG, "starting WiFi");
    wifi_init();
}

esp_err_t wifi_scan(wifi_ap_record_t **out_aps, uint16_t *out_count, bool show_hidden){
    if (out_aps == NULL || out_count == NULL) {
        return ESP_ERR_INVALID_ARG;
    }
    *out_aps = NULL;
    *out_count = 0;

    wifi_scan_config_t config = {
        .show_hidden = show_hidden,
    };
    esp_err_t err = esp_wifi_scan_start(&config, true);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_scan_start failed: %s", esp_err_to_name(err));
        return err;
    }

    uint16_t num = 0;
    err = esp_wifi_scan_get_ap_num(&num);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_scan_get_ap_num failed: %s", esp_err_to_name(err));
        return err;
    }
    ESP_LOGI(TAG, "Found %d APs", num);

    if (num == 0) {
        return ESP_OK;
    }

    wifi_ap_record_t *list = (wifi_ap_record_t *)malloc(num * sizeof(wifi_ap_record_t));
    if (list == NULL) {
        ESP_LOGE(TAG, "malloc for scan list failed");
        return ESP_ERR_NO_MEM;
    }
    memset(list, 0, num * sizeof(wifi_ap_record_t));

    uint16_t count = num;
    err = esp_wifi_scan_get_ap_records(&count, list);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_scan_get_ap_records failed: %s", esp_err_to_name(err));
        free(list);
        return err;
    }

    *out_aps = list;
    *out_count = count;
    return ESP_OK;
}

esp_err_t wifi_connect(const char *ssid, const char *password, uint32_t timeout_ms)
{
    if (ssid == NULL || ssid[0] == '\0' || strlen(ssid) > 32) {
        return ESP_ERR_INVALID_ARG;
    }
    if (password != NULL && strlen(password) > 64) {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_wifi_event_group == NULL) {
        ESP_LOGE(TAG, "wifi not initialized");
        return ESP_ERR_INVALID_STATE;
    }
    if (password == NULL) {
        password = "";
    }

    wifi_sta_config_t sta = {
        // Accept any authmode; OPEN is the weakest threshold.
        .threshold.authmode = WIFI_AUTH_OPEN,
    };
    strncpy((char *)sta.ssid, ssid, sizeof(sta.ssid) - 1);
    strncpy((char *)sta.password, password, sizeof(sta.password) - 1);

    wifi_config_t cfg = {
        .sta = sta,
    };

    xEventGroupClearBits(s_wifi_event_group, WIFI_CONNECTED_BIT | WIFI_FAIL_BIT);
    s_retry_num = 0;

    // Drop current connection (if any) before applying the new profile.
    esp_wifi_disconnect();

    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &cfg);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_config failed: %s", esp_err_to_name(err));
        return err;
    }

    err = esp_wifi_connect();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_connect failed: %s", esp_err_to_name(err));
        return err;
    }

    EventBits_t bits = xEventGroupWaitBits(s_wifi_event_group,
            WIFI_CONNECTED_BIT | WIFI_FAIL_BIT,
            pdFALSE,
            pdFALSE,
            pdMS_TO_TICKS(timeout_ms));

    if (bits & WIFI_CONNECTED_BIT) {
        ESP_LOGI(TAG, "connected to SSID:%s", ssid);
        return ESP_OK;
    }
    if (bits & WIFI_FAIL_BIT) {
        ESP_LOGI(TAG, "failed to connect to SSID:%s", ssid);
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "connect to SSID:%s timed out", ssid);
    return ESP_ERR_TIMEOUT;
}

esp_err_t wifi_close_setup_ap(void)
{
    wifi_mode_t mode;
    esp_err_t err = esp_wifi_get_mode(&mode);
    if (err != ESP_OK) {
        return err;
    }
    if (mode == WIFI_MODE_STA) {
        return ESP_OK;
    }
    ESP_LOGI(TAG, "closing setup AP, switching to STA-only");
    err = esp_wifi_stop();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_stop failed: %s", esp_err_to_name(err));
        return err;
    }
    err = esp_wifi_set_mode(WIFI_MODE_STA);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_set_mode failed: %s", esp_err_to_name(err));
        esp_wifi_start();
        return err;
    }
    err = esp_wifi_start();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "esp_wifi_start failed: %s", esp_err_to_name(err));
        return err;
    }
    // STA_START auto-connects to the stored profile.
    return ESP_OK;
}
