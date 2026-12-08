#include "protocol.h"
#include "json_check.h"
#include <arpa/inet.h>
#include <string.h>

enum {
    /* Mỗi frame mở đầu bằng 4 byte độ dài phần JSON, theo thứ tự byte mạng. */
    LENGTH_PREFIX_SIZE = 4
};

/* ------------------------------------------------------------------------ */
/* Đọc/ghi tiền tố độ dài (slide Lec03: htonl/ntohl)                         */
/* ------------------------------------------------------------------------ */

/* Đọc 4 byte độ dài theo thứ tự byte mạng (big-endian) và đổi sang thứ tự của máy. */
static uint32_t readLengthPrefix(const uint8_t prefix[LENGTH_PREFIX_SIZE]) {
    uint32_t networkLength;
    /* memcpy thay vì ép kiểu con trỏ: buffer có thể không căn lề 4 byte. */
    memcpy(&networkLength, prefix, sizeof networkLength);
    return ntohl(networkLength);
}

/* Ghi độ dài theo thứ tự byte mạng để mọi client đọc giống nhau bất kể kiến trúc. */
static void writeLengthPrefix(uint8_t prefix[LENGTH_PREFIX_SIZE], uint32_t length) {
    uint32_t networkLength = htonl(length);
    memcpy(prefix, &networkLength, sizeof networkLength);
}

/* ------------------------------------------------------------------------ */
/* Giải mã thân JSON thành Envelope                                          */
/* ------------------------------------------------------------------------ */

/**
 * @brief Kiểm tra bốn trường của envelope sau khi json-c đã parse.
 * @return true khi v == PROTOCOL_VERSION, 0 <= id <= INT32_MAX, type là chuỗi
 *         khác rỗng không chứa NUL, và payload là object.
 */
static bool validEnvelopeFields(struct json_object *version, struct json_object *id,
                                struct json_object *type, struct json_object *payload) {
    if (!json_object_is_type(version, json_type_int) ||
        json_object_get_int64(version) != PROTOCOL_VERSION) {
        return false;
    }
    if (!json_object_is_type(id, json_type_int) || json_object_get_int64(id) < 0 ||
        json_object_get_int64(id) > INT32_MAX) {
        return false;
    }
    if (!json_object_is_type(type, json_type_string) || json_object_get_string_len(type) <= 0) {
        return false;
    }
    /* strlen ngắn hơn độ dài json-c báo nghĩa là type có NUL nhúng bên trong. */
    size_t typeLength = (size_t)json_object_get_string_len(type);
    if (strlen(json_object_get_string(type)) != typeLength) return false;
    return json_object_is_type(payload, json_type_object);
}

/* Parse JSON ở chế độ strict; trả NULL khi lỗi hoặc còn byte thừa sau object. */
static struct json_object *parseStrictJson(const uint8_t *body, size_t length, bool *outBusy) {
    *outBusy = false;
    /* json-c cần thêm một mức stack cho scalar nằm ở độ sâu tối đa. */
    struct json_tokener *tokener = json_tokener_new_ex(JSON_MAX_DEPTH + 1);
    if (!tokener) {
        *outBusy = true;
        return NULL;
    }
    json_tokener_set_flags(tokener, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *root = json_tokener_parse_ex(tokener, (const char *)body, (int)length);
    bool parsed = json_tokener_get_error(tokener) == json_tokener_success &&
                  json_tokener_get_parse_end(tokener) == length;
    json_tokener_free(tokener);
    if (!parsed) {
        json_object_put(root);
        return NULL;
    }
    return root;
}

/**
 * @brief Parse thân một frame và giao envelope cho @p onFrame.
 * @param[in] body Các byte JSON; không được rỗng.
 * @param[in] length Kích thước thân frame tính bằng byte.
 * @param[in] onFrame Nhận envelope, hoặc NULL nếu chỉ cần kiểm tra hợp lệ.
 * @param[in] context Chuyển nguyên cho @p onFrame.
 * @return BAD_REQUEST khi envelope sai, BUSY khi json-c không cấp phát được,
 *         còn lại là kết quả của callback (OK khi @p onFrame là NULL).
 *         Envelope và payload chỉ còn hợp lệ trong lúc callback chạy.
 */
static Status decodeBody(const uint8_t *body, size_t length, FrameCallback onFrame,
                         void *context) {
    if (body[length - 1] != '}' || !jsonBodyIsStrict(body, length)) return BAD_REQUEST;

    bool busy = false;
    struct json_object *root = parseStrictJson(body, length, &busy);
    if (busy) return BUSY;

    Status status = BAD_REQUEST;
    if (root && json_object_is_type(root, json_type_object)) {
        struct json_object *version = json_object_object_get(root, "v");
        struct json_object *id = json_object_object_get(root, "id");
        struct json_object *type = json_object_object_get(root, "type");
        struct json_object *payload = json_object_object_get(root, "payload");
        if (validEnvelopeFields(version, id, type, payload)) {
            Envelope envelope = {PROTOCOL_VERSION, json_object_get_int(id),
                                 json_object_get_string(type), payload};
            status = onFrame ? onFrame(&envelope, context) : OK;
        }
    }
    json_object_put(root);
    return status;
}

/* ------------------------------------------------------------------------ */
/* Nhận frame từ luồng byte TCP (slide Lec04: length prefixing)              */
/* ------------------------------------------------------------------------ */

/**
 * @brief Chép byte vừa nhận vào reader cho tới khi reader có đủ @p target byte.
 * @return Số byte đã chép: min(target - reader->used, length), hoặc 0 khi
 *         reader đã có đủ @p target byte từ trước.
 */
static size_t copyUpTo(FrameReader *reader, const uint8_t *data, size_t length, size_t target) {
    if (reader->used >= target) return 0;
    size_t take = target - reader->used;
    if (take > length) take = length;
    memcpy(reader->buffer + reader->used, data, take);
    reader->used += take;
    return take;
}

void frameReaderReset(FrameReader *reader) {
    reader->used = 0;
}

Status frameFeed(FrameReader *reader, const uint8_t *data, size_t length, FrameCallback onFrame,
                 void *context) {
    if (!reader || (!data && length) || !onFrame) return BAD_REQUEST;

    size_t consumed = 0; /* số byte của data đã chép vào reader */
    while (consumed < length) {
        // Bước 1: gom đủ 4 byte độ dài (TCP có thể cắt đôi cả phần này).
        consumed += copyUpTo(reader, data + consumed, length - consumed, LENGTH_PREFIX_SIZE);
        if (reader->used < LENGTH_PREFIX_SIZE) break;
        uint32_t bodyLength = readLengthPrefix(reader->buffer);
        if (bodyLength == 0 || bodyLength > FRAME_MAX_JSON) return BAD_REQUEST;

        // Bước 2: gom đủ bodyLength byte JSON.
        size_t frameLength = LENGTH_PREFIX_SIZE + bodyLength;
        consumed += copyUpTo(reader, data + consumed, length - consumed, frameLength);
        if (reader->used < frameLength) break;

        // Bước 3: đủ một frame: làm trống reader cho frame sau rồi giải mã.
        reader->used = 0;
        Status status = decodeBody(reader->buffer + LENGTH_PREFIX_SIZE, bodyLength, onFrame,
                                   context);
        if (status != OK) return status;
    }
    return OK;
}

/* ------------------------------------------------------------------------ */
/* Mã hóa Envelope thành frame                                               */
/* ------------------------------------------------------------------------ */

/* Envelope phải có v đúng phiên bản, id không âm, type khác rỗng, payload là object. */
static bool encodableEnvelope(const Envelope *envelope) {
    return envelope && envelope->v == PROTOCOL_VERSION && envelope->id >= 0 && envelope->type &&
           *envelope->type && json_object_is_type(envelope->payload, json_type_object);
}

/**
 * @brief Dựng object JSON {"v","id","type","payload"} cho một envelope.
 *
 * Nếu hết bộ nhớ giữa chừng, trường bị thiếu trở thành null; bước giải mã lại
 * trong frameEncode sẽ từ chối frame đó nên không có gì sai được gửi đi.
 *
 * @return Object mới mà caller phải json_object_put, hoặc NULL khi hết bộ nhớ.
 */
static struct json_object *buildEnvelopeJson(const Envelope *envelope) {
    struct json_object *root = json_object_new_object();
    if (!root) return NULL;
    json_object_object_add(root, "v", json_object_new_int(PROTOCOL_VERSION));
    json_object_object_add(root, "id", json_object_new_int(envelope->id));
    json_object_object_add(root, "type", json_object_new_string(envelope->type));
    /* json_object_get tăng reference để root không giải phóng payload của caller. */
    json_object_object_add(root, "payload", json_object_get(envelope->payload));
    return root;
}

Status frameEncode(const Envelope *envelope, uint8_t *out, size_t capacity, size_t *written) {
    if (!written) return BAD_REQUEST;
    *written = 0;
    if (!out || capacity < LENGTH_PREFIX_SIZE || !encodableEnvelope(envelope)) return BAD_REQUEST;

    struct json_object *root = buildEnvelopeJson(envelope);
    if (!root) return BUSY;
    size_t jsonLength = 0;
    const char *json = json_object_to_json_string_length(root, JSON_C_TO_STRING_PLAIN, &jsonLength);
    Status status = BUSY;
    if (json) {
        bool fits = jsonLength > 0 && jsonLength <= FRAME_MAX_JSON &&
                    jsonLength <= capacity - LENGTH_PREFIX_SIZE;
        /* Cho thân vừa mã hóa chạy lại qua bộ giải mã (onFrame = NULL: chỉ kiểm
         * tra) để server không bao giờ gửi frame mà chính nó sẽ từ chối. */
        status = fits ? decodeBody((const uint8_t *)json, jsonLength, NULL, NULL) : BAD_REQUEST;
    }
    if (status == OK) {
        writeLengthPrefix(out, (uint32_t)jsonLength);
        memcpy(out + LENGTH_PREFIX_SIZE, json, jsonLength);
        *written = LENGTH_PREFIX_SIZE + jsonLength;
    }
    json_object_put(root);
    return status;
}

/* ------------------------------------------------------------------------ */
/* Bảng lệnh và mã lỗi                                                       */
/* ------------------------------------------------------------------------ */

/* Mọi lệnh client được phép gửi, kèm nhóm của nó. */
static const struct {
    const char *name;
    CommandGroup group;
} COMMAND_TABLE[] = {
    {"HELLO", COMMAND_HELLO},
    {"PING", COMMAND_PING},
    {"REGISTER", COMMAND_ACCOUNT},
    {"LOGIN", COMMAND_ACCOUNT},
    {"RESUME", COMMAND_ACCOUNT},
    {"LOGOUT", COMMAND_ACCOUNT},
    {"ROOM_CREATE", COMMAND_ROOM},
    {"ROOM_JOIN", COMMAND_ROOM},
    {"ROOM_LEAVE", COMMAND_ROOM},
    {"ROOM_BOT", COMMAND_ROOM},
    {"ROOM_KICK", COMMAND_ROOM},
    {"ROOM_MODE", COMMAND_ROOM},
    {"ROOM_START", COMMAND_ROOM},
    {"INVITE_SEND", COMMAND_ROOM},
    {"INVITE_REPLY", COMMAND_ROOM},
    {"PARTY_LEAVE", COMMAND_ROOM},
    {"QUEUE_JOIN", COMMAND_QUEUE},
    {"QUEUE_LEAVE", COMMAND_QUEUE},
    {"FRIEND_LIST", COMMAND_SOCIAL},
    {"FRIEND_REQUEST", COMMAND_SOCIAL},
    {"FRIEND_REPLY", COMMAND_SOCIAL},
    {"PROFILE_GET", COMMAND_SOCIAL},
    {"PROFILE_UPDATE", COMMAND_SOCIAL},
    {"LEADERBOARD_GET", COMMAND_SOCIAL},
    {"LOBBY_GET", COMMAND_SOCIAL},
    {"PLAY", COMMAND_MATCH},
    {"DRAW", COMMAND_MATCH},
    {"PASS", COMMAND_MATCH},
    {"SAY_UNO", COMMAND_MATCH},
    {"DRAFT_PICK", COMMAND_MATCH},
    {"MATCH_LEAVE", COMMAND_MATCH},
    {"CHAT", COMMAND_MATCH}
};

CommandGroup commandGroupOf(const char *type) {
    if (!type) return COMMAND_UNKNOWN;
    for (size_t i = 0; i < sizeof COMMAND_TABLE / sizeof COMMAND_TABLE[0]; i++) {
        if (strcmp(type, COMMAND_TABLE[i].name) == 0) return COMMAND_TABLE[i].group;
    }
    return COMMAND_UNKNOWN;
}

const char *statusCode(Status status) {
    switch (status) {
    case OK: return "OK";
    case BAD_REQUEST: return "BAD_REQUEST";
    case UNAUTHENTICATED: return "UNAUTHENTICATED";
    case FORBIDDEN: return "FORBIDDEN";
    case BUSY: return "BUSY";
    case NOT_FOUND: return "NOT_FOUND";
    case ROOM_FULL: return "ROOM_FULL";
    case INVALID_ACTION: return "INVALID_ACTION";
    case NOT_YOUR_TURN: return "NOT_YOUR_TURN";
    case STALE_TURN: return "STALE_TURN";
    case STALE_REQUEST: return "STALE_REQUEST";
    case RATE_LIMITED: return "RATE_LIMITED";
    case STORAGE_ERROR: return "STORAGE_ERROR";
    case SERVER_FULL: return "SERVER_FULL";
    default: return "BAD_REQUEST"; /* giá trị ngoài enum không được lọt ra wire */
    }
}
