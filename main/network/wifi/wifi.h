#pragma once
#include "esp_err.h"
#include "esp_wifi.h"
#include <stdbool.h>
#include <stdint.h>

void init_wifi(void);

// Common driver init. Dispatches to wifi_start_sta() when a STA profile is
// stored, otherwise to wifi_start_ap() (open setup AP for provisioning).
void wifi_init(void);

esp_err_t wifi_scan(wifi_ap_record_t **out_aps, uint16_t *out_count, bool show_hidden);

esp_err_t wifi_connect(const char *ssid, const char *password, uint32_t timeout_ms);

// Take down the setup AP after successful provisioning (APSTA -> STA).
// No-op when already STA-only. STA auto-reconnects to the stored profile.
esp_err_t wifi_close_setup_ap(void);
