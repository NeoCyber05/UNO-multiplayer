#include "match.h"
#include "match_internal.h"

#include "server/game/bot.h"
#include "server/game/profile.h"
#include "server/app.h"
#include "server/storage/store.h"

#include <stdlib.h>
#include <string.h>

enum {
    MAX_MATCHES = 16,
    TURN_MS = 20000,
    BOT_DELAY_MS = 700,
    STORAGE_RETRY_MS = 1000
};

/*
 * Tạm dừng khi SQLite lỗi:
 * - Nước đi chỉ được công bố sau khi lưu xong. Nếu lưu lỗi, trận tạm dừng: đồng hồ lượt
 *   đứng ở pausedAt và retryAt hẹn lần thử lại sau STORAGE_RETRY_MS.
 * - Đến retryAt, tickMatch thử lại việc đang dở: lưu kết quả nếu trận đang kết thúc,
 *   chạy lại hết giờ hoặc nước bot đã đến hạn lúc dừng, hoặc chỉ thử lấy quyền ghi.
 * - Lưu được thì resumeClock cộng thời gian đã dừng vào các mốc rồi xóa retryAt.
 */
typedef struct {
    Game game;
    MatchResult result;
    char roomId[ROOM_CODE_SIZE];
    bool connected[SEAT_COUNT];
    bool active;
    bool played;    /* Đã qua giai đoạn chọn bài, bắt đầu tính thời lượng trận. */
    bool finishing; /* Kết quả đã chốt, đang chờ lưu xong. */
    uint64_t playStartedAt;
    uint64_t deadline;       /* Hết giờ lượt hiện tại. */
    uint64_t botAt;          /* Thời điểm bot được đi. */
    uint64_t botRng;
    uint64_t retryAt;        /* Khác 0 nghĩa là đang tạm dừng vì lỗi lưu. */
    uint64_t pausedAt;       /* Thời điểm bắt đầu tạm dừng. */
    uint64_t finishRevision; /* Revision lúc chốt kết quả, dùng lại khi lưu lại. */
} Match;

struct Matches {
    Store *store;
    MatchPush push;
    MatchEnded ended;
    void *context;
    uint64_t seedState; /* 0: seed từ /dev/urandom; khác 0: kiểm thử cần ván lặp lại được */
    Match slots[MAX_MATCHES];
};

Matches *matchesCreate(Store *store, MatchPush push, MatchEnded ended, void *context) {
    if (!store || !push) return NULL;
    Matches *matches = calloc(1, sizeof *matches);
    if (matches) {
        matches->store = store;
        matches->push = push;
        matches->ended = ended;
        matches->context = context;
    }
    return matches;
}

void matchesSetSeed(Matches *matches, uint64_t state) {
    if (matches) matches->seedState = state;
}

void matchesDestroy(Matches *matches) {
    free(matches);
}

static int seatOf(const Match *match, UserId userId) {
    if (userId) {
        for (int seat = 0; seat < SEAT_COUNT; seat++) {
            if (match->result.players[seat].userId == userId) return seat;
        }
    }
    return -1;
}

static Match *findByUser(Matches *matches, UserId userId) {
    for (int index = 0; index < MAX_MATCHES; index++) {
        Match *match = &matches->slots[index];
        if (match->active && seatOf(match, userId) >= 0) return match;
    }
    return NULL;
}

bool matchesContains(const Matches *matches, UserId userId) {
    /* findByUser chỉ đọc, nên bỏ const ở đây là an toàn. */
    return matches && findByUser((Matches *)matches, userId) != NULL;
}

static bool isPaused(const Match *match) {
    return match->retryAt != 0;
}

static uint64_t durationAt(const Match *match, uint64_t nowMs) {
    return match->played ? nowMs - match->playStartedAt : 0;
}

/**
 * @brief Tính hạn lượt gửi cho client.
 * @return 0 khi trận đang kết thúc. Khi tạm dừng, trả nowMs cộng thời gian còn lại
 *         tại lúc dừng để đồng hồ phía client đứng yên.
 */
static uint64_t viewDeadline(const Match *match, uint64_t nowMs) {
    if (match->finishing) return 0;
    if (!isPaused(match)) return match->deadline;
    uint64_t remaining = match->deadline > match->pausedAt ? match->deadline - match->pausedAt : 0;
    return nowMs + remaining;
}

static void sendView(Matches *matches, const Match *match, Seat seat, uint64_t nowMs) {
    GameView view;
    json_object *payload = NULL;
    if (viewBuild(&match->game, seat, &view) != OK) return;
    memcpy(view.matchId, match->result.matchId, sizeof view.matchId);
    view.deadline = viewDeadline(match, nowMs);
    view.serverNowMs = nowMs;
    view.durationMs = match->finishing ? match->result.durationMs : durationAt(match, nowMs);
    for (Seat index = 0; index < SEAT_COUNT; index++) {
        view.players[index].connected = match->connected[index];
    }
    if (viewJson(&view, &payload) != OK) return;
    json_object_object_add(payload, "paused", json_object_new_boolean(isPaused(match)));
    json_object_object_add(payload, "unoCalls",
                           json_object_new_uint64(match->game.stats[seat].unoCalls));
    matches->push(matches->context, match->result.players[seat].userId, "GAME_STATE", payload);
    json_object_put(payload);
}

static void broadcastView(Matches *matches, const Match *match, uint64_t nowMs) {
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        if (match->connected[seat]) sendView(matches, match, seat, nowMs);
    }
}

static void broadcast(Matches *matches, const Match *match, const char *type,
                      json_object *payload) {
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        if (match->connected[seat]) {
            matches->push(matches->context, match->result.players[seat].userId, type, payload);
        }
    }
}

static void scheduleTurn(Match *match, uint64_t nowMs) {
    match->deadline = nowMs + TURN_MS;
    match->botAt = nowMs + BOT_DELAY_MS;
    /* Chỉ tính thời lượng trận từ lượt đánh đầu tiên, sau giai đoạn chọn bài. */
    if (match->game.phase == PLAYING && !match->played) {
        match->played = true;
        match->playStartedAt = nowMs;
    }
}

/* Mã trận: 16 byte ngẫu nhiên dạng hex (32 ký tự). */
static void generateId(MatchId *out) {
    appRandomHex(*out, 16);
}

static Status prepareSeats(Matches *matches, Match *next, const RoomStart *room) {
    bool hasHuman = false;
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        UserId userId = room->players[seat].userId;
        if (room->players[seat].isBot) {
            /* Chỉ trận toàn người chơi mới được tính ELO xếp hạng. gameInit đã kiểm botLevel. */
            if (room->ranked || userId) return BAD_REQUEST;
            continue;
        }
        if (!userId || seatOf(next, userId) >= 0) return BAD_REQUEST;
        if (findByUser(matches, userId)) return BUSY;
        Account account;
        Status status = storeAccountGetById(matches->store, userId, &account);
        if (status != OK) return status;
        next->result.players[seat].userId = userId;
        next->result.players[seat].eloBefore = account.elo;
        next->result.players[seat].eloAfter = account.elo;
        next->connected[seat] = true;
        hasHuman = true;
    }
    return hasHuman ? OK : BAD_REQUEST;
}

Status matchesStart(Matches *matches, const RoomStart *room, uint64_t nowMs, MatchId *outMatchId) {
    if (!matches || !room || !outMatchId) return BAD_REQUEST;
    Match *slot = NULL;
    for (int index = 0; index < MAX_MATCHES; index++) {
        if (!matches->slots[index].active) {
            slot = &matches->slots[index];
            break;
        }
    }
    if (!slot) return SERVER_FULL;

    Match next = {.active = true};
    uint64_t seed;
    if (matches->seedState) {
        seed = gameRandom(&matches->seedState);
        next.botRng = gameRandom(&matches->seedState);
    } else {
        appRandomBytes(&seed, sizeof seed);
        appRandomBytes(&next.botRng, sizeof next.botRng);
    }
    Status status = gameInit(&next.game, room->mode, room->players, seed);
    if (status != OK) return status;
    status = prepareSeats(matches, &next, room);
    if (status != OK) return status;
    next.result.mode = room->mode;
    next.result.ranked = room->ranked;
    next.result.status = MATCH_ACTIVE;
    memcpy(next.roomId, room->roomId, sizeof next.roomId);
    generateId(&next.result.matchId);
    status = storeMatchStart(matches->store, (const MatchId *)&next.result.matchId, room->players,
                               room->mode, room->ranked);
    if (status != OK) return status;
    scheduleTurn(&next, nowMs);
    *slot = next;
    memcpy(*outMatchId, next.result.matchId, sizeof *outMatchId);
    broadcastView(matches, slot, nowMs);
    return OK;
}

static void beginFinish(Match *match, MatchStatus status, uint64_t nowMs) {
    /* Chốt kết quả và revision một lần để lần lưu lại dùng cùng dữ liệu. */
    match->finishing = true;
    match->finishRevision = match->game.revision;
    matchBuildResult(&match->game, status, durationAt(match, nowMs), &match->result);
}

static Status persistMatchAbort(Store *store, const Match *match) {
    MatchEvent event = {.seq = match->game.eventSeq + 1,
                        .revision = match->finishRevision,
                        .actor = -1,
                        .type = "MATCH_ABORTED",
                        .payload = "{}"};
    return storeAbort(store, (const MatchId *)&match->result.matchId, &event,
                       match->result.durationMs);
}

/**
 * @brief Tạm dừng trận sau lỗi lưu và hẹn lần thử lại.
 *
 * Chỉ lần lỗi đầu tiên ghi pausedAt và báo cho người chơi. Các lần lỗi sau chỉ dời retryAt,
 * nên thời gian còn lại của lượt vẫn tính từ lúc bắt đầu dừng.
 *
 * @return Luôn trả STORAGE_ERROR để nơi gọi chuyển tiếp cho client.
 */
static Status pauseMatch(Matches *matches, Match *match, uint64_t nowMs) {
    bool firstFailure = !isPaused(match);
    match->retryAt = nowMs + STORAGE_RETRY_MS;
    if (firstFailure) {
        match->pausedAt = nowMs;
        match->game.revision++;
        if (!match->finishing) broadcastView(matches, match, nowMs);
    }
    return STORAGE_ERROR;
}

static Status finishMatch(Matches *matches, Match *match, uint64_t nowMs) {
    bool aborted = match->result.status == MATCH_ABORTED;
    Status status;
    if (aborted) {
        status = persistMatchAbort(matches->store, match);
    } else {
        /* Vòng lặp poll xử lý tuần tự nên không xen cập nhật hồ sơ giữa hai bước này. */
        ProfileDelta deltas[PROFILE_SEAT_COUNT];
        status = profileCompute(matches->store, &match->result, deltas);
        if (status == OK) status = storeFinalize(matches->store, &match->result, deltas);
    }
    if (status != OK) return pauseMatch(matches, match, nowMs);

    match->retryAt = 0;
    if (!aborted) {
        broadcastView(matches, match, nowMs);
        json_object *payload = matchResultJson(&match->game, &match->result);
        broadcast(matches, match, "MATCH_RESULT", payload);
        json_object_put(payload);
    }
    match->active = false;
    if (matches->ended) matches->ended(matches->context, match->roomId);
    return OK;
}

/* Lưu đã thành công: dời các mốc thời gian thêm đúng khoảng đã dừng. */
static void resumeClock(Match *match, uint64_t nowMs) {
    if (!isPaused(match)) return;
    uint64_t pausedFor = nowMs - match->pausedAt;
    match->deadline += pausedFor;
    match->botAt += pausedFor;
    match->retryAt = 0;
}

/* Không có hành động nào đến hạn lúc dừng: chỉ cần SQLite ghi được là chạy tiếp. */
static void retryPausedTurn(Matches *matches, Match *match, uint64_t nowMs) {
    sqlite3 *db = storeGetDb(matches->store);
    /* Thử lấy quyền ghi SQLite rồi nhả ngay, tránh chạy lại lệnh đã báo lỗi cho client. */
    if (sqlite3_exec(db, "BEGIN IMMEDIATE; ROLLBACK", NULL, NULL, NULL) != SQLITE_OK) {
        match->retryAt = nowMs + STORAGE_RETRY_MS;
        return;
    }
    resumeClock(match, nowMs);
    match->game.revision++;
    broadcastView(matches, match, nowMs);
}

static Status applyEvents(Matches *matches, Match *match, const Game *candidate,
                          const EventBatch *events, uint64_t nowMs) {
    /* Chỉ công bố nước đi sau khi lưu sự kiện để bộ nhớ và nhật ký khớp nhau. */
    if (storeEvents(matches->store, (const MatchId *)&match->result.matchId, events) != OK) {
        return pauseMatch(matches, match, nowMs);
    }
    bool turnChanged = candidate->turnNo != match->game.turnNo ||
                       candidate->phase != match->game.phase ||
                       candidate->draft.turn != match->game.draft.turn;
    resumeClock(match, nowMs);
    match->game = *candidate;
    if (candidate->phase == FINISHED) {
        beginFinish(match, MATCH_FINALIZED, nowMs);
        return finishMatch(matches, match, nowMs);
    }
    if (turnChanged) scheduleTurn(match, nowMs);
    broadcastView(matches, match, nowMs);
    return OK;
}

static bool hasConnectedHuman(const Match *match) {
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        if (match->connected[seat]) return true;
    }
    return false;
}

/**
 * @brief Cho ghế đang tới lượt hết giờ, hoặc cho bot đi một nước.
 *
 * Chạy trên bản sao ván. Chỉ ghi vào trận khi applyEvents lưu được sự kiện.
 *
 * @param[in] expired true để xử lý hết giờ, false để bot đi.
 */
static void runDueAction(Matches *matches, Match *match, bool expired, uint64_t nowMs) {
    Game candidate = match->game;
    Seat turn = candidate.turn;
    EventBatch events;
    Status status;
    uint64_t botRng = match->botRng;
    if (expired && candidate.phase == DRAFTING) {
        status = gameDraftTimeout(&candidate, candidate.draft.turn, &events);
    } else if (expired) {
        status = gameTimeout(&candidate, candidate.turnNo, &events);
    } else {
        GameView view;
        Intent intent;
        status = viewBuild(&candidate, turn, &view);
        if (status == OK) {
            status = botChoose(&view, candidate.players[turn].botLevel, &botRng, &intent);
        }
        if (status == OK) status = gameApply(&candidate, turn, &intent, &events);
    }
    /* Lưu lỗi thì giữ botRng cũ để lần thử lại chọn đúng nước đi như trước. */
    if (status == OK && applyEvents(matches, match, &candidate, &events, nowMs) == OK) {
        match->botRng = botRng;
        match->botAt = nowMs + BOT_DELAY_MS;
    }
}

static void tickMatch(Matches *matches, Match *match, uint64_t nowMs) {
    if (nowMs < match->retryAt) return;
    if (match->finishing) {
        finishMatch(matches, match, nowMs);
        return;
    }
    /* Khi tạm dừng, đồng hồ đứng ở pausedAt: chỉ làm lại việc đã đến hạn lúc dừng. */
    uint64_t clockMs = isPaused(match) ? match->pausedAt : nowMs;
    bool expired = clockMs >= match->deadline;
    bool botReady = match->game.players[match->game.turn].isBot && clockMs >= match->botAt;
    if (expired || botReady) {
        runDueAction(matches, match, expired, nowMs);
    } else if (isPaused(match)) {
        retryPausedTurn(matches, match, nowMs);
    }
}

void matchesTick(Matches *matches, uint64_t nowMs) {
    if (!matches) return;
    for (int index = 0; index < MAX_MATCHES; index++) {
        Match *match = &matches->slots[index];
        if (match->active) tickMatch(matches, match, nowMs);
    }
}

static void updatePresence(Matches *matches, Match *match, Seat seat, bool connected,
                           uint64_t nowMs) {
    match->connected[seat] = connected;
    match->game.revision++;
    if (!match->finishing && !hasConnectedHuman(match)) {
        beginFinish(match, MATCH_ABORTED, nowMs);
        finishMatch(matches, match, nowMs);
    } else if (!match->finishing) {
        broadcastView(matches, match, nowMs);
    }
}

Status matchesConnected(Matches *matches, UserId userId, bool connected, uint64_t nowMs) {
    if (!matches) return BAD_REQUEST;
    Match *match = findByUser(matches, userId);
    if (!match) return NOT_FOUND;
    Seat seat = (Seat)seatOf(match, userId);
    if (match->result.players[seat].left) return FORBIDDEN;
    if (connected && !match->finishing) tickMatch(matches, match, nowMs);
    if (!match->active) return NOT_FOUND;
    if (connected == match->connected[seat]) {
        if (connected && !match->finishing) sendView(matches, match, seat, nowMs);
    } else {
        updatePresence(matches, match, seat, connected, nowMs);
    }
    return OK;
}

static Status leaveMatch(Matches *matches, Match *match, Seat seat, uint64_t nowMs) {
    Game candidate = match->game;
    EventBatch events = {.count = 1};
    events.events[0] = (MatchEvent){.seq = ++candidate.eventSeq,
                                    .revision = ++candidate.revision,
                                    .actor = seat,
                                    .type = "MATCH_LEAVE",
                                    .payload = "{}"};
    if (storeEvents(matches->store, (const MatchId *)&match->result.matchId, &events) != OK) {
        return pauseMatch(matches, match, nowMs);
    }
    resumeClock(match, nowMs);
    candidate.players[seat].isBot = true;
    candidate.players[seat].botLevel = NORMAL;
    match->game = candidate;
    match->result.players[seat].left = true;
    if (seat == candidate.turn) match->botAt = nowMs + BOT_DELAY_MS;
    updatePresence(matches, match, seat, false, nowMs);
    return OK;
}

Status matchesHandle(Matches *matches, UserId userId, const Envelope *request, uint64_t nowMs) {
    if (!matches || !request || !request->type || !request->payload) return BAD_REQUEST;
    Intent intent;
    if (!matchReadIntent(request, &intent)) return BAD_REQUEST;

    Match *match = findByUser(matches, userId);
    if (!match || strcmp(intent.matchId, match->result.matchId)) return NOT_FOUND;
    Seat seat = (Seat)seatOf(match, userId);
    if (!match->connected[seat]) return FORBIDDEN;
    tickMatch(matches, match, nowMs);
    if (!match->active || match->finishing) return INVALID_ACTION;
    if (nowMs < match->retryAt) return STORAGE_ERROR;
    if (intent.kind == LEAVE) return leaveMatch(matches, match, seat, nowMs);
    if (intent.kind == CHAT) {
        json_object *payload = json_object_new_object();
        json_object_object_add(payload, "matchId", json_object_new_string(intent.matchId));
        json_object_object_add(payload, "seat", json_object_new_int(seat));
        json_object_object_add(payload, "chatId", json_object_new_int(intent.chatId));
        broadcast(matches, match, "GAME_CHAT", payload);
        json_object_put(payload);
        return OK;
    }
    Game candidate = match->game;
    EventBatch events;
    Status status = gameApply(&candidate, seat, &intent, &events);
    return status == OK ? applyEvents(matches, match, &candidate, &events, nowMs) : status;
}
