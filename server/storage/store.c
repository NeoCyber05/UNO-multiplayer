#include "store_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Store {
    sqlite3 *db;
};

/* Tạo bảng còn thiếu khi mở kho dữ liệu. Schema này chưa có bước nâng cấp. */
static const char *SCHEMA_SQL =
    "PRAGMA foreign_keys = ON;"
    "CREATE TABLE IF NOT EXISTS matches ("
    "  match_id TEXT PRIMARY KEY, mode INTEGER NOT NULL, ranked INTEGER NOT NULL,"
    "  status INTEGER NOT NULL, winner_seat INTEGER NOT NULL DEFAULT -1,"
    "  winner_team INTEGER NOT NULL DEFAULT -1, duration_ms INTEGER NOT NULL DEFAULT 0,"
    "  created_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now')),"
    "  ended_at INTEGER NOT NULL DEFAULT 0);"
    "CREATE TABLE IF NOT EXISTS match_players ("
    "  match_id TEXT NOT NULL REFERENCES matches(match_id) ON DELETE CASCADE,"
    "  seat INTEGER NOT NULL, user_id INTEGER NOT NULL DEFAULT 0,"
    "  name TEXT NOT NULL DEFAULT '', avatar TEXT NOT NULL DEFAULT '',"
    "  bot_level INTEGER NOT NULL DEFAULT 0, is_bot INTEGER NOT NULL DEFAULT 0,"
    "  team INTEGER NOT NULL DEFAULT -1, points INTEGER NOT NULL DEFAULT 0,"
    "  elo_before INTEGER NOT NULL DEFAULT 1000, elo_after INTEGER NOT NULL DEFAULT 1000,"
    "  player_left INTEGER NOT NULL DEFAULT 0, played INTEGER NOT NULL DEFAULT 0,"
    "  attacks INTEGER NOT NULL DEFAULT 0, uno_calls INTEGER NOT NULL DEFAULT 0,"
    "  penalties INTEGER NOT NULL DEFAULT 0, plus4 INTEGER NOT NULL DEFAULT 0,"
    "  PRIMARY KEY (match_id, seat));"
    "CREATE TABLE IF NOT EXISTS match_events ("
    "  match_id TEXT NOT NULL REFERENCES matches(match_id) ON DELETE CASCADE,"
    "  seq INTEGER NOT NULL, revision INTEGER NOT NULL, actor INTEGER NOT NULL,"
    "  type TEXT NOT NULL, payload TEXT NOT NULL, PRIMARY KEY (match_id, seq));"
    "CREATE TABLE IF NOT EXISTS accounts ("
    "  id INTEGER PRIMARY KEY AUTOINCREMENT, email TEXT UNIQUE NOT NULL,"
    "  password_hash TEXT NOT NULL, name TEXT NOT NULL, avatar TEXT NOT NULL,"
    "  elo INTEGER NOT NULL DEFAULT 1000,"
    "  created_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now')));"
    "CREATE TABLE IF NOT EXISTS friends ("
    "  user_id INTEGER NOT NULL, friend_id INTEGER NOT NULL,"
    "  status INTEGER NOT NULL DEFAULT 0,"
    "  created_at INTEGER NOT NULL DEFAULT (strftime('%s', 'now')),"
    "  PRIMARY KEY (user_id, friend_id));"
    "CREATE TABLE IF NOT EXISTS profile_stats ("
    "  user_id INTEGER PRIMARY KEY REFERENCES accounts(id),"
    "  matches INTEGER NOT NULL DEFAULT 0, wins INTEGER NOT NULL DEFAULT 0,"
    "  team_wins INTEGER NOT NULL DEFAULT 0, plus4 INTEGER NOT NULL DEFAULT 0,"
    "  uno_calls INTEGER NOT NULL DEFAULT 0, streak INTEGER NOT NULL DEFAULT 0,"
    "  best_streak INTEGER NOT NULL DEFAULT 0, peak_elo INTEGER NOT NULL DEFAULT 1000);"
    "CREATE TABLE IF NOT EXISTS achievements ("
    "  user_id INTEGER NOT NULL, badge INTEGER NOT NULL, unlocked_at INTEGER NOT NULL,"
    "  match_id TEXT NOT NULL, PRIMARY KEY (user_id, badge));";

/* Khi prepare lỗi, sqlite3_step(NULL) trả SQLITE_MISUSE để nơi gọi xử lý chung. */
sqlite3_stmt *storePrepare(Store *store, const char *sql) {
    sqlite3_stmt *stmt = NULL;
    if (sqlite3_prepare_v2(store->db, sql, -1, &stmt, NULL) != SQLITE_OK) {
        fprintf(stderr, "sqlite prepare: %s\n", sqlite3_errmsg(store->db));
        return NULL;
    }
    return stmt;
}

int storeStepAndFinalize(sqlite3_stmt *stmt) {
    int resultCode = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    return resultCode;
}

Status storeBegin(Store *store) {
    return sqlite3_exec(store->db, "BEGIN IMMEDIATE;", NULL, NULL, NULL) == SQLITE_OK
               ? OK : STORAGE_ERROR;
}

/* Gọi được cả khi SQLite đã tự hủy giao dịch sau lỗi. */
Status storeRollback(Store *store, Status status) {
    sqlite3_exec(store->db, "ROLLBACK;", NULL, NULL, NULL);
    return status;
}

Status storeCommit(Store *store) {
    if (sqlite3_exec(store->db, "COMMIT;", NULL, NULL, NULL) == SQLITE_OK) return OK;
    return storeRollback(store, STORAGE_ERROR);
}

void storeCopyColumn(char *dest, size_t size, sqlite3_stmt *stmt, int column) {
    const char *text = (const char *)sqlite3_column_text(stmt, column);
    snprintf(dest, size, "%s", text ? text : "");
}

Status storeOpen(Store **out, const char *path) {
    if (!out || !path) return BAD_REQUEST;
    *out = NULL;

    Store *store = calloc(1, sizeof(Store));
    if (!store) return STORAGE_ERROR;
    if (sqlite3_open(path, &store->db) != SQLITE_OK ||
        sqlite3_exec(store->db, SCHEMA_SQL, NULL, NULL, NULL) != SQLITE_OK) {
        fprintf(stderr, "sqlite open %s: %s\n", path, sqlite3_errmsg(store->db));
        storeClose(store);
        return STORAGE_ERROR;
    }

    /* Sau sự cố, không còn trạng thái trong RAM để khôi phục trận đang diễn ra. */
    char sql[96];
    snprintf(sql, sizeof sql, "UPDATE matches SET status = %d WHERE status = %d;",
             (int)MATCH_ABORTED, (int)MATCH_ACTIVE);
    sqlite3_exec(store->db, sql, NULL, NULL, NULL);

    *out = store;
    return OK;
}

void storeClose(Store *store) {
    if (!store) return;
    sqlite3_close(store->db);
    free(store);
}

sqlite3 *storeGetDb(Store *store) {
    return store ? store->db : NULL;
}

Status storeAccountCreate(Store *store, const AccountCreate *newAccount, UserId *outId) {
    if (!store || !newAccount || !outId) return BAD_REQUEST;

    /* Ghi hai bảng cùng giao dịch để email vẫn đăng ký lại được nếu ghi thống kê lỗi. */
    if (storeBegin(store) != OK) return STORAGE_ERROR;
    sqlite3_stmt *stmt = storePrepare(store,
        "INSERT INTO accounts (email, password_hash, name, avatar, elo) VALUES (?, ?, ?, ?, ?);");
    sqlite3_bind_text(stmt, 1, newAccount->email, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 2, newAccount->hash, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 3, newAccount->name, -1, SQLITE_STATIC);
    sqlite3_bind_text(stmt, 4, newAccount->avatar, -1, SQLITE_STATIC);
    /* Ghi rõ điểm khởi đầu vì file cũ vẫn giữ DEFAULT của lúc tạo bảng. */
    sqlite3_bind_int(stmt, 5, STORE_START_ELO);
    int resultCode = storeStepAndFinalize(stmt);
    if (resultCode == SQLITE_CONSTRAINT) return storeRollback(store, BAD_REQUEST);
    if (resultCode != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    UserId newId = (UserId)sqlite3_last_insert_rowid(store->db);
    stmt = storePrepare(store, "INSERT INTO profile_stats (user_id, peak_elo) VALUES (?, ?);");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)newId);
    sqlite3_bind_int(stmt, 2, STORE_START_ELO);
    if (storeStepAndFinalize(stmt) != SQLITE_DONE) return storeRollback(store, STORAGE_ERROR);

    Status status = storeCommit(store);
    if (status == OK) *outId = newId;
    return status;
}

/* Hai truy vấn tài khoản phải trả cột theo cùng thứ tự này. */
static Status readAccount(sqlite3_stmt *stmt, Account *out) {
    int resultCode = sqlite3_step(stmt);
    if (resultCode == SQLITE_ROW) {
        memset(out, 0, sizeof(*out));
        out->id = (UserId)sqlite3_column_int64(stmt, 0);
        storeCopyColumn(out->email, sizeof out->email, stmt, 1);
        storeCopyColumn(out->hash, sizeof out->hash, stmt, 2);
        storeCopyColumn(out->name, sizeof out->name, stmt, 3);
        storeCopyColumn(out->avatar, sizeof out->avatar, stmt, 4);
        out->elo = sqlite3_column_int(stmt, 5);
    }
    sqlite3_finalize(stmt);
    if (resultCode == SQLITE_ROW) return OK;
    return resultCode == SQLITE_DONE ? NOT_FOUND : STORAGE_ERROR;
}

Status storeAccountGet(Store *store, const char *email, Account *out) {
    if (!store || !email || !out) return BAD_REQUEST;
    sqlite3_stmt *stmt = storePrepare(store,
        "SELECT id, email, password_hash, name, avatar, elo FROM accounts WHERE email = ?;");
    sqlite3_bind_text(stmt, 1, email, -1, SQLITE_STATIC);
    return readAccount(stmt, out);
}

Status storeAccountGetById(Store *store, UserId id, Account *out) {
    if (!store || !out) return BAD_REQUEST;
    sqlite3_stmt *stmt = storePrepare(store,
        "SELECT id, email, password_hash, name, avatar, elo FROM accounts WHERE id = ?;");
    sqlite3_bind_int64(stmt, 1, (sqlite3_int64)id);
    return readAccount(stmt, out);
}
