#include "monitor.h"

#include <glib.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

static double clamp(double value, double low, double high)
{
    return value < low ? low : value > high ? high : value;
}

/* ---- CPU usage from /proc/stat ---- */

static bool cpu_read(unsigned long long *total, unsigned long long *idle)
{
    FILE *file = fopen("/proc/stat", "r");
    if (!file) return false;
    char line[256];
    unsigned long long user = 0, nice = 0, system = 0, idle_ = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
    bool ok = false;
    if (fgets(line, sizeof(line), file) && sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu", &user, &nice,
                                                  &system, &idle_, &iowait, &irq, &softirq, &steal) >= 4) {
        // guest and guest_nice are already included in user/nice on modern kernels.
        *idle = idle_ + iowait;
        *total = user + nice + system + *idle + irq + softirq + steal;
        ok = true;
    }
    fclose(file);
    return ok;
}

/* ---- CPU temperature from /sys/class/hwmon ---- */

// Prefer the die temperature, then the control temp, then the package/core sensor.
static int temp_label_rank(const char *label)
{
    if (!label) return 0;
    if (strstr(label, "tdie") || strstr(label, "Tdie")) return 4;
    if (strstr(label, "tctl") || strstr(label, "Tctl")) return 3;
    if (strstr(label, "package")) return 2;
    if (strstr(label, "core")) return 1;
    return 0;
}

static void temp_pick(struct monitor *self, const char *hwmon)
{
    g_autoptr(GDir) dir = g_dir_open(hwmon, 0, NULL);
    if (!dir) return;
    int best_rank = -1;
    const char *file;
    while ((file = g_dir_read_name(dir))) {
        if (!g_str_has_prefix(file, "temp") || !g_str_has_suffix(file, "_input")) continue;
        // Derive the label filename: tempN_input -> tempN_label.
        g_autofree char *base = g_strndup(file, strlen(file) - strlen("_input"));
        g_autofree char *label_file = g_strconcat(base, "_label", NULL);
        g_autofree char *label = NULL;
        g_autofree char *label_path = g_build_filename(hwmon, label_file, NULL);
        g_file_get_contents(label_path, &label, NULL, NULL);
        int rank = temp_label_rank(label);
        if (rank > best_rank) {
            best_rank = rank;
            snprintf(self->temp_path, sizeof(self->temp_path), "%s/%s", hwmon, file);
        }
    }
}

static bool temp_detect(struct monitor *self)
{
    self->temp_path[0] = '\0';
    g_autoptr(GDir) dir = g_dir_open("/sys/class/hwmon", 0, NULL);
    if (!dir) return false;
    static const char *const candidates[] = {"coretemp", "k10temp", "zenpower", "cpu_thermal"};
    const char *entry;
    while ((entry = g_dir_read_name(dir))) {
        if (!g_str_has_prefix(entry, "hwmon")) continue;
        g_autofree char *hwmon = g_build_filename("/sys/class/hwmon", entry, NULL);
        g_autofree char *name = NULL;
        g_file_get_contents(g_build_filename(hwmon, "name", NULL), &name, NULL, NULL);
        if (!name) continue;
        g_autofree char *lower = g_ascii_strdown(g_strstrip(name), -1);
        bool match = false;
        for (size_t i = 0; i < G_N_ELEMENTS(candidates); i++) {
            if (strstr(lower, candidates[i])) {
                match = true;
                break;
            }
        }
        if (match) temp_pick(self, hwmon);
    }
    return self->temp_path[0] != '\0';
}

static void temp_update(struct monitor *self)
{
    if (!*self->temp_path && !temp_detect(self)) {
        self->cpu_temp_valid = false;
        return;
    }
    g_autofree char *content = NULL;
    if (!g_file_get_contents(self->temp_path, &content, NULL, NULL)) {
        self->temp_path[0] = '\0'; // Re-detect on the next sample.
        self->cpu_temp_valid = false;
        return;
    }
    self->cpu_temp = strtol(content, NULL, 10) / 1000.0;
    self->cpu_temp_valid = true;
}

static void cpu_sample(uint64_t, void *data)
{
    struct monitor *self = data;
    unsigned long long total, idle;
    if (!cpu_read(&total, &idle)) return;
    if (self->have_baseline && total > self->prev_total) {
        double usage = clamp((1 - (double)(idle - self->prev_idle) / (total - self->prev_total)) * 100, 0, 100);
        self->cpu_usage = usage;
        self->samples[self->head] = usage;
        self->head = (self->head + 1) % MONITOR_SAMPLES;
        if (self->count < MONITOR_SAMPLES) self->count++;
    }
    self->prev_total = total;
    self->prev_idle = idle;
    self->have_baseline = true;
    temp_update(self);
    self->changed(self->data);
}

/* ---- Storage usage from statvfs ---- */

static void drive_type_detect(struct monitor *self)
{
    self->drive_type[0] = '\0';
    FILE *file = fopen("/proc/mounts", "r");
    if (!file) return;
    char device[256], mount[256], type[64], options[256], line[1024];
    g_autofree char *found = NULL;
    while (fgets(line, sizeof(line), file)) {
        if (sscanf(line, "%255s %255s %63s %255s", device, mount, type, options) == 4 && !strcmp(mount, "/")) {
            found = g_strdup(strrchr(device, '/') ? strrchr(device, '/') + 1 : device);
            break;
        }
    }
    fclose(file);
    if (!found || !*found) return;

    g_autoptr(GDir) dir = g_dir_open("/sys/block", 0, NULL);
    if (!dir) return;
    g_autofree char *best = NULL;
    const char *block;
    while ((block = g_dir_read_name(dir))) {
        if (!strcmp(block, found)) {
            best = g_strdup(block);
            break;
        }
        if (g_str_has_prefix(found, block) && (!best || strlen(block) > strlen(best))) best = g_strdup(block);
    }
    if (!best) return;
    g_autofree char *rotational_path = g_build_filename("/sys/block", best, "queue", "rotational", NULL);
    g_autofree char *rotational = NULL;
    if (g_file_get_contents(rotational_path, &rotational, NULL, NULL) && g_strstrip(rotational)[0] == '0')
        strcpy(self->drive_type, "SSD");
}

static void drive_sample(uint64_t, void *data)
{
    struct monitor *self = data;
    struct statvfs vfs;
    if (statvfs("/", &vfs) == 0 && vfs.f_blocks > 0 && vfs.f_frsize > 0) {
        self->drive_total = (double)vfs.f_blocks * vfs.f_frsize;
        self->drive_used = (double)(vfs.f_blocks - vfs.f_bfree) * vfs.f_frsize;
        self->drive_usage = self->drive_total > 0 ? self->drive_used * 100 / self->drive_total : 0;
    }
    drive_type_detect(self);
    self->changed(self->data);
}

void monitor_init(struct monitor *self, struct event *event, void (*changed)(void *), void *data)
{
    *self = (struct monitor){.event = event, .changed = changed, .data = data};
    timer_init(&self->cpu_timer, event, cpu_sample, self);
    timer_init(&self->drive_timer, event, drive_sample, self);
}

void monitor_destroy(struct monitor *self)
{
    monitor_set_active(self, false);
    timer_destroy(&self->cpu_timer);
    timer_destroy(&self->drive_timer);
}

void monitor_set_active(struct monitor *self, bool active)
{
    if (active == self->active) return;
    self->active = active;
    if (active) {
        unsigned long long total, idle;
        if (cpu_read(&total, &idle)) {
            self->prev_total = total;
            self->prev_idle = idle;
            self->have_baseline = true;
        }
        temp_update(self);
        drive_sample(0, self); // Sample once immediately, then every 5 seconds.
        timer_start(&self->cpu_timer, 1000, 1000);
        timer_start(&self->drive_timer, 5000, 5000);
    } else {
        timer_stop(&self->cpu_timer);
        timer_stop(&self->drive_timer);
    }
}
