// Jayam Srivastava

#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_partition.h"
#include "nmea.h"
#include "store.h"

#define CHECK(x) do { \
    if (!(x)) { \
        printf("%s:%d: %s\n", __FILE__, __LINE__, #x); \
        exit(1); \
    } \
} while (0)

#define SECTORS 4
#define SLOTS   (SECTORS * 64)

static uint8_t flash[SECTORS * 4096];
static const esp_partition_t part = { sizeof(flash) };
static int cut = -1;
static jmp_buf power;

const esp_partition_t *esp_partition_find_first(int type, int subtype, const char *label)
{
    (void)type;
    (void)subtype;
    return strcmp(label, "track") ? NULL : &part;
}

esp_err_t esp_partition_read(const esp_partition_t *p, size_t at, void *dst, size_t len)
{
    CHECK(at + len <= p->size);
    memcpy(dst, flash + at, len);
    return ESP_OK;
}

esp_err_t esp_partition_write(const esp_partition_t *p, size_t at, const void *src, size_t len)
{
    const uint8_t *s = src;

    CHECK(at + len <= p->size);
    for (size_t i = 0; i < len; i++) {
        if (cut == (int)i)
            longjmp(power, 1);
        flash[at + i] &= s[i];
    }
    return ESP_OK;
}

esp_err_t esp_partition_erase_range(const esp_partition_t *p, size_t at, size_t len)
{
    CHECK(at % 4096 == 0 && len % 4096 == 0 && at + len <= p->size);
    memset(flash + at, 0xff, len);
    return ESP_OK;
}

static void put(int count)
{
    struct fix f = { .time = 1700000000, .lat = 1, .lon = 2 };
    uint32_t seq;

    while (count--)
        CHECK(store_put(&f, &seq) == ESP_OK);
}

static uint32_t drain(uint32_t from)
{
    struct rec r;

    while (store_peek(&r)) {
        CHECK(r.seq == from);
        store_ack(from++);
    }
    CHECK(store_pending() == 0);
    return from;
}

static void wipe(void)
{
    memset(flash, 0xff, sizeof(flash));
    CHECK(store_init() == ESP_OK);
}

static void test_restart(void)
{
    struct rec r;

    wipe();
    CHECK(!store_peek(&r));
    put(100);
    for (uint32_t i = 1; i <= 40; i++) {
        CHECK(store_peek(&r) && r.seq == i);
        store_ack(i);
    }
    store_ack(7);
    CHECK(store_init() == ESP_OK);
    CHECK(store_pending() == 60);
    put(5);
    CHECK(drain(41) == 106);

    CHECK(store_init() == ESP_OK);
    CHECK(store_pending() == 0);
    put(1);
    CHECK(drain(106) == 107);
}

static void test_wrap(void)
{
    uint32_t next = 1;

    wipe();
    for (int i = 0; i < 50; i++) {
        put(37);
        CHECK(store_init() == ESP_OK);
        next = drain(next);
    }
    CHECK(next == 50 * 37 + 1);
}

static void test_full(void)
{
    struct rec r;

    wipe();
    put(SLOTS);
    CHECK(store_pending() == SLOTS);
    CHECK(store_peek(&r) && r.seq == 1);

    put(1);
    CHECK(store_pending() == SLOTS - 63);
    store_ack(1);
    CHECK(store_pending() == SLOTS - 63);

    CHECK(store_init() == ESP_OK);
    CHECK(store_pending() == SLOTS - 63);
    CHECK(drain(65) == SLOTS + 2);
}

static void put_cut(int at)
{
    struct fix f = { .time = 1700000000 };
    uint32_t seq;

    cut = at;
    if (!setjmp(power)) {
        store_put(&f, &seq);
        CHECK(!"write was not cut");
    }
    cut = -1;
}

static void test_power_cut(void)
{
    for (int used = 1; used <= 130; used++) {
        for (int at = 0; at < 64; at++) {
            wipe();
            put(used);
            put_cut(at);
            CHECK(store_init() == ESP_OK);

            // a cut after the crc still leaves a whole record, 0xff is already in the flash
            uint32_t kept = store_pending();
            CHECK(kept == (uint32_t)used || (at > 56 && kept == (uint32_t)used + 1));
            CHECK(at < 60 || kept == (uint32_t)used + 1);
            put(70);
            CHECK(drain(1) == kept + 71);
        }
    }
}

static int feed(const char *body, struct fix *out)
{
    static struct nmea n;
    char msg[128];
    uint8_t sum = 0;
    int hits = 0;

    for (const char *p = body; *p; p++)
        sum ^= *p;
    snprintf(msg, sizeof(msg), "$%s*%02X\r\n", body, sum);
    for (const char *p = msg; *p; p++)
        hits += nmea_feed(&n, *p, out);
    return hits;
}

static void test_nmea(void)
{
    static struct nmea n;
    struct fix f;

    CHECK(!feed("GPRMC,123519.00,A,4807.03800,N,01131.00000,E,022.4,084.4,230323,,,A", &f));
    CHECK(feed("GPGGA,123519.00,4807.03800,N,01131.00000,E,1,08,0.90,545.4,M,46.9,M,,", &f));
    CHECK(f.time == 1679574919);
    CHECK(f.lat == 481173000 && f.lon == 115166667);
    CHECK(f.speed == 1152 && f.course == 844);
    CHECK(f.alt == 54540 && f.hdop == 90 && f.sats == 8);

    CHECK(!feed("GPRMC,000000.00,A,3351.00000,S,07030.00000,W,,,290224,,,A", &f));
    CHECK(feed("GPGGA,000000.00,3351.00000,S,07030.00000,W,1,05,2.10,-3.2,M,,M,,", &f));
    CHECK(f.time == 1709164800);
    CHECK(f.lat == -338500000 && f.lon == -705000000 && f.alt == -320);

    CHECK(!feed("GPRMC,123520.00,V,,,,,,,230323,,,N", &f));
    CHECK(!feed("GPGGA,123520.00,,,,,0,00,99.99,,,,,,", &f));

    CHECK(!feed("GPRMC,123521.00,A,4807.03800,N,01131.00000,E,,,230323,,,A", &f));
    CHECK(!feed("GPGGA,123522.00,4807.03800,N,01131.00000,E,1,08,0.90,545.4,M,46.9,M,,", &f));

    CHECK(!feed("GPRMC,123523.00,A,9107.03800,N,01131.00000,E,,,230323,,,A", &f));
    CHECK(!feed("GPGGA,123523.00,9107.03800,N,01131.00000,E,1,08,0.90,545.4,M,46.9,M,,", &f));

    const char *bad = "$GPRMC,123519.00,A,4807.03800,N,01131.00000,E,022.4,084.4,230323,,,A*00\r\n";
    for (const char *p = bad; *p; p++)
        CHECK(!nmea_feed(&n, *p, &f));
    CHECK(!n.rmc_ok);
}

int main(void)
{
    test_nmea();
    test_restart();
    test_wrap();
    test_full();
    test_power_cut();
    puts("ok");
    return 0;
}
