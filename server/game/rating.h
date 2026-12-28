#ifndef UNO_RATING_H
#define UNO_RATING_H

#include "shared/contracts.h"

#include <stdbool.h>

enum {
    RATING_BASE_POINTS = 10,
    RATING_MIN_POINTS = 5,
    RATING_MAX_POINTS = 15,
    RATING_GAP_PER_POINT = 50,
    RATING_TEAM_OPPONENTS = 2,
    RATING_SILVER_MIN = 1200,
    RATING_GOLD_MIN = 1400,
    RATING_DIAMOND_MIN = 1800
};

typedef enum { RANK_BRONZE, RANK_SILVER, RANK_GOLD, RANK_DIAMOND } Rank;

/**
 * @brief Tính số điểm một người thua phải trả cho một người thắng.
 *
 * Bằng điểm thì trả RATING_BASE_POINTS. Cứ chênh RATING_GAP_PER_POINT thì thêm 1 điểm nếu
 * người thua mạnh hơn, bớt 1 điểm nếu người thắng mạnh hơn.
 *
 * @param[in] winnerElo ELO trước trận của người thắng, hoặc trung bình đội thắng.
 * @param[in] loserElo  ELO trước trận của người thua, hoặc trung bình đội thua.
 * @return Số điểm trong khoảng RATING_MIN_POINTS đến RATING_MAX_POINTS.
 */
int ratingPoints(int winnerElo, int loserElo);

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
 * Mỗi người thua trả điểm cho từng người thắng theo ratingPoints, nên tổng điểm được giữ nguyên.
 * Trận đội dùng trung bình của đội, đồng đội nhận cùng mức thay đổi. Ghế đã rời trận được giữ
 * nguyên eloAfter mà ratingForfeit đã tính. ELO không xuống dưới 0.
 *
 * @param[in,out] result Kết quả trận, đã có eloBefore.
 * @param[in]     isBot  Ghế nào là bot, hoặc NULL nếu cả bốn ghế là người chơi.
 */
void ratingApply(MatchResult *result, const bool isBot[4]);

/**
 * @brief Tính ELO của người bỏ trận, coi như thua ngay lúc rời.
 *
 * Lúc này chưa biết ai thắng nên đối thủ được tính theo ELO trung bình: ba người còn lại, hoặc
 * đội bên kia ở trận đội. Trận không xếp hạng giữ nguyên ELO.
 *
 * @param[in] result Trận đang chạy, đã có eloBefore và team của bốn ghế.
 * @param[in] seat   Ghế rời trận.
 * @return ELO mới, không dưới 0.
 */
int ratingForfeit(const MatchResult *result, int seat);

#endif
