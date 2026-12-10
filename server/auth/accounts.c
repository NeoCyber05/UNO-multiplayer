#define _POSIX_C_SOURCE 200809L
#include "accounts_internal.h"
#include "server/core/json_util.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/rooms.h"
#include "server/lobby/social.h"
#include "server/storage/store.h"
#include <crypt.h>
#include <stdio.h>
#include <string.h>

enum { SALT_LENGTH = 16 };

void accountsGenerateToken(char outToken[SESSION_TOKEN_SIZE]) {
    appRandomHex(outToken, (SESSION_TOKEN_SIZE - 1) / 2);
}

/* Tiền tố $6$ yêu cầu crypt() băm SHA-512 với salt riêng cho mỗi tài khoản. */
static bool hashPassword(const char *password, char outHash[PASSWORD_HASH_SIZE]) {
    static const char SALT_CHARS[] =
        "./0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    unsigned char random[SALT_LENGTH];
    appRandomBytes(random, sizeof random);
    char salt[3 + SALT_LENGTH + 2] = "$6$";
    for (int i = 0; i < SALT_LENGTH; i++) salt[3 + i] = SALT_CHARS[random[i] % 64];
    salt[3 + SALT_LENGTH] = '$';
    salt[4 + SALT_LENGTH] = '\0';

    const char *hash = crypt(password, salt);
    if (!hash || hash[0] == '*') return false; /* crypt() có thể trả "*0" khi lỗi. */
    snprintf(outHash, PASSWORD_HASH_SIZE, "%s", hash);
    return true;
}

/* crypt() đọc salt và thuật toán từ chuỗi băm đã lưu. */
static bool checkPassword(const char *password, const char *storedHash) {
    const char *hash = crypt(password, storedHash);
    return hash && strcmp(hash, storedHash) == 0;
}

void accountsFormatTag(UserId userId, char outTag[ACCOUNT_TAG_SIZE]) {
    snprintf(outTag, ACCOUNT_TAG_SIZE, "UNO#%llu", (unsigned long long)userId);
}

static json_object *meJson(UserId userId, const Account *account) {
    char tagText[ACCOUNT_TAG_SIZE];
    accountsFormatTag(userId, tagText);
    json_object *me = json_object_new_object();
    json_object_object_add(me, "userId", jsonUserId(userId));
    json_object_object_add(me, "tag", json_object_new_string(tagText));
    json_object_object_add(me, "name", json_object_new_string(account->name));
    json_object_object_add(me, "avatar", json_object_new_string(account->avatar));
    json_object_object_add(me, "elo", json_object_new_int(account->elo));
    return me;
}

static void replyPayload(App *app, ConnId conn, int32_t id, json_object *payload) {
    appReplyOk(app, conn, id, payload);
    json_object_put(payload);
}

/* Giữ cách json-c chuyển giá trị sang chuỗi mà các lệnh auth đang dùng. */
static const char *readAccountText(json_object *payload, const char *key) {
    return json_object_get_string(json_object_object_get(payload, key));
}

/* Dọn trạng thái của tài khoản cũ trước khi dùng cùng socket cho tài khoản mới. */
static void releaseOtherAccount(App *app, ConnId conn, UserId incoming) {
    UserId current = 0;
    if (sessionsUser(app, conn, &current) != OK || current == incoming) return;
    appUserLeave(app, conn, current);
    sessionsLogout(app, conn);
}

static void handleRegister(App *app, ConnId conn, const Envelope *envelope) {
    json_object *payload = envelope->payload;
    const char *email = readAccountText(payload, "email");
    const char *password = readAccountText(payload, "password");
    const char *name = accountsReadName(payload);
    const char *avatar = readAccountText(payload, "avatar");
    if (!accountsValidateEmail(email) || !accountsValidatePassword(password) ||
        !accountsValidateName(name) || !accountsValidateAvatar(avatar)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }

    AccountCreate newAccount;
    memset(&newAccount, 0, sizeof(newAccount));
    snprintf(newAccount.email, sizeof newAccount.email, "%s", email);
    snprintf(newAccount.name, sizeof newAccount.name, "%s", name);
    snprintf(newAccount.avatar, sizeof newAccount.avatar, "%s", avatar);
    if (!hashPassword(password, newAccount.hash)) {
        appReplyStatus(app, conn, envelope->id, STORAGE_ERROR);
        return;
    }

    UserId newUserId = 0;
    /* Store trả BAD_REQUEST cho email đã đăng ký. */
    Status status = storeAccountCreate(app->store, &newAccount, &newUserId);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "userId", jsonUserId(newUserId));
    replyPayload(app, conn, envelope->id, reply);
}

/* Socket mới cần nhận lại trạng thái mà nó đã bỏ lỡ trước LOGIN hoặc RESUME. */
static void syncAfterLogin(App *app, UserId userId) {
    (void)matchesConnected(app->matches, userId, true, appNowMs());
    roomsSyncUser(app, userId);
    queueSyncUser(app, userId);
    socialPresence(app, userId);
}

static void handleLogin(App *app, ConnId conn, const Envelope *envelope) {
    json_object *payload = envelope->payload;
    const char *email = readAccountText(payload, "email");
    const char *password = readAccountText(payload, "password");
    if (!accountsValidateEmail(email) || !accountsValidatePassword(password)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }

    Account account;
    if (storeAccountGet(app->store, email, &account) != OK ||
        !checkPassword(password, account.hash)) {
        appReplyStatus(app, conn, envelope->id, UNAUTHENTICATED);
        return;
    }

    releaseOtherAccount(app, conn, account.id);
    /* Gỡ phiên trước khi đóng socket cũ để giữ ghế và phòng khi chuyển kết nối. */
    ConnId previousConn;
    if (sessionsFindConn(app, account.id, &previousConn) == OK && previousConn.slot != conn.slot) {
        sessionsDisconnect(app, previousConn);
        appCloseSlot(app, (int)previousConn.slot);
    }

    char token[SESSION_TOKEN_SIZE];
    accountsGenerateToken(token);
    /* Không gửi token cho client nếu bảng phiên không nhận nó. */
    if (sessionsBind(app, conn, account.id, token) != OK) {
        appReplyStatus(app, conn, envelope->id, SERVER_FULL);
        return;
    }

    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "token", json_object_new_string(token));
    json_object_object_add(reply, "me", meJson(account.id, &account));
    replyPayload(app, conn, envelope->id, reply);
    syncAfterLogin(app, account.id);
}

static void handleResume(App *app, ConnId conn, const Envelope *envelope) {
    const char *token = readAccountText(envelope->payload, "token");
    if (!token) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }

    /* Token không hợp lệ phải giữ nguyên tài khoản đang dùng socket này. */
    UserId targetUser;
    if (sessionsTokenUser(app, token, &targetUser)) {
        releaseOtherAccount(app, conn, targetUser);
    }
    if (sessionsResume(app, conn, token) != OK) {
        appReplyStatus(app, conn, envelope->id, UNAUTHENTICATED);
        return;
    }

    UserId userId = 0;
    sessionsUser(app, conn, &userId);
    Account account = {0};
    storeAccountGetById(app->store, userId, &account);

    /* Client đã có token dùng để RESUME. */
    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "me", meJson(userId, &account));
    replyPayload(app, conn, envelope->id, reply);
    syncAfterLogin(app, userId);
}

static void handleLogout(App *app, ConnId conn, const Envelope *envelope) {
    UserId userId = 0;
    /* Socket còn gắn phiên để người rời nhận được các thông báo dọn trạng thái. */
    if (sessionsUser(app, conn, &userId) == OK) {
        appUserLeave(app, conn, userId);
    }
    sessionsLogout(app, conn);
    appReplyStatus(app, conn, envelope->id, OK);
}

Status accountsHandle(App *app, ConnId conn, const Envelope *envelope) {
    if (!app || !envelope || !envelope->type) return BAD_REQUEST;

    if (strcmp(envelope->type, "REGISTER") == 0) handleRegister(app, conn, envelope);
    else if (strcmp(envelope->type, "LOGIN") == 0) handleLogin(app, conn, envelope);
    else if (strcmp(envelope->type, "RESUME") == 0) handleResume(app, conn, envelope);
    else if (strcmp(envelope->type, "LOGOUT") == 0) handleLogout(app, conn, envelope);
    else return BAD_REQUEST;
    return OK;
}
