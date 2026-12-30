#include "queue_internal.h"
#include "server/app.h"
#include "server/lobby/social.h"
#include "server/auth/accounts.h"
#include "server/core/util.h"
#include "server/game/match.h"
#include "server/lobby/rooms.h"
#include "server/storage/store.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char *const MODE_NAMES[QUEUE_MODE_COUNT] = {"classic", "2v2", "side", "draft"};

/* Một người chơi trong QUEUE_STATE. elo là điểm của cả lượt chờ, với party là điểm trung bình. */
static json_object *playerJson(App *app, UserId user, int elo) {
    Account account;
    memset(&account, 0, sizeof account);
    json_object *player = json_object_new_object();
    json_object_object_add(player, "userId", jsonUserId(user));
    /* Giữ ghế trong trạng thái gửi đi ngay cả khi chưa đọc được tên. */
    if (!app->store || storeAccountGetById(app->store, user, &account) != OK) {
        snprintf(account.name, sizeof account.name, "Player%llu", (unsigned long long)user);
    }
    json_object_object_add(player, "name", json_object_new_string(account.name));
    json_object_object_add(player, "avatar", json_object_new_string(account.avatar));
    json_object_object_add(player, "elo", json_object_new_int(elo));
    return player;
}

/* Chỉ gửi người cùng lượt và số người đang chờ, để không ai biết đối thủ trước khi vào trận.
 * Người đơn và party không ghép với nhau nên chỉ đếm các lượt cùng cỡ. */
static json_object *activeStateJson(App *app, Mode mode, const QueueEntry *entry) {
    const ModeQueue *modeQueue = &app->queue->modes[mode];
    uint64_t nowMs = appNowMs();
    int waiting = 0;
    for (size_t index = 0; index < modeQueue->count; index++) {
        if (modeQueue->entries[index].count == entry->count) waiting += (int)entry->count;
    }
    json_object *payload = json_object_new_object();
    json_object *players = json_object_new_array();
    for (size_t member = 0; member < entry->count; member++) {
        json_object_array_add(players, playerJson(app, entry->users[member], entry->elo));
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
static void notifyInactive(App *app, Mode mode, const UserId users[], size_t count,
                            const char *matchId) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "mode", json_object_new_string(MODE_NAMES[mode]));
    json_object_object_add(payload, "active", json_object_new_boolean(false));
    if (matchId) json_object_object_add(payload, "matchId", json_object_new_string(matchId));
    json_object_object_add(payload, "revision",
                           json_object_new_uint64(app->queue->modes[mode].revision));
    for (size_t index = 0; index < count; index++) {
        (void)appPush(app, users[index], "QUEUE_STATE", payload);
    }
    json_object_put(payload);
}

/* only là NULL khi gửi cho mọi lượt, ngược lại chỉ gửi cho các lượt được đánh dấu. */
static void broadcastMode(App *app, Mode mode, const bool only[]) {
    const ModeQueue *modeQueue = &app->queue->modes[mode];
    for (size_t index = 0; index < modeQueue->count; index++) {
        const QueueEntry *entry = &modeQueue->entries[index];
        if (only && !only[index]) continue;
        json_object *payload = activeStateJson(app, mode, entry);
        for (size_t member = 0; member < entry->count; member++) {
            (void)appPush(app, entry->users[member], "QUEUE_STATE", payload);
        }
        json_object_put(payload);
    }
}

/* Tài khoản đang có phiên gắn với một kết nối. */
static bool isOnline(App *app, UserId user) {
    ConnId conn;
    return sessionsFindConn(app, user, &conn) == OK;
}

/* LOGOUT có thể giữ socket mở nhưng tài khoản đã mất phiên. */
static UserId firstOfflineUser(App *app, const UserId users[], size_t count) {
    for (size_t index = 0; index < count; index++) {
        if (!isOnline(app, users[index])) return users[index];
    }
    return 0;
}

/* Giữ nguyên lượt chờ để thử lại nếu cơ sở dữ liệu bận hoặc hết chỗ mở trận. */
static void tryStart(App *app, Mode mode, uint64_t nowMs) {
    ModeQueue *modeQueue = &app->queue->modes[mode];
    UserId seats[QUEUE_MATCH_SEATS];
    size_t picked[QUEUE_MATCH_SEATS];
    size_t pickedCount = 0;
    bool started = false;
    modeQueue->retryPending = false;
    while (queuePick(app->queue, mode, seats, picked, &pickedCount)) {
        /* LOGOUT trong cùng vòng poll có thể xảy ra trước khi queueTick dọn hàng. */
        UserId offline = firstOfflineUser(app, seats, QUEUE_MATCH_SEATS);
        if (offline) {
            queueUserGone(app, offline);
            continue;
        }
        MatchId matchId = {0};
        if (roomsMakeMatch(app, mode, seats, &matchId) != OK) {
            modeQueue->retryPending = true;
            modeQueue->retryAtMs = nowMs + QUEUE_RETRY_MS;
            break;
        }
        logLine("QUEUE", "ghép trận %s %s: UNO#%" PRIu64 ", UNO#%" PRIu64 ", UNO#%" PRIu64
                ", UNO#%" PRIu64, MODE_NAMES[mode], matchId, seats[0], seats[1], seats[2], seats[3]);
        queueTake(app->queue, mode, picked, pickedCount);
        notifyInactive(app, mode, seats, QUEUE_MATCH_SEATS, matchId);
        started = true;
    }
    if (started) broadcastMode(app, mode, NULL);
}

void queueUserGone(App *app, UserId user) {
    if (!app || !app->queue) return;
    Mode mode = CLASSIC;
    QueueEntry removed;
    if (!queueRemove(app->queue, user, &mode, &removed)) return;
    /* Một thành viên rời thì cả party mất lượt chờ và cùng nhận cập nhật. */
    notifyInactive(app, mode, removed.users, removed.count, NULL);
    broadcastMode(app, mode, NULL);
    if (app->running) {
        for (size_t i = 0; i < removed.count; i++) {
            if (removed.users[i] != app->leavingUser) socialPresence(app, removed.users[i]);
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
            json_object *state = activeStateJson(app, (Mode)mode, &modeQueue->entries[index]);
            (void)appPush(app, user, "QUEUE_STATE", state);
            json_object_put(state);
            return;
        }
    }
}

void queueTick(App *app, uint64_t nowMs) {
    if (!app || !app->queue) return;
    for (int mode = 0; mode < QUEUE_MODE_COUNT; mode++) {
        ModeQueue *modeQueue = &app->queue->modes[mode];
        size_t index = 0;
        while (index < modeQueue->count) {
            const QueueEntry *entry = &modeQueue->entries[index];
            UserId offline = firstOfflineUser(app, entry->users, entry->count);
            /* Xóa lượt chờ dồn phần tử tiếp theo vào đúng vị trí đang xét. */
            if (offline) queueUserGone(app, offline);
            else index++;
        }
        bool widened[QUEUE_MAX_ENTRIES];
        if (queueWiden(app->queue, (Mode)mode, nowMs, widened)) {
            broadcastMode(app, (Mode)mode, widened);
            tryStart(app, (Mode)mode, nowMs);
        } else if (modeQueue->retryPending && nowMs >= modeQueue->retryAtMs) {
            tryStart(app, (Mode)mode, nowMs);
        }
    }
}

/* QUEUE_JOIN: kiểm tra người gửi và đồng đội, xếp vào hàng chờ rồi thử ghép trận ngay. */
static void handleJoin(App *app, ConnId conn, const Envelope *envelope, UserId user) {
    const char *modeName = jsonStringField(envelope->payload, "mode");
    int modeIndex = 0;
    while (modeName && modeIndex < QUEUE_MODE_COUNT &&
           strcmp(modeName, MODE_NAMES[modeIndex]) != 0) {
        modeIndex++;
    }
    if (!modeName || modeIndex == QUEUE_MODE_COUNT) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    Mode mode = (Mode)modeIndex;

    /* Lấy thành viên party và ELO từ server để người gửi không thể tự khai. */
    QueueEntry entry = {0};
    const Party *party = partyFindByUser(app->rooms, user);
    if (party) {
        if (party->mode != mode) {
            appReplyStatus(app, conn, envelope->id, INVALID_ACTION);
            return;
        }
        entry.count = party->memberCount;
        memcpy(entry.users, party->members, entry.count * sizeof entry.users[0]);
    } else {
        entry.users[0] = user;
        entry.count = 1;
    }
    Status status;
    for (size_t i = 0; i < entry.count; i++) {
        UserId member = entry.users[i];
        /* Chỉ tài khoản có phiên và chưa tham gia phòng, trận hay hàng chờ mới được ghép. */
        if (!isOnline(app, member) || roomsFindByUser(app->rooms, member) ||
            matchesContains(app->matches, member) || queueContains(app->queue, member)) {
            appReplyStatus(app, conn, envelope->id, BUSY);
            return;
        }
        Account account;
        status = storeAccountGetById(app->store, member, &account);
        if (status != OK) {
            appReplyStatus(app, conn, envelope->id, status);
            return;
        }
        entry.elo += account.elo;
    }
    entry.elo /= (int)entry.count;
    entry.joinedMs = appNowMs();

    status = queueAdd(app->queue, mode, &entry);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    logLine("QUEUE", "UNO#%" PRIu64 " chờ %s, %zu người, ELO %d", user, MODE_NAMES[mode],
            entry.count, entry.elo);
    /* Client phải thấy active:true trước thông báo ghép trận có revision cao hơn. */
    const ModeQueue *modeQueue = &app->queue->modes[mode];
    json_object *state = activeStateJson(app, mode, &modeQueue->entries[modeQueue->count - 1]);
    json_object *reply = json_object_new_object();
    json_object_object_add(reply, "queue", state);
    appReplyOk(app, conn, envelope->id, reply);
    json_object_put(reply);
    broadcastMode(app, mode, NULL);
    tryStart(app, mode, appNowMs());
    for (size_t i = 0; i < entry.count; i++) {
        if (!matchesContains(app->matches, entry.users[i])) socialPresence(app, entry.users[i]);
    }
}

Status queueHandle(App *app, ConnId conn, UserId user, const Envelope *envelope) {
    if (strcmp(envelope->type, "QUEUE_JOIN") == 0) {
        handleJoin(app, conn, envelope, user);
        return OK;
    }
    if (strcmp(envelope->type, "QUEUE_LEAVE") == 0) {
        /* Giữ QUEUE_LEAVE lặp lại được, kể cả khi lượt đã rời hàng. */
        queueUserGone(app, user);
        appReplyStatus(app, conn, envelope->id, OK);
        return OK;
    }
    appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
    return OK;
}
