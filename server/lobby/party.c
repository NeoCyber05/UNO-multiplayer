#include "rooms_internal.h"
#include "server/app.h"
#include "server/auth/accounts.h"
#include "server/core/json_util.h"
#include "server/lobby/queue.h"
#include "server/lobby/social.h"
#include <string.h>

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

static json_object *partyStateJson(const Party *party) {
    struct json_object *payload = json_object_new_object();
    json_object_object_add(payload, "partyId", json_object_new_int((int)party->partyId));
    json_object_object_add(payload, "leaderId", jsonUserId(party->leaderId));
    json_object_object_add(payload, "revision", json_object_new_int64(party->revision));
    json_object_object_add(payload, "mode", json_object_new_string(roomModeName(party->mode)));

    struct json_object *membersJson = json_object_new_array();
    for (size_t i = 0; i < party->memberCount; i++) {
        json_object_array_add(membersJson, jsonUserId(party->members[i]));
    }
    json_object_object_add(payload, "members", membersJson);
    return payload;
}

void partyBroadcastState(App *app, const Party *party) {
    if (!app || !party) return;

    json_object *payload = partyStateJson(party);
    for (size_t i = 0; i < party->memberCount; i++) {
        (void)appPush(app, party->members[i], "PARTY_STATE", payload);
    }
    json_object_put(payload);
}

void partySyncUser(App *app, UserId user) {
    const Party *party = partyFindByUser(app->rooms, user);
    if (!party) return;
    json_object *payload = partyStateJson(party);
    (void)appPush(app, user, "PARTY_STATE", payload);
    json_object_put(payload);
}

void partyLeave(Rooms *rooms, UserId userId) {
    Party *party = partyFindByUser(rooms, userId);
    if (!party) return;
    /* Nhóm tối đa hai người. Báo giải tán cho thành viên cũ trước khi xóa nhóm. */
    Party dissolved = {.partyId = party->partyId, .mode = party->mode,
                       .revision = party->revision + 1};
    json_object *payload = partyStateJson(&dissolved);
    Envelope push = {1, 0, "PARTY_STATE", payload};
    UserId formerMembers[PARTY_MAX_MEMBERS];
    size_t formerCount = party->memberCount;
    memcpy(formerMembers, party->members, formerCount * sizeof formerMembers[0]);
    for (size_t i = 0; i < formerCount; i++) {
        ConnId conn;
        if (sessionsFindConn(rooms->app, formerMembers[i], &conn) == OK) {
            appSendRoomFrame(rooms->app, conn, &push);
        }
    }
    json_object_put(payload);
    memset(party, 0, sizeof *party);
    if (rooms->app && rooms->app->running) {
        for (size_t i = 0; i < formerCount; i++) {
            if (formerMembers[i] != rooms->app->leavingUser) {
                socialPresence(rooms->app, formerMembers[i]);
            }
        }
    }
}

/* Tạo party lúc chấp nhận để lời mời chờ chưa chiếm chỗ trong mảng party. */
Party *partyAcceptInvite(Rooms *rooms, const Invite *invite, UserId user) {
    Party *party = partyFindByUser(rooms, invite->senderId);
    if (party) {
        party->members[party->memberCount++] = user;
        party->revision++;
        return party;
    }
    for (size_t i = 0; i < MAX_PARTIES; i++) {
        party = &rooms->parties[i];
        if (party->active) continue;
        *party = (Party){.active = true, .partyId = rooms->nextPartyId++,
                         .leaderId = invite->senderId, .members = {invite->senderId, user},
                         .memberCount = 2, .mode = invite->mode, .revision = 1};
        return party;
    }
    return NULL;
}

void handlePartyLeave(const RoomRequest *request) {
    App *app = request->app;
    /* Rút entry khi còn tra được thành viên, để hàng chờ báo cho cả hai. */
    if (partyFindByUser(app->rooms, request->user)) queueUserGone(app, request->user);
    partyLeave(app->rooms, request->user);
    roomReplyOk(request, NULL);
}
