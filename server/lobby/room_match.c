#define _POSIX_C_SOURCE 200809L
#include "rooms_internal.h"
#include "server/app.h"
#include "server/storage/store.h"
#include <stdio.h>
#include <string.h>

Status roomsStart(App *app, const char *roomId) {
    if (!app || !app->rooms || !roomId) return BAD_REQUEST;
    Rooms *rooms = app->rooms;

    Room *room = roomsFindByCode(rooms, roomId);
    if (!room) return NOT_FOUND;

    if (room->status != ROOM_STATUS_WAITING) return INVALID_ACTION;

    /* Sao chép người chơi sau khi đủ ghế để không tạo trận thiếu người. */
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        if (!room->seats[i].occupied) return INVALID_ACTION;
    }

    if (!rooms->onStart) return BUSY;

    RoomStart roomStart;
    memset(&roomStart, 0, sizeof(roomStart));
    strncpy(roomStart.roomId, room->code, sizeof(roomStart.roomId) - 1);
    roomStart.mode = room->mode;
    roomStart.ranked = room->ranked;
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        roomStart.players[i].userId = room->seats[i].userId;
        strncpy(roomStart.players[i].name, room->seats[i].name,
                sizeof(roomStart.players[i].name) - 1);
        strncpy(roomStart.players[i].avatar, room->seats[i].avatar,
                sizeof(roomStart.players[i].avatar) - 1);
        roomStart.players[i].isBot = room->seats[i].isBot;
        roomStart.players[i].botLevel = room->seats[i].botLevel;
    }

    MatchId outMatchId = {0};
    Status status = rooms->onStart(app, &roomStart, &outMatchId);
    if (status != OK) {
        /* Giữ phòng ở trạng thái chờ nếu bộ điều phối không tạo được trận. */
        return status;
    }

    room->status = ROOM_STATUS_IN_MATCH;
    return OK;
}

void roomsDisconnect(App *app, UserId userId) {
    if (!app || !app->rooms || userId == 0) return;
    Rooms *rooms = app->rooms;

    partyLeave(rooms, userId);

    /* Hủy lời mời của cả hai chiều để phiên đã ngắt không vào phòng sau đó. */
    for (int i = 0; i < MAX_INVITES; i++) {
        if (rooms->invites[i].active &&
            (rooms->invites[i].senderId == userId || rooms->invites[i].recipientId == userId)) {
            rooms->invites[i].active = false;
        }
    }

    Room *room = roomsFindByUser(rooms, userId);
    if (room && room->status == ROOM_STATUS_WAITING) {
        char code[ROOM_CODE_SIZE];
        strcpy(code, room->code);
        roomsLeave(rooms, userId);
        Room *after = roomsFindByCode(rooms, code);
        if (after) {
            roomsBroadcastState(app, after);
        }
    }
}

Status roomsMakeMatch(App *app, Mode mode, const UserId users[4], MatchId *outMatchId) {
    if (!app || !app->rooms || !users || !outMatchId) return BAD_REQUEST;
    Rooms *rooms = app->rooms;
    if (!rooms->onStart) return BUSY;
    if (!app->store) return STORAGE_ERROR;

    RoomStart roomStart;
    memset(&roomStart, 0, sizeof(roomStart));
    unsigned serial = (unsigned)(rooms->nextQueueRoom % QUEUE_ROOM_SERIAL_LIMIT);
    snprintf(roomStart.roomId, sizeof(roomStart.roomId), "%c%05u", QUEUE_ROOM_PREFIX, serial);
    roomStart.mode = mode;
    /* Chỉ hàng chờ ghép đủ bốn người thật mới tính xếp hạng. */
    roomStart.ranked = true;
    for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
        if (users[seat] == 0) return BAD_REQUEST;
        Account account;
        Status lookup = storeAccountGetById(app->store, users[seat], &account);
        if (lookup != OK) return lookup;
        PlayerSpec *player = &roomStart.players[seat];
        player->userId = users[seat];
        strncpy(player->name, account.name, sizeof(player->name) - 1);
        strncpy(player->avatar, account.avatar, sizeof(player->avatar) - 1);
    }

    /* Bộ điều phối lưu trận và phát GAME_STATE trước khi báo tạo thành công. */
    Status started = rooms->onStart(app, &roomStart, outMatchId);
    if (started == OK) rooms->nextQueueRoom++;
    return started;
}

void roomsMatchEnded(App *app, const char *roomId) {
    if (!app || !app->rooms || !roomId || roomId[0] == '\0') return;
    Room *room = roomsFindByCode(app->rooms, roomId);
    /* Nếu mọi người rời giữa trận, mã này có thể đã thuộc một phòng chờ mới. */
    if (!room || room->status != ROOM_STATUS_IN_MATCH) return;
    /* Các thành viên đã nhận MATCH_RESULT nên có thể giải phóng toàn bộ ghế. */
    memset(room, 0, sizeof(*room));
}
