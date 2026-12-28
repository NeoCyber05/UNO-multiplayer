#ifndef UNO_UTIL_H
#define UNO_UTIL_H

#include "shared/contracts.h"
#include <json-c/json.h>
#include <stddef.h>

/* Các hàm nhỏ dùng chung cho mọi module của server: thời gian, số ngẫu nhiên, JSON và nhật ký. */

/**
 * @brief Lấy thời gian đơn điệu theo mili giây.
 *
 * Dùng CLOCK_MONOTONIC nên việc chỉnh giờ hệ thống không làm sai timeout.
 *
 * @return Số mili giây tính từ một mốc cố định của hệ điều hành.
 */
uint64_t appNowMs(void);

/**
 * @brief Lấy byte ngẫu nhiên từ hệ điều hành bằng getrandom().
 *
 * Token đăng nhập phải khó đoán, nên dừng máy chủ nếu nguồn ngẫu nhiên lỗi.
 *
 * @param[out] buffer Bộ đệm nhận dữ liệu.
 * @param[in]  length Số byte cần lấy, tối đa 256.
 */
void appRandomBytes(void *buffer, size_t length);

/**
 * @brief Tạo chuỗi hex ngẫu nhiên.
 * @param[out] out       Bộ đệm cần ít nhất 2 * byteCount + 1 byte.
 * @param[in]  byteCount Số byte ngẫu nhiên, tối đa 64.
 */
void appRandomHex(char *out, size_t byteCount);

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

/** @brief Bật nhật ký hoạt động. Mặc định tắt. */
void logEnable(void);

/**
 * @brief In một dòng "giờ [nhãn] nội dung" ra stdout nếu nhật ký đang bật.
 *
 * Không truyền mật khẩu, token hay bài trên tay vào hàm này.
 *
 * @param[in] tag    Nhóm sự kiện, ví dụ "RECV".
 * @param[in] format Chuỗi định dạng như printf.
 */
__attribute__((format(printf, 2, 3))) void logLine(const char *tag, const char *format, ...);

#endif
