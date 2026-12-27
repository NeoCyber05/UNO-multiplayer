#ifndef UNO_LOG_H
#define UNO_LOG_H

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
