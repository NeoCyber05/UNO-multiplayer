#ifndef UNO_PROTOCOL_H
#define UNO_PROTOCOL_H

#include "shared/contracts.h"
#include <json-c/json.h>

/*
 * TCP là luồng byte, không giữ ranh giới thông điệp: một lần recv() có thể nhận
 * nửa frame hoặc hai frame dính nhau. Vì vậy mỗi thông điệp được đóng khung
 * bằng tiền tố độ dài (slide Lec04: length prefixing):
 *
 *   +------------------+----------------------------+
 *   | N: 4 byte        | N byte JSON UTF-8          |
 *   | big-endian       | {"v":1,"id":..,"type":..,  |
 *   | (htonl / ntohl)  |  "payload":{..}}           |
 *   +------------------+----------------------------+
 *   1 <= N <= FRAME_MAX_JSON
 *
 * Bên nhận đọc đủ 4 byte để biết N, rồi đọc đủ N byte mới giải mã (frameFeed).
 */
enum { FRAME_MAX_JSON = 65536, FRAME_CAPACITY = 4 + FRAME_MAX_JSON };

enum {
    /* Giá trị trường "v" của mọi envelope UNOP/1. */
    PROTOCOL_VERSION = 1,
    /* Push từ server luôn mang id 0 để client không ghép nhầm với request nào. */
    PUSH_ENVELOPE_ID = 0
};

/* Giữ tối đa một frame còn dở giữa các lần đọc từ socket dạng luồng. */
typedef struct {
    uint8_t buffer[FRAME_CAPACITY];
    size_t used;
} FrameReader;

/* Một thông điệp UNOP/1: {"v":1,"id":n,"type":"...","payload":{...}}. */
typedef struct {
    int v;
    int32_t id;
    const char *type;
    struct json_object *payload;
} Envelope;

/* Nhận một envelope đã giải mã; trả khác OK thì frameFeed dừng lại. */
typedef Status (*FrameCallback)(const Envelope *envelope, void *context);

/**
 * @brief Bỏ frame còn dở, ví dụ khi một kết nối được dùng lại.
 * @param[out] reader Bộ đọc cần xóa trạng thái.
 */
void frameReaderReset(FrameReader *reader);

/**
 * @brief Nối các byte vừa nhận và giải mã mọi frame đã đủ.
 *
 * Byte có thể đến bị cắt nhỏ hoặc dính nhau tùy ý; frame chưa đủ được giữ lại
 * trong @p reader cho lần gọi sau.
 *
 * @param[in,out] reader Bộ đệm ghép frame của riêng từng kết nối.
 * @param[in] data Các byte vừa nhận (được phép NULL khi @p length là 0).
 * @param[in] length Số byte trong @p data.
 * @param[in] onFrame Được gọi đúng thứ tự cho mỗi frame đủ. Envelope và payload
 *            thuộc bộ giải mã và chỉ hợp lệ trong lúc callback chạy.
 * @param[in] context Chuyển nguyên cho @p onFrame.
 * @return OK khi đã dùng hết byte; BAD_REQUEST khi tiền tố độ dài bằng 0 hoặc quá
 *         lớn, hoặc envelope sai; nếu không là kết quả khác OK đầu tiên của
 *         callback. Sau khi lỗi, caller nên đóng kết nối.
 */
Status frameFeed(FrameReader *reader, const uint8_t *data, size_t length, FrameCallback onFrame,
                 void *context);

/**
 * @brief Tuần tự hóa một envelope thành một frame có tiền tố độ dài.
 * @param[in] envelope Thông điệp cần mã hóa; payload không bị chiếm quyền sở hữu.
 * @param[out] out Buffer do caller sở hữu.
 * @param[in] capacity Kích thước @p out; FRAME_CAPACITY luôn đủ cho frame hợp lệ.
 * @param[out] written Kích thước frame khi thành công, 0 nếu thất bại.
 * @return OK; BAD_REQUEST khi envelope sai hoặc frame không vừa buffer; BUSY khi
 *         json-c không cấp phát được bộ nhớ.
 */
Status frameEncode(const Envelope *envelope, uint8_t *out, size_t capacity, size_t *written);

/*
 * Nhóm lệnh mà client được phép gửi (slide Lec04: mỗi loại thông điệp một mã,
 * bên nhận dùng switch để chọn hàm xử lý). Trên wire lệnh vẫn là chuỗi "type";
 * commandGroupOf đổi chuỗi đó sang nhóm để server và desktop dùng chung một bảng.
 */
typedef enum {
    COMMAND_UNKNOWN = 0,
    COMMAND_HELLO,
    COMMAND_PING,
    COMMAND_ACCOUNT, /* REGISTER, LOGIN, RESUME, LOGOUT */
    COMMAND_ROOM,    /* ROOM_*, INVITE_*, PARTY_LEAVE */
    COMMAND_QUEUE,   /* QUEUE_JOIN, QUEUE_LEAVE */
    COMMAND_SOCIAL,  /* FRIEND_*, PROFILE_*, LEADERBOARD_GET, LOBBY_GET */
    COMMAND_MATCH    /* PLAY, DRAW, PASS, SAY_UNO, DRAFT_PICK, MATCH_LEAVE, CHAT */
} CommandGroup;

/**
 * @brief Tra nhóm của một lệnh client gửi lên.
 * @param[in] type Trường "type" của envelope; so khớp chính xác, phân biệt hoa thường.
 * @return Nhóm của lệnh; COMMAND_UNKNOWN khi @p type là NULL, rỗng, hoặc không
 *         phải lệnh client được gửi (kể cả push do server tự sinh như TIMEOUT).
 */
CommandGroup commandGroupOf(const char *type);

/**
 * @brief Đổi Status thành chuỗi mã lỗi dùng trong payload của ERROR.
 * @param[in] status Giá trị Status bất kỳ, kể cả giá trị nằm ngoài enum.
 * @return Chuỗi tĩnh trùng tên enum (OK -> "OK", STALE_REQUEST ->
 *         "STALE_REQUEST", ...). Giá trị ngoài enum trả "BAD_REQUEST" để một
 *         status hỏng không bao giờ lọt ra ngoài wire.
 */
const char *statusCode(Status status);

#endif
