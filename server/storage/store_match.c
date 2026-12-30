#include "store_internal.h"

#include <time.h>

/* Đọc trạng thái đã lưu của trận, để không kết thúc hay hủy một trận hai lần. */
static Status readMatchStatus(Store *store, const char *matchId, MatchStatus *out) {
    sqlite3_stmt *stmt = storePrepare(store, "SELECT status FROM matches WHERE match_id = ?;");
    sqlite3_bind_text(stmt, 1, matchId, -1, SQLITE_STATIC);
    int resultCode = sqlite3_step(stmt);
    if (resultCode == SQLITE_ROW) *out = (MatchStatus)sqlite3_column_int(stmt, 0);
    sqlite3_finalize(stmt);
    if (resultCode == SQLITE_ROW) return OK;
    return resultCode == SQLITE_DONE ? NOT_FOUND : STORAGE_ERROR;
}

Status storeMatchStart(Store *store, const MatchId *matchId, const PlayerSpec players[4],
                       Mode mode, bool ranked) {
    if (!store || !matchId || !players) return BAD_REQUEST;
    const char *id = (const char *)matchId;
    if (id[0] == '\0') return BAD_REQUEST;

    if (storeBegin(store) != OK) return STORAGE_ERROR;
    sqlite3_stmt *stmt = storePrepare(store,
        "INSERT INTO matches (match_id, mode, ranked, status, created_at) VALUES (?, ?, ?, ?, ?);");
    sqlite3_bind_text(stmt, 1, id, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 2, (int)mode);
    sqlite3_bind_int(stmt, 3, ranked ? 1 : 0);
    sqlite3_bind_int(stmt, 4, (int)MATCH_ACTIVE);
    sqlite3_bind_int64(stmt, 5, (sqlite3_int64)time(NULL));
    int resultCode = storeStepAndFinalize(stmt);
    /* Trùng mã trận vi phạm khóa chính. */
    if (resultCode == SQLITE_CONSTRAINT) return storeRollback(store, INVALID_ACTION);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    stmt = storePrepare(store,
        "INSERT INTO match_players (match_id, seat, user_id, name, avatar, bot_level, is_bot) "
        "VALUES (?, ?, ?, ?, ?, ?, ?);");
    for (int seat = 0; seat < 4 && resultCode == SQLITE_DONE; seat++) {
        sqlite3_reset(stmt);
        sqlite3_bind_text(stmt, 1, id, -1, SQLITE_STATIC);
        sqlite3_bind_int(stmt, 2, seat);
        sqlite3_bind_int64(stmt, 3, (sqlite3_int64)players[seat].userId);
        sqlite3_bind_text(stmt, 4, players[seat].name, -1, SQLITE_STATIC);
        sqlite3_bind_text(stmt, 5, players[seat].avatar, -1, SQLITE_STATIC);
        sqlite3_bind_int(stmt, 6, (int)players[seat].botLevel);
        sqlite3_bind_int(stmt, 7, players[seat].isBot ? 1 : 0);
        resultCode = sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);
    return storeCommit(store);
}

/* Ghi một diễn biến bằng câu lệnh đã chuẩn bị sẵn. Trả mã SQLite, SQLITE_DONE là thành công. */
static int insertEvent(sqlite3_stmt *stmt, const char *matchId, const MatchEvent *event) {
    sqlite3_reset(stmt);
    sqlite3_bind_text(stmt, 1, matchId, -1, SQLITE_STATIC);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)event->seq);
    sqlite3_bind_int64(stmt, 3, (sqlite3_int64)event->revision);
    sqlite3_bind_int(stmt, 4, event->actor);
    sqlite3_bind_text(stmt, 5, event->type, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 6, event->payload, -1, SQLITE_STATIC);
    return sqlite3_step(stmt);
}

/* Chuẩn bị câu INSERT một lần để dùng lại cho nhiều diễn biến. */
static sqlite3_stmt *prepareEventInsert(Store *store) {
    return storePrepare(store, "INSERT INTO match_events (match_id, seq, revision, actor, type, payload) "
                          "VALUES (?, ?, ?, ?, ?, ?);");
}

Status storeEvents(Store *store, const MatchId *matchId, const EventBatch *batch) {
    if (!store || !matchId || !batch) return BAD_REQUEST;
    if (batch->count == 0) return OK;
    const char *id = (const char *)matchId;

    if (storeBegin(store) != OK) return STORAGE_ERROR;
    sqlite3_stmt *stmt = prepareEventInsert(store);
    int resultCode = SQLITE_DONE;
    for (size_t i = 0; i < batch->count && resultCode == SQLITE_DONE; i++) {
        resultCode = insertEvent(stmt, id, &batch->events[i]);
    }
    sqlite3_finalize(stmt);
    /* Khóa ngoại chặn mã trận lạ, khóa chính chặn ghi trùng số thứ tự. */
    if (resultCode == SQLITE_CONSTRAINT) return storeRollback(store, INVALID_ACTION);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);
    return storeCommit(store);
}

/* Cộng kết quả trận vào thống kê của người chơi và lưu huy hiệu mới mở. */
static Status applyProfileDelta(Store *store, UserId userId, const char *matchId,
                                const ProfileDelta *delta) {
    sqlite3_stmt *stmt = storePrepare(store,
        "INSERT INTO profile_stats (user_id, matches, wins, team_wins, plus4, uno_calls, "
        "streak, best_streak, peak_elo) VALUES (?1, ?2, ?3, ?4, ?5, ?6, ?7, ?8, ?9) "
        "ON CONFLICT(user_id) DO UPDATE SET matches = matches + ?2, wins = wins + ?3, "
        "team_wins = team_wins + ?4, plus4 = plus4 + ?5, uno_calls = uno_calls + ?6, "
        "streak = ?7, best_streak = ?8, peak_elo = ?9;");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)userId);
    sqlite3_bind_int64(stmt, 2, delta->add.matches);
    sqlite3_bind_int64(stmt, 3, delta->add.wins);
    sqlite3_bind_int64(stmt, 4, delta->add.teamWins);
    sqlite3_bind_int64(stmt, 5, delta->add.plus4);
    sqlite3_bind_int64(stmt, 6, delta->add.unoCalls);
    sqlite3_bind_int(stmt, 7, delta->streak);
    sqlite3_bind_int64(stmt, 8, delta->bestStreak);
    sqlite3_bind_int(stmt, 9, delta->peakElo);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return STORAGE_ERROR;

    /* Mỗi bit huy hiệu mới tương ứng một dòng trong bảng achievements. */
    stmt = storePrepare(store, "INSERT OR IGNORE INTO achievements (user_id, badge, unlocked_at, "
                          "match_id) VALUES (?, ?, ?, ?);");
    int resultCode = SQLITE_DONE;
    for (int bitIndex = 0; bitIndex < 32 && resultCode == SQLITE_DONE; bitIndex++) {
        uint32_t bit = 1u << bitIndex;
        if (!(delta->unlocked & bit)) continue;
        sqlite3_reset(stmt);
        sqlite3_bind_int64(stmt, 1, (sqlite3_int64)userId);
        sqlite3_bind_int64(stmt, 2, bit);
        sqlite3_bind_int64(stmt, 3, (sqlite3_int64)time(NULL));
        sqlite3_bind_text(stmt, 4, matchId, -1, SQLITE_STATIC);
        resultCode = sqlite3_step(stmt);
    }
    sqlite3_finalize(stmt);
    return resultCode == SQLITE_DONE ? OK : STORAGE_ERROR;
}

/* Lưu kết quả của một ghế. Trả mã SQLite, SQLITE_DONE là thành công. */
static int updateSeat(sqlite3_stmt *stmt, const char *matchId, int seat,
                      const PlayerResult *player) {
    sqlite3_reset(stmt);
    sqlite3_bind_int(stmt, 1, player->team);
    sqlite3_bind_int(stmt, 2, player->points);
    sqlite3_bind_int(stmt, 3, player->eloBefore);
    sqlite3_bind_int(stmt, 4, player->eloAfter);
    sqlite3_bind_int(stmt, 5, player->left ? 1 : 0);
    sqlite3_bind_int(stmt, 6, (int)player->stats.played);
    sqlite3_bind_int(stmt, 7, (int)player->stats.attacks);
    sqlite3_bind_int(stmt, 8, (int)player->stats.unoCalls);
    sqlite3_bind_int(stmt, 9, (int)player->stats.penalties);
    sqlite3_bind_int(stmt, 10, (int)player->stats.plus4);
    sqlite3_bind_text(stmt, 11, matchId, -1, SQLITE_STATIC);
    sqlite3_bind_int(stmt, 12, seat);
    return sqlite3_step(stmt);
}

/* Ghi điểm ELO mới vào tài khoản. */
static Status updateElo(Store *store, UserId userId, int elo) {
    sqlite3_stmt *stmt = storePrepare(store, "UPDATE accounts SET elo = ? WHERE id = ?;");
    sqlite3_bind_int(stmt, 1, elo);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)userId);
    return storeStepAndFinalize(stmt) == SQLITE_DONE ? OK : STORAGE_ERROR;
}

/* Chuẩn bị câu UPDATE cho updateSeat. Thứ tự tham số phải khớp với updateSeat. */
static sqlite3_stmt *prepareSeatUpdate(Store *store) {
    return storePrepare(store,
        "UPDATE match_players SET team = ?, points = ?, elo_before = ?, elo_after = ?, "
        "player_left = ?, played = ?, attacks = ?, uno_calls = ?, penalties = ?, plus4 = ? "
        "WHERE match_id = ? AND seat = ?;");
}

Status storeForfeit(Store *store, const MatchResult *result, int seat, const MatchEvent *event,
                    const ProfileDelta *delta) {
    if (!store || !result || !event || !delta || seat < 0 || seat >= 4) return BAD_REQUEST;
    const PlayerResult *player = &result->players[seat];
    const char *id = (const char *)result->matchId;

    if (storeBegin(store) != OK) return STORAGE_ERROR;
    MatchStatus current = MATCH_ACTIVE;
    Status status = readMatchStatus(store, id, &current);
    if (status != OK) return storeRollback(store, status);
    if (current != MATCH_ACTIVE) return storeRollback(store, INVALID_ACTION);

    sqlite3_stmt *stmt = prepareEventInsert(store);
    int resultCode = insertEvent(stmt, id, event);
    sqlite3_finalize(stmt);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    stmt = prepareSeatUpdate(store);
    resultCode = updateSeat(stmt, id, seat, player);
    sqlite3_finalize(stmt);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    if (result->ranked) status = updateElo(store, player->userId, player->eloAfter);
    if (status == OK) status = applyProfileDelta(store, player->userId, id, delta);
    if (status != OK) return storeRollback(store, status);
    return storeCommit(store);
}

Status storeFinalize(Store *store, const MatchResult *result, const ProfileDelta deltas[4]) {
    if (!store || !result) return BAD_REQUEST;
    const char *id = (const char *)result->matchId;

    if (storeBegin(store) != OK) return STORAGE_ERROR;
    /* Chỉ chốt trận ACTIVE để ELO và thống kê được cập nhật đúng một lần. */
    MatchStatus current = MATCH_ACTIVE;
    Status status = readMatchStatus(store, id, &current);
    if (status != OK) return storeRollback(store, status);
    if (current != MATCH_ACTIVE) return storeRollback(store, INVALID_ACTION);

    sqlite3_stmt *stmt = storePrepare(store,
        "UPDATE matches SET status = ?, winner_seat = ?, winner_team = ?, duration_ms = ?, "
        "ended_at = ? WHERE match_id = ?;");
    sqlite3_bind_int(stmt, 1, (int)MATCH_FINALIZED);
    sqlite3_bind_int(stmt, 2, result->winnerSeat);
    sqlite3_bind_int(stmt, 3, result->winnerTeam);
    sqlite3_bind_int64(stmt, 4, (sqlite3_int64)result->durationMs);
    sqlite3_bind_int64(stmt, 5, (sqlite3_int64)time(NULL));
    sqlite3_bind_text(stmt, 6, id, -1, SQLITE_STATIC);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    stmt = prepareSeatUpdate(store);
    for (int seat = 0; seat < 4 && status == OK; seat++) {
        const PlayerResult *player = &result->players[seat];
        if (player->left) continue; /* storeForfeit đã ghi lúc rời trận. */
        if (updateSeat(stmt, id, seat, player) != SQLITE_DONE) status = STORAGE_ERROR;
        if (player->userId == 0) continue;
        if (status == OK && result->ranked) status = updateElo(store, player->userId, player->eloAfter);
        if (status == OK && deltas) status = applyProfileDelta(store, player->userId, id, &deltas[seat]);
    }
    sqlite3_finalize(stmt);
    if (status != OK) return storeRollback(store, status);
    return storeCommit(store);
}

Status storeAbort(Store *store, const MatchId *matchId, const MatchEvent *event,
                  uint64_t durationMs) {
    if (!store || !matchId || !event) return BAD_REQUEST;
    const char *id = (const char *)matchId;

    /* Ghi cùng giao dịch để sự kiện hủy luôn khớp với trạng thái trận. */
    if (storeBegin(store) != OK) return STORAGE_ERROR;
    MatchStatus current = MATCH_ACTIVE;
    Status status = readMatchStatus(store, id, &current);
    if (status != OK) return storeRollback(store, status);
    if (current != MATCH_ACTIVE) return storeRollback(store, INVALID_ACTION);

    sqlite3_stmt *stmt = prepareEventInsert(store);
    int resultCode = insertEvent(stmt, id, event);
    sqlite3_finalize(stmt);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    stmt = storePrepare(store, "UPDATE matches SET status = ?, duration_ms = ? WHERE match_id = ?;");
    sqlite3_bind_int(stmt, 1, (int)MATCH_ABORTED);
    sqlite3_bind_int64(stmt, 2, (sqlite3_int64)durationMs);
    sqlite3_bind_text(stmt, 3, id, -1, SQLITE_STATIC);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);
    return storeCommit(store);
}
