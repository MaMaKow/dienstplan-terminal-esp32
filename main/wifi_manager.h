#pragma once

#include "esp_err.h"
#ifdef __cplusplus
extern "C" {
#endif
#include <stdbool.h>
void wifi_init(void);
esp_err_t wifi_manager_connect(void);
bool wifi_is_connected(void);
#ifdef __cplusplus
}
#endif
