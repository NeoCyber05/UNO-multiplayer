#ifndef UNO_MATCH_INTERNAL_H
#define UNO_MATCH_INTERNAL_H

#include "game.h"
#include "shared/protocol.h"

/**
 * @brief Đọc lệnh trận đấu từ envelope của client.
 *
 * Ghế người chơi lấy từ phiên đăng nhập, nên payload có trường "actor" hoặc "seat"
 * bị coi là giả mạo và bị từ chối.
 *
 * @param[in]  request Envelope PLAY, DRAW, PASS, SAY_UNO, DRAFT_PICK, MATCH_LEAVE hoặc CHAT.
 * @param[out] intent  Lệnh đã kiểm tra kiểu và phạm vi.
 * @return true nếu payload hợp lệ.
 */
bool matchReadCommand(const Envelope *request, Intent *intent);

/**
 * @brief Tạo kết quả trận từ trạng thái ván cuối.
 * @param[in]     game       Ván đã kết thúc hoặc bị hủy.
 * @param[in]     status     MATCH_FINALIZED hoặc MATCH_ABORTED.
 * @param[in]     durationMs Thời lượng tính từ lượt đánh đầu tiên.
 * @param[in,out] result     Giữ sẵn mã trận và người chơi, được bổ sung điểm, đội thắng và ELO.
 *                           Ghế đã bỏ trận giữ nguyên số liệu lúc rời.
 */
void matchBuildResult(const Game *game, MatchStatus status, uint64_t durationMs,
                      MatchResult *result);

/**
 * @brief Chốt phần thua của người bỏ trận theo ván lúc rời đi.
 * @param[in]     game   Ván đang chạy, trước khi giao ghế cho bot.
 * @param[in]     seat   Ghế rời trận.
 * @param[in,out] result Kết quả của trận, chỉ hoàn tất phần của ghế này.
 */
void matchBuildForfeit(const Game *game, Seat seat, MatchResult *result);

/**
 * @brief Tạo payload MATCH_RESULT gửi cho người chơi.
 * @param[in] game   Ván đã kết thúc.
 * @param[in] result Kết quả đã chốt.
 * @return Đối tượng JSON mới, nơi gọi sở hữu.
 */
json_object *matchResultJson(const Game *game, const MatchResult *result);

#endif
