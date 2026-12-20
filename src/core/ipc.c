#include "ipc.h"

#include <errno.h>
#include <glib.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

static bool valid_request(const struct ipc_request *request)
{
    const char *arg = request->argument;
    switch (request->command) {
    case IPC_CLOCK:
    case IPC_HOME:
    case IPC_WALLPAPER:
    case IPC_MUSIC:
    case IPC_LAUNCHER:
    case IPC_CAPTURE:
    case IPC_CONTROL:
    case IPC_POWER:
        return !*arg;
    case IPC_WORKSPACE:
        return !*arg || (arg[0] != '0' && strspn(arg, "0123456789") == strlen(arg));
    case IPC_VOLUME:
        if (!*arg || !strcmp(arg, "mute") || !strcmp(arg, "unmute") || !strcmp(arg, "toggle")) return true;
        if (*arg == '+' || *arg == '-') arg++;
        return *arg && strspn(arg, "0123456789") == strlen(arg) && strtoul(arg, NULL, 10) <= 120;
    default:
        return false;
    }
}

bool ipc_parse(struct ipc_request *request, int argc, char **argv)
{
    static const char *const options[] = {
        [IPC_CONTROL] = "--control",   [IPC_POWER] = "--power", [IPC_CAPTURE] = "--capture",
        [IPC_LAUNCHER] = "--launcher", [IPC_HOME] = "--home",   [IPC_WALLPAPER] = "--wallpaper",
        [IPC_MUSIC] = "--music",       [IPC_CLOCK] = "--clock", [IPC_WORKSPACE] = "--workspace",
        [IPC_VOLUME] = "--volume",
    };
    *request = (struct ipc_request){0};
    if (argc == 1) return true;
    if (argc > 3) return false;
    for (size_t i = 1; i < G_N_ELEMENTS(options); i++) {
        if (options[i] && !strcmp(argv[1], options[i])) request->command = i;
    }
    if (argc == 3) {
        if (!argv[2][0] || strlen(argv[2]) >= sizeof(request->argument)) return false;
        strcpy(request->argument, argv[2]);
    }
    return valid_request(request);
}

static socklen_t session_address(struct sockaddr_un *address)
{
    const char *display = getenv("WAYLAND_DISPLAY");
    if (!display || !*display) display = "wayland-0";
    const char *runtime = getenv("XDG_RUNTIME_DIR");
    if (*display != '/' && (!runtime || *runtime != '/')) return 0;
    char *path = *display == '/' ? g_strdup(display) : g_build_filename(runtime, display, NULL);
    struct stat info;
    int status = stat(path, &info);
    g_free(path);
    if (status < 0 || !S_ISSOCK(info.st_mode)) return 0;

    // An abstract socket is released by the kernel, including after a crash.
    address->sun_family = AF_UNIX;
    int size = snprintf(address->sun_path + 1, sizeof(address->sun_path) - 1, "lishell.%ju.%ju.%ju",
                        (uintmax_t)getuid(), (uintmax_t)info.st_dev, (uintmax_t)info.st_ino);
    if (size < 0 || (size_t)size >= sizeof(address->sun_path) - 1) return 0;
    return offsetof(struct sockaddr_un, sun_path) + 1 + size;
}

int ipc_init(struct ipc *ipc, const struct ipc_request *request)
{
    *ipc = (struct ipc){0};
    struct sockaddr_un address = {0};
    socklen_t length = session_address(&address);
    if (!length) {
        fprintf(stderr, "[ipc] cannot locate wayland display\n");
        return 1;
    }
    int fd = socket(AF_UNIX, SOCK_DGRAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    int enabled = 1;
    setsockopt(fd, SOL_SOCKET, SO_PASSCRED, &enabled, sizeof(enabled));
    ipc->owner = bind(fd, (struct sockaddr *)&address, length) == 0;
    if (ipc->owner) {
        ipc->subscriber.fd = fd;
        return 0;
    }
    int status = 1;
    if (errno == EADDRINUSE && request->command != IPC_NONE) {
        // Keep the single-byte wire format for commands without arguments.
        size_t size = offsetof(struct ipc_request, argument) + strlen(request->argument);
        status = sendto(fd, request, size, 0, (struct sockaddr *)&address, length) != (ssize_t)size;
    }
    close(fd);
    return status;
}

void ipc_update(struct ipc *ipc)
{
    int fd = ipc->subscriber.fd;
    struct ipc_request request = {0};
    struct iovec payload = {.iov_base = &request, .iov_len = sizeof(request) - 1};
    union {
        struct cmsghdr alignment;
        char bytes[CMSG_SPACE(sizeof(struct ucred))];
    } control;
    struct msghdr message = {
        .msg_iov = &payload,
        .msg_iovlen = 1,
        .msg_control = control.bytes,
        .msg_controllen = sizeof(control.bytes),
    };
    ssize_t count = recvmsg(fd, &message, MSG_CMSG_CLOEXEC);
    if (count < 1 || (message.msg_flags & (MSG_TRUNC | MSG_CTRUNC))) return;
    if (memchr(request.argument, '\0', count - 1) || !valid_request(&request)) return;
    struct cmsghdr *header = CMSG_FIRSTHDR(&message);
    if (!header || header->cmsg_level != SOL_SOCKET || header->cmsg_type != SCM_CREDENTIALS ||
        header->cmsg_len != CMSG_LEN(sizeof(struct ucred)))
        return;
    struct ucred sender;
    memcpy(&sender, CMSG_DATA(header), sizeof(sender));
    if (sender.uid == getuid() && sender.pid > 0) ipc->activate(ipc->data, &request);
}

void ipc_destroy(struct ipc *ipc)
{
    event_remove(ipc->event, &ipc->subscriber);
    close(ipc->subscriber.fd);
    *ipc = (struct ipc){0};
}

static void on_message(uint32_t, void *data)
{
    ipc_update(data);
}

void ipc_set_listener(struct ipc *ipc, struct event *event, ipc_listener activate, void *data)
{
    ipc->event = event;
    ipc->activate = activate;
    ipc->data = data;
    ipc->subscriber.callback = on_message;
    ipc->subscriber.data = ipc;
    event_add(event, &ipc->subscriber, EPOLLIN);
}
