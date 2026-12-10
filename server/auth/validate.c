#include "accounts.h"
#include <ctype.h>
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
    if (!atSign) return false;
    if (atSign == email) return false;
    if (*(atSign + 1) == '\0') return false;
    if (strchr(atSign + 1, '@')) return false;

    for (size_t i = 0; i < length; i++) {
        unsigned char character = (unsigned char)email[i];
        /* Chỉ dùng ASCII để kiểm tra địa chỉ độc lập với locale. */
        if (character < 33 || character > 126) return false;
        if (character >= 'A' && character <= 'Z') return false;
        if (isalnum(character) || strchr("._-+@%~", character)) {
            continue;
        }
        return false;
    }

    return true;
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

    /* ASCII in được nằm từ dấu cách đến dấu ngã, mỗi ký tự chiếm một byte. */
    bool hasVisibleCharacter = false;
    for (size_t index = 0; index < length; index++) {
        unsigned char character = (unsigned char)name[index];
        if (character < ' ' || character > '~') return false;
        if (character != ' ') hasVisibleCharacter = true;
    }
    return hasVisibleCharacter;
}

const char *accountsReadName(json_object *payload) {
    json_object *field = json_object_object_get(payload, "name");
    if (!json_object_is_type(field, json_type_string)) return NULL;

    /* C coi NUL là cuối chuỗi, còn JSON có thể chứa NUL giữa giá trị. */
    const char *name = json_object_get_string(field);
    if (strlen(name) != (size_t)json_object_get_string_len(field)) return NULL;
    return name;
}

bool accountsValidateAvatar(const char *avatar) {
    if (!avatar || avatar[0] == '\0') return false;

    static const char *const WHITELIST[] = {
        "fox", "panda", "bear", "owl", "lion", "tiger", "rabbit", "koala",
        "boy", "girl", "bun", "afro", "nerd", "beard", "cap", "punk", "grandpa",
        "blonde", "pigtails", "cat", "frog", "robot", "bunny", "ghost", "alien",
        "sun", "cool"
    };
    static const size_t COUNT = sizeof(WHITELIST) / sizeof(WHITELIST[0]);

    for (size_t i = 0; i < COUNT; i++) {
        if (strcmp(avatar, WHITELIST[i]) == 0) return true;
    }

    return false;
}
