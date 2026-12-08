#ifndef UNO_JSON_CHECK_H
#define UNO_JSON_CHECK_H

/*
 * Kiểm tra thêm cho thân JSON trước khi giao cho json-c.
 *
 * Vì sao cần file này: đã đo trên json-c 0.15 (Ubuntu 22.04), kể cả khi bật
 * JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8, json-c vẫn NHẬN "\u0000"
 * trong chuỗi, ký tự xuống dòng thô trong chuỗi, NaN, Infinity, 1., -01,
 * UTF-8 overlong, surrogate và mã vượt U+10FFFF. Giao thức UNOP/1 phải từ chối
 * các mẫu đó, nên frame được quét qua đây trước.
 *
 * Người đọc phần mạng (protocol.c) có thể coi hai hàm dưới là hộp đen: không có
 * kiến thức socket nào bên trong.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum { JSON_MAX_DEPTH = 16 }; /* độ sâu lồng tối đa, tính cả object ngoài cùng */

/**
 * @brief Đo một ký tự UTF-8 bắt đầu tại @p text.
 * @param[in] text Byte đầu của ký tự.
 * @param[in] available Số byte còn đọc được tính từ @p text.
 * @return 1..4 là số byte của ký tự; 0 khi byte đầu là byte nối hoặc byte dẫn
 *         không hợp lệ, khi chuỗi overlong, surrogate, vượt U+10FFFF, byte nối
 *         sai, hoặc @p available không đủ. Mọi byte ASCII (kể cả ký tự điều
 *         khiển) trả 1: bên gọi tự quyết có nhận ký tự điều khiển hay không.
 */
size_t utf8CharLength(const uint8_t *text, size_t available);

/**
 * @brief Chặn các mẫu byte mà chế độ strict của json-c vẫn để lọt.
 * @param[in] body Thân frame, không gồm tiền tố độ dài.
 * @param[in] length Kích thước thân frame tính bằng byte.
 * @return true khi thân không có: ký tự < 0x20 hoặc escape "\u0000" trong
 *         chuỗi, số sai ngữ pháp JSON, NaN/Infinity, byte NUL, lồng sâu hơn
 *         JSON_MAX_DEPTH, hay UTF-8 sai theo utf8CharLength.
 */
bool jsonBodyIsStrict(const uint8_t *body, size_t length);

#endif
