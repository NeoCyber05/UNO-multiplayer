#ifndef UNO_ACCOUNTS_INTERNAL_H
#define UNO_ACCOUNTS_INTERNAL_H

#include "accounts.h"

/**
 * @brief Tra tài khoản sở hữu token phiên.
 *
 * Token hết hạn bị xóa khỏi bảng ngay khi tra, nên không thể dùng cho RESUME sau đó.
 *
 * @param[in]  app       Máy chủ đang chạy.
 * @param[in]  token     Token 64 ký tự hex do client gửi.
 * @param[out] outUserId Chỉ được ghi khi hàm trả true.
 * @return true nếu token tồn tại và còn hạn.
 */
bool sessionsTokenUser(App *app, const char *token, UserId *outUserId);

#endif
