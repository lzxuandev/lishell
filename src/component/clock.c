#include "clock.h"
#include "core/draw.h"

#include <time.h>

static const struct component_style style = {
    .width = 100,
    .height = 34,
    .radius = 18,
    .background = {0, 0, 0},
};

static void on_tick(uint64_t, void *data)
{
    struct clock_component *clock = data;
    clock_update(clock);
    clock->on_changed(clock->data);
}

void clock_init(struct clock_component *clock, struct event *event)
{
    *clock = (struct clock_component){0};
    timer_init(&clock->timer, event, on_tick, clock);
    clock_update(clock);
}

void clock_update(struct clock_component *clock)
{
    struct timespec now;
    struct tm local;
    clock_gettime(CLOCK_REALTIME, &now);
    localtime_r(&now.tv_sec, &local);
    strftime(clock->time, sizeof(clock->time), "%I:%M", &local);
    strftime(clock->date, sizeof(clock->date), "%A, %B %d", &local);

    int seconds = local.tm_sec < 60 ? 60 - local.tm_sec : 1;
    timer_start(&clock->timer, seconds * 1000 - now.tv_nsec / 1000000, 0);
}

void clock_destroy(struct clock_component *clock)
{
    timer_destroy(&clock->timer);
    *clock = (struct clock_component){0};
}

void clock_set_listener(struct clock_component *clock, void (*changed)(void *), void *data)
{
    clock->on_changed = changed;
    clock->data = data;
}

const struct component_style *clock_get_style(void)
{
    return &style;
}

const char *clock_get_time(const struct clock_component *clock)
{
    return clock->time;
}

const char *clock_get_date(const struct clock_component *clock)
{
    return clock->date;
}

void clock_draw(const struct clock_component *clock, cairo_t *cr, double width, double height)
{
    cairo_set_source_rgb(cr, 0.867, 0.867, 0.867);
    draw_label(cr, clock_get_time(clock), "Inter Bold 15px", 8, 0, width - 16, MIN(height, style.height), PANGO_ALIGN_CENTER);
}
