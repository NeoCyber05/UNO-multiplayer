#ifndef UNO_BOT_INTERNAL_H
#define UNO_BOT_INTERNAL_H

#include "bot.h"

/*
 * Mỗi độ khó một hàm, mỗi hàm một file. Cả ba nhận cùng tham số:
 *   view         những gì bot nhìn thấy
 *   randomState  trạng thái ngẫu nhiên của bot
 *   intent       nước đi được chọn
 * Trả false nếu không có nước nào đi được.
 */
bool botEasyMove(const GameView *view, uint64_t *randomState, Intent *intent);
bool botNormalMove(const GameView *view, uint64_t *randomState, Intent *intent);
bool botHardMove(const GameView *view, uint64_t *randomState, Intent *intent);

/**
 * @brief Đánh lá hợp lệ có điểm cao nhất, không có lá nào thì rút bài hoặc bỏ lượt.
 *
 * Mức dễ và mức trung bình chỉ khác nhau ở cách chấm điểm, phần còn lại dùng chung hàm này.
 *
 * @param[in] scores Điểm của từng lá, cùng thứ tự với các lá trên tay bot.
 */
bool botPlayBestCard(const GameView *view, const int scores[], uint64_t *randomState,
                     Intent *intent);

#endif
