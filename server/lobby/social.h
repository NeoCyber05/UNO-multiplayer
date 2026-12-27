#ifndef UNO_SOCIAL_H
#define UNO_SOCIAL_H

#include "server/app.h"
#include "shared/contracts.h"
#include "shared/protocol.h"
#include <stdbool.h>

/* Server suy ra trạng thái từ phiên và hoạt động hiện tại. */
typedef enum { PRESENCE_OFFLINE, PRESENCE_IDLE, PRESENCE_ONLINE, PRESENCE_IN_MATCH } Presence;

/**
 * @brief Suy ra trạng thái hiện diện của một tài khoản.
 *
 * Thứ tự ưu tiên: offline, trong trận, rồi đang ở phòng, party hoặc hàng chờ, cuối cùng là rảnh.
 *
 * @param[in] app  Máy chủ đang chạy.
 * @param[in] user Tài khoản cần xét.
 * @return Trạng thái hiện diện.
 */
Presence socialPresenceOf(App *app, UserId user);

/**
 * @brief Đổi Presence thành khóa chuỗi của giao thức.
 * @param[in] presence Giá trị cần đổi. Giá trị ngoài enum dùng "offline".
 * @return Chuỗi tĩnh, ví dụ "idle" hoặc "in_match".
 */
const char *socialPresenceKey(Presence presence);

/**
 * @brief Đọc mã kết bạn dạng "UNO#<id>".
 * @param[in]  tag       Chuỗi do người dùng nhập, có thể là NULL.
 * @param[out] outUserId Chỉ được ghi khi mã hợp lệ.
 * @return true nếu mã đúng định dạng và id lớn hơn 0.
 */
bool socialParseTag(const char *tag, UserId *outUserId);

/**
 * @brief Xử lý lệnh bạn bè, hồ sơ, xếp hạng và lobby.
 * @param[in] app      Máy chủ đang chạy.
 * @param[in] conn     Kết nối gửi lệnh.
 * @param[in] me       Tài khoản đã xác thực bởi appOnFrame.
 * @param[in] envelope Lệnh FRIEND_*, PROFILE_* hoặc LEADERBOARD_GET.
 * @return OK. Lỗi của lệnh được gửi cho client qua ERROR.
 */
Status socialHandle(App *app, ConnId conn, UserId me, const Envelope *envelope);

/**
 * @brief Gửi lại FRIEND_STATE cho tài khoản và mọi bạn bè đã chấp nhận.
 *
 * Gọi khi tên, avatar hoặc trạng thái hiện diện thay đổi.
 *
 * @param[in] app  Máy chủ đang chạy.
 * @param[in] user Tài khoản vừa thay đổi.
 */
void socialPresence(App *app, UserId user);

/**
 * @brief Đổi tập huy hiệu thành mảng khóa của giao thức.
 * @param[in] badges Các bit BadgeBit.
 * @return Mảng JSON mới, nơi gọi sở hữu, ví dụ ["first-win"].
 */
json_object *socialBadgesJson(uint32_t badges);

#endif
