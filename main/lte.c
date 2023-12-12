// Jayam Srivastava

#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include "driver/gpio.h"
#include "esp_log.h"
#include "sdkconfig.h"
#include "at.h"
#include "pins.h"
#include "uplink.h"

static const char *TAG = "lte";

static bool mqtt_up;
static uint16_t msg_id;

static void on_line(const char *line)
{
    if (!strncmp(line, "+QMTSTAT:", 9) || !strcmp(line, "RDY")) {
        if (mqtt_up)
            ESP_LOGW(TAG, "connection lost: %s", line);
        mqtt_up = false;
    }
}

static void press_pwrkey(void)
{
    gpio_set_level(LTE_PWRKEY, 1);
    nap(2500);
    gpio_set_level(LTE_PWRKEY, 0);
}

static esp_err_t lte_start(void)
{
    static bool ready, restart;

    if (!ready) {
        gpio_reset_pin(LTE_PWRKEY);
        gpio_set_level(LTE_PWRKEY, 0);
        gpio_set_direction(LTE_PWRKEY, GPIO_MODE_OUTPUT);
        at_init(on_line);
        ready = true;
    }

    mqtt_up = false;
    bool alive = at_sync(5);
    if (!alive) {
        press_pwrkey();
    } else if (restart) {
        at_cmd(15000, "AT+CFUN=1,1");
        nap(5000);
    }
    if ((!alive || restart) && !at_sync(30))
        return ESP_ERR_TIMEOUT;
    restart = true;

    return at_cmd(1000, "ATE0");
}

static bool registered(void)
{
    static const char *const cmd[] = { "AT+CEREG?", "AT+CGREG?" };
    static const char *const prefix[] = { "+CEREG:", "+CGREG:" };
    char buf[64];

    for (int i = 0; i < 2; i++) {
        int stat;
        if (at_query(cmd[i], prefix[i], buf, sizeof(buf)) == ESP_OK
            && sscanf(buf + 7, " %*d,%d", &stat) == 1 && (stat == 1 || stat == 5))
            return true;
    }
    return false;
}

static bool has_ip(void)
{
    char buf[96];
    int ctx, state;

    return at_query("AT+QIACT?", "+QIACT:", buf, sizeof(buf)) == ESP_OK
        && sscanf(buf, "+QIACT: %d,%d", &ctx, &state) == 2 && ctx == 1 && state == 1;
}

static esp_err_t lte_attach(void)
{
    char buf[48];
    int tries = 45;

    while (!registered()) {
        if (!--tries) {
            if (at_query("AT+CPIN?", "+CPIN:", buf, sizeof(buf)) != ESP_OK)
                strcpy(buf, "no SIM");
            ESP_LOGW(TAG, "not registered, %s", buf);
            return ESP_ERR_TIMEOUT;
        }
        nap(2000);
    }
    if (at_query("AT+CSQ", "+CSQ:", buf, sizeof(buf)) == ESP_OK)
        ESP_LOGI(TAG, "registered, %s", buf);

    if (has_ip())
        return ESP_OK;
    esp_err_t err = at_cmd(5000, "AT+QICSGP=1,1,\"%s\"", CONFIG_TRACKER_APN);
    if (err == ESP_OK)
        err = at_cmd(150000, "AT+QIACT=1");
    return err;
}

static esp_err_t lte_open(void)
{
    char buf[48];
    int res = -1, code = -1;
    esp_err_t err;

    mqtt_up = false;
    if (at_cmd(5000, "AT+QMTCLOSE=0") == ESP_OK)
        at_wait("+QMTCLOSE:", buf, sizeof(buf), 30000);

    err = at_cmd(5000, "AT+QMTCFG=\"version\",0,4");
    if (err == ESP_OK)
        err = at_cmd(5000, "AT+QMTCFG=\"pdpcid\",0,1");
    if (err == ESP_OK)
        err = at_cmd(5000, "AT+QMTOPEN=0,\"%s\",%d", CONFIG_TRACKER_BROKER, CONFIG_TRACKER_PORT);
    if (err == ESP_OK)
        err = at_wait("+QMTOPEN:", buf, sizeof(buf), 120000);
    if (err != ESP_OK)
        return err;
    if (sscanf(buf, "+QMTOPEN: %*d,%d", &res) != 1 || res != 0) {
        ESP_LOGW(TAG, "open: %s", buf);
        return ESP_FAIL;
    }

    if (CONFIG_TRACKER_USER[0])
        err = at_cmd(5000, "AT+QMTCONN=0,\"%s\",\"%s\",\"%s\"",
                     CONFIG_TRACKER_ID, CONFIG_TRACKER_USER, CONFIG_TRACKER_PASS);
    else
        err = at_cmd(5000, "AT+QMTCONN=0,\"%s\"", CONFIG_TRACKER_ID);

    // result 1 means the module is retrying
    do {
        if (err == ESP_OK)
            err = at_wait("+QMTCONN:", buf, sizeof(buf), 30000);
        if (err != ESP_OK)
            return err;
        if (sscanf(buf, "+QMTCONN: %*d,%d,%d", &res, &code) < 1)
            return ESP_ERR_INVALID_RESPONSE;
    } while (res == 1);

    if (res != 0 || code != 0) {
        ESP_LOGW(TAG, "connect: %s", buf);
        return ESP_FAIL;
    }
    mqtt_up = true;
    return ESP_OK;
}

static esp_err_t lte_publish(const char *msg, size_t len)
{
    char buf[80];
    int id, res;

    if (!mqtt_up)
        return ESP_ERR_INVALID_STATE;
    if (++msg_id == 0)
        msg_id = 1;

    int n = snprintf(buf, sizeof(buf), "AT+QMTPUBEX=0,%u,1,0,\"gps/%s\",%u",
                     msg_id, CONFIG_TRACKER_ID, (unsigned)len);
    if (n >= (int)sizeof(buf))
        return ESP_ERR_INVALID_SIZE;

    esp_err_t err = at_send(buf, msg, len);
    while (err == ESP_OK) {
        err = at_wait("+QMTPUBEX:", buf, sizeof(buf), 20000);
        if (err != ESP_OK)
            break;
        if (sscanf(buf, "+QMTPUBEX: %*d,%d,%d", &id, &res) != 2 || id != msg_id)
            continue;
        if (res == 0)
            return ESP_OK;
        if (res == 2)
            err = ESP_FAIL;
    }
    return err;
}

static enum up_state lte_probe(void)
{
    if (!at_sync(3))
        return UP_MODEM;
    if (!registered() || !has_ip())
        return UP_NETWORK;
    return mqtt_up ? UP_ONLINE : UP_SERVER;
}

const struct link_ops lte_link = {
    .start = lte_start,
    .attach = lte_attach,
    .open = lte_open,
    .publish = lte_publish,
    .probe = lte_probe,
};
