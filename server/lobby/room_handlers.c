#define _POSIX_C_SOURCE 200809L
#include "rooms_internal.h"
#include "server/app.h"
#include "server/lobby/social.h"
#include "server/auth/accounts.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include <stdio.h>
#include <string.h>
#include <strings.h>

void roomReplyError(const RoomRequest *request, Status status, const char *message) {
    appReplyError(request->app, request->conn, request->envelope->id, status, message);
}

void roomReplyOk(const RoomRequest *request, json_object *payload) {
    if (!payload) payload = json_object_new_object();
    if (!payload) return;
    Envelope reply = {request->envelope->id, "OK", payload};
    appSendToConn(request->app, request->conn, &reply);
    json_object_put(payload);
}

Account roomLoadIdentity(App *app, UserId user) {
    Account account = {0};
    if (app->store) storeAccountGetById(app->store, user, &account);
    if (!account.name[0]) {
        snprintf(account.name, sizeof account.name, "Player%llu", (unsigned long long)user);
        strcpy(account.avatar, "fox");
    }
    return account;
}

bool roomRejectIfBusy(const RoomRequest *request) {
    App *app = request->app;
    /* Ghế trong trận còn được giữ. Entry hàng chờ cũng giữ cả thành viên party. */
    if (matchesContains(app->matches, request->user)) {
        roomReplyError(request, BUSY, "User is in a match");
        return true;
    }
    if (queueContains(app->queue, request->user)) {
        roomReplyError(request, BUSY, "User is in matchmaking");
        return true;
    }
    return false;
}

/* Đọc mode dạng số hoặc tên. Thiếu mode thì mặc định CLASSIC, sai thì trả false. */
static bool parseMode(json_object *value, Mode *mode) {
    if (!value) {
        *mode = CLASSIC;
        return true;
    }
    if (json_object_is_type(value, json_type_int)) {
        int number = json_object_get_int(value);
        if (number < CLASSIC || number > DRAFT) return false;
        *mode = (Mode)number;
        return true;
    }
    if (!json_object_is_type(value, json_type_string)) return false;
    const char *text = json_object_get_string(value);
    for (Mode candidate = CLASSIC; candidate <= DRAFT; candidate++) {
        if (strcasecmp(text, roomModeName(candidate)) == 0) {
            *mode = candidate;
            return true;
        }
    }
    if (strcasecmp(text, "two_v_two") != 0) return false;
    *mode = TWO_V_TWO;
    return true;
}

static const char *const BOT_LEVEL_NAMES[] = {"easy", "normal", "hard"};

static bool parseBotLevel(json_object *value, BotLevel *level) {
    if (json_object_is_type(value, json_type_int)) {
        int number = json_object_get_int(value);
        if (number < EASY || number > HARD) return false;
        *level = (BotLevel)number;
        return true;
    }
    if (!json_object_is_type(value, json_type_string)) return false;
    const char *text = json_object_get_string(value);
    for (BotLevel candidate = EASY; candidate <= HARD; candidate++) {
        if (strcasecmp(text, BOT_LEVEL_NAMES[candidate]) == 0) {
            *level = candidate;
            return true;
        }
    }
    if (strcasecmp(text, "medium") != 0) return false;
    *level = NORMAL;
    return true;
}

/* Phần chung của phản hồi tạo phòng và vào phòng. roomId và code là cùng một mã. */
static json_object *roomCodeJson(const char *code) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "roomId", json_object_new_string(code));
    json_object_object_add(payload, "code", json_object_new_string(code));
    return payload;
}

/* Phát ROOM_STATE theo mã. Bỏ qua nếu phòng vừa đóng vì người cuối cùng đã rời. */
static void broadcastRoomByCode(App *app, const char *code) {
    Room *room = roomsFindByCode(app->rooms, code);
    if (room) roomsBroadcastState(app, room);
}

bool roomsWithOthers(Rooms *rooms, UserId user) {
    const Party *party = partyFindByUser(rooms, user);
    if (party && party->memberCount > 1) return true;
    const Room *room = roomsFindByUser(rooms, user);
    if (!room) return false;
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        const RoomSeat *seat = &room->seats[i];
        if (seat->occupied && !seat->isBot && seat->userId != user) return true;
    }
    return false;
}

bool roomLeaveIfAlone(const RoomRequest *request) {
    Rooms *rooms = request->app->rooms;
    if (roomsWithOthers(rooms, request->user)) {
        roomReplyError(request, BUSY, "Already in a room or party");
        return false;
    }
    roomsLeave(rooms, request->user);
    partyLeave(rooms, request->user);
    return true;
}

void roomPushKicked(App *app, UserId user) {
    json_object *payload = json_object_new_object();
    (void)appPushToUser(app, user, "KICKED", payload);
    json_object_put(payload);
}

/* Đổi lỗi vào phòng thành câu thông báo cho người chơi. */
static void replyJoinError(const RoomRequest *request, Status status) {
    switch (status) {
        case BUSY: roomReplyError(request, status, "User already in a room"); break;
        case NOT_FOUND: roomReplyError(request, status, "Room not found"); break;
        case ROOM_FULL: roomReplyError(request, status, "Room is full"); break;
        default: roomReplyError(request, INVALID_ACTION, "Could not join room"); break;
    }
}

Status roomJoinByCode(const RoomRequest *request, const char *code) {
    App *app = request->app;
    /* Xét phòng đích trước, để mã sai không làm mất chỗ đang ngồi. */
    const Room *target = roomsFindByCode(app->rooms, code);
    Status status = OK;
    if (!target) status = NOT_FOUND;
    else if (target == roomsFindByUser(app->rooms, request->user)) status = BUSY;
    else if (target->status != ROOM_STATUS_WAITING || roomIsFull(target)) status = ROOM_FULL;
    if (status != OK) {
        replyJoinError(request, status);
        return status;
    }
    if (!roomLeaveIfAlone(request)) return BUSY;

    Account account = roomLoadIdentity(app, request->user);
    Seat seat = 0;
    status = roomsJoin(app->rooms, request->user, account.name, account.avatar, code, &seat);
    if (status != OK) {
        replyJoinError(request, status);
        return status;
    }
    /* Trạng thái đi trước phản hồi để client đã có phòng khi chuyển trang. */
    broadcastRoomByCode(app, code);
    json_object *payload = roomCodeJson(code);
    json_object_object_add(payload, "seat", json_object_new_int(seat));
    roomReplyOk(request, payload);
    socialBroadcastPresence(app, request->user);
    return OK;
}

/* Đổi lỗi của các lệnh chỉ chủ phòng được dùng thành câu thông báo cho người chơi. */
static void replyHostError(const RoomRequest *request, Status status,
                           const char *forbiddenMessage, const char *failureMessage) {
    if (status == FORBIDDEN) roomReplyError(request, status, forbiddenMessage);
    else if (status == NOT_FOUND) roomReplyError(request, status, "Room not found");
    else roomReplyError(request, INVALID_ACTION, failureMessage);
}

/* ROOM_CREATE: tạo phòng riêng, người gửi làm chủ phòng ở ghế 0. */
static void handleRoomCreate(const RoomRequest *request) {
    if (roomRejectIfBusy(request)) return;
    Mode mode = CLASSIC;
    json_object *modeValue = NULL;
    if (json_object_object_get_ex(request->envelope->payload, "mode", &modeValue)) {
        (void)parseMode(modeValue, &mode);
    }

    Account account = roomLoadIdentity(request->app, request->user);
    char code[ROOM_CODE_SIZE] = {0};
    Status status = roomsCreate(request->app->rooms, request->user, account.name,
                                account.avatar, mode, code);
    if (status != OK) {
        switch (status) {
            case BUSY: roomReplyError(request, status, "User already in a room"); break;
            case SERVER_FULL: roomReplyError(request, status, "Server room capacity reached"); break;
            default: roomReplyError(request, INVALID_ACTION, "Could not create room"); break;
        }
        return;
    }

    /* Mỗi người chỉ ở một phòng hoặc một party. */
    partyLeave(request->app->rooms, request->user);
    /* Trạng thái đi trước phản hồi để client đã có phòng khi chuyển trang. */
    broadcastRoomByCode(request->app, code);
    json_object *payload = roomCodeJson(code);
    json_object_object_add(payload, "mode", json_object_new_string(roomModeName(mode)));
    json_object_object_add(payload, "seat", json_object_new_int(0));
    roomReplyOk(request, payload);
    socialBroadcastPresence(request->app, request->user);
}

/* ROOM_JOIN: vào bằng mã. Phòng và party dùng chung ô nhập mã nên phải thử cả hai. */
static void handleRoomJoin(const RoomRequest *request) {
    json_object *codeValue = NULL;
    if (!json_object_object_get_ex(request->envelope->payload, "code", &codeValue)) {
        roomReplyError(request, BAD_REQUEST, "Room code is required");
        return;
    }
    if (roomRejectIfBusy(request)) return;

    const char *code = json_object_get_string(codeValue);
    Party *party = partyFindByCode(request->app->rooms, code);
    if (party) partyJoinByCode(request, party);
    else (void)roomJoinByCode(request, code);
}

/* ROOM_LEAVE: rời phòng rồi báo cho người còn lại. Không ở phòng nào vẫn trả OK. */
static void handleRoomLeave(const RoomRequest *request) {
    App *app = request->app;
    Room *room = roomsFindByUser(app->rooms, request->user);
    char code[ROOM_CODE_SIZE] = {0};
    if (room) {
        /* roomsLeave có thể xóa phòng, nên lưu mã trước khi rời. */
        strcpy(code, room->code);
        roomsLeave(app->rooms, request->user);
    }
    roomReplyOk(request, NULL);
    if (room) {
        broadcastRoomByCode(app, code);
        socialBroadcastPresence(app, request->user);
    }
}

/* ROOM_MODE: chủ phòng đổi chế độ chơi. */
static void handleRoomMode(const RoomRequest *request) {
    json_object *modeValue = NULL;
    if (!json_object_object_get_ex(request->envelope->payload, "mode", &modeValue)) {
        roomReplyError(request, BAD_REQUEST, "Mode is required");
        return;
    }
    Mode mode = CLASSIC;
    if (!parseMode(modeValue, &mode)) {
        roomReplyError(request, BAD_REQUEST, "Invalid mode");
        return;
    }
    App *app = request->app;
    Status status = roomsSetMode(app->rooms, request->user, mode);
    if (status != OK) {
        replyHostError(request, status, "Only host can change room mode", "Could not set mode");
        return;
    }
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "mode", json_object_new_string(roomModeName(mode)));
    roomReplyOk(request, payload);
    Room *room = roomsFindByUser(app->rooms, request->user);
    if (room) roomsBroadcastState(app, room);
}

/* Đọc số ghế trong lệnh. Trả -1 nếu sai, khi đó đã gửi ERROR và nơi gọi chỉ cần dừng. */
static int requestSeat(const RoomRequest *request, json_object *seatValue) {
    int seat = json_object_get_int(seatValue);
    if (seat >= 0 && seat < ROOM_MAX_SEATS) return seat;
    roomReplyError(request, BAD_REQUEST, "Seat must be between 0 and 3");
    return -1;
}

/* ROOM_BOT: chủ phòng thêm bot vào ghế trống hoặc đổi độ khó của bot đang ngồi. */
static void handleRoomBot(const RoomRequest *request) {
    json_object *seatValue = NULL, *levelValue = NULL;
    json_object *body = request->envelope->payload;
    if (!json_object_object_get_ex(body, "seat", &seatValue) ||
        !json_object_object_get_ex(body, "level", &levelValue)) {
        roomReplyError(request, BAD_REQUEST, "Seat and level are required");
        return;
    }
    int seat = requestSeat(request, seatValue);
    if (seat < 0) return;
    BotLevel level = EASY;
    if (!parseBotLevel(levelValue, &level)) {
        roomReplyError(request, BAD_REQUEST, "Invalid bot level");
        return;
    }

    App *app = request->app;
    Status status = roomsSetBot(app->rooms, request->user, seat, level);
    if (status != OK) {
        replyHostError(request, status, "Only host can configure bots", "Could not configure bot");
        return;
    }
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "seat", json_object_new_int(seat));
    json_object_object_add(payload, "level", json_object_new_string(BOT_LEVEL_NAMES[level]));
    roomReplyOk(request, payload);
    Room *room = roomsFindByUser(app->rooms, request->user);
    if (room) roomsBroadcastState(app, room);
}

/* ROOM_KICK: chủ phòng mời một người ra hoặc bỏ một bot. */
static void handleRoomKick(const RoomRequest *request) {
    json_object *seatValue = NULL;
    if (!json_object_object_get_ex(request->envelope->payload, "seat", &seatValue)) {
        roomReplyError(request, BAD_REQUEST, "Seat is required");
        return;
    }
    int seat = requestSeat(request, seatValue);
    if (seat < 0) return;

    App *app = request->app;
    Room *room = roomsFindByUser(app->rooms, request->user);
    UserId kicked = 0;
    /* Ghi lại người ở ghế để báo sau khi roomsKick dọn ghế. */
    if (room && room->seats[seat].occupied && !room->seats[seat].isBot) {
        kicked = room->seats[seat].userId;
    }
    Status status = roomsKick(app->rooms, request->user, seat);
    if (status != OK) {
        replyHostError(request, status, "Only host can kick members", "Could not kick member");
        return;
    }
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "seat", json_object_new_int(seat));
    roomReplyOk(request, payload);
    room = roomsFindByUser(app->rooms, request->user);
    if (room) roomsBroadcastWithRemoved(app, room, kicked);
    if (kicked) {
        roomPushKicked(app, kicked);
        socialBroadcastPresence(app, kicked);
    }
}

/* ROOM_START: chủ phòng bắt đầu trận khi đủ bốn ghế. */
static void handleRoomStart(const RoomRequest *request) {
    App *app = request->app;
    Room *room = NULL;
    Status status = roomsFindHosted(app->rooms, request->user, &room);
    if (status != OK) {
        replyHostError(request, status, "Only host can start room", "Room not found");
        return;
    }
    status = roomsStart(app, room->code);
    if (status == BUSY) {
        roomReplyError(request, BUSY, "Match engine not available");
    } else if (status != OK) {
        roomReplyError(request, INVALID_ACTION, "Cannot start room: all 4 seats must be filled");
    } else {
        roomReplyOk(request, NULL);
    }
}

Status roomsHandle(App *app, ConnId conn, UserId user, const Envelope *envelope) {
    RoomRequest request = {.app = app, .conn = conn, .envelope = envelope, .user = user};
    static const struct {
        const char *type;
        void (*handle)(const RoomRequest *);
    } commands[] = {
        {"ROOM_CREATE", handleRoomCreate},
        {"ROOM_JOIN", handleRoomJoin},
        {"ROOM_LEAVE", handleRoomLeave},
        {"ROOM_MODE", handleRoomMode},
        {"ROOM_BOT", handleRoomBot},
        {"ROOM_KICK", handleRoomKick},
        {"ROOM_START", handleRoomStart},
        {"SEAT_SWAP", handleSeatSwap},
        {"SEAT_SWAP_REPLY", handleSeatSwapReply},
        {"INVITE_SEND", handleInviteSend},
        {"INVITE_REPLY", handleInviteReply},
        {"PARTY_CREATE", handlePartyCreate},
        {"PARTY_LEAVE", handlePartyLeave},
        {"PARTY_KICK", handlePartyKick},
    };
    for (size_t i = 0; i < sizeof commands / sizeof commands[0]; i++) {
        if (strcmp(envelope->type, commands[i].type) == 0) {
            commands[i].handle(&request);
            return OK;
        }
    }
    roomReplyError(&request, BAD_REQUEST, "Unknown command");
    return OK;
}
