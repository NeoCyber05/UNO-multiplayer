#include "protocol.h"
#include <arpa/inet.h>
#include <string.h>

enum {
    /* Tiền tố 4 byte big-endian ghi độ dài phần JSON. */
    LENGTH_PREFIX_SIZE = 4,
    /* Giới hạn độ sâu đối tượng và mảng mà client được gửi. */
    MAX_JSON_DEPTH = 16
};

/**
 * @brief Phân tích phần JSON của frame ở chế độ chặt.
 *
 * Từ chối JSON sai UTF-8, lồng quá MAX_JSON_DEPTH tầng hoặc còn byte thừa sau giá trị.
 *
 * @param[in] body   Phần JSON, không kết thúc bằng NUL.
 * @param[in] length Số byte của body.
 * @return Đối tượng gốc nơi gọi phải json_object_put, hoặc NULL nếu JSON sai.
 */
static struct json_object *parseJson(const uint8_t *body, size_t length) {
    struct json_tokener *tokener = json_tokener_new_ex(MAX_JSON_DEPTH);
    if (!tokener) return NULL;
    json_tokener_set_flags(tokener, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *root = json_tokener_parse_ex(tokener, (const char *)body, (int)length);
    bool parsed = json_tokener_get_error(tokener) == json_tokener_success &&
                  json_tokener_get_parse_end(tokener) == length;
    json_tokener_free(tokener);
    if (parsed) return root;
    json_object_put(root);
    return NULL;
}

/**
 * @brief Kiểm tra và đọc các trường của envelope UNOP/1.
 * @param[in]  root Đối tượng JSON gốc của frame.
 * @param[out] out  Envelope mượn chuỗi type và payload từ root.
 * @return true nếu có đủ v = 1, id trong [0, INT32_MAX], type khác rỗng và payload là đối tượng.
 */
static bool readEnvelope(struct json_object *root, Envelope *out) {
    if (!json_object_is_type(root, json_type_object)) return false;
    struct json_object *version = json_object_object_get(root, "v");
    struct json_object *id = json_object_object_get(root, "id");
    struct json_object *type = json_object_object_get(root, "type");
    struct json_object *payload = json_object_object_get(root, "payload");

    if (!json_object_is_type(version, json_type_int) || json_object_get_int64(version) != 1) {
        return false;
    }
    if (!json_object_is_type(id, json_type_int)) return false;
    int64_t idValue = json_object_get_int64(id);
    if (idValue < 0 || idValue > INT32_MAX) return false;

    if (!json_object_is_type(type, json_type_string)) return false;
    size_t typeLength = (size_t)json_object_get_string_len(type);
    /* "\u0000" trong JSON tạo byte NUL giữa chuỗi. strlen ngắn hơn nghĩa là type bị cắt. */
    if (typeLength == 0 || strlen(json_object_get_string(type)) != typeLength) return false;

    if (!json_object_is_type(payload, json_type_object)) return false;
    *out = (Envelope){1, (int32_t)idValue, json_object_get_string(type), payload};
    return true;
}

/**
 * @brief Giải mã một frame đầy đủ rồi đưa envelope cho callback.
 * @param[in] body    Phần JSON của frame.
 * @param[in] length  Số byte của body.
 * @param[in] onFrame Callback nhận envelope. Envelope chỉ hợp lệ trong lúc callback chạy.
 * @param[in] context Đối số truyền lại cho callback.
 * @return Mã của callback, hoặc BAD_REQUEST nếu frame sai.
 */
static Status decode(const uint8_t *body, size_t length, FrameCallback onFrame, void *context) {
    struct json_object *root = parseJson(body, length);
    Envelope envelope;
    Status status = readEnvelope(root, &envelope) ? onFrame(&envelope, context) : BAD_REQUEST;
    json_object_put(root);
    return status;
}

/**
 * @brief Chép thêm byte cho đến khi buffer của reader đạt targetLength.
 *
 * Nơi gọi bảo đảm reader->used <= targetLength.
 * @param[in,out] reader       Bộ ghép frame.
 * @param[in,out] data         Con trỏ dữ liệu, được dời qua phần đã chép.
 * @param[in,out] length       Số byte còn lại, được trừ đi phần đã chép.
 * @param[in]     targetLength Số byte cần có trong buffer.
 * @return true nếu buffer đã đủ targetLength byte.
 */
static bool fillReader(FrameReader *reader, const uint8_t **data, size_t *length,
                       size_t targetLength) {
    size_t take = targetLength - reader->used;
    if (take > *length) take = *length;
    memcpy(reader->buffer + reader->used, *data, take);
    reader->used += take;
    *data += take;
    *length -= take;
    return reader->used == targetLength;
}

void frameReaderReset(FrameReader *reader) {
    reader->used = 0;
}

Status frameFeed(FrameReader *reader, const uint8_t *data, size_t length, FrameCallback onFrame,
                  void *context) {
    if (!reader || (!data && length) || !onFrame) return BAD_REQUEST;
    while (length) {
        /* TCP có thể chia nhỏ cả tiền tố độ dài, nên giữ từng phần đã đọc. */
        if (reader->used < LENGTH_PREFIX_SIZE &&
            !fillReader(reader, &data, &length, LENGTH_PREFIX_SIZE)) {
            return OK;
        }
        /* Đổi tiền tố từ thứ tự byte mạng sang thứ tự byte của máy. */
        uint32_t bodyLength;
        memcpy(&bodyLength, reader->buffer, LENGTH_PREFIX_SIZE);
        bodyLength = ntohl(bodyLength);
        if (!bodyLength || bodyLength > FRAME_MAX_JSON) return BAD_REQUEST;
        if (!fillReader(reader, &data, &length, LENGTH_PREFIX_SIZE + bodyLength)) return OK;
        reader->used = 0;
        Status status = decode(reader->buffer + LENGTH_PREFIX_SIZE, bodyLength, onFrame, context);
        if (status != OK) return status;
    }
    return OK;
}

Status frameEncode(const Envelope *envelope, uint8_t *out, size_t capacity, size_t *written) {
    if (!written) return BAD_REQUEST;
    *written = 0;
    if (!envelope || !out || capacity < LENGTH_PREFIX_SIZE || envelope->v != 1 ||
        envelope->id < 0 || !envelope->type || !*envelope->type ||
        !json_object_is_type(envelope->payload, json_type_object)) {
        return BAD_REQUEST;
    }

    struct json_object *root = json_object_new_object();
    if (!root) return BUSY;
    json_object_object_add(root, "v", json_object_new_int(1));
    json_object_object_add(root, "id", json_object_new_int(envelope->id));
    json_object_object_add(root, "type", json_object_new_string(envelope->type));
    /* Giữ thêm một tham chiếu để root không giải phóng payload của nơi gọi. */
    json_object_object_add(root, "payload", json_object_get(envelope->payload));

    size_t jsonLength = 0;
    const char *json = json_object_to_json_string_length(root, JSON_C_TO_STRING_PLAIN, &jsonLength);
    Status status = OK;
    if (!json) {
        status = BUSY;
    } else if (jsonLength == 0 || jsonLength > FRAME_MAX_JSON ||
               jsonLength > capacity - LENGTH_PREFIX_SIZE) {
        status = BAD_REQUEST;
    } else {
        /* Ghi tiền tố 4 byte theo thứ tự byte mạng. */
        uint32_t prefix = htonl((uint32_t)jsonLength);
        memcpy(out, &prefix, LENGTH_PREFIX_SIZE);
        memcpy(out + LENGTH_PREFIX_SIZE, json, jsonLength);
        *written = LENGTH_PREFIX_SIZE + jsonLength;
    }
    json_object_put(root);
    return status;
}

/* Dùng Status làm chỉ số. static assert kiểm tra số phần tử khớp contracts.h. */
static const char *const STATUS_NAMES[] = {
    "OK", "BAD_REQUEST", "UNAUTHENTICATED", "FORBIDDEN", "BUSY", "NOT_FOUND",
    "ROOM_FULL", "INVALID_ACTION", "NOT_YOUR_TURN", "STALE_TURN",
    "STALE_REQUEST", "RATE_LIMITED", "STORAGE_ERROR", "SERVER_FULL"
};
_Static_assert(sizeof STATUS_NAMES / sizeof STATUS_NAMES[0] == SERVER_FULL + 1,
               "STATUS_NAMES must list every Status in enum order");

const char *statusCode(Status status) {
    size_t statusCount = sizeof STATUS_NAMES / sizeof STATUS_NAMES[0];
    if ((size_t)status >= statusCount) return "BAD_REQUEST";
    return STATUS_NAMES[status];
}
