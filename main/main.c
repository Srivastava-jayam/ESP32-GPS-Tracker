// Jayam Srivastava

#include <inttypes.h>
#include <stdlib.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "sdkconfig.h"
#include "nmea.h"
#include "pins.h"
#include "store.h"
#include "uplink.h"

static const char *TAG = "tracker";

static void save(const struct fix *f)
{
    uint32_t seq;
    esp_err_t err = store_put(f, &seq);

    if (err != ESP_OK) {
        ESP_LOGE(TAG, "store: %s", esp_err_to_name(err));
        return;
    }
    ESP_LOGI(TAG, "#%" PRIu32 " %.5f %.5f, %u sats", seq, f->lat / 1e7, f->lon / 1e7, f->sats);
}

static void gps_init(void)
{
    const uart_config_t cfg = {
        .baud_rate = 9600,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    ESP_ERROR_CHECK(uart_driver_install(GPS_UART, 1024, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(GPS_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(GPS_UART, GPS_TX, GPS_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static void gps_task(void *arg)
{
    static struct nmea parser;
    struct fix fix;
    uint8_t buf[64];
    uint32_t saved = 0;
    TickType_t last_fix = xTaskGetTickCount();

    ESP_ERROR_CHECK(esp_task_wdt_add(NULL));
    for (;;) {
        int n = uart_read_bytes(GPS_UART, buf, sizeof(buf), pdMS_TO_TICKS(200));

        esp_task_wdt_reset();
        for (int i = 0; i < n; i++) {
            if (!nmea_feed(&parser, buf[i], &fix))
                continue;
            last_fix = xTaskGetTickCount();
            if (saved && fix.time - saved < CONFIG_TRACKER_INTERVAL)
                continue;
            saved = fix.time;
            save(&fix);
        }

        if (xTaskGetTickCount() - last_fix > pdMS_TO_TICKS(60000)) {
            ESP_LOGW(TAG, "no GPS fix for a minute");
            last_fix = xTaskGetTickCount();
        }
    }
}

void app_main(void)
{
    ESP_LOGI(TAG, "reset reason %d", esp_reset_reason());

    ESP_ERROR_CHECK(store_init());
    gps_init();
    if (xTaskCreate(gps_task, "gps", 4096, NULL, 6, NULL) != pdPASS)
        abort();
    uplink_start();
}
