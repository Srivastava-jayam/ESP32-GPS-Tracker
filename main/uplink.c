// Jayam Srivastava

#include "uplink.h"

#include <inttypes.h>
#include <stdio.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "sdkconfig.h"
#include "store.h"

#define WAIT_MIN    2
#define WAIT_MAX    300
#define RESTART_AT  10      // failures in a row before the modem is restarted

static const char *TAG = "uplink";
static const char *const names[] = { "modem", "network", "server", "online" };

#if CONFIG_TRACKER_LINK_WIFI
static const struct link_ops *const up = &wifi_link;
#else
static const struct link_ops *const up = &lte_link;
#endif

void nap(int ms)
{
    while (ms > 0) {
        int t = ms < 1000 ? ms : 1000;
        vTaskDelay(pdMS_TO_TICKS(t));
        esp_task_wdt_reset();
        ms -= t;
    }
}

static char *degrees(int32_t v, char *buf, size_t len)
{
    uint32_t a = labs(v);

    snprintf(buf, len, "%s%" PRIu32 ".%07" PRIu32, v < 0 ? "-" : "", a / 10000000, a % 10000000);
    return buf;
}

static int format(const struct rec *r, char *msg, size_t len)
{
    const struct fix *f = &r->fix;
    char lat[16], lon[16];

    return snprintf(msg, len,
                    "{\"seq\":%" PRIu32 ",\"time\":%" PRIu32 ",\"lat\":%s,\"lon\":%s,"
                    "\"alt\":%.1f,\"speed\":%.1f,\"course\":%.1f,\"hdop\":%.2f,\"sats\":%u}",
                    r->seq, f->time,
                    degrees(f->lat, lat, sizeof(lat)), degrees(f->lon, lon, sizeof(lon)),
                    f->alt / 100.0, f->speed * 0.036, f->course / 10.0, f->hdop / 100.0, f->sats);
}

static esp_err_t send_next(void)
{
    struct rec r;
    char msg[224];

    if (!store_peek(&r)) {
        nap(500);
        return ESP_OK;
    }

    int len = format(&r, msg, sizeof(msg));
    esp_err_t err = up->publish(msg, len);
    if (err != ESP_OK)
        return err;

    store_ack(r.seq);
    ESP_LOGI(TAG, "sent %" PRIu32 ", %" PRIu32 " left", r.seq, store_pending());
    return ESP_OK;
}

static esp_err_t run(enum up_state st)
{
    switch (st) {
    case UP_MODEM:
        return up->start();
    case UP_NETWORK:
        return up->attach();
    case UP_SERVER:
        return up->open();
    default:
        return send_next();
    }
}

static void uplink_task(void *arg)
{
    enum up_state st = UP_MODEM;
    int wait = WAIT_MIN, fails = 0;

    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    for (;;) {
        esp_task_wdt_reset();

        esp_err_t err = run(st);
        if (err == ESP_OK) {
            if (st == UP_ONLINE) {
                wait = WAIT_MIN;
                fails = 0;
            } else {
                st++;
                ESP_LOGI(TAG, "-> %s", names[st]);
            }
            continue;
        }

        enum up_state back = up->probe();
        if (back > UP_SERVER)
            back = UP_SERVER;
        if (back > st)
            back = st;
        if (++fails % RESTART_AT == 0)
            back = UP_MODEM;

        ESP_LOGW(TAG, "%s failed (%s), back to %s in %d s, %" PRIu32 " stored",
                 names[st], esp_err_to_name(err), names[back], wait, store_pending());
        st = back;
        nap(wait * 1000);
        wait = wait * 2 > WAIT_MAX ? WAIT_MAX : wait * 2;
    }
}

void uplink_start(void)
{
    if (!CONFIG_TRACKER_BROKER[0]) {
        ESP_LOGE(TAG, "no broker set in menuconfig, only logging to flash");
        return;
    }
    if (xTaskCreate(uplink_task, "uplink", 6144, NULL, 5, NULL) != pdPASS)
        abort();
}
