#include "accounts.h"
#include <string.h>

enum {
    EMAIL_MIN_LENGTH = 3,
    EMAIL_MAX_LENGTH = 254,
    PASSWORD_MIN_LENGTH = 6,
    PASSWORD_MAX_LENGTH = 128,
    NAME_MAX_LENGTH = 16
};

bool accountsValidateEmail(const char *email) {
    if (!email) return false;
    size_t length = strlen(email);
    if (length < EMAIL_MIN_LENGTH || length > EMAIL_MAX_LENGTH) return false;

    const char *atSign = strchr(email, '@');
    return atSign && atSign != email && *(atSign + 1) != '\0' && !strchr(atSign + 1, '@');
}

bool accountsValidatePassword(const char *password) {
    if (!password) return false;
    size_t length = strlen(password);
    return length >= PASSWORD_MIN_LENGTH && length <= PASSWORD_MAX_LENGTH;
}

bool accountsValidateName(const char *name) {
    if (!name) return false;
    size_t length = strlen(name);
    if (length == 0 || length > NAME_MAX_LENGTH) return false;
    for (size_t i = 0; i < length; i++) {
        if (name[i] != ' ') return true;
    }
    return false;
}

const char *accountsReadName(json_object *payload) {
    json_object *field = json_object_object_get(payload, "name");
    if (!json_object_is_type(field, json_type_string)) return NULL;
    return json_object_get_string(field);
}

bool accountsValidateAvatar(const char *avatar) {
    if (!avatar || avatar[0] == '\0') return false;
    return strlen(avatar) < AVATAR_SIZE;
}
