/*
 * Bảng phiên đăng nhập: cho biết kết nối nào đang thuộc tài khoản nào.
 *
 * Một ô trong bảng có ba trạng thái:
 *   Trống         inUse = false
 *   Đang kết nối  inUse = true, connected = true
 *   Đã ngắt       inUse = true, connected = false, vẫn giữ token để RESUME
 *
 *   Trống -> sessionsCreate -> Đang kết nối -> sessionsDisconnect -> Đã ngắt
 *   Đã ngắt -> handleResume (accounts.c) -> Đang kết nối
 *   sessionsLogout xóa ô về Trống
 *
 * Bảng chỉ nằm trong RAM, nên khởi động lại server thì mọi người phải đăng nhập lại.
 * Bảng nhỏ nên các hàm đều duyệt tuần tự.
 */

#include "accounts.h"
#include <stdlib.h>
#include <string.h>

Status sessionsInit(App *app) {
    if (!app) return BAD_REQUEST;
    if (!app->sessions) app->sessions = calloc(1, sizeof(Sessions));
    return app->sessions ? OK : STORAGE_ERROR;
}

void sessionsCleanup(App *app) {
    if (!app) return;
    free(app->sessions);
    app->sessions = NULL;
}

Status sessionsCreate(App *app, ConnId connId, UserId userId, const char *token) {
    if (!app || !app->sessions || !token) return BAD_REQUEST;
    /* Ưu tiên ô cũ của tài khoản để mỗi người chỉ có một phiên, sau đó mới tới ô trống đầu tiên. */
    SessionEntry *entry = NULL;
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        SessionEntry *candidate = &app->sessions->entries[index];
        if (candidate->inUse && candidate->userId == userId) {
            entry = candidate;
            break;
        }
        if (!candidate->inUse && !entry) entry = candidate;
    }
    if (!entry) return BUSY;

    /* Ghi đè cả token, nên token của lần đăng nhập trước hết hiệu lực. */
    entry->inUse = true;
    entry->userId = userId;
    strncpy(entry->token, token, sizeof(entry->token) - 1);
    entry->connId = connId;
    entry->connected = true;
    return OK;
}

/* So cả generation vì slot được dùng lại: kết nối mới không được nhận phiên của kết nối cũ. */
static bool sessionUsesConn(const SessionEntry *entry, ConnId conn) {
    return entry->inUse && entry->connId.slot == conn.slot &&
           entry->connId.generation == conn.generation;
}

Status sessionsFindUser(App *app, ConnId connId, UserId *outUserId) {
    if (!app || !app->sessions || !outUserId) return BAD_REQUEST;
    /* Kết nối đã đóng thì không còn được coi là đăng nhập. */
    if (!appFindLiveSlot(app, connId)) return UNAUTHENTICATED;

    Sessions *sessions = app->sessions;
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        const SessionEntry *entry = &sessions->entries[index];
        if (entry->connected && sessionUsesConn(entry, connId)) {
            *outUserId = entry->userId;
            return OK;
        }
    }

    return UNAUTHENTICATED;
}

Status sessionsFindConn(App *app, UserId userId, ConnId *outConn) {
    if (!app || !app->sessions || !outConn) return BAD_REQUEST;
    Sessions *sessions = app->sessions;
    for (size_t i = 0; i < MAX_SESSIONS; i++) {
        const SessionEntry *entry = &sessions->entries[i];
        if (entry->inUse && entry->connected && entry->userId == userId) {
            *outConn = entry->connId;
            return OK;
        }
    }
    return NOT_FOUND;
}

void sessionsDisconnect(App *app, ConnId connId) {
    if (!app || !app->sessions) return;

    Sessions *sessions = app->sessions;
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        SessionEntry *entry = &sessions->entries[index];
        if (sessionUsesConn(entry, connId)) {
            /* Không xóa token để người chơi còn quay lại được. */
            entry->connected = false;
        }
    }
}

void sessionsLogout(App *app, ConnId connId) {
    if (!app || !app->sessions) return;

    Sessions *sessions = app->sessions;
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        SessionEntry *entry = &sessions->entries[index];
        if (sessionUsesConn(entry, connId)) {
            /* Xóa cả ô nên token cũ không RESUME được nữa. */
            memset(entry, 0, sizeof(*entry));
        }
    }
}
