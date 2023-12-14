// Jayam Srivastava

#include "store.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_log.h"
#include "esp_partition.h"
#include "esp_rom_crc.h"

#define SECTOR      4096
#define PER_SECTOR  (SECTOR / sizeof(struct rec))
#define UNSENT      0xffffffffu

static const char *TAG = "store";

static const esp_partition_t *part;
static SemaphoreHandle_t lock;
static uint32_t slots, head, tail, pending, next_seq;

static uint32_t next(uint32_t slot)
{
    return (slot + 1) % slots;
}

static uint32_t rec_crc(const struct rec *r)
{
    return esp_rom_crc32_le(0, (const uint8_t *)r, offsetof(struct rec, crc));
}

static esp_err_t load(uint32_t slot, struct rec *r)
{
    return esp_partition_read(part, slot * sizeof(*r), r, sizeof(*r));
}

static bool load_unsent(uint32_t slot, struct rec *r)
{
    return load(slot, r) == ESP_OK && r->crc == rec_crc(r) && r->sent == UNSENT;
}

static bool is_blank(const struct rec *r)
{
    const uint8_t *p = (const uint8_t *)r;

    for (size_t i = 0; i < sizeof(*r); i++)
        if (p[i] != 0xff)
            return false;
    return true;
}

esp_err_t store_init(void)
{
    uint32_t newest = 0, oldest = UINT32_MAX;
    struct rec r;

    part = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "track");
    if (!part)
        return ESP_ERR_NOT_FOUND;
    if (!lock)
        lock = xSemaphoreCreateMutex();
    if (!lock)
        return ESP_ERR_NO_MEM;

    slots = part->size / sizeof(struct rec);
    head = tail = pending = 0;

    struct rec *page = malloc(SECTOR);
    if (!page)
        return ESP_ERR_NO_MEM;

    for (uint32_t i = 0; i < slots; i++) {
        const struct rec *p = &page[i % PER_SECTOR];

        if (i % PER_SECTOR == 0) {
            esp_err_t err = esp_partition_read(part, i * sizeof(r), page, SECTOR);
            if (err != ESP_OK) {
                free(page);
                return err;
            }
        }
        if (p->crc != rec_crc(p))
            continue;
        if (p->seq > newest) {
            newest = p->seq;
            head = i;
        }
        if (p->sent == UNSENT) {
            pending++;
            if (p->seq < oldest) {
                oldest = p->seq;
                tail = i;
            }
        }
    }
    free(page);

    // a write cut short by power loss leaves a dirty slot after the newest record
    if (newest) {
        head = next(head);
        while (head % PER_SECTOR) {
            if (load(head, &r) == ESP_OK && is_blank(&r))
                break;
            head = next(head);
        }
    }
    if (!pending)
        tail = head;
    next_seq = newest + 1;

    ESP_LOGI(TAG, "%" PRIu32 " slots, next seq %" PRIu32 ", %" PRIu32 " unsent",
             slots, next_seq, pending);
    return ESP_OK;
}

// the log is full, give up the oldest sector
static void drop_oldest(void)
{
    struct rec r;
    uint32_t lost = 0;

    do {
        if (load_unsent(tail, &r)) {
            pending--;
            lost++;
        }
        tail = next(tail);
    } while (pending && tail % PER_SECTOR);
    ESP_LOGW(TAG, "log full, dropped %" PRIu32 " oldest", lost);
}

static esp_err_t append(const struct fix *fix)
{
    struct rec r = { .seq = next_seq, .fix = *fix, .sent = UNSENT };
    struct rec check;
    esp_err_t err;

    if (head % PER_SECTOR == 0) {
        if (pending && tail / PER_SECTOR == head / PER_SECTOR)
            drop_oldest();
        err = esp_partition_erase_range(part, head * sizeof(r), SECTOR);
        if (err != ESP_OK)
            return err;
    }
    if (!pending)
        tail = head;

    r.crc = rec_crc(&r);
    uint32_t slot = head;
    head = next(head);

    err = esp_partition_write(part, slot * sizeof(r), &r, sizeof(r));
    if (err == ESP_OK)
        err = load(slot, &check);
    if (err == ESP_OK && memcmp(&r, &check, sizeof(r)))
        err = ESP_ERR_INVALID_CRC;
    if (err != ESP_OK)
        return err;

    next_seq++;
    pending++;
    return ESP_OK;
}

esp_err_t store_put(const struct fix *fix, uint32_t *seq)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    *seq = next_seq;
    esp_err_t err = append(fix);
    xSemaphoreGive(lock);
    return err;
}

bool store_peek(struct rec *r)
{
    bool found = false;

    xSemaphoreTake(lock, portMAX_DELAY);
    for (uint32_t i = 0; pending && i < slots; i++) {
        if (load_unsent(tail, r)) {
            found = true;
            break;
        }
        tail = next(tail);
    }
    if (!found)
        pending = 0;
    xSemaphoreGive(lock);
    return found;
}

void store_ack(uint32_t seq)
{
    struct rec r;
    const uint32_t done = 0;

    xSemaphoreTake(lock, portMAX_DELAY);
    // the record may have been dropped while it was in flight
    if (pending && load_unsent(tail, &r) && r.seq == seq) {
        esp_err_t err = esp_partition_write(part, tail * sizeof(r) + offsetof(struct rec, sent),
                                            &done, sizeof(done));
        if (err != ESP_OK)
            ESP_LOGE(TAG, "mark %" PRIu32 ": %s", seq, esp_err_to_name(err));
        tail = next(tail);
        pending--;
    }
    xSemaphoreGive(lock);
}

uint32_t store_pending(void)
{
    xSemaphoreTake(lock, portMAX_DELAY);
    uint32_t n = pending;
    xSemaphoreGive(lock);
    return n;
}
