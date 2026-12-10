#include "match_internal.h"

#include <string.h>

enum { QUICK_CHAT_COUNT = 8 };

static bool readInt(json_object *payload, const char *key, int64_t min, int64_t max, int64_t *out) {
    json_object *field;
    if (!json_object_object_get_ex(payload, key, &field) ||
        !json_object_is_type(field, json_type_int))
        return false;
    *out = json_object_get_int64(field);
    return *out >= min && *out <= max;
}

static const char *readString(json_object *payload, const char *key, size_t maxLength) {
    json_object *field;
    if (!json_object_object_get_ex(payload, key, &field) ||
        !json_object_is_type(field, json_type_string))
        return NULL;
    const char *value = json_object_get_string(field);
    size_t length = (size_t)json_object_get_string_len(field);
    /* Loại byte NUL giữa chuỗi để strcmp và strcpy đọc đủ giá trị JSON. */
    return length && length <= maxLength && strlen(value) == length ? value : NULL;
}

static bool readAction(const Envelope *request, Intent *intent) {
    static const char *const INTENT_TYPES[] = {"PLAY",       "DRAW",        "PASS", "SAY_UNO",
                                               "DRAFT_PICK", "MATCH_LEAVE", "CHAT"};
    int kind;
    for (kind = PLAY; kind <= CHAT; kind++) {
        if (!strcmp(request->type, INTENT_TYPES[kind])) break;
    }
    if (kind > CHAT) return false;
    intent->kind = (IntentKind)kind;
    int64_t value;
    if (kind == DRAFT_PICK) {
        if (!readInt(request->payload, "draftTurn", 0, UINT32_MAX, &value)) return false;
        intent->draftTurn = (uint32_t)value;
        if (!readInt(request->payload, "index", 0, DRAFT_OFFER_COUNT - 1, &value)) return false;
        intent->index = (int)value;
    } else if (kind == CHAT) {
        if (!readInt(request->payload, "chatId", 0, QUICK_CHAT_COUNT - 1, &value)) return false;
        intent->chatId = (int)value;
    } else if (kind <= PASS) {
        if (!readInt(request->payload, "turnNo", 1, UINT32_MAX, &value)) return false;
        intent->turnNo = (uint32_t)value;
    }
    if (kind == PLAY) {
        const char *cardId = readString(request->payload, "cardId", sizeof intent->cardId - 1);
        if (!cardId) return false;
        strcpy(intent->cardId, cardId);
        if (json_object_object_get_ex(request->payload, "color", NULL)) {
            const char *color = readString(request->payload, "color", 6);
            if (!color) return false;
            static const char *const COLOR_NAMES[] = {"", "red", "yellow", "green", "blue"};
            for (Color index = RED; index <= BLUE; index++) {
                if (!strcmp(color, COLOR_NAMES[index])) intent->color = index;
            }
            if (intent->color == NO_COLOR) return false;
        }
    }
    return true;
}

bool matchReadIntent(const Envelope *request, Intent *intent) {
    /* Danh tính lấy từ phiên đã xác thực, vì vậy không nhận ghế do client gửi. */
    const char *matchId = readString(request->payload, "matchId", sizeof intent->matchId - 1);
    if (!matchId || json_object_object_get_ex(request->payload, "actor", NULL) ||
        json_object_object_get_ex(request->payload, "seat", NULL)) {
        return false;
    }
    *intent = (Intent){0};
    strcpy(intent->matchId, matchId);
    return readAction(request, intent);
}
