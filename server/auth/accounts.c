/*
 * Xử lý bốn lệnh tài khoản: REGISTER, LOGIN, RESUME và LOGOUT.
 *
 *   REGISTER -> kiểm tra dữ liệu -> băm mật khẩu -> lưu tài khoản (chưa đăng nhập)
 *   LOGIN    -> so mật khẩu -> đóng socket cũ nếu có -> tạo token -> gắn phiên
 *   RESUME   -> tìm phiên theo token -> chuyển phiên sang socket mới
 *   LOGOUT   -> rời phòng, hàng chờ -> xóa phiên và token
 *
 * Tài khoản nằm trong SQLite (store.c), còn phiên chỉ nằm trong RAM (sessions.c).
 */

#define _POSIX_C_SOURCE 200809L
#include "accounts.h"
#include "server/core/log.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/rooms.h"
#include "server/lobby/social.h"
#include "server/storage/store.h"
#include <crypt.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* Mỗi byte ngẫu nhiên thành hai ký tự hex, nên 64 ký tự cần 32 byte. */
void accountsGenerateToken(char outToken[SESSION_TOKEN_SIZE]) {
    appRandomHex(outToken, (SESSION_TOKEN_SIZE - 1) / 2);
}

/* Băm SHA-512 bằng crypt() với salt cố định. */
static bool hashPassword(const char *password, char outHash[PASSWORD_HASH_SIZE]) {
    const char *hash = crypt(password, "$6$uno_salt$");
    /* crypt() báo lỗi bằng NULL hoặc chuỗi bắt đầu bằng '*', tùy phiên bản thư viện. */
    if (!hash || hash[0] == '*') return false;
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

/* Thông tin của chính người chơi, dùng chung cho phản hồi LOGIN và RESUME. */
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

/* Gửi phản hồi thành công rồi giải phóng payload, nơi gọi không dùng lại nó nữa. */
static void replyAndFree(App *app, ConnId conn, int32_t id, json_object *payload) {
    appReplyOk(app, conn, id, payload);
    json_object_put(payload);
}

/* Giữ cách json-c chuyển giá trị sang chuỗi mà các lệnh auth đang dùng. */
static const char *readAccountText(json_object *payload, const char *key) {
    return json_object_get_string(json_object_object_get(payload, key));
}

/* Dọn trạng thái của tài khoản cũ trước khi dùng cùng socket cho tài khoản mới. */
static void logoutOtherAccount(App *app, ConnId conn, UserId incoming) {
    UserId current = 0;
    if (sessionsFindUser(app, conn, &current) != OK || current == incoming) return;
    appUserLeave(app, conn, current);
    sessionsLogout(app, conn);
}

/* Chỉ tạo tài khoản. Client phải gửi LOGIN sau đó để có phiên. */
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
    /* Chỉ lưu chuỗi băm, không lưu mật khẩu gốc. */
    if (!hashPassword(password, newAccount.hash)) {
        appReplyStatus(app, conn, envelope->id, STORAGE_ERROR);
        return;
    }

    UserId newUserId = 0;
    Status status = storeAccountCreate(app->store, &newAccount, &newUserId);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "userId", jsonUserId(newUserId));
    replyAndFree(app, conn, envelope->id, reply);
}

/* Socket mới cần nhận lại trạng thái mà nó đã bỏ lỡ trước LOGIN hoặc RESUME. */
static void resendStateAfterLogin(App *app, UserId userId) {
    (void)matchesSetConnected(app->matches, userId, true, appNowMs());
    roomsSyncUser(app, userId);
    queueSyncUser(app, userId);
    socialBroadcastPresence(app, userId);
}

/* Mỗi tài khoản chỉ có một phiên: đăng nhập ở máy mới sẽ đóng kết nối ở máy cũ. */
static void handleLogin(App *app, ConnId conn, const Envelope *envelope) {
    json_object *payload = envelope->payload;
    const char *email = readAccountText(payload, "email");
    const char *password = readAccountText(payload, "password");
    if (!accountsValidateEmail(email) || !accountsValidatePassword(password)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }

    Account account;
    /* Sai email và sai mật khẩu trả cùng một lỗi để không lộ email nào đã đăng ký. */
    if (storeAccountGet(app->store, email, &account) != OK ||
        !checkPassword(password, account.hash)) {
        appReplyStatus(app, conn, envelope->id, UNAUTHENTICATED);
        return;
    }

    logoutOtherAccount(app, conn, account.id);
    /* Gỡ phiên trước khi đóng socket cũ để giữ ghế và phòng khi chuyển kết nối. */
    ConnId previousConn;
    if (sessionsFindConn(app, account.id, &previousConn) == OK && previousConn.slot != conn.slot) {
        sessionsDisconnect(app, previousConn);
        appCloseSlot(app, (int)previousConn.slot);
    }

    char token[SESSION_TOKEN_SIZE];
    accountsGenerateToken(token);
    /* Không gửi token cho client nếu bảng phiên không nhận nó. */
    if (sessionsCreate(app, conn, account.id, token) != OK) {
        appReplyStatus(app, conn, envelope->id, SERVER_FULL);
        return;
    }

    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "token", json_object_new_string(token));
    json_object_object_add(reply, "me", meJson(account.id, &account));
    replyAndFree(app, conn, envelope->id, reply);
    logLine("AUTH", "#%u đăng nhập UNO#%" PRIu64 " (%s)", conn.slot, account.id, account.name);
    resendStateAfterLogin(app, account.id);
}

/* Vào lại bằng token sau khi rớt mạng, không cần nhập mật khẩu. */
static void handleResume(App *app, ConnId conn, const Envelope *envelope) {
    const char *token = readAccountText(envelope->payload, "token");
    if (!token) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }

    /* Bước 1. Tìm phiên theo token, kể cả phiên đã ngắt. */
    SessionEntry *session = NULL;
    for (size_t index = 0; index < MAX_SESSIONS; index++) {
        SessionEntry *entry = &app->sessions->entries[index];
        if (entry->inUse && strcmp(entry->token, token) == 0) {
            session = entry;
            break;
        }
    }
    /* Token sai thì dừng tại đây, tài khoản đang dùng socket này được giữ nguyên. */
    if (!session) {
        appReplyStatus(app, conn, envelope->id, UNAUTHENTICATED);
        return;
    }

    /* Bước 2. Chuyển phiên sang socket mới, giữ nguyên token. Socket cũ nếu còn mở sẽ mất phiên. */
    UserId userId = session->userId;
    logoutOtherAccount(app, conn, userId);
    session->connId = conn;
    session->connected = true;

    /* Bước 3. Trả thông tin tài khoản và gửi lại trạng thái phòng, trận đang chơi. */
    Account account = {0};
    storeAccountGetById(app->store, userId, &account);

    /* Client đã có token dùng để RESUME. */
    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "me", meJson(userId, &account));
    replyAndFree(app, conn, envelope->id, reply);
    logLine("AUTH", "#%u khôi phục phiên UNO#%" PRIu64 " (%s)", conn.slot, userId, account.name);
    resendStateAfterLogin(app, userId);
}

/* LOGOUT: rời phòng và hàng chờ rồi xóa phiên. Token cũ không dùng lại được, socket vẫn mở. */
static void handleLogout(App *app, ConnId conn, const Envelope *envelope) {
    UserId userId = 0;
    /* Socket còn gắn phiên để người rời nhận được các thông báo dọn trạng thái. */
    if (sessionsFindUser(app, conn, &userId) == OK) {
        appUserLeave(app, conn, userId);
    }
    sessionsLogout(app, conn);
    appReplyStatus(app, conn, envelope->id, OK);
}

/* Lỗi của từng lệnh đã được gửi cho client, nên lệnh hợp lệ luôn trả OK. */
Status accountsHandle(App *app, ConnId conn, const Envelope *envelope) {
    if (!app || !envelope || !envelope->type) return BAD_REQUEST;

    if (strcmp(envelope->type, "REGISTER") == 0) handleRegister(app, conn, envelope);
    else if (strcmp(envelope->type, "LOGIN") == 0) handleLogin(app, conn, envelope);
    else if (strcmp(envelope->type, "RESUME") == 0) handleResume(app, conn, envelope);
    else if (strcmp(envelope->type, "LOGOUT") == 0) handleLogout(app, conn, envelope);
    else return BAD_REQUEST;
    return OK;
}
