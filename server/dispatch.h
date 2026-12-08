#ifndef UNO_DISPATCH_H
#define UNO_DISPATCH_H

/*
 * Tầng giao thức ứng dụng của server: nhận một Envelope đã giải mã và chuyển
 * tới mô-đun xử lý theo nhóm lệnh (commandGroupOf). app.c chỉ lo socket và vòng
 * poll; mọi quyết định "lệnh này làm gì" nằm ở đây.
 */

#include "server/app.h"
#include "shared/protocol.h"
#include <json-c/json.h>

/**
 * @brief Chuyển một request tới mô-đun xử lý theo nhóm lệnh.
 *
 * onFrame (app.c) gọi hàm này sau khi đã kiểm tra hạn mức, id tăng dần và cập
 * nhật lastFrameMs.
 * @param[in,out] app Trạng thái server do vòng poll sở hữu.
 * @param[in] conn Kết nối đã gửi request.
 * @param[in] envelope Request; chỉ mượn trong lúc gọi.
 * @param[in] nowMs Thời điểm đơn điệu (appNowMs) khi nhận frame.
 * @return OK để connRead đọc tiếp, kể cả khi đã gửi ERROR cho client; giá trị
 *         khác làm kết nối bị đánh dấu đóng.
 */
Status dispatchRequest(App *app, ConnId conn, const Envelope *envelope, uint64_t nowMs);

/**
 * @brief Callback OnMatchStart: mở trận cho phòng/hàng chờ và báo in_match.
 * @return OK; BUSY khi chưa có bộ điều phối; hoặc lỗi của matchesStart.
 */
Status dispatchMatchStart(App *app, const RoomStart *roomStart, MatchId *outMatchId);

/** @brief Callback MatchPush: gửi push của trận tới tài khoản nếu còn kết nối. */
void dispatchMatchPush(void *context, UserId userId, const char *type, json_object *payload);

/** @brief Callback MatchEnded: trả phòng và cập nhật presence sau khi trận kết thúc. */
void dispatchMatchEnded(void *context, const char *roomId);

#endif
