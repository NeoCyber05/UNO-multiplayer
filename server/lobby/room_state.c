#include "rooms_internal.h"
#include "server/app.h"
#include "server/core/util.h"
#include <stdio.h>

/* Payload của ROOM_STATE: toàn bộ phòng và bốn ghế, để client vẽ lại từ đầu. */
static json_object *roomStateJson(const Room *room) {
    static const char *const levelNames[] = {"easy", "normal", "hard"};
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "revision", json_object_new_int64(room->revision));
    json_object_object_add(payload, "roomId", json_object_new_string(room->code));
    json_object_object_add(payload, "code", json_object_new_string(room->code));
    json_object_object_add(payload, "mode", json_object_new_string(roomModeName(room->mode)));
    json_object_object_add(payload, "ranked", json_object_new_boolean(room->ranked));
    json_object_object_add(payload, "hostSeat", json_object_new_int(room->hostSeat));

    json_object *seats = json_object_new_array();
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        const RoomSeat *seat = &room->seats[i];
        /* Ghế trống vẫn chiếm một phần tử null để client giữ đúng số ghế. */
        if (!seat->occupied) {
            json_object_array_add(seats, NULL);
            continue;
        }
        json_object *state = json_object_new_object();
        json_object_object_add(state, "seat", json_object_new_int(i));
        json_object_object_add(state, "isBot", json_object_new_boolean(seat->isBot));
        if (!seat->isBot) json_object_object_add(state, "userId", jsonUserId(seat->userId));
        json_object_object_add(state, "name", json_object_new_string(seat->name));
        json_object_object_add(state, "avatar", json_object_new_string(seat->avatar));
        if (seat->isBot) {
            json_object_object_add(state, "botLevel",
                                   json_object_new_string(levelNames[seat->botLevel]));
        }
        json_object_array_add(seats, state);
    }
    json_object_object_add(payload, "seats", seats);
    return payload;
}

void roomsBroadcastWithRemoved(App *app, const Room *room, UserId removed) {
    json_object *payload = roomStateJson(room);
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        if (room->seats[i].occupied && !room->seats[i].isBot) {
            (void)appPushToUser(app, room->seats[i].userId, "ROOM_STATE", payload);
        }
    }
    /* Ghế đã trống nên gửi riêng cùng bản trạng thái cho người bị mời ra. */
    if (removed) (void)appPushToUser(app, removed, "ROOM_STATE", payload);
    json_object_put(payload);
}

Status roomsBroadcastState(App *app, const Room *room) {
    if (!app || !room) return BAD_REQUEST;
    roomsBroadcastWithRemoved(app, room, 0);
    return OK;
}

void roomsUpdateIdentity(App *app, UserId userId, const char *name, const char *avatar) {
    if (!app || !app->rooms || userId == 0 || !name || !avatar) return;
    Room *room = roomsFindByUser(app->rooms, userId);
    /* Trận đã mở dùng bản sao thông tin ghế; chỉ cập nhật phòng đang chờ. */
    if (!room || room->status != ROOM_STATUS_WAITING) return;
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        RoomSeat *seat = &room->seats[i];
        if (!seat->occupied || seat->isBot || seat->userId != userId) continue;
        snprintf(seat->name, sizeof(seat->name), "%s", name);
        snprintf(seat->avatar, sizeof(seat->avatar), "%s", avatar);
        room->revision++;
        roomsBroadcastState(app, room);
        return;
    }
}

void roomsSyncUser(App *app, UserId user) {
    if (!app || !app->rooms || !user) return;
    Room *room = roomsFindByUser(app->rooms, user);
    if (room) {
        json_object *payload = roomStateJson(room);
        (void)appPushToUser(app, user, "ROOM_STATE", payload);
        json_object_put(payload);
    }
    partySyncUser(app, user);
}
