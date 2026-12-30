#ifndef UNO_LOG_H
#define UNO_LOG_H

#include "server/game/game.h"

/*
 * Nhật ký của server, gồm hai loại, mặc định đều tắt:
 *
 *   Log server     (--log)              in ra terminal: kết nối, đăng nhập, bản tin, ELO
 *   Log trận đấu   (--match-log <dir>)  mỗi trận một file chữ, ghi từng nước đi
 */

/** @brief Bật log server. */
void logEnable(void);

/**
 * @brief In một dòng "giờ [nhãn] nội dung" ra terminal.
 *
 * Không truyền mật khẩu, token hay bài trên tay vào hàm này.
 *
 * @param[in] tag    Nhóm sự kiện, ví dụ "RECV".
 * @param[in] format Chuỗi định dạng như printf.
 */
__attribute__((format(printf, 2, 3))) void logLine(const char *tag, const char *format, ...);

/**
 * @brief Bật log trận, ghi vào file "<dir>/<mã trận>.txt".
 *
 * File có bài trên tay của mọi người, nên chỉ để trên máy chạy server.
 *
 * @param[in] dir Thư mục chứa log, được tạo nếu chưa có. Chuỗi phải tồn tại tới khi server dừng.
 * @return false nếu không tạo hoặc không ghi được vào thư mục.
 */
bool logOpenMatchDir(const char *dir);

/** @brief Ghi phần đầu file: chế độ, người chơi, bài được chia và lá mở đầu. */
void logMatchStart(const char *matchId, bool ranked, const Game *game);

/** @brief Ghi các sự kiện của một nước đi, gọi sau khi đã lưu vào cơ sở dữ liệu. */
void logMatchEvents(const char *matchId, const Game *game, const MatchEvent events[], size_t count);

/** @brief Ghi phần cuối file: thắng thua, số lá còn lại và ELO, hoặc trận bị huỷ. */
void logMatchEnd(const Game *game, const MatchResult *result);

#endif
