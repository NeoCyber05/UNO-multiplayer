#ifndef UNO_RATING_H
#define UNO_RATING_H

#include "shared/contracts.h"

#include <stdbool.h>

enum {
    RATING_K_FACTOR = 32,
    RATING_SILVER_MIN = 1200,
    RATING_GOLD_MIN = 1400,
    RATING_DIAMOND_MIN = 1800
};

typedef enum { RANK_BRONZE, RANK_SILVER, RANK_GOLD, RANK_DIAMOND } Rank;

/**
 * @brief Tính mức thay đổi ELO: K * (điểm thực tế - điểm kỳ vọng).
 * @param[in] own        ELO của người chơi hoặc trung bình đội.
 * @param[in] opposition ELO trung bình của phía đối thủ.
 * @param[in] won        true nếu thắng.
 * @return Số ELO cộng thêm (âm khi thua). Nửa đơn vị làm tròn theo hướng xa 0.
 */
int ratingDelta(double own, double opposition, bool won);

/**
 * @brief Xác định hạng theo các ngưỡng RATING_*_MIN.
 * @param[in] elo Điểm ELO.
 * @return Hạng tương ứng.
 */
Rank ratingRank(int elo);

/**
 * @brief Đổi hạng thành khóa chuỗi của giao thức.
 * @param[in] rank Hạng. Giá trị ngoài phạm vi dùng "bronze".
 * @return Chuỗi tĩnh.
 */
const char *ratingRankKey(Rank rank);

/**
 * @brief Điền eloAfter cho trận xếp hạng đã chốt.
 *
 * Đồng đội nhận cùng mức thay đổi. ELO không xuống dưới 0.
 *
 * @param[in,out] result Kết quả trận, đã có eloBefore.
 * @param[in]     isBot  Ghế nào là bot, hoặc NULL nếu cả bốn ghế là người chơi.
 */
void ratingApply(MatchResult *result, const bool isBot[4]);

#endif
