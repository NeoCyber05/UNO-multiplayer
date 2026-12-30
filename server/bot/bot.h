#ifndef UNO_BOT_H
#define UNO_BOT_H

#include "server/game/view.h"

/**
 * @brief Chọn nước đi cho ghế bot.
 *
 * EASY bỏ lá điểm cao nhất, NORMAL chấm điểm theo chiến thuật, HARD chơi thử từng nước tới hết ván.
 * Bot chỉ nhận GameView của ghế mình nên không nhìn được bài của đối thủ.
 *
 * @param[in]     view        Trạng thái ván nhìn từ ghế bot.
 * @param[in]     level       Mức bot EASY, NORMAL hoặc HARD.
 * @param[in,out] randomState Trạng thái SplitMix64, được cập nhật mỗi lần bốc ngẫu nhiên.
 * @param[out]    out         Nước đi đã chọn.
 * @return OK khi chọn được nước đi.
 *         NOT_YOUR_TURN nếu chưa đến lượt bot.
 *         INVALID_ACTION nếu không còn nước đi.
 */
Status botChooseMove(const GameView *view, BotLevel level, uint64_t *randomState, Intent *out);

#endif
