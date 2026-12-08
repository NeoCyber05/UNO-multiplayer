/*
 * "Message handler" của slide Lec04: server đọc loại thông điệp rồi dùng switch
 * để gọi đúng hàm xử lý. Ở đây loại thông điệp là chuỗi "type" của envelope,
 * được commandGroupOf (shared/protocol.c) đổi sang enum CommandGroup.
 */
#define _POSIX_C_SOURCE 200809L
#include "dispatch.h"
#include "server/auth/accounts.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/rooms.h"
#include "server/lobby/social.h"
#include <string.h>
#include <time.h>

enum {
    MS_PER_SECOND = 1000,
    NS_PER_MS = 1000000
};

/* ------------------------------------------------------------------------ */
/* Callback của bộ điều phối trận                                            */
/* ------------------------------------------------------------------------ */

void dispatchMatchPush(void *context, UserId userId, const char *type, json_object *payload) {
    /* Ghế mất kết nối nhận lại trạng thái hiện tại qua RESUME. */
    (void)appPush((App *)context, userId, type, payload);
}

static bool recordInMatch(const App *app, const AppMatchRecord *record) {
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        if (matchesContains(app->matches, record->users[seat])) return true;
    }
    return false;
}

/* Ghi lại ai đang chơi trong phòng để biết cần báo presence cho ai khi trận kết thúc. */
static void recordMatch(App *app, const RoomStart *roomStart) {
    AppMatchRecord *slot = NULL;
    for (int index = 0; index < APP_MATCH_RECORDS && !slot; index++) {
        if (!app->matchRecords[index].active) slot = &app->matchRecords[index];
    }
    /* Nếu hết bản ghi trống, có thể dùng lại bản ghi của trận đã kết thúc. */
    for (int index = 0; index < APP_MATCH_RECORDS && !slot; index++) {
        if (!recordInMatch(app, &app->matchRecords[index])) {
            slot = &app->matchRecords[index];
        }
    }
    if (!slot) return;
    memset(slot, 0, sizeof *slot);
    slot->active = true;
    memcpy(slot->roomId, roomStart->roomId, sizeof slot->roomId);
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        if (!roomStart->players[seat].isBot) slot->users[seat] = roomStart->players[seat].userId;
    }
}

void dispatchMatchEnded(void *context, const char *roomId) {
    App *app = (App *)context;
    /* Bộ điều phối đã nhả trận để các thành viên có thể vào phòng ngay. */
    roomsMatchEnded(app, roomId);
    for (int index = 0; index < APP_MATCH_RECORDS; index++) {
        AppMatchRecord *record = &app->matchRecords[index];
        /* Giữ bản ghi còn tài khoản trong trận vì mã phòng có thể được tái sử dụng. */
        if (!record->active || strcmp(record->roomId, roomId) != 0 ||
            recordInMatch(app, record)) {
            continue;
        }
        record->active = false;
        /* Bỏ qua cập nhật hiện diện nếu máy chủ đang đóng tất cả kết nối. */
        if (!app->running) continue;
        for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
            UserId seated = record->users[seat];
            /* Phiên người đang rời vẫn còn gắn với socket. Đợi appUserLeave
             * ngắt phiên và gửi trạng thái offline để tránh báo online thoáng qua. */
            if (seated && seated != app->leavingUser) socialPresence(app, seated);
        }
    }
}

Status dispatchMatchStart(App *app, const RoomStart *roomStart, MatchId *outMatchId) {
    if (!app || !app->matches) return BUSY;
    Status started = matchesStart(app->matches, roomStart, appNowMs(), outMatchId);
    if (started != OK) return started;
    recordMatch(app, roomStart);
    /* Cả phòng và hàng chờ báo in_match tại đây để bạn bè không nhận tin trùng. */
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        if (!roomStart->players[seat].isBot) socialPresence(app, roomStart->players[seat].userId);
    }
    return OK;
}

/* ------------------------------------------------------------------------ */
/* Hàm xử lý từng nhóm lệnh                                                  */
/* ------------------------------------------------------------------------ */

/* HELLO trả giờ thực để client hiển thị mốc thời gian. Bộ đếm thời hạn nội bộ
 * (appNowMs) dùng CLOCK_MONOTONIC để không nhảy khi hệ thống chỉnh giờ. */
static void replyHello(App *app, ConnId conn, int32_t requestId) {
    struct timespec wallClock;
    if (clock_gettime(CLOCK_REALTIME, &wallClock) != 0) {
        appReplyStatus(app, conn, requestId, BUSY);
        return;
    }
    uint64_t serverTimeMs = (uint64_t)wallClock.tv_sec * MS_PER_SECOND +
                            (uint64_t)(wallClock.tv_nsec / NS_PER_MS);

    json_object *payload = json_object_new_object();
    if (!payload) return;
    json_object_object_add(payload, "serverTimeMs", json_object_new_int64((int64_t)serverTimeMs));
    appReplyOk(app, conn, requestId, payload);
    json_object_put(payload);
}

/* Chấp nhận lời mời vào nhóm có thể đổi cả trạng thái của người mời. */
static void watchInviter(App *app, PresenceWatch *watch, const Envelope *envelope) {
    json_object *idObj = NULL;
    if (!envelope->payload || !json_object_object_get_ex(envelope->payload, "inviteId", &idObj) ||
        !json_object_is_type(idObj, json_type_string)) {
        return;
    }
    const char *inviteId = json_object_get_string(idObj);
    for (int index = 0; index < MAX_INVITES; index++) {
        const Invite *invite = &app->rooms->invites[index];
        if (invite->active && strcmp(invite->inviteId, inviteId) == 0) {
            socialWatchAdd(app, watch, invite->senderId);
            return;
        }
    }
}

/* Bao quanh lệnh phòng hoặc hàng chờ để so trạng thái trước và sau xử lý. */
static Status dispatchWatched(App *app, ConnId conn, const Envelope *envelope, bool roomCommand) {
    PresenceWatch watch;
    UserId actor = 0;
    memset(&watch, 0, sizeof watch);
    if (app->rooms && sessionsUser(app, conn, &actor) == OK && actor != 0) {
        socialWatchBegin(app, &watch, actor);
        if (strcmp(envelope->type, "INVITE_REPLY") == 0) watchInviter(app, &watch, envelope);
    }
    Status result = roomCommand ? roomsHandle(app, conn, envelope)
                                : queueHandle(app, conn, envelope);
    socialWatchEnd(app, &watch);
    return result;
}

/* Lệnh trận dùng danh tính lấy từ phiên đã xác thực, không tin dữ liệu client gửi. */
static Status handleMatchCommand(App *app, ConnId conn, const Envelope *envelope,
                                 uint64_t nowMs) {
    UserId userId = 0;
    if (sessionsUser(app, conn, &userId) != OK) {
        appReplyStatus(app, conn, envelope->id, UNAUTHENTICATED);
        return OK;
    }
    /* matchesHandle có thể gửi GAME_STATE trước phản hồi mang id yêu cầu. */
    Status result = matchesHandle(app->matches, userId, envelope, nowMs);
    appReplyStatus(app, conn, envelope->id, result);
    return OK;
}

/* ------------------------------------------------------------------------ */
/* Điểm vào                                                                  */
/* ------------------------------------------------------------------------ */

Status dispatchRequest(App *app, ConnId conn, const Envelope *envelope, uint64_t nowMs) {
    /* Xử lý lượt hết hạn trước để không nhận lệnh cho lượt đã hết giờ. */
    matchesTick(app->matches, nowMs);

    switch (commandGroupOf(envelope->type)) {
    case COMMAND_HELLO:
        replyHello(app, conn, envelope->id);
        return OK;
    case COMMAND_PING:
        appReplyStatus(app, conn, envelope->id, OK); /* OK với payload {} */
        return OK;
    case COMMAND_ACCOUNT:
        return accountsHandle(app, conn, envelope);
    case COMMAND_ROOM:
        return dispatchWatched(app, conn, envelope, true);
    case COMMAND_QUEUE:
        return dispatchWatched(app, conn, envelope, false);
    case COMMAND_SOCIAL:
        return socialHandle(app, conn, envelope);
    case COMMAND_MATCH:
        return handleMatchCommand(app, conn, envelope, nowMs);
    case COMMAND_UNKNOWN:
    default:
        /* Tên lạ, hoặc TIMEOUT/UNO_PENALTY vốn do server sinh: chỉ trả BAD_REQUEST
         * để client vẫn gửi được lệnh hợp lệ tiếp theo. */
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return OK;
    }
}
