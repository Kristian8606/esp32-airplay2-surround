#pragma once

/* /api/amp for the speaker page's Amplifier card (web_amp.c). Only in
 * builds with CONFIG_SPK_AMP_TAS5805M. */

#include "esp_http_server.h"

void web_amp_register(httpd_handle_t server);
