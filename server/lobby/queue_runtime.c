/*
 * Ghép trận tự động: nhận lệnh tìm trận, mở trận khi đủ người và báo cho client.
 *
 *   Bấm tìm trận    queueHandle -> handleQueueJoin -> tryMakeMatches
 *   Mỗi vòng poll   queueCheckWaiting -> nới khoảng ELO -> tryMakeMatches
 *   Thoát hàng chờ  queueLeave (bấm huỷ, đăng xuất hoặc mất kết nối)
 *
 * tryMakeMatches gọi queuePickPlayers (queue.c) để chọn bốn người, rồi roomsMakeMatch để mở trận.
 * Client luôn nhận QUEUE_STATE khi trạng thái chờ của mình thay đổi.
 */
#include "queue_internal.h"
#include "server/app.h"
#include "server/lobby/social.h"
#include "server/auth/accounts.h"
#include "server/core/log.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/lobby/rooms.h"
#include "server/storage/store.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char *const MODE_NAMES[QUEUE_MODE_COUNT] = {"classic", "2v2", "side", "draft"};

/* Chỉ gửi người cùng lượt và số người đang chờ, để không ai biết đối thủ trước khi vào trận.
 * Người đơn và party không ghép với nhau nên chỉ đếm các lượt cùng cỡ. */
static json_object *queueStateJson(App *app, Mode mode, const QueueEntry *entry) {
    const ModeQueue *modeQueue = &app->queue->modes[mode];
    uint64_t nowMs = appNowMs();
    int waiting = 0;
    for (size_t index = 0; index < modeQueue->count; index++) {
        if (modeQueue->entries[index].count == entry->count) waiting += (int)entry->count;
    }
    json_object *payload = json_object_new_object();
    json_object *players = json_object_new_array();
    for (size_t member = 0; member < entry->count; member++) {
        UserId user = entry->users[member];
        Account account = {0};
        /* Giữ ghế trong trạng thái gửi đi ngay cả khi chưa đọc được tên. */
        if (!app->store || storeAccountGetById(app->store, user, &account) != OK) {
            snprintf(account.name, sizeof account.name, "Player%llu", (unsigned long long)user);
        }
        json_object *player = json_object_new_object();
        json_object_object_add(player, "userId", jsonUserId(user));
        json_object_object_add(player, "name", json_object_new_string(account.name));
        json_object_object_add(player, "avatar", json_object_new_string(account.avatar));
        json_object_object_add(player, "elo", json_object_new_int(entry->elo));
        json_object_array_add(players, player);
    }
    json_object_object_add(payload, "mode", json_object_new_string(MODE_NAMES[mode]));
    json_object_object_add(payload, "active", json_object_new_boolean(true));
    json_object_object_add(payload, "players", players);
    json_object_object_add(payload, "waiting", json_object_new_int(waiting));
    json_object_object_add(payload, "elo", json_object_new_int(entry->elo));
    json_object_object_add(payload, "range", entry->range == QUEUE_RANGE_ANY
                                                 ? NULL : json_object_new_int(entry->range));
    json_object_object_add(payload, "waitedMs", json_object_new_uint64(
        nowMs > entry->joinedMs ? nowMs - entry->joinedMs : 0));
    json_object_object_add(payload, "revision", json_object_new_uint64(modeQueue->revision));
    return payload;
}

/* matchId chỉ có khi đã ghép trận, để client phân biệt với thao tác rời hàng. */
static void notifyLeftQueue(App *app, Mode mode, const UserId users[], size_t count,
                            const char *matchId) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "mode", json_object_new_string(MODE_NAMES[mode]));
    json_object_object_add(payload, "active", json_object_new_boolean(false));
    if (matchId) json_object_object_add(payload, "matchId", json_object_new_string(matchId));
    json_object_object_add(payload, "revision",
                           json_object_new_uint64(app->queue->modes[mode].revision));
    for (size_t index = 0; index < count; index++) {
        (void)appPushToUser(app, users[index], "QUEUE_STATE", payload);
    }
    json_object_put(payload);
}

/* only là NULL khi gửi cho mọi lượt, ngược lại chỉ gửi cho các lượt được đánh dấu. */
static void broadcastQueueState(App *app, Mode mode, const bool only[]) {
    const ModeQueue *modeQueue = &app->queue->modes[mode];
    for (size_t index = 0; index < modeQueue->count; index++) {
        const QueueEntry *entry = &modeQueue->entries[index];
        if (only && !only[index]) continue;
        json_object *payload = queueStateJson(app, mode, entry);
        for (size_t member = 0; member < entry->count; member++) {
            (void)appPushToUser(app, entry->users[member], "QUEUE_STATE", payload);
        }
        json_object_put(payload);
    }
}

/* Bốn cách ngồi, mỗi dòng là ghế mới của người 0, 1, 2, 3. Cách nào cũng giữ nguyên đồng đội:
 * 2 vs 2 có đội {0, 2} và {1, 3}, Side to Side có đội {0, 1} và {2, 3}. */
enum { SEAT_ORDER_COUNT = 4 };
static const Seat SEAT_ORDERS[SEAT_ORDER_COUNT][QUEUE_MATCH_SEATS] = {
    {0, 1, 2, 3}, /* Giữ nguyên, người 0 đi trước. */
    {1, 0, 3, 2}, /* Người 1 đi trước. */
    {2, 3, 0, 1}, /* Người 2 đi trước. */
    {3, 2, 1, 0}, /* Người 3 đi trước. */
};

/* Mở trận cho đến khi không còn đủ bốn người phù hợp. Không cần kiểm tra ai đã thoát, vì
 * appUserLeave rút họ khỏi hàng ngay khi đăng xuất hoặc mất kết nối. */
static void tryMakeMatches(App *app, Mode mode, uint64_t nowMs) {
    ModeQueue *modeQueue = &app->queue->modes[mode];
    UserId picked[QUEUE_MATCH_SEATS];
    bool started = false;
    modeQueue->retryPending = false;
    while (queuePickPlayers(app->queue, mode, picked)) {
        /* Ghế 0 luôn đi trước, nên bốc ngẫu nhiên một cách ngồi cho công bằng. */
        UserId seats[QUEUE_MATCH_SEATS];
        uint8_t random;
        appRandomBytes(&random, sizeof random);
        const Seat *newSeats = SEAT_ORDERS[random % SEAT_ORDER_COUNT];
        for (int player = 0; player < QUEUE_MATCH_SEATS; player++) {
            seats[newSeats[player]] = picked[player];
        }
        MatchId matchId = {0};
        if (roomsMakeMatch(app, mode, seats, &matchId) != OK) {
            /* Database bận hoặc hết chỗ mở trận: giữ mọi người trong hàng và thử lại sau. */
            modeQueue->retryPending = true;
            modeQueue->retryAtMs = nowMs + QUEUE_RETRY_MS;
            break;
        }
        logLine("QUEUE", "ghép trận %s %s: UNO#%" PRIu64 ", UNO#%" PRIu64 ", UNO#%" PRIu64
                ", UNO#%" PRIu64, MODE_NAMES[mode], matchId, seats[0], seats[1], seats[2], seats[3]);
        /* Người thứ hai của party đã ra khỏi hàng cùng người thứ nhất. */
        for (int seat = 0; seat < QUEUE_MATCH_SEATS; seat++) {
            queueRemove(app->queue, seats[seat], NULL, NULL);
        }
        notifyLeftQueue(app, mode, seats, QUEUE_MATCH_SEATS, matchId);
        started = true;
    }
    /* Những người còn lại cần biết số người đang chờ đã giảm. */
    if (started) broadcastQueueState(app, mode, NULL);
}

void queueLeave(App *app, UserId user) {
    if (!app || !app->queue) return;
    Mode mode = CLASSIC;
    QueueEntry removed;
    if (!queueRemove(app->queue, user, &mode, &removed)) return;
    /* Một thành viên rời thì cả party mất lượt chờ và cùng nhận cập nhật. */
    notifyLeftQueue(app, mode, removed.users, removed.count, NULL);
    broadcastQueueState(app, mode, NULL);
    if (app->running) {
        for (size_t i = 0; i < removed.count; i++) {
            UserId member = removed.users[i];
            if (member != app->leavingUser) socialBroadcastPresence(app, member);
        }
    }
}

void queueSyncUser(App *app, UserId user) {
    if (!app || !app->queue || user == 0) return;
    for (int mode = 0; mode < QUEUE_MODE_COUNT; mode++) {
        const ModeQueue *modeQueue = &app->queue->modes[mode];
        for (size_t index = 0; index < modeQueue->count; index++) {
            if (!queueEntryHas(&modeQueue->entries[index], user)) continue;
            /* Chỉ socket mới cần nhận lại trạng thái ở revision hiện tại. */
            json_object *state = queueStateJson(app, (Mode)mode, &modeQueue->entries[index]);
            (void)appPushToUser(app, user, "QUEUE_STATE", state);
            json_object_put(state);
            return;
        }
    }
}

void queueCheckWaiting(App *app, uint64_t nowMs) {
    if (!app || !app->queue) return;
    for (int mode = 0; mode < QUEUE_MODE_COUNT; mode++) {
        ModeQueue *modeQueue = &app->queue->modes[mode];
        bool widened[QUEUE_MAX_ENTRIES]; /* Lượt nào vừa được nới thì mới cần báo. */
        if (queueWidenEloRange(app->queue, (Mode)mode, nowMs, widened)) {
            broadcastQueueState(app, (Mode)mode, widened);
            tryMakeMatches(app, (Mode)mode, nowMs);
        } else if (modeQueue->retryPending && nowMs >= modeQueue->retryAtMs) {
            tryMakeMatches(app, (Mode)mode, nowMs);
        }
    }
}

/* QUEUE_JOIN: kiểm tra người gửi và đồng đội, xếp vào hàng chờ rồi thử ghép trận ngay. */
static void handleQueueJoin(App *app, ConnId conn, const Envelope *envelope, UserId user) {
    /* Bước 1. Đọc chế độ chơi. */
    const char *modeName = jsonStringField(envelope->payload, "mode");
    int modeIndex = 0;
    while (modeName && modeIndex < QUEUE_MODE_COUNT && strcmp(modeName, MODE_NAMES[modeIndex])) {
        modeIndex++;
    }
    if (!modeName || modeIndex == QUEUE_MODE_COUNT) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    Mode mode = (Mode)modeIndex;

    /* Bước 2. Lập lượt chờ gồm người gửi, hoặc cả party nếu đang trong party. */
    Status status = OK;
    QueueEntry entry = {.users = {user}, .count = 1, .joinedMs = appNowMs()};
    Party *party = partyFindByUser(app->rooms, user);
    if (party) {
        if (party->mode != mode) status = INVALID_ACTION;
        entry.count = party->memberCount;
        memcpy(entry.users, party->members, entry.count * sizeof entry.users[0]);
    }

    /* Bước 3. Ai cũng phải online và đang rảnh. ELO lấy từ database để client không thể tự khai,
     * party dùng ELO trung bình. */
    for (size_t member = 0; member < entry.count && status == OK; member++) {
        UserId memberId = entry.users[member];
        ConnId memberConn;
        Account account = {0};
        if (sessionsFindConn(app, memberId, &memberConn) != OK ||
            roomsFindByUser(app->rooms, memberId) || matchesContains(app->matches, memberId) ||
            queueContains(app->queue, memberId)) {
            status = BUSY;
        } else {
            status = storeAccountGetById(app->store, memberId, &account);
        }
        entry.elo += account.elo;
    }
    entry.elo /= (int)entry.count;

    /* Bước 4. Vào cuối hàng chờ. */
    if (status == OK) status = queueAdd(app->queue, mode, &entry);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    logLine("QUEUE", "UNO#%" PRIu64 " chờ %s, %zu người, ELO %d", user, MODE_NAMES[mode],
            entry.count, entry.elo);

    /* Bước 5. Báo đã vào hàng trước khi thử ghép, để client không nhận tin ghép trận trước. */
    const ModeQueue *modeQueue = &app->queue->modes[mode];
    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "queue",
                           queueStateJson(app, mode, &modeQueue->entries[modeQueue->count - 1]));
    appReplyOk(app, conn, envelope->id, reply);
    json_object_put(reply);
    broadcastQueueState(app, mode, NULL);

    /* Bước 6. Thử ghép ngay. Ai chưa có trận thì bạn bè thấy họ đang chờ. */
    tryMakeMatches(app, mode, appNowMs());
    for (size_t member = 0; member < entry.count; member++) {
        if (!matchesContains(app->matches, entry.users[member])) {
            socialBroadcastPresence(app, entry.users[member]);
        }
    }
}

Status queueHandle(App *app, ConnId conn, UserId user, const Envelope *envelope) {
    if (strcmp(envelope->type, "QUEUE_JOIN") == 0) {
        handleQueueJoin(app, conn, envelope, user);
        return OK;
    }
    if (strcmp(envelope->type, "QUEUE_LEAVE") == 0) {
        /* Giữ QUEUE_LEAVE lặp lại được, kể cả khi lượt đã rời hàng. */
        queueLeave(app, user);
        appReplyStatus(app, conn, envelope->id, OK);
        return OK;
    }
    appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
    return OK;
}
