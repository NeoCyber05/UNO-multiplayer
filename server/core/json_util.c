#include "json_util.h"
#include <inttypes.h>
#include <stdio.h>

json_object *jsonUserId(UserId user) {
    char idText[sizeof "18446744073709551615"];
    snprintf(idText, sizeof idText, "%" PRIu64, (uint64_t)user);
    return json_object_new_string(idText);
}

const char *jsonStringField(json_object *payload, const char *key) {
    json_object *value = NULL;
    if (!payload || !json_object_object_get_ex(payload, key, &value) ||
        !json_object_is_type(value, json_type_string)) {
        return NULL;
    }
    return json_object_get_string(value);
}
