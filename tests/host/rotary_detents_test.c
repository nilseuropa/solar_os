#include <assert.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "solar_os_key_codes.h"

#define pdTRUE 1
#define pdMS_TO_TICKS(ms) (ms)
#define portMAX_DELAY UINT32_MAX
#define portTICK_PERIOD_MS 1U
#define ROTARY_BUTTON_POLL_MS 10U
#define ESP_OK 0

typedef struct {
    bool stop_requested, worker_done, have_button;
    uint8_t state, clockwise_key, counter_clockwise_key;
    unsigned input_source, clockwise, counter_clockwise, dropped;
    void *edge_queue;
} solar_os_rotary_device_t;

static const uint8_t *next_edge;
static const uint8_t *last_edge;
static uint8_t keys[8];
static unsigned sources[8];
static size_t emitted;

static int xQueueReceive(void *queue, uint8_t *pinstate, unsigned timeout)
{
    solar_os_rotary_device_t *device = queue;
    assert(timeout == portMAX_DELAY);
    if (next_edge == last_edge) {
        device->stop_requested = true;
        return 0;
    }
    *pinstate = *next_edge++;
    return pdTRUE;
}

static int solar_os_input_write_char(unsigned source, char key)
{
    assert(emitted < sizeof(keys));
    sources[emitted] = source;
    keys[emitted++] = (uint8_t)key;
    return ESP_OK;
}

static unsigned xTaskGetTickCount(void) { return 0; }
static void solar_os_task_delete_internal(void *task) { assert(task == NULL); }
static void rotary_poll_button(solar_os_rotary_device_t *device, unsigned now_ms)
{ assert(!device->have_button && now_ms == 0); }

#include "rotary_worker.inc"

static void feed_edges(solar_os_rotary_device_t *device, const uint8_t *edges, size_t count)
{
    device->edge_queue = device;
    device->stop_requested = false;
    device->worker_done = false;
    next_edge = edges;
    last_edge = edges + count;
    rotary_worker(device);
    assert(device->worker_done && device->dropped == 0);
}

int main(void)
{
    solar_os_rotary_device_t vertical = {
        .input_source = 1, .clockwise_key = SOLAR_OS_KEY_DOWN,
        .counter_clockwise_key = SOLAR_OS_KEY_UP,
    };
    solar_os_rotary_device_t horizontal = {
        .input_source = 2, .clockwise_key = SOLAR_OS_KEY_RIGHT,
        .counter_clockwise_key = SOLAR_OS_KEY_LEFT,
    };
    const uint8_t a_leads_start[] = {3, 2, 3, 2, 0, 2, 0};
    const uint8_t a_leads_end[] = {1, 0, 1, 3};
    const uint8_t b_leads[] = {3, 1, 0, 2, 3};

    feed_edges(&vertical, a_leads_start, sizeof(a_leads_start));
    assert(emitted == 0);
    feed_edges(&horizontal, b_leads, sizeof(b_leads));
    assert(emitted == 1 && sources[0] == 2 && keys[0] == SOLAR_OS_KEY_RIGHT);
    feed_edges(&vertical, a_leads_end, sizeof(a_leads_end));
    assert(emitted == 2 && sources[1] == 1 && keys[1] == SOLAR_OS_KEY_UP);
    feed_edges(&vertical, b_leads, sizeof(b_leads));
    assert(emitted == 3 && sources[2] == 1 && keys[2] == SOLAR_OS_KEY_DOWN);
    feed_edges(&horizontal, a_leads_start, sizeof(a_leads_start));
    assert(emitted == 3);
    feed_edges(&horizontal, a_leads_end, sizeof(a_leads_end));
    assert(emitted == 4 && sources[3] == 2 && keys[3] == SOLAR_OS_KEY_LEFT);
    return 0;
}
