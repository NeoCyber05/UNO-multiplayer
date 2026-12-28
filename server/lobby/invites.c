#define _POSIX_C_SOURCE 200809L
#include "rooms_internal.h"
#include "server/app.h"
#include "server/lobby/social.h"
#include "server/auth/accounts.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/lobby/queue.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

static bool invitePending(const Invite *invite, uint64_t nowMs) {
    bool expired = nowMs > invite->createdAtMs &&
                   nowMs - invite->createdAtMs > INVITE_TIMEOUT_MS;
    return invite->active && !expired;
}

static bool inviteCoolingDown(const Invite *invite, uint64_t nowMs) {
    return invite->declinedAtMs != 0 &&
           nowMs - invite->declinedAtMs < INVITE_DECLINE_COOLDOWN_MS;
}

static Invite *availableInviteSlot(Rooms *rooms, uint64_t nowMs) {
    for (size_t i = 0; i < MAX_INVITES; i++) {
        Invite *invite = &rooms->invites[i];
        if (!invitePending(invite, nowMs) && !inviteCoolingDown(invite, nowMs)) return invite;
    }
    return NULL;
}

bool roomsInviteBlocked(const Rooms *rooms, UserId senderId, UserId recipientId, uint64_t nowMs) {
    for (size_t i = 0; i < MAX_INVITES; i++) {
        const Invite *invite = &rooms->invites[i];
        if (invite->senderId != senderId || invite->recipientId != recipientId) continue;
        if (invitePending(invite, nowMs) || inviteCoolingDown(invite, nowMs)) return true;
    }
    return false;
}

Invite *roomsInviteCreate(Rooms *rooms, UserId senderId, UserId recipientId, bool isParty,
                          Mode mode, const char *roomCode) {
    uint64_t nowMs = appNowMs();
    Invite *invite = availableInviteSlot(rooms, nowMs);
    if (!invite) return NULL;

    memset(invite, 0, sizeof *invite);
    invite->active = true;
    /* ID khó đoán và độc lập với mã phòng có thể chia sẻ. */
    appRandomHex(invite->inviteId, 16);
    invite->senderId = senderId;
    invite->recipientId = recipientId;
    invite->isParty = isParty;
    invite->mode = mode;
    if (roomCode) snprintf(invite->roomCode, sizeof invite->roomCode, "%s", roomCode);
    invite->createdAtMs = nowMs;
    return invite;
}

Invite *roomsFindInvite(Rooms *rooms, const char *inviteId) {
    if (!rooms || !inviteId) return NULL;
    for (size_t i = 0; i < MAX_INVITES; i++) {
        Invite *invite = &rooms->invites[i];
        if (invite->active && strcmp(invite->inviteId, inviteId) == 0) return invite;
    }
    return NULL;
}

static bool parsePartyMode(json_object *payload, Mode *mode) {
    /* Party chỉ ghép ở hai mode đánh đội, nên yêu cầu đúng tên mode. */
    const char *name = jsonStringField(payload, "mode");
    if (!name) return false;
    if (strcmp(name, roomModeName(TWO_V_TWO)) == 0) {
        *mode = TWO_V_TWO;
        return true;
    }
    if (strcmp(name, roomModeName(SIDE)) != 0) return false;
    *mode = SIDE;
    return true;
}

static UserId inviteTarget(json_object *value) {
    if (json_object_is_type(value, json_type_string)) {
        return (UserId)strtoull(json_object_get_string(value), NULL, 10);
    }
    if (json_object_is_type(value, json_type_int)) {
        return (UserId)json_object_get_int64(value);
    }
    return 0;
}

typedef struct {
    UserId user;
    bool isParty;
    Mode mode;
    ConnId conn;
    char roomCode[ROOM_CODE_SIZE];
} InviteTarget;

/* Mỗi người chỉ ở một phòng hoặc một party, nên nhận lời mời mới sẽ làm lệch chỗ đang ngồi. */
static bool inRoomOrParty(Rooms *rooms, UserId user) {
    return roomsFindByUser(rooms, user) || partyFindByUser(rooms, user);
}

static bool checkInviteParty(const RoomRequest *request) {
    Rooms *rooms = request->app->rooms;
    Party *party = partyFindByUser(rooms, request->user);
    if (party && party->memberCount >= PARTY_MAX_MEMBERS) {
        roomReplyError(request, BUSY, "Party is full");
        return false;
    }
    return true;
}

static bool checkInviteRoom(const RoomRequest *request, InviteTarget *target) {
    Rooms *rooms = request->app->rooms;
    Room *room = roomsFindByUser(rooms, request->user);
    if (!room) {
        roomReplyError(request, INVALID_ACTION, "You are not in a room");
        return false;
    }
    int occupiedSeats = 0;
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        if (room->seats[i].occupied) occupiedSeats++;
    }
    if (occupiedSeats >= ROOM_MAX_SEATS) {
        roomReplyError(request, ROOM_FULL, "Room is full");
        return false;
    }
    strcpy(target->roomCode, room->code);
    return true;
}

static bool readInviteTarget(const RoomRequest *request, InviteTarget *target) {
    json_object *body = request->envelope->payload;
    json_object *userValue = NULL, *kindValue = NULL;
    if (!json_object_object_get_ex(body, "userId", &userValue) ||
        !json_object_object_get_ex(body, "kind", &kindValue)) {
        roomReplyError(request, BAD_REQUEST, "userId and kind required");
        return false;
    }

    target->user = inviteTarget(userValue);
    if (!target->user || target->user == request->user) {
        roomReplyError(request, BAD_REQUEST, "Invalid target user");
        return false;
    }
    const char *kind = json_object_get_string(kindValue);
    target->isParty = kind && strcasecmp(kind, "party") == 0;
    if (!kind || (!target->isParty && strcasecmp(kind, "room") != 0)) {
        roomReplyError(request, BAD_REQUEST, "Kind must be room or party");
        return false;
    }
    if (target->isParty && !parsePartyMode(body, &target->mode)) {
        roomReplyError(request, BAD_REQUEST, "Party mode must be 2v2 or side");
        return false;
    }
    if (sessionsFindConn(request->app, target->user, &target->conn) != OK) {
        roomReplyError(request, NOT_FOUND, "User is offline");
        return false;
    }
    App *app = request->app;
    if (matchesContains(app->matches, target->user) || queueContains(app->queue, target->user)) {
        roomReplyError(request, BUSY, "Target user is in a match or matchmaking");
        return false;
    }
    if (inRoomOrParty(app->rooms, target->user)) {
        roomReplyError(request, BUSY, "Target user is already in a room or party");
        return false;
    }
    if (roomsInviteBlocked(app->rooms, request->user, target->user, appNowMs())) {
        roomReplyError(request, RATE_LIMITED, "This user was invited recently");
        return false;
    }
    return target->isParty ? checkInviteParty(request) : checkInviteRoom(request, target);
}

static void pushInvite(const RoomRequest *request, const InviteTarget *target,
                       const Invite *invite) {
    Account sender = roomLoadIdentity(request->app, request->user);
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "inviteId", json_object_new_string(invite->inviteId));
    json_object_object_add(payload, "senderId", jsonUserId(request->user));
    json_object_object_add(payload, "senderName", json_object_new_string(sender.name));
    json_object_object_add(payload, "kind", json_object_new_string(invite->isParty ? "party" : "room"));
    if (target->roomCode[0]) {
        json_object_object_add(payload, "roomId", json_object_new_string(target->roomCode));
    }
    if (target->isParty) {
        json_object_object_add(payload, "mode", json_object_new_string(roomModeName(invite->mode)));
    }
    Envelope push = {0, "INVITE", payload};
    appSendRoomFrame(request->app, target->conn, &push);
    json_object_put(payload);
}

/* Người mời đã ngắt kết nối thì không cần báo, nên bỏ qua lỗi gửi. */
static void pushInviteResult(App *app, const Invite *invite, bool accepted) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "inviteId", json_object_new_string(invite->inviteId));
    json_object_object_add(payload, "accepted", json_object_new_boolean(accepted));
    (void)appPush(app, invite->senderId, "INVITE_RESULT", payload);
    json_object_put(payload);
}

void handleInviteSend(const RoomRequest *request) {
    InviteTarget target = {.mode = TWO_V_TWO};
    if (!readInviteTarget(request, &target)) return;

    Invite *invite = roomsInviteCreate(request->app->rooms, request->user, target.user,
                                       target.isParty, target.mode, target.roomCode);
    if (!invite) {
        roomReplyError(request, SERVER_FULL, "Too many active invites");
        return;
    }
    pushInvite(request, &target, invite);

    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "inviteId", json_object_new_string(invite->inviteId));
    roomReplyOk(request, reply);
}

static void acceptRoomInvite(const RoomRequest *request, Invite *invite) {
    App *app = request->app;
    if (inRoomOrParty(app->rooms, request->user)) {
        roomReplyError(request, BUSY, "Already in a room or party");
        return;
    }

    Account account = roomLoadIdentity(app, request->user);
    Seat seat = 0;
    Status status = roomsJoin(app->rooms, request->user, account.name, account.avatar,
                              invite->roomCode, &seat);
    /* Người bận có thể dùng lại lời mời. Phòng mất hoặc đầy thì kết thúc lời mời. */
    if (status != BUSY) invite->active = false;
    if (status != OK) {
        roomReplyJoinError(request, status, "Already in a room");
        return;
    }
    roomReplyJoined(request, invite->roomCode, seat);
    pushInviteResult(app, invite, true);
}

static void acceptPartyInvite(const RoomRequest *request, Invite *invite) {
    App *app = request->app;
    if (inRoomOrParty(app->rooms, request->user)) {
        roomReplyError(request, BUSY, "Already in a room or party");
        return;
    }
    const Party *existing = partyFindByUser(app->rooms, invite->senderId);
    invite->active = false;
    if (existing && existing->memberCount >= PARTY_MAX_MEMBERS) {
        roomReplyError(request, BUSY, "Party is full");
        return;
    }
    Party *party = partyAcceptInvite(app->rooms, invite, request->user);
    roomReplyOk(request, NULL);
    pushInviteResult(app, invite, true);
    partyBroadcastState(app, party);
    socialPresence(app, invite->senderId);
    socialPresence(app, request->user);
}

void handleInviteReply(const RoomRequest *request) {
    json_object *body = request->envelope->payload;
    json_object *idValue = NULL, *acceptValue = NULL;
    if (!json_object_object_get_ex(body, "inviteId", &idValue) ||
        !json_object_object_get_ex(body, "accept", &acceptValue)) {
        roomReplyError(request, BAD_REQUEST, "inviteId and accept required");
        return;
    }
    App *app = request->app;
    Invite *invite = roomsFindInvite(app->rooms, json_object_get_string(idValue));
    if (!invite || invite->recipientId != request->user) {
        roomReplyError(request, NOT_FOUND, "Invite not found");
        return;
    }
    if (appNowMs() - invite->createdAtMs > INVITE_TIMEOUT_MS) {
        invite->active = false;
        roomReplyError(request, NOT_FOUND, "Invite has expired");
        return;
    }
    if (!json_object_get_boolean(acceptValue)) {
        invite->active = false;
        invite->declinedAtMs = appNowMs();
        roomReplyOk(request, NULL);
        pushInviteResult(app, invite, false);
        return;
    }

    /* Lời mời còn hiệu lực nếu người nhận có thể thử lại sau trận hoặc hàng chờ. */
    if (roomRejectUnavailable(request)) return;
    if (invite->isParty && queueContains(app->queue, invite->senderId)) {
        roomReplyError(request, BUSY, "Inviter is in matchmaking");
        return;
    }
    if (invite->isParty) acceptPartyInvite(request, invite);
    else acceptRoomInvite(request, invite);
}
