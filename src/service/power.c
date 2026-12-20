#include "power.h"

#include <signal.h>
#include <time.h>

static void reset_signals(void *)
{
    sigset_t mask;
    sigemptyset(&mask);
    sigprocmask(SIG_SETMASK, &mask, NULL);
}

static bool run(struct power_service *self, const char *const *argv, char **output)
{
    if (g_cancellable_is_cancelled(self->cancel)) return false;
    g_autoptr(GSubprocessLauncher) launcher =
        g_subprocess_launcher_new(output ? G_SUBPROCESS_FLAGS_STDOUT_PIPE : G_SUBPROCESS_FLAGS_NONE);
    g_subprocess_launcher_set_child_setup(launcher, reset_signals, NULL, NULL);
    if (output) g_subprocess_launcher_setenv(launcher, "LC_ALL", "C", TRUE);
    g_autoptr(GSubprocess) child = g_subprocess_launcher_spawnv(launcher, argv, NULL);
    if (!child) return false;
    if (!output) return g_subprocess_wait_check(child, self->cancel, NULL);
    return g_subprocess_communicate_utf8(child, NULL, self->cancel, output, NULL, NULL) &&
           g_subprocess_get_successful(child);
}

static void *execute(void *data)
{
    struct power_service *self = data;
    static const char *const commands[POWER_ACTION_COUNT][3] = {
        [POWER_SUSPEND] = {"systemctl", "suspend"},
        [POWER_REBOOT] = {"systemctl", "reboot"},
        [POWER_SHUTDOWN] = {"systemctl", "poweroff"},
        [POWER_LOCK] = {"/proc/self/exe", "--lock"},
    };
    if (self->action != POWER_WINDOWS) return run(self, commands[self->action], NULL) ? NULL : "Action failed";

    g_autofree char *entries = NULL;
    if (!run(self, (const char *[]){"/usr/bin/efibootmgr", "-v", NULL}, &entries)) return "Could not read UEFI entries";
    g_autoptr(GRegex) pattern =
        g_regex_new("^Boot([0-9A-Fa-f]{4})\\*[ \\t]+Windows Boot Manager(?:\\s|$)", G_REGEX_MULTILINE, 0, NULL);
    g_autoptr(GMatchInfo) match = NULL;
    if (!g_regex_match(pattern, entries, 0, &match)) return "Windows boot entry not found";
    g_autofree char *id = g_match_info_fetch(match, 1);
    // BootNext is one-shot; never change the permanent boot order.
    if (!run(self, (const char *[]){"/usr/bin/pkexec", "/usr/bin/efibootmgr", "-n", id, NULL}, NULL))
        return "Windows boot not set";
    if (!run(self, commands[POWER_REBOOT], NULL)) return "Reboot failed; next boot is Windows";
    return NULL;
}

static void complete(void *data, void *result)
{
    struct power_service *self = data;
    self->finished(self->data, result);
}

void power_service_init(struct power_service *self, struct event *event, void (*finished)(void *, const char *),
                        void *data)
{
    *self = (struct power_service){.event = event, .cancel = g_cancellable_new(), .finished = finished, .data = data};
}

void power_service_update(struct power_service *self, enum power_action action)
{
    self->action = action;
    load_job_init(&self->job, self->event, execute, self, complete, self);
}

void power_service_destroy(struct power_service *self)
{
    // Stop waiting without killing an active lock screen.
    g_cancellable_cancel(self->cancel);
    load_job_destroy(&self->job);
    g_object_unref(self->cancel);
    *self = (struct power_service){0};
}

bool power_service_busy(const struct power_service *self)
{
    return self->job.thread != NULL;
}

uint64_t power_service_uptime(void)
{
    struct timespec now;
    clock_gettime(CLOCK_BOOTTIME, &now);
    return now.tv_sec;
}
