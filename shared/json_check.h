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
 * @brief Kiểm tra @p text có phải UTF-8 hợp lệ không, nhờ iconv của thư viện C.
 * @param[in] text Dãy byte cần kiểm tra (không cần kết thúc bằng NUL).
 * @param[in] length Số byte của @p text; 0 là chuỗi rỗng, hợp lệ.
 * @param[out] outCharCount Nhận số ký tự (code point) khi hợp lệ, 0 khi không;
 *             được phép NULL nếu không cần đếm.
 * @return true khi hợp lệ; false khi có byte lạ, ký tự bị cắt, mã hóa thừa byte
 *         (overlong), surrogate hoặc mã vượt U+10FFFF. Ký tự điều khiển ASCII
 *         vẫn là UTF-8 hợp lệ: bên gọi tự quyết có nhận chúng hay không.
 */
bool utf8Validate(const uint8_t *text, size_t length, size_t *outCharCount);

/**
 * @brief Chặn các mẫu byte mà chế độ strict của json-c vẫn để lọt.
 * @param[in] body Thân frame, không gồm tiền tố độ dài.
 * @param[in] length Kích thước thân frame tính bằng byte.
 * @return true khi thân không có: ký tự < 0x20 hoặc escape "\u0000" trong
 *         chuỗi, số sai ngữ pháp JSON, NaN/Infinity, byte NUL, lồng sâu hơn
 *         JSON_MAX_DEPTH, hay UTF-8 sai theo utf8Validate.
 */
bool jsonBodyIsStrict(const uint8_t *body, size_t length);

#endif
