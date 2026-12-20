#include "backend/input.h"
#include "backend/surface.h"
#include "backend/wayland.h"
#include "backend/wayland_event.h"
#include "component/clock.h"
#include "component/lock.h"
#include "component/status.h"
#include "core/event.h"
#include "core/ipc.h"
#include "core/island.h"
#include "core/signals.h"
#include "service/devices.h"
#include "service/workspaces.h"

#include <signal.h>
#include <sys/prctl.h>
#include <stdio.h>
#include <string.h>

static void on_command(void *data, const struct ipc_request *request)
{
    struct island *island = data;
    switch (request->command) {
    case IPC_CLOCK:
        volume_set_visible(&island->volume, false);
        island_set_view(island, VIEW_CLOCK);
        break;
    case IPC_HOME:
        island_toggle(island, VIEW_HOME);
        break;
    case IPC_CONTROL:
        island_toggle(island, VIEW_CONTROL);
        break;
    case IPC_POWER:
        island_toggle(island, VIEW_POWER);
        break;
    case IPC_CAPTURE:
        island_toggle(island, VIEW_CAPTURE);
        break;
    case IPC_LAUNCHER:
        island_toggle(island, VIEW_LAUNCHER);
        break;
    case IPC_WALLPAPER:
        island_toggle(island, VIEW_WALLPAPER);
        break;
    case IPC_MUSIC:
        island_toggle(island, VIEW_MUSIC);
        break;
    case IPC_WORKSPACE:
        if (request->argument[0]) workspaces_set_active(island->workspaces, request->argument);
        island_set_view(island, VIEW_WORKSPACE);
        break;
    case IPC_VOLUME:
        volume_request(&island->volume, request->argument);
        break;
    }
}

// The locker owns an independent connection and never accepts shell IPC or panel input.
static int run_lock(void)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigaddset(&mask, SIGINT);
    sigaddset(&mask, SIGQUIT);
    sigaddset(&mask, SIGTERM);
    sigaddset(&mask, SIGHUP);
    sigprocmask(SIG_BLOCK, &mask, NULL);
    prctl(PR_SET_DUMPABLE, 0);

    struct event event;
    struct wayland wayland;
    struct wayland_event source;
    struct input input;
    struct lock_screen screen;
    event_init(&event);
    wayland_init(&wayland);
    if (!wayland.seat || !wayland.shared_memory || !wayland.compositor) return 1;
    wayland_event_init(&source, &wayland, &event);
    input_init(&input, wayland.seat, wayland.cursor_manager);
    bool unlocked = false;
    if (lock_init(&screen, &wayland, &event, &input)) {
        while (event.running && !wl_display_get_error(wayland.display)) {
            wayland_event_update(&source);
            if (event.running) event_update(&event);
        }
        if (screen.authenticated || screen.session.finished) unlocked = session_unlock(&screen.session);
        lock_destroy(&screen);
    }
    input_destroy(&input);
    wayland_event_destroy(&source);
    wayland_destroy(&wayland);
    event_destroy(&event);
    if (!unlocked) fprintf(stderr, "[lock] Could not acquire or complete the Wayland session lock\n");
    return unlocked ? 0 : 1;
}

int main(int argc, char **argv)
{
    if (argc == 2 && !strcmp(argv[1], "--lock")) return run_lock();
    struct ipc_request request;
    if (!ipc_parse(&request, argc, argv)) {
        bool help = argc == 2 && !strcmp(argv[1], "--help");
        fprintf(help ? stdout : stderr,
                "usage: %s [--clock | --home | --control | --power | --lock | --capture | --launcher | --wallpaper | "
                "--music | "
                "--workspace "
                "[N] | "
                "--volume [0..120 | +N | -N | mute | unmute | toggle]]\n",
                argv[0]);
        return help ? 0 : 1;
    }

    struct ipc ipc = {0};
    struct event event = {.fd = -1};
    struct signals signals = {0};
    struct wayland wayland = {0};
    struct wayland_event wayland_event = {0};
    struct input input = {0};
    struct workspaces workspaces = {0};
    struct clock_component clock = {0};
    struct surface surface = {0};
    struct island island = {0};
    struct devices devices = {0};
    struct status_component status_indicators = {0};

    int status = ipc_init(&ipc, &request);
    if (!ipc.owner) return status;

    event_init(&event);
    signals_init(&signals, &event);
    wayland_init(&wayland);
    if (!wayland.display) return 1;
    wayland_event_init(&wayland_event, &wayland, &event);
    input_init(&input, wayland.seat, wayland.cursor_manager);
    workspaces_init(&workspaces, wayland.workspace_manager);
    clock_init(&clock, &event);
    surface_init(&surface, &wayland, ZWLR_LAYER_SHELL_V1_LAYER_TOP);
    devices_init(&devices, &event);
    island_init(&island, &event, &surface, &input, &clock, &workspaces, &devices);
    status_init(&status_indicators, &wayland, &devices, &event);
    ipc_set_listener(&ipc, &event, on_command, &island);
    // Collect the initial workspace handles before accepting activation commands.
    wl_display_roundtrip(wayland.display);
    on_command(&island, &request);

    while (event.running && !surface.closed) {
        wayland_event_update(&wayland_event);
        event_update(&event);
    }

    event_stop(&event);
    ipc_destroy(&ipc);
    status_destroy(&status_indicators);
    island_destroy(&island);
    devices_destroy(&devices);
    surface_destroy(&surface);
    clock_destroy(&clock);
    workspaces_destroy(&workspaces);
    input_destroy(&input);
    wayland_event_destroy(&wayland_event);
    wayland_destroy(&wayland);
    signals_destroy(&signals);
    event_destroy(&event);
    return 0;
}
