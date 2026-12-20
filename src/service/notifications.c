#include "notifications.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#define NOTIFICATIONS_INTERFACE "org.freedesktop.Notifications"
#define NOTIFICATIONS_PATH "/org/freedesktop/Notifications"

enum { queue_limit = 32, text_limit = 4096 };

static GList *find_notification(struct notifications *self, uint32_t id)
{
    if (!id) return NULL;
    for (GList *link = self->pending.head; link; link = link->next) {
        const struct notification *item = link->data;
        if (item->id == id) return link;
    }
    return NULL;
}

static void free_notification(void *ptr)
{
    struct notification *item = ptr;
    g_free(item->text);
    g_free(item->icon);
    g_free(item->desktop_entry);
    g_free(item);
}

const struct notification *notifications_front(const struct notifications *self)
{
    return self->pending.head ? self->pending.head->data : NULL;
}

void notifications_close(struct notifications *self, uint32_t id, enum notification_close_reason reason)
{
    GList *link = find_notification(self, id);
    if (!link) return;
    bool was_front = link == self->pending.head;
    free_notification(link->data);
    g_queue_delete_link(&self->pending, link);
    if (self->bus.bus) {
        sd_bus_emit_signal(self->bus.bus, NOTIFICATIONS_PATH, NOTIFICATIONS_INTERFACE, "NotificationClosed", "uu", id,
                           (uint32_t)reason);
        system_bus_arm(&self->bus);
    }
    if (was_front) self->changed(self->data);
}

static int on_capabilities(sd_bus_message *message, void *, sd_bus_error *)
{
    return sd_bus_reply_method_return(message, "as", 0);
}

static int on_server_info(sd_bus_message *message, void *, sd_bus_error *)
{
    return sd_bus_reply_method_return(message, "ssss", "Lishell", "Lishell", "2", "1.2");
}

static char *notice_text(const char *app, const char *summary)
{
    char *text = g_strndup(*summary ? summary : *app ? app : "Notification", text_limit);
    // Render application-supplied text literally, on one line.
    g_strdelimit(text, "\r\n\t", ' ');
    char *valid = g_utf8_make_valid(text, -1);
    g_free(text);
    return valid;
}

static int read_icon_hints(sd_bus_message *message, const char **image_path, const char **desktop_entry)
{
    int result = sd_bus_message_enter_container(message, 'a', "{sv}");
    if (result < 0) return result;
    while ((result = sd_bus_message_enter_container(message, 'e', "sv")) > 0) {
        const char *key, *signature;
        if ((result = sd_bus_message_read(message, "s", &key)) < 0) return result;
        if ((result = sd_bus_message_peek_type(message, NULL, &signature)) < 0) return result;
        if (strcmp(signature, "s") == 0 && strcmp(key, "desktop-entry") == 0)
            result = sd_bus_message_read(message, "v", "s", desktop_entry);
        else if (strcmp(signature, "s") == 0 && strcmp(key, "image-path") == 0)
            result = sd_bus_message_read(message, "v", "s", image_path);
        else
            result = sd_bus_message_skip(message, "v");
        if (result < 0) return result;
        if ((result = sd_bus_message_exit_container(message)) < 0) return result;
    }
    return result < 0 ? result : sd_bus_message_exit_container(message);
}

static int on_notify(sd_bus_message *message, void *data, sd_bus_error *error)
{
    struct notifications *self = data;
    const char *app, *icon, *summary, *body, *image_path = "", *desktop_entry = "";
    uint32_t replaces;
    int result = sd_bus_message_read(message, "susss", &app, &replaces, &icon, &summary, &body);
    if (result < 0) return result;
    if ((result = sd_bus_message_skip(message, "as")) < 0) return result;
    if ((result = read_icon_hints(message, &image_path, &desktop_entry)) < 0) return result;
    // Lishell uses its own display duration instead of the client's timeout.
    if ((result = sd_bus_message_skip(message, "i")) < 0) return result;

    GList *link = find_notification(self, replaces);
    if (!link && self->pending.length >= queue_limit)
        return sd_bus_error_set_const(error, SD_BUS_ERROR_LIMITS_EXCEEDED, "Notification queue is full");
    struct notification *item;
    if (link) {
        item = link->data;
        g_free(item->text);
        g_free(item->icon);
        g_free(item->desktop_entry);
    } else {
        item = g_new0(struct notification, 1);
        do {
            item->id = ++self->next_id;
        } while (!item->id || find_notification(self, item->id));
        g_queue_push_tail(&self->pending, item);
    }
    item->text = notice_text(app, summary);
    item->icon = g_strndup(*icon ? icon : image_path, text_limit);
    item->desktop_entry = g_strndup(desktop_entry, text_limit);
    result = sd_bus_reply_method_return(message, "u", item->id);
    if (item == notifications_front(self)) self->changed(self->data);
    return result;
}

static int on_close(sd_bus_message *message, void *data, sd_bus_error *error)
{
    struct notifications *self = data;
    uint32_t id;
    int result = sd_bus_message_read(message, "u", &id);
    if (result < 0) return result;
    if (!find_notification(self, id))
        return sd_bus_error_set_const(error, SD_BUS_ERROR_INVALID_ARGS, "Unknown notification ID");
    result = sd_bus_reply_method_return(message, "");
    notifications_close(self, id, NOTIFICATION_CLOSED);
    return result;
}

static const sd_bus_vtable server[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("GetCapabilities", "", "as", on_capabilities, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", on_server_info, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", on_notify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", on_close, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_VTABLE_END,
};

void notifications_init(struct notifications *self, struct event *event, void (*changed)(void *), void *data)
{
    *self = (struct notifications){.changed = changed, .data = data};
    session_bus_init(&self->bus, event);
    if (!self->bus.bus) return;
    if (sd_bus_add_object_vtable(self->bus.bus, &self->slot, NOTIFICATIONS_PATH, NOTIFICATIONS_INTERFACE, server, self) < 0)
        return;
    int result = sd_bus_request_name(self->bus.bus, NOTIFICATIONS_INTERFACE, 0);
    if (result < 0) {
        self->slot = sd_bus_slot_unref(self->slot);
        if (result == -EEXIST) fprintf(stderr, "[notifications] Another notification daemon is running\n");
    }
    system_bus_arm(&self->bus);
}

void notifications_destroy(struct notifications *self)
{
    self->slot = sd_bus_slot_unref(self->slot);
    system_bus_destroy(&self->bus);
    g_queue_clear_full(&self->pending, free_notification);
}
