#pragma once
#include "esp_err.h"
#include "esp_wifi.h"
#include <stdbool.h>
#include <stdint.h>

void init_wifi(void);

esp_err_t wifi_scan(wifi_ap_record_t **out_aps, uint16_t *out_count, bool show_hidden);

esp_err_t wifi_connect(const char *ssid, const char *password, uint32_t timeout_ms);
