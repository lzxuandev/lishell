#include "auth.h"

#include <pwd.h>
#include <security/pam_appl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

struct prompt
{
    const char *password;
    bool answered;
};

static int respond(int count, const struct pam_message **messages, struct pam_response **response, void *data)
{
    if (count <= 0 || count > PAM_MAX_NUM_MSG) return PAM_CONV_ERR;
    struct prompt *prompt = data;
    int index = -1;
    for (int i = 0; i < count; i++) {
        switch (messages[i]->msg_style) {
        case PAM_PROMPT_ECHO_OFF:
            // Never reuse the password for a second challenge, such as a one-time code.
            if (prompt->answered || index >= 0) return PAM_CONV_ERR;
            index = i;
            break;
        case PAM_TEXT_INFO:
        case PAM_ERROR_MSG:
            break;
        default:
            return PAM_CONV_ERR;
        }
    }
    struct pam_response *answers = calloc(count, sizeof(*answers));
    if (!answers) return PAM_BUF_ERR;
    if (index >= 0) {
        answers[index].resp = strdup(prompt->password);
        if (!answers[index].resp) {
            free(answers);
            return PAM_BUF_ERR;
        }
        prompt->answered = true;
    }
    *response = answers;
    return PAM_SUCCESS;
}

static void *authenticate(void *data)
{
    struct auth *self = data;
    struct prompt prompt = {.password = self->secret};
    const struct pam_conv conversation = {.conv = respond, .appdata_ptr = &prompt};
    const char *service = access("/etc/pam.d/lishell", R_OK) == 0 ? "lishell" : "login";
    pam_handle_t *handle = NULL;
    int status = pam_start(service, self->user, &conversation, &handle);
    bool accepted = false;
    if (status == PAM_SUCCESS) {
        status = pam_authenticate(handle, PAM_DISALLOW_NULL_AUTHTOK);
        const void *user = NULL;
        accepted = status == PAM_SUCCESS && pam_get_item(handle, PAM_USER, &user) == PAM_SUCCESS && user &&
                   !strcmp(user, self->user);
        pam_end(handle, status);
    }
    explicit_bzero(self->secret, PAM_MAX_RESP_SIZE);
    return GINT_TO_POINTER(accepted);
}

static void complete(void *data, void *result)
{
    struct auth *self = data;
    self->length = self->count = 0;
    self->finished(self->data, GPOINTER_TO_INT(result));
}

bool auth_init(struct auth *self, struct event *event, void (*finished)(void *, bool), void *data)
{
    struct passwd *user = getpwuid(getuid());
    if (!user) return false;
    char *secret = mmap(NULL, PAM_MAX_RESP_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (secret == MAP_FAILED) return false;
    if (mlock(secret, PAM_MAX_RESP_SIZE) != 0) {
        munmap(secret, PAM_MAX_RESP_SIZE);
        return false;
    }
    madvise(secret, PAM_MAX_RESP_SIZE, MADV_DONTDUMP);
    *self = (struct auth){
        .event = event, .user = g_strdup(user->pw_name), .secret = secret, .finished = finished, .data = data};
    return true;
}

void auth_update(struct auth *self)
{
    if (self->length && !self->job.thread) load_job_init(&self->job, self->event, authenticate, self, complete, self);
}

void auth_destroy(struct auth *self)
{
    load_job_destroy(&self->job);
    auth_clear(self);
    munmap(self->secret, PAM_MAX_RESP_SIZE);
    g_free(self->user);
    *self = (struct auth){0};
}

void auth_clear(struct auth *self)
{
    explicit_bzero(self->secret, PAM_MAX_RESP_SIZE);
    self->length = self->count = 0;
}

void auth_append(struct auth *self, const char *text)
{
    size_t bytes = strlen(text);
    if (self->length + bytes >= PAM_MAX_RESP_SIZE || !g_utf8_validate(text, bytes, NULL)) return;
    memcpy(self->secret + self->length, text, bytes + 1);
    self->length += bytes;
    self->count += g_utf8_strlen(text, bytes);
}

void auth_backspace(struct auth *self)
{
    if (!self->length) return;
    char *end = self->secret + self->length;
    char *last = g_utf8_prev_char(end);
    explicit_bzero(last, end - last);
    self->length = last - self->secret;
    self->count--;
}
