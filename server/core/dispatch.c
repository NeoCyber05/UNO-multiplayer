/*
 * Nhận từng lệnh của client và chuyển tới module xử lý.
 *
 *   app_loop.c đọc đủ một frame -> appHandleCommand -> tra bảng COMMANDS -> kiểm tra đăng nhập
 *     -> accounts / rooms / queue / social / matches
 *
 * Thêm lệnh mới: thêm một dòng vào COMMANDS, rồi xử lý lệnh đó trong module tương ứng.
 */

#include "server/app.h"
#include "server/auth/accounts.h"
#include "server/core/log.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include "server/lobby/social.h"
#include "server/storage/store.h"
#include <string.h>

/* Mọi hàm xử lý có chung dạng này để đặt được vào bảng. user bằng 0 nếu không cần đăng nhập. */
typedef Status (*CommandHandler)(App *app, ConnId conn, UserId user, const Envelope *envelope);

typedef struct {
    const char *type;
    bool needsLogin;
    CommandHandler handle;
} Command;

/* PING chỉ cần trả OK. Thời điểm nhận frame đã được appHandleCommand ghi lại. */
static Status handlePing(App *app, ConnId conn, UserId user, const Envelope *envelope) {
    (void)user;
    appReplyStatus(app, conn, envelope->id, OK);
    return OK;
}

/* Bọc accountsHandle cho khớp kiểu CommandHandler, vì các lệnh tài khoản không cần user. */
static Status handleAccount(App *app, ConnId conn, UserId user, const Envelope *envelope) {
    (void)user;
    return accountsHandle(app, conn, envelope);
}

/* Chuyển lệnh trong trận cho module trận rồi trả kết quả về client. */
static Status handleMatch(App *app, ConnId conn, UserId user, const Envelope *envelope) {
    /* matchesHandle có thể phát GAME_STATE trước phản hồi mang id yêu cầu. */
    Status result = matchesHandle(app->matches, user, envelope, appNowMs());
    appReplyStatus(app, conn, envelope->id, result);
    return OK;
}

/* MATCH_LEAVE: bỏ trận và chịu thua, rời phòng rồi trả điểm ELO sau khi bị trừ. */
static Status handleMatchLeave(App *app, ConnId conn, UserId user, const Envelope *envelope) {
    Status result = matchesHandle(app->matches, user, envelope, appNowMs());
    if (result != OK) {
        appReplyStatus(app, conn, envelope->id, result);
        return OK;
    }
    /* Đã thua thì rời luôn phòng của trận để tạo hoặc vào phòng khác được ngay. */
    roomsLeave(app->rooms, user);
    json_object *payload = json_object_new_object();
    Account account;
    if (storeAccountGetById(app->store, user, &account) == OK) {
        json_object_object_add(payload, "elo", json_object_new_int(account.elo));
    }
    appReplyOk(app, conn, envelope->id, payload);
    json_object_put(payload);
    socialBroadcastPresence(app, user);
    return OK;
}

static const Command COMMANDS[] = {
    {"PING", false, handlePing},
    /* Tài khoản: dùng để đăng nhập nên chưa thể đòi đăng nhập. */
    {"REGISTER", false, handleAccount},
    {"LOGIN", false, handleAccount},
    {"RESUME", false, handleAccount},
    {"LOGOUT", false, handleAccount},
    /* Phòng chờ, lời mời và nhóm hai người. */
    {"ROOM_CREATE", true, roomsHandle},
    {"ROOM_JOIN", true, roomsHandle},
    {"ROOM_LEAVE", true, roomsHandle},
    {"ROOM_BOT", true, roomsHandle},
    {"ROOM_KICK", true, roomsHandle},
    {"ROOM_MODE", true, roomsHandle},
    {"ROOM_START", true, roomsHandle},
    {"SEAT_SWAP", true, roomsHandle},
    {"SEAT_SWAP_REPLY", true, roomsHandle},
    {"INVITE_SEND", true, roomsHandle},
    {"INVITE_REPLY", true, roomsHandle},
    {"PARTY_CREATE", true, roomsHandle},
    {"PARTY_LEAVE", true, roomsHandle},
    {"PARTY_KICK", true, roomsHandle},
    /* Hàng chờ ghép trận xếp hạng. */
    {"QUEUE_JOIN", true, queueHandle},
    {"QUEUE_LEAVE", true, queueHandle},
    /* Bạn bè, hồ sơ và bảng xếp hạng. */
    {"FRIEND_LIST", true, socialHandle},
    {"FRIEND_REQUEST", true, socialHandle},
    {"FRIEND_REPLY", true, socialHandle},
    {"FRIEND_REMOVE", true, socialHandle},
    {"PROFILE_GET", true, socialHandle},
    {"PROFILE_UPDATE", true, socialHandle},
    {"LEADERBOARD_GET", true, socialHandle},
    /* Trong trận đấu. */
    {"PLAY", true, handleMatch},
    {"DRAW", true, handleMatch},
    {"PASS", true, handleMatch},
    {"SAY_UNO", true, handleMatch},
    {"DRAFT_PICK", true, handleMatch},
    {"MATCH_LEAVE", true, handleMatchLeave},
    {"CHAT", true, handleMatch},
};

Status appHandleCommand(const Envelope *envelope, void *context) {
    const AppFrameContext *frame = context;
    App *app = frame->app;
    ConnId conn = frame->conn;
    /* Lệnh trước trong cùng lần đọc có thể đã đóng hoặc cấp lại ô này. */
    AppConnSlot *slot = appFindLiveSlot(app, conn);
    if (!slot) return BAD_REQUEST;
    slot->lastFrameMs = appNowMs();

    /* Tra tên lệnh trong bảng COMMANDS. */
    const Command *command = NULL;
    for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; i++) {
        if (strcmp(envelope->type, COMMANDS[i].type) == 0) {
            command = &COMMANDS[i];
            break;
        }
    }
    if (!command) {
        /* Không in nguyên chuỗi lạ do client gửi ra terminal. Client vẫn có thể gửi lệnh tiếp. */
        logLine("RECV", "#%u (lệnh lạ) id=%d", conn.slot, (int)envelope->id);
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return OK;
    }
    /* PING đến đều đặn nên không in để khỏi che các bản tin khác. */
    if (command->handle != handlePing) {
        logLine("RECV", "#%u %s id=%d", conn.slot, envelope->type, (int)envelope->id);
    }

    /* Kiểm tra đăng nhập một lần tại đây, nên các module phía sau nhận sẵn UserId hợp lệ. */
    UserId user = 0;
    if (command->needsLogin && sessionsFindUser(app, conn, &user) != OK) {
        appReplyStatus(app, conn, envelope->id, UNAUTHENTICATED);
        return OK;
    }
    return command->handle(app, conn, user, envelope);
}
