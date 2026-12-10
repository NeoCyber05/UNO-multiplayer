#ifndef UNO_JSON_UTIL_H
#define UNO_JSON_UTIL_H

#include "shared/contracts.h"
#include <json-c/json.h>

/**
 * @brief Mã hóa UserId thành chuỗi JSON thập phân.
 *
 * Số JavaScript chỉ chính xác tới 2^53, nên gửi chuỗi để client giữ đủ 64 bit.
 *
 * @param[in] user Mã tài khoản.
 * @return Đối tượng JSON mới, nơi gọi sở hữu.
 */
json_object *jsonUserId(UserId user);

/**
 * @brief Đọc một trường chuỗi trong payload.
 * @param[in] payload Đối tượng JSON, có thể là NULL.
 * @param[in] key     Tên trường.
 * @return Chuỗi mượn từ payload, hoặc NULL nếu trường vắng hay không phải chuỗi.
 */
const char *jsonStringField(json_object *payload, const char *key);

#endif
