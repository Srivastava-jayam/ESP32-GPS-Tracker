// Jayam Srivastava

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "mqtt_client.h"
#include "nvs_flash.h"
#include "sdkconfig.h"
#include "uplink.h"

#define GOT_IP      BIT0
#define MQTT_UP     BIT1
#define MQTT_FAIL   BIT2

static const char *TAG = "wifi";

static EventGroupHandle_t bits;
static QueueHandle_t acks;
static esp_mqtt_client_handle_t mqtt;

static void on_net(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP)
        xEventGroupSetBits(bits, GOT_IP);
    else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED)
        xEventGroupClearBits(bits, GOT_IP);
}

static void on_mqtt(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    esp_mqtt_event_handle_t ev = data;

    switch (id) {
    case MQTT_EVENT_CONNECTED:
        xEventGroupSetBits(bits, MQTT_UP);
        break;
    case MQTT_EVENT_DISCONNECTED:
        xEventGroupClearBits(bits, MQTT_UP);
        xEventGroupSetBits(bits, MQTT_FAIL);
        break;
    case MQTT_EVENT_PUBLISHED:
        xQueueSend(acks, &ev->msg_id, 0);
        break;
    default:
        break;
    }
}

static EventBits_t wait_bits(EventBits_t want, int seconds)
{
    EventBits_t got = 0;

    while (seconds-- && !got) {
        got = xEventGroupWaitBits(bits, want, pdFALSE, pdFALSE, pdMS_TO_TICKS(1000)) & want;
        nap(1);
    }
    return got;
}

static esp_err_t wifi_start(void)
{
    static bool ready;

    if (ready) {
        esp_wifi_stop();
        return esp_wifi_start();
    }

    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    bits = xEventGroupCreate();
    acks = xQueueCreate(8, sizeof(int));
    if (!bits || !acks)
        return ESP_ERR_NO_MEM;

    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t init = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&init));
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_net, NULL));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP, on_net, NULL));

    wifi_config_t cfg = { 0 };
    strncpy((char *)cfg.sta.ssid, CONFIG_TRACKER_SSID, sizeof(cfg.sta.ssid));
    strncpy((char *)cfg.sta.password, CONFIG_TRACKER_WIFI_PASS, sizeof(cfg.sta.password));
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &cfg));

    ready = true;
    return esp_wifi_start();
}

static esp_err_t wifi_attach(void)
{
    if (xEventGroupGetBits(bits) & GOT_IP)
        return ESP_OK;

    esp_err_t err = esp_wifi_connect();
    if (err != ESP_OK)
        return err;
    return wait_bits(GOT_IP, 20) ? ESP_OK : ESP_ERR_TIMEOUT;
}

static esp_err_t wifi_open(void)
{
    const esp_mqtt_client_config_t cfg = {
        .broker.address.hostname = CONFIG_TRACKER_BROKER,
        .broker.address.port = CONFIG_TRACKER_PORT,
        .broker.address.transport = MQTT_TRANSPORT_OVER_TCP,
        .credentials.client_id = CONFIG_TRACKER_ID,
        .credentials.username = CONFIG_TRACKER_USER[0] ? CONFIG_TRACKER_USER : NULL,
        .credentials.authentication.password = CONFIG_TRACKER_USER[0] ? CONFIG_TRACKER_PASS : NULL,
        .network.disable_auto_reconnect = true,
    };

    if (mqtt) {
        esp_mqtt_client_destroy(mqtt);
        mqtt = NULL;
    }
    xEventGroupClearBits(bits, MQTT_UP | MQTT_FAIL);

    mqtt = esp_mqtt_client_init(&cfg);
    if (!mqtt)
        return ESP_ERR_NO_MEM;
    esp_err_t err = esp_mqtt_client_register_event(mqtt, ESP_EVENT_ANY_ID, on_mqtt, NULL);
    if (err == ESP_OK)
        err = esp_mqtt_client_start(mqtt);
    if (err != ESP_OK)
        return err;

    return wait_bits(MQTT_UP | MQTT_FAIL, 20) == MQTT_UP ? ESP_OK : ESP_FAIL;
}

static esp_err_t wifi_publish(const char *msg, size_t len)
{
    int done;

    if (!(xEventGroupGetBits(bits) & MQTT_UP))
        return ESP_ERR_INVALID_STATE;

    xQueueReset(acks);
    int id = esp_mqtt_client_publish(mqtt, "gps/" CONFIG_TRACKER_ID, msg, len, 1, 0);
    if (id < 0)
        return ESP_FAIL;

    while (xQueueReceive(acks, &done, pdMS_TO_TICKS(15000)))
        if (done == id)
            return ESP_OK;
    ESP_LOGW(TAG, "no ack for message %d", id);
    return ESP_ERR_TIMEOUT;
}

static enum up_state wifi_probe(void)
{
    if (!bits)
        return UP_MODEM;

    EventBits_t now = xEventGroupGetBits(bits);
    if (!(now & GOT_IP))
        return UP_NETWORK;
    return now & MQTT_UP ? UP_ONLINE : UP_SERVER;
}

const struct link_ops wifi_link = {
    .start = wifi_start,
    .attach = wifi_attach,
    .open = wifi_open,
    .publish = wifi_publish,
    .probe = wifi_probe,
};
