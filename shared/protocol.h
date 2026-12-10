#ifndef UNO_PROTOCOL_H
#define UNO_PROTOCOL_H

#include "shared/contracts.h"
#include <json-c/json.h>

/* Mỗi frame có độ dài JSON dạng big-endian 4 byte, theo sau là số byte JSON đó. */
enum { FRAME_MAX_JSON = 65536, FRAME_CAPACITY = 4 + FRAME_MAX_JSON };

/* Giữ phần frame còn thiếu giữa hai lần đọc TCP. */
typedef struct {
    uint8_t buffer[FRAME_CAPACITY];
    size_t used;
} FrameReader;

/* Thông điệp UNOP/1 có dạng {"v":1,"id":n,"type":"...","payload":{...}}. */
typedef struct {
    int v;
    int32_t id;
    const char *type;
    struct json_object *payload;
} Envelope;

/* Callback mượn envelope trong lúc chạy. Trả khác OK thì frameFeed dừng. */
typedef Status (*FrameCallback)(const Envelope *, void *);

/**
 * @brief Bỏ frame đang nhận dở, ví dụ khi tái sử dụng kết nối.
 */
void frameReaderReset(FrameReader *reader);

/**
 * @brief Ghép byte theo thứ tự TCP và gọi callback cho mỗi frame đầy đủ.
 *
 * Envelope, chuỗi type và payload chỉ có hiệu lực trong lúc callback chạy. Trả BAD_REQUEST khi
 * frame sai, hoặc mã lỗi callback. Nơi gọi nên đóng kết nối khi lỗi.
 */
Status frameFeed(FrameReader *reader, const uint8_t *data, size_t length, FrameCallback onFrame,
                  void *context);

/**
 * @brief Mã hóa vào đệm do nơi gọi giữ, gồm tiền tố độ dài và JSON.
 *
 * Không lấy quyền sở hữu payload. written bằng 0 nếu lỗi. BAD_REQUEST nếu frame sai/không vừa đệm,
 * BUSY nếu thiếu bộ nhớ.
 */
Status frameEncode(const Envelope *envelope, uint8_t *out, size_t capacity, size_t *written);

/**
 * @brief Trả tên Status để đưa vào ERROR.
 *
 * Giá trị ngoài enum trả "BAD_REQUEST".
 */
const char *statusCode(Status status);

#endif
