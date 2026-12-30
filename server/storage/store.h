#ifndef UNO_STORE_H
#define UNO_STORE_H

#include "shared/contracts.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sqlite3.h>

/* Kích thước cột chuỗi của bảng accounts, đã tính byte NUL. */
enum {
    EMAIL_SIZE = 255,          /* Email dài tối đa 254 byte. */
    PASSWORD_HASH_SIZE = 128   /* Chuỗi crypt() SHA-512 dài khoảng 106 byte. */
};

typedef struct {
    char email[EMAIL_SIZE];
    char hash[PASSWORD_HASH_SIZE];
    char name[NAME_SIZE];
    char avatar[AVATAR_SIZE];
} AccountCreate;

typedef struct {
    UserId id;
    char email[EMAIL_SIZE];
    char hash[PASSWORD_HASH_SIZE];
    char name[NAME_SIZE];
    char avatar[AVATAR_SIZE];
    int elo;
} Account;

/**
 * @brief Mở hoặc tạo kho dữ liệu, đánh dấu trận dở dang sau sự cố là ABORTED.
 *
 * Đường dẫn :memory: dùng RAM. Giải phóng kho bằng storeClose.
 */
Status storeOpen(Store **out, const char *path);

/**
 * @brief Đóng cơ sở dữ liệu và giải phóng store.
 *
 * Giá trị NULL được bỏ qua.
 */
void storeClose(Store *store);

/**
 * @brief Ghi một trận ACTIVE và bốn ghế trong cùng giao dịch.
 *
 * Trùng mã trận trả INVALID_ACTION.
 */
Status storeMatchStart(Store *store, const MatchId *matchId, const PlayerSpec players[4],
                         Mode mode, bool ranked);

/**
 * @brief Ghi cả lô sự kiện trong một giao dịch.
 *
 * Lô rỗng thành công. Mã trận lạ hoặc số thứ tự đã lưu trả INVALID_ACTION.
 */
Status storeMatchEvents(Store *store, const MatchId *matchId, const EventBatch *batch);

/**
 * @brief Chốt kết quả, ghế, ELO và hồ sơ trong một giao dịch.
 *
 * Điền eloAfter trước khi gọi. deltas có thể là NULL. Bỏ qua người đã được storeMatchForfeit xử thua,
 * vì họ có thể đang chơi trận khác với ELO mới. Trận chưa tồn tại trả NOT_FOUND, trận đã xử
 * lý trả INVALID_ACTION.
 */
Status storeMatchResult(Store *store, const MatchResult *result, const ProfileDelta deltas[4]);

/**
 * @brief Xử thua người bỏ trận: ghi sự kiện, ghế, ELO và hồ sơ trong một giao dịch.
 *
 * Trận vẫn ACTIVE cho những người còn lại. Trận không còn ACTIVE trả INVALID_ACTION.
 */
Status storeMatchForfeit(Store *store, const MatchResult *result, int seat, const MatchEvent *event,
                         const ProfileDelta *delta);

/**
 * @brief Đánh dấu ABORTED và ghi sự kiện hủy trong một giao dịch.
 *
 * Trận không còn ACTIVE trả INVALID_ACTION.
 */
Status storeMatchAbort(Store *store, const MatchId *id, const MatchEvent *event,
                       uint64_t durationMs);

enum { STORE_LEADERBOARD_MAX = 20 };

typedef struct { UserId userId; char name[NAME_SIZE], avatar[AVATAR_SIZE]; int elo; } LeaderboardEntry;

/**
 * @brief Lấy tối đa STORE_LEADERBOARD_MAX tài khoản theo ELO giảm dần, hòa thì ưu tiên ID nhỏ.
 *
 * Giữ nguyên count nếu SQLite báo lỗi.
 */
Status storeLeaderboard(Store *store, LeaderboardEntry out[STORE_LEADERBOARD_MAX], size_t *count);

enum {
    STORE_START_ELO = 1000, /* Dưới mốc Bạc nên người mới bắt đầu ở hạng Đồng. */
    STORE_FRIEND_MAX = 64,
    STORE_HISTORY_MAX = 20,
    STORE_MODE_COUNT = 4 /* Chỉ số theo thứ tự CLASSIC, TWO_V_TWO, SIDE, DRAFT. */
};

/* Trạng thái tính từ người xem: user_id gửi và friend_id nhận lời mời. */
typedef enum { FRIEND_NONE, FRIEND_PENDING_OUT, FRIEND_PENDING_IN, FRIEND_ACCEPTED } FriendLink;

typedef struct { UserId userId; char name[NAME_SIZE], avatar[AVATAR_SIZE]; int elo; FriendLink link; } FriendRow;

/**
 * @brief Lưu lời mời đang chờ.
 *
 * Người nhận không tồn tại trả NOT_FOUND. Hai tài khoản đã liên kết theo bất kỳ chiều nào trả
 * INVALID_ACTION.
 */
Status storeFriendRequest(Store *store, UserId from, UserId to);

/**
 * @brief Chấp nhận hoặc xóa lời mời đang chờ gửi từ requester đến me.
 *
 * Chấp nhận thì cả hai cùng mở thành tựu BADGE_FRIEND nếu chưa có.
 * Trả NOT_FOUND nếu lời mời không còn hoặc sai chiều.
 */
Status storeFriendReply(Store *store, UserId me, UserId requester, bool accept);

/**
 * @brief Xóa liên kết giữa hai tài khoản: bạn bè hoặc lời mời đang chờ, theo cả hai chiều.
 *
 * Trả NOT_FOUND nếu hai tài khoản không có liên kết.
 */
Status storeFriendRemove(Store *store, UserId me, UserId other);

/**
 * @brief Lấy cả bạn bè và lời mời.
 *
 * Bạn đã chấp nhận xếp trước, trong mỗi nhóm theo ID. Giữ nguyên count nếu SQLite báo lỗi.
 */
Status storeFriendList(Store *store, UserId me, FriendRow out[STORE_FRIEND_MAX], size_t *count);

/* endedAt tính bằng giây Unix, cùng đồng hồ với thời điểm tạo trận. */
typedef struct {
    char matchId[MATCH_ID_SIZE]; Mode mode; bool ranked, won; int eloDelta; int64_t endedAt;
} HistoryRow;

/* Hồ sơ công khai, có thể gửi cho mọi người xem. */
typedef struct {
    UserId userId; char name[NAME_SIZE], avatar[AVATAR_SIZE]; int elo;
    ProfileStats stats; uint32_t badges;           /* các bit huy hiệu đã lưu */
    struct { uint32_t matches, wins; } modes[STORE_MODE_COUNT]; /* chỉ trận đã chốt */
    HistoryRow history[STORE_HISTORY_MAX]; size_t historyCount; /* mới nhất trước */
} Profile;

/**
 * @brief Đọc hồ sơ và lịch sử các trận đã chốt, gồm cả trận mà người này đã bỏ.
 *
 * Người bỏ trận không được tính thắng. Tài khoản lạ trả NOT_FOUND. SQLite lỗi có thể chỉ điền một
 * phần out.
 */
Status storeProfileGet(Store *store, UserId id, Profile *out);

/**
 * @brief Cập nhật tên và avatar đã được xác thực.
 *
 * Tài khoản lạ trả NOT_FOUND.
 */
Status storeProfileUpdate(Store *store, UserId id, const char *name, const char *avatar);

/**
 * @brief Tạo tài khoản và hồ sơ trống trong một giao dịch.
 *
 * Mật khẩu phải được băm trước. Email đã tồn tại trả EMAIL_TAKEN, SQLite lỗi trả STORAGE_ERROR.
 */
Status storeAccountCreate(Store *store, const AccountCreate *newAccount, UserId *outId);

/**
 * @brief Đọc tài khoản theo email để kiểm tra đăng nhập.
 *
 * Email lạ trả NOT_FOUND.
 */
Status storeAccountGet(Store *store, const char *email, Account *out);

/**
 * @brief Đọc tài khoản theo ID.
 *
 * ID lạ trả NOT_FOUND.
 */
Status storeAccountGetById(Store *store, UserId id, Account *out);

/**
 * @brief Đọc thống kê tích lũy dùng để xét huy hiệu.
 *
 * Tài khoản lạ trả NOT_FOUND.
 */
Status storeProfileStats(Store *store, UserId userId, ProfileStats *out);

/**
 * @brief Mượn kết nối SQLite cho đến khi store đóng.
 */
sqlite3 *storeGetDb(Store *store);

#endif
