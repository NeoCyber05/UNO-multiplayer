#ifndef UNO_SOCIAL_INTERNAL_H
#define UNO_SOCIAL_INTERNAL_H

#include "social.h"

/**
 * @brief Tạo payload FRIEND_STATE gồm bạn bè và lời mời kết bạn.
 * @param[in]  app     Máy chủ đang chạy.
 * @param[in]  user    Tài khoản cần lấy danh sách.
 * @param[out] outJson Khi trả OK, nơi gọi sở hữu đối tượng JSON.
 * @return OK, hoặc lỗi của kho dữ liệu.
 */
Status socialFriendStateJson(App *app, UserId user, json_object **outJson);

/**
 * @brief Tạo mảng bảng xếp hạng theo ELO.
 * @param[in]  app     Máy chủ đang chạy.
 * @param[out] outJson Khi trả OK, nơi gọi sở hữu mảng JSON.
 * @return OK, hoặc lỗi của kho dữ liệu.
 */
Status socialLeaderboardJson(App *app, json_object **outJson);

/**
 * @brief Tạo hồ sơ công khai của một tài khoản.
 * @param[in]  app     Máy chủ đang chạy.
 * @param[in]  user    Tài khoản cần xem.
 * @param[out] outJson Khi trả OK, nơi gọi sở hữu đối tượng JSON.
 * @return OK, NOT_FOUND nếu tài khoản không tồn tại, hoặc lỗi kho dữ liệu.
 */
Status socialProfileJson(App *app, UserId user, json_object **outJson);

/**
 * @brief Gửi lại FRIEND_STATE cho một tài khoản đang trực tuyến.
 *
 * Tài khoản đã ngắt kết nối bị bỏ qua vì sẽ nhận danh sách khi đăng nhập lại.
 *
 * @param[in] app  Máy chủ đang chạy.
 * @param[in] user Tài khoản nhận thông báo.
 */
void socialPushFriendState(App *app, UserId user);

#endif
