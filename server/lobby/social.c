#include "social_internal.h"
#include "server/auth/accounts.h"
#include "server/core/util.h"
#include "server/lobby/rooms.h"
#include "server/storage/store.h"
#include <stdint.h>
#include <string.h>

enum { DECIMAL_BASE = 10 };

static const char TAG_PREFIX[] = "UNO#";

/* Dùng số thập phân chuẩn của giao thức và giới hạn trong rowid của SQLite. */
static bool parseIdText(const char *text, UserId *outUserId) {
    if (!text || text[0] < '1' || text[0] > '9') return false;
    uint64_t value = 0;
    for (const char *cursor = text; *cursor; cursor++) {
        if (*cursor < '0' || *cursor > '9') return false;
        uint64_t digit = (uint64_t)(*cursor - '0');
        if (value > ((uint64_t)INT64_MAX - digit) / DECIMAL_BASE) return false;
        value = value * DECIMAL_BASE + digit;
    }
    *outUserId = (UserId)value;
    return true;
}

bool socialParseTag(const char *tag, UserId *outUserId) {
    if (!tag || !outUserId) return false;
    size_t prefixLength = sizeof TAG_PREFIX - 1;
    if (strncmp(tag, TAG_PREFIX, prefixLength) != 0) return false;
    return parseIdText(tag + prefixLength, outUserId);
}

/* Ngoài chuỗi ID thập phân, yêu cầu này chấp nhận số nguyên JSON dương. */
static bool parseUserIdValue(json_object *value, UserId *outUserId) {
    if (json_object_is_type(value, json_type_string)) {
        return parseIdText(json_object_get_string(value), outUserId);
    }
    if (json_object_is_type(value, json_type_int)) {
        int64_t number = json_object_get_int64(value);
        if (number <= 0) return false;
        *outUserId = (UserId)number;
        return true;
    }
    return false;
}

/* FRIEND_LIST: trả danh sách bạn bè và lời mời kết bạn. */
static void handleFriendList(App *app, ConnId conn, const Envelope *envelope, UserId me) {
    json_object *state = NULL;
    Status status = socialFriendStateJson(app, me, &state);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    appReplyOk(app, conn, envelope->id, state);
    json_object_put(state);
}

/* FRIEND_REQUEST: gửi lời mời kết bạn theo tag UNO#<id>, rồi cập nhật danh sách của cả hai. */
static void handleFriendRequest(App *app, ConnId conn, const Envelope *envelope, UserId me) {
    UserId target = 0;
    if (!socialParseTag(jsonStringField(envelope->payload, "tag"), &target) || target == me) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    Status status = storeFriendRequest(app->store, me, target);
    appReplyStatus(app, conn, envelope->id, status);
    if (status != OK) return;
    socialPushFriendState(app, me);
    socialPushFriendState(app, target);
}

/* FRIEND_REPLY: đồng ý hoặc từ chối lời mời. requestId chính là id của người gửi lời mời. */
static void handleFriendReply(App *app, ConnId conn, const Envelope *envelope, UserId me) {
    json_object *requestObj = NULL;
    json_object *acceptObj = NULL;
    UserId requester = 0;
    if (!envelope->payload ||
        !json_object_object_get_ex(envelope->payload, "requestId", &requestObj) ||
        !json_object_object_get_ex(envelope->payload, "accept", &acceptObj) ||
        !json_object_is_type(acceptObj, json_type_boolean) ||
        !parseUserIdValue(requestObj, &requester)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    Status status = storeFriendReply(app->store, me, requester,
                                       json_object_get_boolean(acceptObj));
    appReplyStatus(app, conn, envelope->id, status);
    if (status != OK) return;
    socialPushFriendState(app, me);
    socialPushFriendState(app, requester);
}

/* Dùng cho cả xóa bạn và thu hồi lời mời đã gửi. */
static void handleFriendRemove(App *app, ConnId conn, const Envelope *envelope, UserId me) {
    json_object *userObj = NULL;
    UserId target = 0;
    if (!json_object_object_get_ex(envelope->payload, "userId", &userObj) ||
        !parseUserIdValue(userObj, &target)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    Status status = storeFriendRemove(app->store, me, target);
    appReplyStatus(app, conn, envelope->id, status);
    if (status != OK) return;
    socialPushFriendState(app, me);
    socialPushFriendState(app, target);
}

/* Trả OK kèm hồ sơ. Hàm nhận quyền sở hữu profile. */
static void replyProfile(App *app, ConnId conn, int32_t id, json_object *profile) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "profile", profile);
    appReplyOk(app, conn, id, payload);
    json_object_put(payload);
}

/* PROFILE_GET: xem hồ sơ của một người, thiếu userId thì xem của chính mình. */
static void handleProfileGet(App *app, ConnId conn, const Envelope *envelope, UserId me) {
    UserId target = me;
    json_object *userObj = NULL;
    if (envelope->payload && json_object_object_get_ex(envelope->payload, "userId", &userObj) &&
        !parseUserIdValue(userObj, &target)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    json_object *profile = NULL;
    Status status = socialProfileJson(app, target, &profile);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    replyProfile(app, conn, envelope->id, profile);
}

/* Chỉ sửa hồ sơ của tài khoản trong phiên. Trường userId nếu client gửi sẽ bị bỏ qua. */
static void handleProfileUpdate(App *app, ConnId conn, const Envelope *envelope, UserId me) {
    /* Tài khoản cần sửa luôn lấy từ phiên, nên userId trong payload chỉ được trùng người gọi. */
    json_object *userObj = NULL;
    UserId target = 0;
    if (json_object_object_get_ex(envelope->payload, "userId", &userObj)) {
        if (!parseUserIdValue(userObj, &target)) {
            appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
            return;
        }
        if (target != me) {
            appReplyStatus(app, conn, envelope->id, FORBIDDEN);
            return;
        }
    }
    const char *name = accountsReadName(envelope->payload);
    const char *avatar = jsonStringField(envelope->payload, "avatar");
    if (!name || !accountsValidateAvatar(avatar)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    if (!accountsValidateName(name)) {
        /* Đổi avatar vẫn được nếu tài khoản giữ nguyên tên cũ đã lưu. */
        Account account;
        Status status = storeAccountGetById(app->store, me, &account);
        if (status != OK || strcmp(name, account.name) != 0) {
            appReplyStatus(app, conn, envelope->id, status == OK ? BAD_REQUEST : status);
            return;
        }
    }
    Status status = storeProfileUpdate(app->store, me, name, avatar);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }

    /* Danh tính đã lưu phải đến phòng và bạn bè dù đọc lại hồ sơ để trả lời bị lỗi. */
    roomsUpdateIdentity(app, me, name, avatar);
    socialBroadcastPresence(app, me);

    json_object *profile = NULL;
    status = socialProfileJson(app, me, &profile);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    (void)appPushToUser(app, me, "PROFILE_STATE", profile);
    replyProfile(app, conn, envelope->id, profile);
}

/* LEADERBOARD_GET: trả bảng xếp hạng theo ELO. */
static void handleLeaderboard(App *app, ConnId conn, const Envelope *envelope) {
    json_object *entries = NULL;
    Status status = socialLeaderboardJson(app, &entries);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "entries", entries);
    appReplyOk(app, conn, envelope->id, payload);
    json_object_put(payload);
}

Status socialHandle(App *app, ConnId conn, UserId me, const Envelope *envelope) {
    if (strcmp(envelope->type, "FRIEND_LIST") == 0) handleFriendList(app, conn, envelope, me);
    else if (strcmp(envelope->type,
                    "FRIEND_REQUEST") == 0) handleFriendRequest(app, conn, envelope, me);
    else if (strcmp(envelope->type,
                    "FRIEND_REPLY") == 0) handleFriendReply(app, conn, envelope, me);
    else if (strcmp(envelope->type,
                    "FRIEND_REMOVE") == 0) handleFriendRemove(app, conn, envelope, me);
    else if (strcmp(envelope->type, "PROFILE_GET") == 0) handleProfileGet(app, conn, envelope, me);
    else if (strcmp(envelope->type,
                    "PROFILE_UPDATE") == 0) handleProfileUpdate(app, conn, envelope, me);
    else if (strcmp(envelope->type, "LEADERBOARD_GET") == 0) handleLeaderboard(app, conn, envelope);
    else appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
    return OK;
}
