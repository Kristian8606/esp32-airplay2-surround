#pragma once

#include <stdbool.h>

#include "esp_http_server.h"

esp_err_t strm_nas_handler(httpd_req_t *req);

/* Whether url is on a DLNA server that answered a NAS search since boot (an
 * http:// URL with its IPv4 address): the Now playing card lights NAS. */
bool strm_nas_serves(const char *url);
