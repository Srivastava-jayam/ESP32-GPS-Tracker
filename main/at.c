// Jayam Srivastava

#include "at.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include "driver/uart.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "pins.h"

static const char *TAG = "at";

static at_urc_cb on_line;
static char line[192];
static size_t fill;

void at_init(at_urc_cb cb)
{
    const uart_config_t cfg = {
        .baud_rate = 115200,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_DEFAULT,
    };

    on_line = cb;
    ESP_ERROR_CHECK(uart_driver_install(LTE_UART, 2048, 0, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_param_config(LTE_UART, &cfg));
    ESP_ERROR_CHECK(uart_set_pin(LTE_UART, LTE_TX, LTE_RX, UART_PIN_NO_CHANGE, UART_PIN_NO_CHANGE));
}

static int64_t deadline(int ms)
{
    return esp_timer_get_time() + ms * 1000LL;
}

static bool read_line(int64_t until)
{
    for (;;) {
        char c;
        bool expired = esp_timer_get_time() >= until;

        esp_task_wdt_reset();
        if (uart_read_bytes(LTE_UART, &c, 1, expired ? 0 : pdMS_TO_TICKS(100)) != 1) {
            if (expired)
                return false;
            continue;
        }
        if (c == '\r' || c == '\n') {
            if (!fill)
                continue;
        } else {
            if (fill == 0 && c == ' ')
                continue;
            if (fill < sizeof(line) - 1)
                line[fill++] = c;
            if (fill != 1 || c != '>')
                continue;
        }
        line[fill] = 0;
        fill = 0;
        ESP_LOGD(TAG, "< %s", line);
        on_line(line);
        return true;
    }
}

static bool starts(const char *s, const char *prefix)
{
    return strncmp(s, prefix, strlen(prefix)) == 0;
}

static esp_err_t expect(const char *end, const char *prefix, char *out, size_t len, int ms)
{
    int64_t until = deadline(ms);
    bool got = false;

    while (read_line(until)) {
        if (prefix && starts(line, prefix)) {
            strlcpy(out, line, len);
            got = true;
            if (!end)
                return ESP_OK;
        }
        if (!end)
            continue;
        if (!strcmp(line, end))
            return prefix && !got ? ESP_ERR_NOT_FOUND : ESP_OK;
        if (!strcmp(line, "ERROR") || starts(line, "+CME ERROR"))
            return ESP_FAIL;
    }
    return ESP_ERR_TIMEOUT;
}

static void send_cmd(const char *cmd)
{
    while (read_line(0))
        ;
    ESP_LOGD(TAG, "> %s", cmd);
    uart_write_bytes(LTE_UART, cmd, strlen(cmd));
    uart_write_bytes(LTE_UART, "\r", 1);
}

esp_err_t at_cmd(int ms, const char *fmt, ...)
{
    char cmd[256];
    va_list ap;

    va_start(ap, fmt);
    int n = vsnprintf(cmd, sizeof(cmd), fmt, ap);
    va_end(ap);
    if (n < 0 || n >= (int)sizeof(cmd))
        return ESP_ERR_INVALID_SIZE;

    send_cmd(cmd);
    return expect("OK", NULL, NULL, 0, ms);
}

esp_err_t at_query(const char *cmd, const char *prefix, char *out, size_t len)
{
    send_cmd(cmd);
    return expect("OK", prefix, out, len, 5000);
}

esp_err_t at_wait(const char *prefix, char *out, size_t len, int ms)
{
    return expect(NULL, prefix, out, len, ms);
}

esp_err_t at_send(const char *cmd, const void *data, size_t len)
{
    send_cmd(cmd);
    esp_err_t err = expect(">", NULL, NULL, 0, 5000);
    if (err != ESP_OK)
        return err;
    uart_write_bytes(LTE_UART, data, len);
    return expect("OK", NULL, NULL, 0, 10000);
}

bool at_sync(int tries)
{
    while (tries--)
        if (at_cmd(1000, "AT") == ESP_OK)
            return true;
    return false;
}
