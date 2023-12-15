#pragma once

#include <stddef.h>
#include "esp_err.h"

enum up_state { UP_MODEM, UP_NETWORK, UP_SERVER, UP_ONLINE };

struct link_ops {
    esp_err_t (*start)(void);
    esp_err_t (*attach)(void);
    esp_err_t (*open)(void);
    esp_err_t (*publish)(const char *msg, size_t len);  // returns once the server has acked
    enum up_state (*probe)(void);                       // how far up the link still is
};

extern const struct link_ops lte_link;
extern const struct link_ops wifi_link;

void uplink_start(void);
void nap(int ms);
