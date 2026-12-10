#include "accounts_internal.h"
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

static SessionEntry *entryForBind(Sessions *sessions, UserId userId) {
    SessionEntry *freeEntry = NULL;
    SessionEntry *oldestDisconnected = NULL;
    uint64_t oldest = UINT64_MAX;
    /* Ưu tiên phiên của tài khoản, rồi ô trống hoặc phiên đã ngắt được tạo sớm nhất. */
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        SessionEntry *entry = &sessions->entries[index];
        if (entry->inUse && entry->userId == userId) return entry;
        if (!entry->inUse && !freeEntry) freeEntry = entry;
        if (!entry->connected && entry->createdAtMs < oldest) {
            oldest = entry->createdAtMs;
            oldestDisconnected = entry;
        }
    }
    return freeEntry ? freeEntry : oldestDisconnected;
}

Status sessionsBind(App *app, ConnId connId, UserId userId, const char *token) {
    if (!app || !app->sessions || !token) return BAD_REQUEST;
    uint64_t now = appNowMs();
    SessionEntry *entry = entryForBind(app->sessions, userId);
    if (!entry) return BUSY;

    entry->inUse = true;
    entry->userId = userId;
    strncpy(entry->token, token, sizeof(entry->token) - 1);
    entry->connId = connId;
    entry->connected = true;
    entry->createdAtMs = now;
    return OK;
}

static bool sessionUsesConn(const SessionEntry *entry, ConnId conn) {
    return entry->inUse && entry->connId.slot == conn.slot &&
           entry->connId.generation == conn.generation;
}

Status sessionsUser(App *app, ConnId connId, UserId *outUserId) {
    if (!app || !app->sessions || !outUserId) return BAD_REQUEST;
    if (!appLiveSlot(app, connId)) return UNAUTHENTICATED;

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

enum {
    TOKEN_HEX_LENGTH = SESSION_TOKEN_SIZE - 1,
    /* Token tính 24 giờ từ lần LOGIN, kể cả khi socket đã ngắt. */
    SESSION_TTL_MS = 24 * 3600 * 1000
};

/* Xóa phiên hết hạn khi tra token để nó không thể dùng cho RESUME sau đó. */
static SessionEntry *findLiveToken(Sessions *sessions, const char *token) {
    if (!token || strlen(token) != TOKEN_HEX_LENGTH) return NULL;
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        SessionEntry *entry = &sessions->entries[index];
        if (!entry->inUse || strcmp(entry->token, token) != 0) continue;
        uint64_t now = appNowMs();
        /* Hiệu hai số không dấu vẫn dùng được khi bộ đếm quay vòng. */
        if (now - entry->createdAtMs > SESSION_TTL_MS) {
            memset(entry, 0, sizeof(*entry));
            return NULL;
        }
        return entry;
    }
    return NULL;
}

bool sessionsTokenUser(App *app, const char *token, UserId *outUserId) {
    if (!app || !app->sessions) return false;
    const SessionEntry *entry = findLiveToken(app->sessions, token);
    if (!entry) return false;
    *outUserId = entry->userId;
    return true;
}

Status sessionsResume(App *app, ConnId connId, const char *token) {
    if (!app || !app->sessions || !token) return BAD_REQUEST;
    if (!appLiveSlot(app, connId)) return UNAUTHENTICATED;

    SessionEntry *entry = findLiveToken(app->sessions, token);
    if (!entry) return UNAUTHENTICATED;
    entry->connId = connId;
    entry->connected = true;
    return OK;
}

void sessionsDisconnect(App *app, ConnId connId) {
    if (!app || !app->sessions) return;

    Sessions *sessions = app->sessions;
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        SessionEntry *entry = &sessions->entries[index];
        if (sessionUsesConn(entry, connId)) {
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
            memset(entry, 0, sizeof(*entry));
        }
    }
}
