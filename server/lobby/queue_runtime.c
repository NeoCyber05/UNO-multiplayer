#include "queue_internal.h"
#include "server/app.h"
#include "server/lobby/social.h"
#include "server/auth/accounts.h"
#include "server/core/json_util.h"
#include "server/core/log.h"
#include "server/game/match.h"
#include "server/lobby/rooms.h"
#include "server/storage/store.h"
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

static const char *const MODE_NAMES[QUEUE_MODE_COUNT] = {"classic", "2v2", "side", "draft"};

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

/* Mỗi lượt có khoảng tìm riêng nên phải ghi lại trước khi gửi cho lượt đó. */
static void setSearch(json_object *payload, const QueueEntry *entry) {
    json_object_object_add(payload, "elo", json_object_new_int(entry->elo));
    json_object_object_add(payload, "range", entry->range == QUEUE_RANGE_ANY
                                                 ? NULL : json_object_new_int(entry->range));
}

/* Người đơn và party không ghép với nhau nên mỗi bên chỉ thấy các lượt cùng cỡ. */
static json_object *activeStateJson(App *app, Mode mode, size_t entrySize) {
    const ModeQueue *modeQueue = &app->queue->modes[mode];
    json_object *payload = json_object_new_object();
    json_object *players = json_object_new_array();
    json_object_object_add(payload, "mode", json_object_new_string(MODE_NAMES[mode]));
    json_object_object_add(payload, "active", json_object_new_boolean(true));
    for (size_t index = 0; index < modeQueue->count; index++) {
        const QueueEntry *entry = &modeQueue->entries[index];
        if (entry->count != entrySize) continue;
        for (size_t member = 0; member < entry->count; member++) {
            json_object_array_add(players, playerJson(app, entry->users[member], entry->elo));
        }
    }
    json_object_object_add(payload, "players", players);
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
    if (modeQueue->count == 0) return;
    for (size_t size = 1; size <= QUEUE_ENTRY_MAX_USERS; size++) {
        json_object *payload = activeStateJson(app, mode, size);
        for (size_t index = 0; index < modeQueue->count; index++) {
            const QueueEntry *entry = &modeQueue->entries[index];
            if (entry->count != size || (only && !only[index])) continue;
            setSearch(payload, entry);
            for (size_t member = 0; member < size; member++) {
                (void)appPush(app, entry->users[member], "QUEUE_STATE", payload);
            }
        }
        json_object_put(payload);
    }
}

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
            json_object *state = activeStateJson(app, (Mode)mode, modeQueue->entries[index].count);
            setSearch(state, &modeQueue->entries[index]);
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

static bool parseQueueMode(json_object *payload, Mode *outMode) {
    const char *modeName = jsonStringField(payload, "mode");
    if (!modeName) return false;
    for (int mode = 0; mode < QUEUE_MODE_COUNT; mode++) {
        if (strcmp(modeName, MODE_NAMES[mode]) == 0) {
            *outMode = (Mode)mode;
            return true;
        }
    }
    return false;
}

/* Chỉ tài khoản có phiên và chưa tham gia phòng, trận hay hàng chờ mới được ghép. */
static bool isFree(App *app, UserId user) {
    return isOnline(app, user) &&
           roomsFindByUser(app->rooms, user) == NULL &&
           !matchesContains(app->matches, user) &&
           !queueContains(app->queue, user);
}

/* Lấy thành viên party và ELO từ server để người gửi không thể tự khai. */
static Status buildEntry(App *app, UserId user, Mode mode, QueueEntry *entry) {
    memset(entry, 0, sizeof *entry);
    Party *party = partyFindByUser(app->rooms, user);
    if (party) {
        if (party->mode != mode) return INVALID_ACTION;
        entry->count = party->memberCount;
        memcpy(entry->users, party->members, entry->count * sizeof entry->users[0]);
    } else {
        entry->users[0] = user;
        entry->count = 1;
    }
    for (size_t member = 0; member < entry->count; member++) {
        if (!isFree(app, entry->users[member])) return BUSY;
        Account account;
        Status status = storeAccountGetById(app->store, entry->users[member], &account);
        if (status != OK) return status;
        entry->elo += account.elo;
    }
    entry->elo /= (int)entry->count;
    entry->joinedMs = appNowMs();
    return OK;
}

static void handleJoin(App *app, ConnId conn, const Envelope *envelope, UserId user) {
    Mode mode = CLASSIC;
    if (!parseQueueMode(envelope->payload, &mode)) {
        appReplyStatus(app, conn, envelope->id, BAD_REQUEST);
        return;
    }
    QueueEntry entry;
    Status status = buildEntry(app, user, mode, &entry);
    if (status == OK) status = queueAdd(app->queue, mode, &entry);
    if (status != OK) {
        appReplyStatus(app, conn, envelope->id, status);
        return;
    }
    logLine("QUEUE", "UNO#%" PRIu64 " chờ %s, %zu người, ELO %d", user, MODE_NAMES[mode],
            entry.count, entry.elo);
    /* Client phải thấy active:true trước thông báo ghép trận có revision cao hơn. */
    json_object *state = activeStateJson(app, mode, entry.count);
    json_object *reply = json_object_new_object();
    setSearch(state, &app->queue->modes[mode].entries[app->queue->modes[mode].count - 1]);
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
