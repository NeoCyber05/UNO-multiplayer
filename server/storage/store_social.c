#include "store_internal.h"

#include <stdio.h>
#include <string.h>

/* Từ chối sẽ xóa lời mời nên bảng friends không lưu trạng thái từ chối. */
enum { FRIEND_STATUS_PENDING = 0, FRIEND_STATUS_ACCEPTED = 1 };

/* Trận đội xét đội thắng, trận cá nhân xét ghế thắng. Giá trị -1 biểu thị
 * chưa có bên thắng. Người bỏ trận không được tính thắng. */
#define PROFILE_WON_SQL \
    "(mp.player_left = 0 AND CASE WHEN m.mode IN (?3, ?4) " \
    "THEN m.winner_team >= 0 AND mp.team = m.winner_team " \
    "ELSE m.winner_seat >= 0 AND mp.seat = m.winner_seat END)"

/* Hồ sơ chỉ thống kê các trận đã chốt. Người bỏ trận thua ngay, không đợi cả bàn chơi xong. */
#define PROFILE_MATCHES_SQL \
    " FROM match_players mp JOIN matches m ON m.match_id = mp.match_id " \
    "WHERE mp.user_id = ?1 AND (m.status = ?2 OR mp.player_left = 1)"

/* Trận đang chạy hoặc bị hủy có ended_at bằng 0. */
#define PROFILE_ENDED_SQL "CASE WHEN m.ended_at > 0 THEN m.ended_at ELSE m.created_at END"

Status storeLeaderboard(Store *store, LeaderboardEntry out[STORE_LEADERBOARD_MAX], size_t *count) {
    if (!store || !out || !count) return BAD_REQUEST;

    sqlite3_stmt *stmt = storePrepare(store,
        "SELECT id, name, avatar, elo FROM accounts ORDER BY elo DESC, id ASC LIMIT ?;");
    sqlite3_bind_int(stmt, 1, STORE_LEADERBOARD_MAX);
    size_t rows = 0;
    int resultCode;
    while ((resultCode = sqlite3_step(stmt)) == SQLITE_ROW && rows < STORE_LEADERBOARD_MAX) {
        LeaderboardEntry *entry = &out[rows++];
        memset(entry, 0, sizeof *entry);
        entry->userId = (UserId)sqlite3_column_int64(stmt, 0);
        storeCopyColumn(entry->name, sizeof entry->name, stmt, 1);
        storeCopyColumn(entry->avatar, sizeof entry->avatar, stmt, 2);
        entry->elo = sqlite3_column_int(stmt, 3);
    }
    sqlite3_finalize(stmt);
    if (resultCode != SQLITE_DONE) return STORAGE_ERROR;
    *count = rows;
    return OK;
}

Status storeBadgesUnlock(Store *store, UserId userId, uint32_t badges, const char *matchId) {
    /* Mỗi bit thành tựu là một dòng trong bảng achievements. */
    for (uint32_t bit = 1; bit && bit <= badges; bit <<= 1) {
        if (!(badges & bit)) continue;
        sqlite3_stmt *stmt = storePrepare(store,
            "INSERT OR IGNORE INTO achievements (user_id, badge, unlocked_at, match_id) "
            "VALUES (?, ?, strftime('%s', 'now'), ?);");
        sqlite3_bind_int64(stmt, 1, (sqlite3_int64)userId);
        sqlite3_bind_int64(stmt, 2, bit);
        sqlite3_bind_text(stmt, 3, matchId, -1, SQLITE_STATIC);
        if (storeStepAndFinalize(stmt) != SQLITE_DONE) return STORAGE_ERROR;
    }
    return OK;
}

Status storeFriendRequest(Store *store, UserId from, UserId to) {
    if (!store || from == to) return BAD_REQUEST;

    /* Kiểm tra và ghi trong cùng giao dịch để hai lời mời ngược chiều
     * không cùng được lưu. */
    if (storeBegin(store) != OK) return STORAGE_ERROR;
    Account account;
    Status status = storeAccountGetById(store, to, &account);
    if (status != OK) return storeRollback(store, status);

    sqlite3_stmt *stmt = storePrepare(store,
        "SELECT 1 FROM friends WHERE (user_id = ?1 AND friend_id = ?2) "
        "OR (user_id = ?2 AND friend_id = ?1);");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)from);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)to);
    int resultCode = storeStepAndFinalize(stmt);
    if (resultCode == SQLITE_ROW) return storeRollback(store, INVALID_ACTION);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    stmt = storePrepare(store, "INSERT INTO friends (user_id, friend_id, status) VALUES (?, ?, ?);");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)from);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)to);
    sqlite3_bind_int(stmt, 3, FRIEND_STATUS_PENDING);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);
    return storeCommit(store);
}

Status storeFriendReply(Store *store, UserId me, UserId requester, bool accept) {
    if (!store) return BAD_REQUEST;

    if (storeBegin(store) != OK) return STORAGE_ERROR;
    /* Chỉ khớp lời mời đang chờ gửi đến me để người gửi không tự trả lời. */
    sqlite3_stmt *stmt = storePrepare(store, accept
        ? "UPDATE friends SET status = ?4 WHERE user_id = ?1 AND friend_id = ?2 AND status = ?3;"
        : "DELETE FROM friends WHERE user_id = ?1 AND friend_id = ?2 AND status = ?3;");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)requester);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)me);
    sqlite3_bind_int(stmt, 3, FRIEND_STATUS_PENDING);
    if (accept) sqlite3_bind_int(stmt, 4, FRIEND_STATUS_ACCEPTED);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);
    if (sqlite3_changes(storeGetDb(store)) != 1) return storeRollback(store, NOT_FOUND);
    if (accept) {
        /* Cả hai cùng mở thành tựu kết bạn. Ai đã có thì giữ nguyên, kể cả sau khi xoá bạn. */
        Status status = storeBadgesUnlock(store, requester, BADGE_FRIEND, "");
        if (status == OK) status = storeBadgesUnlock(store, me, BADGE_FRIEND, "");
        if (status != OK) return storeRollback(store, status);
    }
    return storeCommit(store);
}

Status storeFriendRemove(Store *store, UserId me, UserId other) {
    if (!store || me == other) return BAD_REQUEST;

    /* Mỗi cặp chỉ có một dòng theo chiều người gửi lời mời, nên phải khớp cả hai chiều. */
    sqlite3_stmt *stmt = storePrepare(store,
        "DELETE FROM friends WHERE (user_id = ?1 AND friend_id = ?2) "
        "OR (user_id = ?2 AND friend_id = ?1);");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)me);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)other);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return STORAGE_ERROR;
    return sqlite3_changes(storeGetDb(store)) == 1 ? OK : NOT_FOUND;
}

Status storeFriendList(Store *store, UserId me, FriendRow out[STORE_FRIEND_MAX], size_t *count) {
    if (!store || !out || !count) return BAD_REQUEST;

    /* Xếp bạn đã chấp nhận lên trước để họ không bị ẩn khi danh sách đầy. */
    sqlite3_stmt *stmt = storePrepare(store,
        "SELECT a.id, a.name, a.avatar, a.elo, f.user_id, f.status FROM friends f "
        "JOIN accounts a ON a.id = CASE WHEN f.user_id = ?1 THEN f.friend_id ELSE f.user_id END "
        "WHERE f.user_id = ?1 OR f.friend_id = ?1 ORDER BY f.status DESC, a.id ASC LIMIT ?2;");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)me);
    sqlite3_bind_int(stmt, 2, STORE_FRIEND_MAX);
    size_t rows = 0;
    int resultCode;
    while ((resultCode = sqlite3_step(stmt)) == SQLITE_ROW && rows < STORE_FRIEND_MAX) {
        FriendRow *row = &out[rows++];
        memset(row, 0, sizeof *row);
        row->userId = (UserId)sqlite3_column_int64(stmt, 0);
        storeCopyColumn(row->name, sizeof row->name, stmt, 1);
        storeCopyColumn(row->avatar, sizeof row->avatar, stmt, 2);
        row->elo = sqlite3_column_int(stmt, 3);
        UserId sender = (UserId)sqlite3_column_int64(stmt, 4);
        if (sqlite3_column_int(stmt, 5) == FRIEND_STATUS_ACCEPTED) row->link = FRIEND_ACCEPTED;
        else row->link = sender == me ? FRIEND_PENDING_OUT : FRIEND_PENDING_IN;
    }
    sqlite3_finalize(stmt);
    if (resultCode != SQLITE_DONE) return STORAGE_ERROR;
    *count = rows;
    return OK;
}

/* Giữ cùng thứ tự tham số với hai câu truy vấn hồ sơ. */
static sqlite3_stmt *prepareProfileQuery(Store *store, const char *sql, UserId id) {
    sqlite3_stmt *stmt = storePrepare(store, sql);
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)id);
    sqlite3_bind_int(stmt, 2, MATCH_FINALIZED);
    sqlite3_bind_int(stmt, 3, TWO_V_TWO);
    sqlite3_bind_int(stmt, 4, SIDE);
    return stmt;
}

static Status readProfileBadges(Store *store, UserId id, uint32_t *badges) {
    sqlite3_stmt *stmt = storePrepare(store, "SELECT badge FROM achievements WHERE user_id = ?;");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)id);
    int resultCode;
    while ((resultCode = sqlite3_step(stmt)) == SQLITE_ROW) {
        *badges |= (uint32_t)sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return resultCode == SQLITE_DONE ? OK : STORAGE_ERROR;
}

static Status readProfileModes(Store *store, UserId id, Profile *out) {
    sqlite3_stmt *stmt = prepareProfileQuery(store,
        "SELECT m.mode, count(*), sum(" PROFILE_WON_SQL ")" PROFILE_MATCHES_SQL " GROUP BY m.mode;",
        id);
    int resultCode;
    while ((resultCode = sqlite3_step(stmt)) == SQLITE_ROW) {
        int mode = sqlite3_column_int(stmt, 0);
        if (mode < 0 || mode >= STORE_MODE_COUNT) continue;
        out->modes[mode].matches = (uint32_t)sqlite3_column_int64(stmt, 1);
        out->modes[mode].wins = (uint32_t)sqlite3_column_int64(stmt, 2);
    }
    sqlite3_finalize(stmt);
    return resultCode == SQLITE_DONE ? OK : STORAGE_ERROR;
}

static Status readProfileHistory(Store *store, UserId id, Profile *out) {
    /* Dùng rowid để sắp thứ tự các trận kết thúc cùng một giây. */
    sqlite3_stmt *stmt = prepareProfileQuery(store,
        "SELECT m.match_id, m.mode, " PROFILE_WON_SQL ", mp.elo_after - mp.elo_before, "
        PROFILE_ENDED_SQL " AS ended, m.ranked" PROFILE_MATCHES_SQL " ORDER BY ended DESC, m.rowid DESC LIMIT ?5;", id);
    sqlite3_bind_int(stmt, 5, STORE_HISTORY_MAX);
    int resultCode;
    while ((resultCode = sqlite3_step(stmt)) == SQLITE_ROW && out->historyCount < STORE_HISTORY_MAX) {
        HistoryRow *row = &out->history[out->historyCount++];
        storeCopyColumn(row->matchId, sizeof row->matchId, stmt, 0);
        row->mode = (Mode)sqlite3_column_int(stmt, 1);
        row->won = sqlite3_column_int(stmt, 2) != 0;
        row->eloDelta = sqlite3_column_int(stmt, 3);
        row->endedAt = (int64_t)sqlite3_column_int64(stmt, 4);
        row->ranked = sqlite3_column_int(stmt, 5) != 0;
    }
    sqlite3_finalize(stmt);
    return resultCode == SQLITE_DONE ? OK : STORAGE_ERROR;
}

Status storeProfileGet(Store *store, UserId id, Profile *out) {
    if (!store || !out) return BAD_REQUEST;

    Account account;
    Status status = storeAccountGetById(store, id, &account);
    if (status != OK) return status;

    /* Chỉ chép dữ liệu công khai để không gửi email hay hash cho người xem. */
    memset(out, 0, sizeof *out);
    out->userId = account.id;
    snprintf(out->name, sizeof out->name, "%s", account.name);
    snprintf(out->avatar, sizeof out->avatar, "%s", account.avatar);
    out->elo = account.elo;

    status = storeProfileStats(store, id, &out->stats);
    if (status == NOT_FOUND) status = OK; /* Tài khoản chưa có thống kê. */
    if (status == OK) status = readProfileBadges(store, id, &out->badges);
    if (status == OK) status = readProfileModes(store, id, out);
    if (status == OK) status = readProfileHistory(store, id, out);
    return status;
}

Status storeProfileUpdate(Store *store, UserId id, const char *name, const char *avatar) {
    if (!store || !name || !avatar) return BAD_REQUEST;

    sqlite3_stmt *stmt = storePrepare(store, "UPDATE accounts SET name = ?, avatar = ? WHERE id = ?;");
    sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, avatar, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)id);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return STORAGE_ERROR;
    return sqlite3_changes(storeGetDb(store)) == 1 ? OK : NOT_FOUND;
}

Status storeProfileStats(Store *store, UserId userId, ProfileStats *out) {
    if (!store || !out) return BAD_REQUEST;

    sqlite3_stmt *stmt = storePrepare(store,
        "SELECT matches, wins, team_wins, plus4, uno_calls, streak, best_streak, peak_elo "
        "FROM profile_stats WHERE user_id = ?;");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)userId);
    int resultCode = sqlite3_step(stmt);
    if (resultCode == SQLITE_ROW) {
        memset(out, 0, sizeof(*out));
        out->matches = (uint32_t)sqlite3_column_int64(stmt, 0);
        out->wins = (uint32_t)sqlite3_column_int64(stmt, 1);
        out->teamWins = (uint32_t)sqlite3_column_int64(stmt, 2);
        out->plus4 = (uint32_t)sqlite3_column_int64(stmt, 3);
        out->unoCalls = (uint32_t)sqlite3_column_int64(stmt, 4);
        out->streak = (int32_t)sqlite3_column_int(stmt, 5);
        out->bestStreak = (uint32_t)sqlite3_column_int64(stmt, 6);
        out->peakElo = (int32_t)sqlite3_column_int(stmt, 7);
    }
    sqlite3_finalize(stmt);
    if (resultCode == SQLITE_ROW) return OK;
    return resultCode == SQLITE_DONE ? NOT_FOUND : STORAGE_ERROR;
}
