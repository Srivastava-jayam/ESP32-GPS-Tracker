#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

typedef void (*at_urc_cb)(const char *line);

void at_init(at_urc_cb cb);

// waits for OK
esp_err_t at_cmd(int ms, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

// waits for OK, copies the line starting with prefix
esp_err_t at_query(const char *cmd, const char *prefix, char *out, size_t len);

// waits for a line that arrives after the OK
esp_err_t at_wait(const char *prefix, char *out, size_t len, int ms);

// sends a command that asks for data with '>', then the data
esp_err_t at_send(const char *cmd, const void *data, size_t len);

bool at_sync(int tries);
