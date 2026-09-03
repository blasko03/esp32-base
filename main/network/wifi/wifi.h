#pragma once
#include "esp_err.h"
#include "esp_wifi.h"
#include <stdint.h>

void init_wifi(void);

esp_err_t wifi_scan(wifi_ap_record_t **out_aps, uint16_t *out_count, bool show_hidden);
