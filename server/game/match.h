#ifndef UNO_MATCH_H
#define UNO_MATCH_H

#include "server/lobby/rooms.h"

/* Callback mượn đối số trong lúc được gọi và tránh sửa trạng thái bộ điều phối. */
typedef void (*MatchPush)(void *context, UserId userId, const char *type, json_object *payload);
typedef void (*MatchEnded)(void *context, const char *roomId, const MatchResult *result);

/**
 * @brief Tạo bộ điều phối trận cho vòng lặp poll.
 * @param[in] store   Kho dữ liệu, phải tồn tại lâu hơn bộ điều phối.
 * @param[in] push    Callback gửi GAME_STATE, GAME_CHAT, MATCH_RESULT cho người chơi.
 * @param[in] ended   Callback khi trận kết thúc hoặc bị hủy, có thể là NULL.
 * @param[in] context Đối số truyền lại cho hai callback.
 * @return Bộ điều phối mới, giải phóng bằng matchesDestroy. NULL nếu thiếu đối số hay bộ nhớ.
 */
Matches *matchesCreate(Store *store, MatchPush push, MatchEnded ended, void *context);

/**
 * @brief Giải phóng bộ điều phối sau khi vòng lặp ngừng dùng.
 * @param[in] matches Bộ điều phối, có thể là NULL.
 */
void matchesDestroy(Matches *matches);

/**
 * @brief Dùng seed cố định cho bài và bot để kiểm thử tái lập được.
 * @param[in,out] matches Bộ điều phối.
 * @param[in]     state   Seed. Giá trị 0 quay lại dùng getrandom().
 */
void matchesSetSeed(Matches *matches, uint64_t state);

/**
 * @brief Tạo trận mới, lưu vào kho rồi gửi trạng thái ban đầu.
 * @param[in,out] matches    Bộ điều phối.
 * @param[in]     room       Bốn ghế, mode và cờ xếp hạng. Chỉ trận không xếp hạng mới có bot.
 * @param[in]     nowMs      Thời điểm theo đồng hồ đơn điệu.
 * @param[out]    outMatchId Mã trận mới.
 * @return OK, BAD_REQUEST nếu ghế không hợp lệ, BUSY nếu người chơi đang ở trận khác,
 *         SERVER_FULL nếu hết chỗ, hoặc lỗi kho dữ liệu.
 */
Status matchesStart(Matches *matches, const RoomStart *room, uint64_t nowMs, MatchId *outMatchId);

/**
 * @brief Kiểm tra tài khoản còn giữ ghế trong một trận đang chạy.
 *
 * Tính cả trận đang chờ lưu kết quả. Người đã bỏ trận không còn ghế.
 *
 * @return true nếu tài khoản còn ghế.
 */
bool matchesContains(const Matches *matches, UserId userId);

/**
 * @brief Cập nhật trạng thái kết nối của ghế khi mất mạng hoặc LOGIN/RESUME.
 *
 * Khi kết nối lại, người chơi nhận ngay GAME_STATE hiện tại.
 *
 * @param[in,out] matches   Bộ điều phối.
 * @param[in]     userId    Tài khoản.
 * @param[in]     connected true khi có socket mới, false khi mất socket.
 * @param[in]     nowMs     Thời điểm theo đồng hồ đơn điệu.
 * @return OK, NOT_FOUND nếu không ở trận nào hoặc đã gửi MATCH_LEAVE.
 */
Status matchesSetConnected(Matches *matches, UserId userId, bool connected, uint64_t nowMs);

/**
 * @brief Xử lý lệnh trận đấu của người chơi đã xác thực.
 *
 * Lượt đã hết hạn được xử lý trước, nên lệnh cũ nhận STALE_TURN. MATCH_LEAVE xử thua người gửi
 * ngay rồi để bot đánh nốt. Mọi đối thủ đã rời thì bên ở lại thắng luôn.
 *
 * @param[in,out] matches Bộ điều phối.
 * @param[in]     userId  Tài khoản lấy từ phiên, không lấy từ payload.
 * @param[in]     request Envelope PLAY, DRAW, PASS, SAY_UNO, DRAFT_PICK, MATCH_LEAVE hoặc CHAT.
 * @param[in]     nowMs   Thời điểm theo đồng hồ đơn điệu.
 * @return OK, hoặc mã lỗi luật chơi như NOT_YOUR_TURN, STALE_TURN, INVALID_ACTION.
 */
Status matchesHandle(Matches *matches, UserId userId, const Envelope *request, uint64_t nowMs);

/**
 * @brief Xử lý lượt hết giờ, nước đi bot và lần thử lưu đến hạn của mọi trận.
 * @param[in,out] matches Bộ điều phối, có thể là NULL.
 * @param[in]     nowMs   Thời điểm theo đồng hồ đơn điệu.
 */
void matchesCheckTimers(Matches *matches, uint64_t nowMs);

#endif
