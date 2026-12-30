#define _POSIX_C_SOURCE 200809L
#include "rooms_internal.h"
#include "server/app.h"
#include "server/core/util.h"
#include <stdio.h>

/* Trả số ghế của người chơi, hoặc -1 nếu không ngồi trong phòng này. */
static int seatOfUser(const Room *room, UserId user) {
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        const RoomSeat *seat = &room->seats[i];
        if (seat->occupied && !seat->isBot && seat->userId == user) return i;
    }
    return -1;
}

/* Yêu cầu đang chờ hết ý nghĩa khi đã chuyển ghế. Lần bị từ chối vẫn giữ để không lách được
 * thời gian chờ bằng cách chuyển qua ghế khác. */
static void cancelPendingSwap(RoomSeat *seat) {
    if (!seat->swap.declined) seat->swap = (SwapRequest){0};
}

/* Đặt lại tên bot theo số ghế. Bỏ qua nếu ghế là người thật. */
static void renameBot(RoomSeat *seat, int index) {
    if (seat->isBot) snprintf(seat->name, sizeof seat->name, "Bot %d", index + 1);
}

/* Đổi chỗ hai ghế, hủy yêu cầu đang chờ của cả hai, sửa tên bot và quyền chủ phòng cho khớp. */
static void swapSeats(Room *room, int first, int second) {
    RoomSeat moved = room->seats[first];
    room->seats[first] = room->seats[second];
    room->seats[second] = moved;
    /* Hủy yêu cầu của cả hai, để hai người xin đổi chéo nhau không bị đổi ngược trở lại. */
    cancelPendingSwap(&room->seats[first]);
    cancelPendingSwap(&room->seats[second]);
    /* Tên bot theo số ghế nên phải đổi cùng chỗ mới. */
    renameBot(&room->seats[first], first);
    renameBot(&room->seats[second], second);
    /* Quyền chủ phòng đi theo người, không theo ghế. */
    if (room->hostSeat == first) room->hostSeat = (Seat)second;
    else if (room->hostSeat == second) room->hostSeat = (Seat)first;
    room->revision++;
}

/* Yêu cầu đổi chỗ còn chờ trả lời: chưa bị từ chối, chưa hết hạn và người được hỏi còn trong
 * phòng. */
static bool swapPending(const Room *room, const SwapRequest *swap, uint64_t nowMs) {
    return swap->targetId != 0 && !swap->declined && seatOfUser(room, swap->targetId) >= 0 &&
           nowMs - swap->atMs <= SWAP_TIMEOUT_MS;
}

Status roomsRequestSwap(Rooms *rooms, UserId requesterId, int seat, uint64_t nowMs,
                        UserId *outTarget) {
    if (seat < 0 || seat >= ROOM_MAX_SEATS || !outTarget) return BAD_REQUEST;
    Room *room = roomsFindByUser(rooms, requesterId);
    if (!room) return NOT_FOUND;
    if (room->status != ROOM_STATUS_WAITING) return INVALID_ACTION;
    int mySeat = seatOfUser(room, requesterId);
    if (seat == mySeat) return INVALID_ACTION;

    const RoomSeat *target = &room->seats[seat];
    *outTarget = 0;
    if (!target->occupied || target->isBot) {
        swapSeats(room, mySeat, seat);
        return OK;
    }

    /* Mỗi người chỉ có một yêu cầu chờ trả lời, và không hỏi lại ngay người vừa từ chối. */
    SwapRequest *swap = &room->seats[mySeat].swap;
    bool coolingDown = swap->declined && swap->targetId == target->userId &&
                       nowMs - swap->atMs < SWAP_DECLINE_COOLDOWN_MS;
    if (swapPending(room, swap, nowMs) || coolingDown) return RATE_LIMITED;
    *swap = (SwapRequest){.targetId = target->userId, .atMs = nowMs};
    *outTarget = target->userId;
    return OK;
}

Status roomsAnswerSwap(Rooms *rooms, UserId userId, UserId requesterId, bool accept,
                       uint64_t nowMs) {
    Room *room = roomsFindByUser(rooms, userId);
    if (!room) return NOT_FOUND;
    if (room->status != ROOM_STATUS_WAITING) return INVALID_ACTION;
    int requesterSeat = seatOfUser(room, requesterId);
    if (requesterSeat < 0) return NOT_FOUND;
    SwapRequest *swap = &room->seats[requesterSeat].swap;
    if (swap->targetId != userId || !swapPending(room, swap, nowMs)) return NOT_FOUND;

    if (accept) {
        swapSeats(room, requesterSeat, seatOfUser(room, userId));
    } else {
        swap->declined = true;
        swap->atMs = nowMs;
    }
    return OK;
}

/* Đổi lỗi đổi chỗ thành câu thông báo cho người chơi. */
static void replySwapError(const RoomRequest *request, Status status) {
    const char *message = "Could not swap seats";
    if (status == RATE_LIMITED) message = "Seat swap was requested recently";
    if (status == NOT_FOUND) message = "Seat swap request not found";
    roomReplyError(request, status, message);
}

void handleSeatSwap(const RoomRequest *request) {
    json_object *seatValue = NULL;
    if (!json_object_object_get_ex(request->envelope->payload, "seat", &seatValue)) {
        roomReplyError(request, BAD_REQUEST, "Seat is required");
        return;
    }
    App *app = request->app;
    UserId target = 0;
    Status status = roomsRequestSwap(app->rooms, request->user, json_object_get_int(seatValue),
                                     appNowMs(), &target);
    if (status != OK) {
        replySwapError(request, status);
        return;
    }

    /* pending cho client biết đã đổi xong hay còn phải chờ người kia đồng ý. */
    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "pending", json_object_new_boolean(target != 0));
    roomReplyOk(request, reply);
    if (!target) {
        roomsBroadcastState(app, roomsFindByUser(app->rooms, request->user));
        return;
    }
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "userId", jsonUserId(request->user));
    (void)appPushToUser(app, target, "SEAT_SWAP_REQUEST", payload);
    json_object_put(payload);
}

void handleSeatSwapReply(const RoomRequest *request) {
    json_object *body = request->envelope->payload;
    json_object *userValue = NULL, *acceptValue = NULL;
    if (!json_object_object_get_ex(body, "userId", &userValue) ||
        !json_object_object_get_ex(body, "accept", &acceptValue)) {
        roomReplyError(request, BAD_REQUEST, "userId and accept required");
        return;
    }
    App *app = request->app;
    UserId requester = roomReadUserId(userValue);
    bool accept = json_object_get_boolean(acceptValue);
    Status status = roomsAnswerSwap(app->rooms, request->user, requester, accept, appNowMs());
    if (status != OK) {
        replySwapError(request, status);
        return;
    }
    roomReplyOk(request, NULL);

    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "userId", jsonUserId(request->user));
    json_object_object_add(payload, "accepted", json_object_new_boolean(accept));
    (void)appPushToUser(app, requester, "SEAT_SWAP_RESULT", payload);
    json_object_put(payload);
    if (accept) roomsBroadcastState(app, roomsFindByUser(app->rooms, request->user));
}
