// Jayam Srivastava

#include "nmea.h"

#include <stdlib.h>
#include <string.h>

#define MAX_FIELDS 20

static bool checksum_ok(char *s)
{
    uint8_t sum = 0;

    while (*s && *s != '*')
        sum ^= (uint8_t)*s++;
    if (*s != '*' || strlen(s) < 3)
        return false;
    *s = 0;
    return strtoul(s + 1, NULL, 16) == sum;
}

static int split(char *s, char **f)
{
    int n = 0;

    f[n++] = s;
    while (*s && n < MAX_FIELDS) {
        if (*s == ',') {
            *s = 0;
            f[n++] = s + 1;
        }
        s++;
    }
    return n;
}

// "12.345" with places = 2 gives 1234
static bool decimal(const char *s, int places, int64_t *out)
{
    int64_t v = 0;
    bool neg = *s == '-';
    bool point = false;
    int digits = 0;

    if (neg)
        s++;
    for (; *s; s++) {
        if (*s == '.' && !point) {
            point = true;
            continue;
        }
        if (*s < '0' || *s > '9')
            return false;
        if (point) {
            if (places == 0)
                continue;
            places--;
        }
        if (++digits > 15)
            return false;
        v = v * 10 + (*s - '0');
    }
    if (!digits)
        return false;
    while (places-- > 0)
        v *= 10;
    *out = neg ? -v : v;
    return true;
}

// ddmm.mmmmm to degrees * 1e7
static bool coord(const char *s, const char *side, int limit, int32_t *out)
{
    int64_t v;

    if (!decimal(s, 5, &v) || v < 0)
        return false;

    int64_t deg = v / 10000000;
    int64_t min = v % 10000000;
    if (min >= 6000000)
        return false;

    v = deg * 10000000 + (min * 100 + 30) / 60;
    if (v > limit * 10000000LL)
        return false;

    if (*side == 'S' || *side == 'W')
        v = -v;
    else if (*side != 'N' && *side != 'E')
        return false;
    *out = (int32_t)v;
    return true;
}

static uint32_t unix_time(int date, int tod)
{
    int d = date / 10000;
    int m = date / 100 % 100;
    int y = 2000 + date % 100;

    if (m <= 2) {
        y--;
        m += 12;
    }
    uint32_t days = 365 * y + y / 4 - y / 100 + y / 400
                  + (153 * (m - 3) + 2) / 5 + d - 1 - 719468;
    return days * 86400 + tod / 10000 * 3600 + tod / 100 % 100 * 60 + tod % 100;
}

static bool parse_rmc(struct nmea *n, char **f, int count)
{
    int64_t tod, date, v;
    struct fix *c = &n->cur;

    if (count < 10 || *f[2] != 'A')
        return false;
    if (!decimal(f[1], 0, &tod) || !decimal(f[9], 0, &date))
        return false;
    if (date < 10100 || date > 311299)
        return false;
    if (!coord(f[3], f[4], 90, &c->lat) || !coord(f[5], f[6], 180, &c->lon))
        return false;

    c->speed = decimal(f[7], 3, &v) ? v * 514444 / 10000000 : 0;
    c->course = decimal(f[8], 1, &v) ? v : 0;
    c->time = unix_time(date, tod);
    n->tod = tod;
    return true;
}

static bool parse_gga(struct nmea *n, char **f, int count)
{
    int64_t v;
    struct fix *c = &n->cur;

    if (count < 10 || !decimal(f[1], 0, &v) || v != n->tod)
        return false;
    if (!decimal(f[6], 0, &v) || v == 0)
        return false;

    c->sats = decimal(f[7], 0, &v) ? v : 0;
    c->hdop = decimal(f[8], 2, &v) ? v : 9999;
    c->alt = decimal(f[9], 2, &v) ? v : 0;
    return true;
}

static bool parse(struct nmea *n, struct fix *out)
{
    char *f[MAX_FIELDS];

    if (!checksum_ok(n->line))
        return false;

    int count = split(n->line, f);
    if (strlen(f[0]) != 5)
        return false;

    if (!strcmp(f[0] + 2, "RMC")) {
        n->rmc_ok = parse_rmc(n, f, count);
        return false;
    }
    if (strcmp(f[0] + 2, "GGA") || !n->rmc_ok)
        return false;

    n->rmc_ok = false;
    if (!parse_gga(n, f, count))
        return false;
    *out = n->cur;
    return true;
}

bool nmea_feed(struct nmea *n, char c, struct fix *out)
{
    if (c == '$') {
        n->len = 0;
        return false;
    }
    if (c == '\r' || c == '\n') {
        if (!n->len)
            return false;
        n->line[n->len] = 0;
        n->len = 0;
        return parse(n, out);
    }
    if (n->len < sizeof(n->line) - 1)
        n->line[n->len++] = c;
    return false;
}
