#pragma once

#include <stdbool.h>
#include <stdint.h>

struct fix {
    uint32_t time;      // unix, UTC
    int32_t lat, lon;   // degrees * 1e7
    int32_t alt;        // cm
    uint16_t speed;     // cm/s
    uint16_t course;    // degrees * 10
    uint16_t hdop;      // * 100
    uint8_t sats;
    uint8_t pad;
};

struct nmea {
    char line[96];
    uint8_t len;
    bool rmc_ok;
    uint32_t tod;
    struct fix cur;
};

// returns true when out holds a new valid fix
bool nmea_feed(struct nmea *n, char c, struct fix *out);
