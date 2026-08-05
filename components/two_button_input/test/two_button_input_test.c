#include "two_button_input.h"

#include <assert.h>
#include <stdio.h>

typedef struct {
    two_button_event_t events[16];
    size_t count;
} event_log_t;

static void record_event(two_button_event_t event, void *context)
{
    event_log_t *log = context;
    assert(log->count < sizeof(log->events) / sizeof(log->events[0]));
    log->events[log->count++] = event;
}

static void update(two_button_input_t *input, event_log_t *log, uint32_t time,
                   bool key1, bool key2)
{
    two_button_input_update(input, time, key1, key2, record_event, log);
}

static void click(two_button_input_t *input, event_log_t *log, uint32_t start,
                  bool key1)
{
    update(input, log, start, key1, !key1);
    update(input, log, start + 25, key1, !key1);
    update(input, log, start + 75, false, false);
    update(input, log, start + 100, false, false);
}

int main(void)
{
    two_button_input_t input;
    event_log_t log = {0};
    two_button_input_init(&input, NULL, 0, false, false);

    click(&input, &log, 10, true);
    update(&input, &log, 460, false, false);
    assert(log.count == 1 && log.events[0] == TWO_BUTTON_EVENT_SEND);

    click(&input, &log, 500, true);
    click(&input, &log, 650, true);
    assert(log.count == 2 && log.events[1] == TWO_BUTTON_EVENT_APPROVE);
    update(&input, &log, 1100, false, false);
    assert(log.count == 2);

    update(&input, &log, 1200, true, false);
    update(&input, &log, 1225, true, false);
    update(&input, &log, 1525, true, false);
    assert(log.events[2] == TWO_BUTTON_EVENT_MIC_PRESS);
    update(&input, &log, 1550, false, false);
    update(&input, &log, 1575, false, false);
    assert(log.events[3] == TWO_BUTTON_EVENT_MIC_RELEASE);

    click(&input, &log, 1700, false);
    update(&input, &log, 2150, false, false);
    assert(log.events[4] == TWO_BUTTON_EVENT_NEXT_AGENT);

    click(&input, &log, 2200, false);
    click(&input, &log, 2350, false);
    assert(log.events[5] == TWO_BUTTON_EVENT_DECLINE_PROMPT);

    update(&input, &log, 2700, false, true);
    update(&input, &log, 2725, false, true);
    update(&input, &log, 3425, false, true);
    assert(log.events[6] == TWO_BUTTON_EVENT_FORK);
    update(&input, &log, 3450, false, false);
    update(&input, &log, 3475, false, false);

    update(&input, &log, 3600, true, false);
    update(&input, &log, 3625, true, false);
    update(&input, &log, 3680, true, true);
    update(&input, &log, 3705, true, true);
    assert(log.events[7] == TWO_BUTTON_EVENT_PALETTE_OPEN);
    update(&input, &log, 3740, false, false);
    update(&input, &log, 3765, false, false);
    update(&input, &log, 4200, false, false);
    assert(log.count == 8);

    puts("two_button_input tests passed");
    return 0;
}
