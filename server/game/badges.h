#ifndef UNO_BADGES_H
#define UNO_BADGES_H

#include "shared/contracts.h"

#include <json-c/json.h>

/**
 * @brief Xét các thành tựu đã đạt theo thống kê của người chơi.
 *
 * Không gồm BADGE_FRIEND, vì thành tựu này mở khi kết bạn chứ không theo thống kê.
 *
 * @param[in] stats Thống kê sau trận.
 * @return Các bit BadgeBit đã đạt.
 */
uint32_t badgesEarned(const ProfileStats *stats);

/**
 * @brief Đổi tập thành tựu thành mảng tên gửi cho client.
 * @param[in] badges Các bit BadgeBit.
 * @return Mảng JSON mới, nơi gọi sở hữu, ví dụ ["first-win"].
 */
json_object *badgesJson(uint32_t badges);

#endif
