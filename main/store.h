#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include "esp_err.h"
#include "nmea.h"

struct rec {
    uint32_t seq;
    struct fix fix;
    uint8_t spare[28];
    uint32_t crc;
    uint32_t sent;      // erased flash = unsent, 0 = sent
};

_Static_assert(sizeof(struct rec) == 64, "record must be 64 bytes");

esp_err_t store_init(void);
esp_err_t store_put(const struct fix *fix, uint32_t *seq);
bool store_peek(struct rec *r);
void store_ack(uint32_t seq);
uint32_t store_pending(void);
