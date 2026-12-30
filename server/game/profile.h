#ifndef UNO_PROFILE_H
#define UNO_PROFILE_H

#include "shared/contracts.h"

enum { PROFILE_SEAT_COUNT = 4 };

/**
 * @brief Tính phần cập nhật hồ sơ cho bốn ghế sau một trận.
 *
 * Trận bị hủy và người đã bỏ trận trả cập nhật rỗng, vì profileForfeit đã lo phần đó. Trận có từ
 * hai người thật được tính đủ, kể cả khi có bot. Trận chỉ có một người với bot chỉ cộng lượt tham
 * gia và xét huy hiệu theo số trận, để không thể cày thống kê bằng bot.
 *
 * @param[in]  store  Kho dữ liệu để đọc thống kê hiện tại.
 * @param[in]  result Kết quả trận đã chốt.
 * @param[out] out    Một phần tử cho mỗi ghế, lưu cùng giao dịch với kết quả.
 * @return OK, hoặc lỗi của kho dữ liệu.
 */
Status profileCompute(Store *store, const MatchResult *result,
                      ProfileDelta out[PROFILE_SEAT_COUNT]);

/**
 * @brief Tính phần cập nhật hồ sơ của người vừa bỏ trận, luôn là một trận thua.
 * @param[in]  store  Kho dữ liệu để đọc thống kê hiện tại.
 * @param[in]  result Trận đang chạy, ghế này đã được matchBuildForfeit chốt.
 * @param[in]  seat   Ghế rời trận.
 * @param[out] out    Phần cập nhật, lưu bằng storeMatchForfeit.
 * @return OK, hoặc lỗi của kho dữ liệu.
 */
Status profileForfeit(Store *store, const MatchResult *result, Seat seat, ProfileDelta *out);

#endif
