#pragma once
#include "esp_http_server.h"

httpd_handle_t start_api_http_server();

// Shared JSON error responder for API handlers.
esp_err_t send_json_error(httpd_req_t *req, const char *status, const char *msg);