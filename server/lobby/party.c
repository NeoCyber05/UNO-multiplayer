#include "rooms_internal.h"
#include "server/app.h"
#include "server/auth/accounts.h"
#include "server/core/util.h"
#include "server/lobby/queue.h"
#include "server/lobby/social.h"
#include "server/game/match.h"
#include <string.h>
#include <strings.h>

Party *partyFindByUser(Rooms *rooms, UserId userId) {
    if (!rooms || userId == 0) return NULL;
    for (int i = 0; i < MAX_PARTIES; i++) {
        if (rooms->parties[i].active) {
            for (size_t member = 0; member < rooms->parties[i].memberCount; member++) {
                if (rooms->parties[i].members[member] == userId) {
                    return &rooms->parties[i];
                }
            }
        }
    }
    return NULL;
}

Party *partyFindByCode(Rooms *rooms, const char *code) {
    if (!rooms || !code) return NULL;
    for (int i = 0; i < MAX_PARTIES; i++) {
        Party *party = &rooms->parties[i];
        if (party->active && strcasecmp(party->code, code) == 0) return party;
    }
    return NULL;
}

/* Payload của PARTY_STATE. Party không có thành viên nghĩa là người nhận đã rời nhóm. */
static json_object *partyStateJson(App *app, const Party *party) {
    struct json_object *payload = json_object_new_object();
    json_object_object_add(payload, "partyId", json_object_new_int((int)party->partyId));
    json_object_object_add(payload, "leaderId", jsonUserId(party->leaderId));
    json_object_object_add(payload, "revision", json_object_new_int64(party->revision));
    json_object_object_add(payload, "mode", json_object_new_string(roomModeName(party->mode)));
    json_object_object_add(payload, "code", json_object_new_string(party->code));

    struct json_object *membersJson = json_object_new_array();
    for (size_t i = 0; i < party->memberCount; i++) {
        /* Gửi kèm tên và avatar vì người vào bằng mã có thể không nằm trong danh sách bạn bè. */
        Account account = roomLoadIdentity(app, party->members[i]);
        json_object *member = json_object_new_object();
        json_object_object_add(member, "userId", jsonUserId(party->members[i]));
        json_object_object_add(member, "name", json_object_new_string(account.name));
        json_object_object_add(member, "avatar", json_object_new_string(account.avatar));
        json_object_array_add(membersJson, member);
    }
    json_object_object_add(payload, "members", membersJson);
    return payload;
}

void partyBroadcastState(App *app, const Party *party) {
    if (!app || !party) return;

    json_object *payload = partyStateJson(app, party);
    for (size_t i = 0; i < party->memberCount; i++) {
        (void)appPushToUser(app, party->members[i], "PARTY_STATE", payload);
    }
    json_object_put(payload);
}

void partySyncUser(App *app, UserId user) {
    const Party *party = partyFindByUser(app->rooms, user);
    if (!party) return;
    json_object *payload = partyStateJson(app, party);
    (void)appPushToUser(app, user, "PARTY_STATE", payload);
    json_object_put(payload);
}

void partyLeave(Rooms *rooms, UserId userId) {
    Party *party = partyFindByUser(rooms, userId);
    if (!party) return;
    App *app = rooms->app;

    party->revision++;
    if (app) {
        Party left = {.partyId = party->partyId, .mode = party->mode, .revision = party->revision};
        json_object *payload = partyStateJson(app, &left);
        (void)appPushToUser(app, userId, "PARTY_STATE", payload);
        json_object_put(payload);
    }

    /* Nhóm tối đa hai người nên chỉ còn nhiều nhất một người ở lại. */
    UserId remaining = party->members[0] == userId ? party->members[1] : party->members[0];
    if (remaining) {
        party->leaderId = remaining;
        party->members[0] = remaining;
        party->members[1] = 0;
        party->memberCount = 1;
        partyBroadcastState(app, party);
    } else {
        memset(party, 0, sizeof *party);
    }
    if (app && app->running) {
        if (userId != app->leavingUser) socialBroadcastPresence(app, userId);
        if (remaining) socialBroadcastPresence(app, remaining);
    }
}

static Party *partyCreate(Rooms *rooms, UserId leaderId, Mode mode) {
    for (size_t i = 0; i < MAX_PARTIES; i++) {
        Party *party = &rooms->parties[i];
        if (party->active) continue;
        *party = (Party){.partyId = rooms->nextPartyId++, .leaderId = leaderId,
                         .members = {leaderId}, .memberCount = 1, .mode = mode, .revision = 1};
        roomsGenerateCode(rooms, party->code);
        party->active = true;
        return party;
    }
    return NULL;
}

bool partyAddMember(const RoomRequest *request, Party *party) {
    App *app = request->app;
    if (party->memberCount >= PARTY_MAX_MEMBERS) {
        roomReplyError(request, ROOM_FULL, "Party is full");
        return false;
    }
    /* Trưởng nhóm đang tìm trận hoặc đang chơi thì lượt đó đã chốt số người. */
    if (queueContains(app->queue, party->leaderId) ||
        matchesContains(app->matches, party->leaderId)) {
        roomReplyError(request, BUSY, "Party is in matchmaking or a match");
        return false;
    }
    if (!roomLeaveIfAlone(request)) return false;
    party->members[party->memberCount++] = request->user;
    party->revision++;
    partyBroadcastState(app, party);
    return true;
}

/* Trả OK kèm mã nhóm, dùng chung cho lúc tạo nhóm và lúc vào bằng mã. */
static void replyParty(const RoomRequest *request, const Party *party) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "partyId", json_object_new_int((int)party->partyId));
    json_object_object_add(payload, "mode", json_object_new_string(roomModeName(party->mode)));
    json_object_object_add(payload, "code", json_object_new_string(party->code));
    roomReplyOk(request, payload);
}

void partyJoinByCode(const RoomRequest *request, Party *party) {
    if (partyFindByUser(request->app->rooms, request->user) == party) {
        roomReplyError(request, BUSY, "Already in this party");
        return;
    }
    if (!partyAddMember(request, party)) return;
    replyParty(request, party);
    socialBroadcastPresence(request->app, party->leaderId);
    socialBroadcastPresence(request->app, request->user);
}

void handlePartyCreate(const RoomRequest *request) {
    App *app = request->app;
    Mode mode = TWO_V_TWO;
    if (!partyParseMode(request->envelope->payload, &mode)) {
        roomReplyError(request, BAD_REQUEST, "Party mode must be 2v2 or side");
        return;
    }
    if (roomRejectIfBusy(request)) return;
    /* Sau trận, hai người vẫn chung nhóm nên quay về phòng cũ thay vì tạo nhóm mới. */
    Party *party = partyFindByUser(app->rooms, request->user);
    if (!party || party->mode != mode) {
        if (!roomLeaveIfAlone(request)) return;
        party = partyCreate(app->rooms, request->user, mode);
        if (!party) {
            roomReplyError(request, SERVER_FULL, "Server party capacity reached");
            return;
        }
    }
    /* Trạng thái đi trước phản hồi để client đã có phòng khi chuyển trang. */
    partyBroadcastState(app, party);
    replyParty(request, party);
    socialBroadcastPresence(app, request->user);
}

void handlePartyLeave(const RoomRequest *request) {
    App *app = request->app;
    /* Rút entry khi còn tra được thành viên, để hàng chờ báo cho cả hai. */
    if (partyFindByUser(app->rooms, request->user)) queueLeave(app, request->user);
    partyLeave(app->rooms, request->user);
    roomReplyOk(request, NULL);
}

void handlePartyKick(const RoomRequest *request) {
    App *app = request->app;
    Party *party = partyFindByUser(app->rooms, request->user);
    if (!party || party->memberCount < PARTY_MAX_MEMBERS) {
        roomReplyError(request, NOT_FOUND, "No teammate to remove");
        return;
    }
    if (party->leaderId != request->user) {
        roomReplyError(request, FORBIDDEN, "Only the leader can remove a teammate");
        return;
    }
    if (roomRejectIfBusy(request)) return;
    UserId kicked = party->members[0] == request->user ? party->members[1] : party->members[0];
    partyLeave(app->rooms, kicked);
    roomPushKicked(app, kicked);
    roomReplyOk(request, NULL);
}
