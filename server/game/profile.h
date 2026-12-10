#ifndef UNO_PROFILE_H
#define UNO_PROFILE_H

#include "shared/contracts.h"

enum { PROFILE_SEAT_COUNT = 4 };

/**
 * @brief Tính phần cập nhật hồ sơ cho bốn ghế sau một trận.
 *
 * Trận bị hủy trả cập nhật rỗng. Nếu trận có ghế bot, chỉ cộng lượt tham gia
 * và xét huy hiệu theo số trận để không thể cày thống kê bằng bot.
 *
 * @param[in]  store  Kho dữ liệu để đọc thống kê hiện tại.
 * @param[in]  result Kết quả trận đã chốt.
 * @param[out] out    Một phần tử cho mỗi ghế, lưu cùng giao dịch với kết quả.
 * @return OK, hoặc lỗi của kho dữ liệu.
 */
Status profileCompute(Store *store, const MatchResult *result,
                      ProfileDelta out[PROFILE_SEAT_COUNT]);

#endif
