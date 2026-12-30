/*
 * Điều phối trận đấu. Luật chơi nằm ở game.c, file này lo phần xung quanh ván bài:
 * ai ngồi ghế nào, còn bao nhiêu giờ, khi nào lưu và gửi gì cho ai.
 *
 * Bốn cửa vào chính, đều do vòng lặp poll gọi lần lượt nên không cần khóa:
 *
 *   matchesStart         phòng chờ hoặc hàng chờ mở trận mới
 *   matchesHandle        người chơi gửi lệnh (đánh, rút, chat, rời trận...)
 *   matchesCheckTimers   đồng hồ: hết giờ lượt, tới lúc bot đi
 *   matchesSetConnected  người chơi mất mạng hoặc vào lại
 *
 * Nước đi của người chơi, của bot và khi hết giờ đều đi chung một đường:
 *
 *   matchesHandle hoặc matchesCheckTimers
 *     -> chép ván ra bản nháp -> game.c áp dụng luật -> saveAndBroadcastMove
 *     -> lưu SQLite -> thay ván cũ -> ghi log trận -> gửi GAME_STATE
 *     -> nếu ván kết thúc: endMatch -> saveMatchResult
 *
 * Khi SQLite lỗi: nước đi chỉ được công bố sau khi lưu xong, nên lưu lỗi thì ván giữ nguyên
 * và người gửi nhận STORAGE_ERROR. Việc do đồng hồ gây ra (hết giờ, bot đi, lưu kết quả)
 * vẫn đến hạn, nên checkMatchTimers tự làm lại ở vòng poll kế tiếp.
 */
#include "match.h"
#include "match_internal.h"

#include "server/bot/bot.h"
#include "server/game/badges.h"
#include "server/game/profile.h"
#include "server/app.h"
#include "server/core/log.h"
#include "server/core/util.h"
#include "server/lobby/social.h"
#include "server/storage/store.h"

#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

/* ===== 1. Dữ liệu trận, tìm trận của người chơi ===== */

enum {
    MAX_MATCHES = 16,
    TURN_MS = 20000,
    BOT_STEP_MS = 1000 /* Chọn bài Draft và các bước tiếp theo trong cùng một lượt. */
};

/* Thời gian bot chờ trước khi đánh, tính từ đầu lượt. Hiệu ứng lá chức năng ở client dài 2,4 giây
 * nên mọi mức đều chờ lâu hơn để hiệu ứng của lượt trước kịp kết thúc. */
static const uint64_t BOT_TURN_MS[] = {[EASY] = 3500, [NORMAL] = 3000, [HARD] = 2500};

typedef struct {
    Game game;                  /* Ván bài: bài trên tay, lượt, chiều đánh. Do game.c thay đổi. */
    MatchResult result;         /* Mã trận, tài khoản ở từng ghế, điểm và ELO khi kết thúc. */
    char roomId[ROOM_CODE_SIZE];
    bool connected[SEAT_COUNT]; /* Ghế có người thật đang kết nối. Ghế bot luôn là false. */
    bool active;                /* false: ô trống, dùng được cho trận mới. */
    bool played;                /* Đã qua giai đoạn chọn bài, bắt đầu tính thời lượng trận. */
    bool finishing;             /* Kết quả đã chốt, đang chờ lưu xong. */
    uint64_t playStartedAt;
    uint64_t deadline;          /* Hết giờ lượt hiện tại. */
    uint64_t botAt;             /* Thời điểm bot được đi. */
    uint64_t botRng;
    uint64_t finishRevision;    /* Revision lúc chốt kết quả, dùng lại khi lưu lại. */
} Match;

struct Matches {
    Store *store;
    MatchPush push;     /* Gửi một tin cho một người chơi. */
    MatchEnded ended;   /* Báo cho phòng chờ biết trận đã xong. */
    void *context;
    uint64_t seedState; /* 0: seed từ getrandom(); khác 0: kiểm thử cần ván lặp lại được */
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

/* Trả về số ghế của tài khoản, -1 nếu không ngồi trong trận này hoặc đã bỏ trận. */
static int seatOf(const Match *match, UserId userId) {
    /* Ghế bot có userId bằng 0, nên không được tìm theo số 0. */
    if (userId) {
        for (int seat = 0; seat < SEAT_COUNT; seat++) {
            const PlayerResult *player = &match->result.players[seat];
            if (player->userId == userId && !player->left) return seat;
        }
    }
    return -1;
}

static Match *findMatchByUser(Matches *matches, UserId userId) {
    for (int index = 0; index < MAX_MATCHES; index++) {
        Match *match = &matches->slots[index];
        if (match->active && seatOf(match, userId) >= 0) return match;
    }
    return NULL;
}

bool matchesContains(const Matches *matches, UserId userId) {
    /* findMatchByUser chỉ đọc, nên bỏ const ở đây là an toàn. */
    return matches && findMatchByUser((Matches *)matches, userId) != NULL;
}

/* ===== 2. Gửi trạng thái cho client ===== */

static uint64_t durationAt(const Match *match, uint64_t nowMs) {
    return match->played ? nowMs - match->playStartedAt : 0;
}

/* Gửi GAME_STATE cho một ghế. viewBuild giấu bài của người khác, nên mỗi ghế nhận một bản riêng. */
static void sendGameState(Matches *matches, const Match *match, Seat seat, uint64_t nowMs) {
    GameView view;
    if (viewBuild(&match->game, seat, &view) != OK) return;
    memcpy(view.matchId, match->result.matchId, sizeof view.matchId);
    /* deadline 0 báo client rằng trận đang kết thúc, không còn đếm giờ lượt. */
    view.deadline = match->finishing ? 0 : match->deadline;
    view.serverNowMs = nowMs;
    view.durationMs = match->finishing ? match->result.durationMs : durationAt(match, nowMs);
    for (Seat index = 0; index < SEAT_COUNT; index++) {
        view.players[index].connected = match->connected[index];
    }
    json_object *payload = viewJson(&view);
    json_object_object_add(payload, "unoCalls",
                           json_object_new_uint64(match->game.stats[seat].unoCalls));
    matches->push(matches->context, match->result.players[seat].userId, "GAME_STATE", payload);
    json_object_put(payload);
}

static void broadcastGameState(Matches *matches, const Match *match, uint64_t nowMs) {
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        if (match->connected[seat]) sendGameState(matches, match, seat, nowMs);
    }
}

/* Gửi cùng một nội dung cho cả bàn, dùng cho chat và kết quả trận. */
static void broadcastToMatch(Matches *matches, const Match *match, const char *type,
                             json_object *payload) {
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        if (match->connected[seat]) {
            matches->push(matches->context, match->result.players[seat].userId, type, payload);
        }
    }
}

/* ===== 3. Bắt đầu trận ===== */

static uint64_t botTurnDelay(const Game *game) {
    return game->phase == DRAFTING ? BOT_STEP_MS : BOT_TURN_MS[game->players[game->turn].botLevel];
}

/* Đặt lại đồng hồ khi sang lượt mới. */
static void startTurnTimer(Match *match, uint64_t nowMs) {
    match->deadline = nowMs + TURN_MS;
    match->botAt = nowMs + botTurnDelay(&match->game);
    /* Chỉ tính thời lượng trận từ lượt đánh đầu tiên, sau giai đoạn chọn bài. */
    if (match->game.phase == PLAYING && !match->played) {
        match->played = true;
        match->playStartedAt = nowMs;
    }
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

    /* Dựng trận ở biến tạm. Bước nào lỗi thì trả về luôn, ô trống không bị ghi dở. */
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

    /* Xếp người chơi vào ghế và lấy ELO hiện tại của họ từ database. */
    bool hasHuman = false;
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        UserId userId = room->players[seat].userId;
        if (room->players[seat].isBot) {
            /* Chỉ trận toàn người chơi mới được tính ELO xếp hạng. gameInit đã kiểm botLevel. */
            if (room->ranked || userId) return BAD_REQUEST;
            continue;
        }
        if (!userId || seatOf(&next, userId) >= 0) return BAD_REQUEST;
        if (findMatchByUser(matches, userId)) return BUSY;
        Account account;
        status = storeAccountGetById(matches->store, userId, &account);
        if (status != OK) return status;
        next.result.players[seat].userId = userId;
        next.result.players[seat].eloBefore = account.elo;
        next.result.players[seat].eloAfter = account.elo;
        next.connected[seat] = true;
        hasHuman = true;
    }
    if (!hasHuman) return BAD_REQUEST;

    next.result.mode = room->mode;
    next.result.ranked = room->ranked;
    next.result.status = MATCH_ACTIVE;
    memcpy(next.roomId, room->roomId, sizeof next.roomId);
    appRandomHex(next.result.matchId, 16); /* Mã trận: 16 byte ngẫu nhiên, 32 ký tự hex. */

    status = storeMatchStart(matches->store, (const MatchId *)&next.result.matchId, room->players,
                             room->mode, room->ranked);
    if (status != OK) return status;
    startTurnTimer(&next, nowMs);
    *slot = next;
    memcpy(*outMatchId, next.result.matchId, sizeof *outMatchId);
    logMatchStart(slot->result.matchId, slot->result.ranked, &slot->game);
    broadcastGameState(matches, slot, nowMs);
    return OK;
}

/* ===== 4. Kết thúc trận ===== */

static void logEloAndBadges(const PlayerResult *player, const ProfileDelta *delta) {
    logLine("ELO", "UNO#%" PRIu64 " %d -> %d", player->userId, player->eloBefore,
            player->eloAfter);
    if (!delta->unlocked) return;
    json_object *badges = badgesJson(delta->unlocked);
    logLine("BADGE", "UNO#%" PRIu64 " mở khóa %s", player->userId,
            json_object_to_json_string(badges));
    json_object_put(badges);
}

/**
 * @brief Lưu kết quả đã chốt, báo cho người chơi rồi trả ô trận về trạng thái trống.
 * @return OK, hoặc lỗi lưu. Khi lỗi, trận vẫn ở trạng thái finishing để checkMatchTimers lưu lại.
 */
static Status saveMatchResult(Matches *matches, Match *match, uint64_t nowMs) {
    if (match->result.status == MATCH_ABORTED) {
        /* Trận hủy vì không còn ai ở lại, nên chỉ lưu, không tính ELO và không gửi kết quả. */
        MatchEvent event = {.seq = match->game.eventSeq + 1,
                            .revision = match->finishRevision,
                            .actor = -1,
                            .type = "MATCH_ABORTED",
                            .payload = "{}"};
        Status status = storeMatchAbort(matches->store, (const MatchId *)&match->result.matchId,
                                        &event, match->result.durationMs);
        if (status != OK) return status;
    } else {
        /* Vòng lặp poll xử lý tuần tự nên không xen cập nhật hồ sơ giữa hai bước này. */
        ProfileDelta deltas[PROFILE_SEAT_COUNT];
        Status status = profileCompute(matches->store, &match->result, deltas);
        if (status == OK) status = storeMatchResult(matches->store, &match->result, deltas);
        if (status != OK) return status;
        logLine("MATCH", "kết thúc %s, ghế thắng %d", match->result.matchId,
                match->result.winnerSeat);
        for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
            const PlayerResult *player = &match->result.players[seat];
            if (player->userId && !player->left) logEloAndBadges(player, &deltas[seat]);
        }

        broadcastGameState(matches, match, nowMs);
        json_object *payload = matchResultJson(&match->game, &match->result);
        broadcastToMatch(matches, match, "MATCH_RESULT", payload);
        json_object_put(payload);
    }
    logMatchEnd(&match->game, &match->result);
    match->active = false;
    if (matches->ended) matches->ended(matches->context, match->roomId, &match->result);
    return OK;
}

/**
 * @brief Chốt kết quả trận rồi lưu.
 *
 * Tách khỏi saveMatchResult vì chỉ được chốt một lần, còn lưu có thể phải thử lại nhiều lần
 * với đúng dữ liệu đã chốt.
 *
 * @param[in] status MATCH_FINALIZED khi có người thắng, MATCH_ABORTED khi mọi người đã rời đi.
 * @return Kết quả của saveMatchResult.
 */
static Status endMatch(Matches *matches, Match *match, MatchStatus status, uint64_t nowMs) {
    match->finishing = true;
    match->finishRevision = match->game.revision;
    matchBuildResult(&match->game, status, durationAt(match, nowMs), &match->result);
    return saveMatchResult(matches, match, nowMs);
}

/* ===== 5. Áp dụng một nước đi ===== */

/**
 * @brief Lưu nước đi, thay ván cũ bằng ván mới rồi gửi cho mọi người.
 *
 * Người chơi, bot và hết giờ đều đi qua đây.
 *
 * @param[in] candidate Bản nháp của ván, game.c đã áp dụng nước đi lên đó.
 * @param[in] events    Các sự kiện mà nước đi sinh ra.
 * @return OK, hoặc STORAGE_ERROR. Nếu nước đi chưa lưu được thì ván giữ nguyên.
 */
static Status saveAndBroadcastMove(Matches *matches, Match *match, const Game *candidate,
                                   const EventBatch *events, uint64_t nowMs) {
    /* Chỉ công bố nước đi sau khi lưu sự kiện để bộ nhớ và nhật ký khớp nhau. */
    if (storeMatchEvents(matches->store, (const MatchId *)&match->result.matchId, events) != OK) {
        return STORAGE_ERROR;
    }
    bool turnChanged = candidate->turnNo != match->game.turnNo ||
                       candidate->phase != match->game.phase ||
                       candidate->draft.turn != match->game.draft.turn;
    match->game = *candidate;
    logMatchEvents(match->result.matchId, &match->game, events->events, events->count);
    if (candidate->phase == FINISHED) return endMatch(matches, match, MATCH_FINALIZED, nowMs);
    if (turnChanged) startTurnTimer(match, nowMs);
    broadcastGameState(matches, match, nowMs);
    return OK;
}

/* ===== 6. Đồng hồ: hết giờ lượt và bot ===== */

/**
 * @brief Làm việc đã đến hạn của một trận, mỗi lần gọi nhiều nhất một việc.
 *
 * Theo thứ tự ưu tiên: lưu lại kết quả đang chờ, xử lý hết giờ, cho bot đi một nước.
 */
static void checkMatchTimers(Matches *matches, Match *match, uint64_t nowMs) {
    if (match->finishing) {
        saveMatchResult(matches, match, nowMs);
        return;
    }
    bool expired = nowMs >= match->deadline;
    bool botReady = match->game.players[match->game.turn].isBot && nowMs >= match->botAt;
    if (!expired && !botReady) return;

    /* Đi thử trên bản nháp. Ván thật chỉ đổi khi saveAndBroadcastMove lưu xong. */
    Game candidate = match->game;
    Seat turn = candidate.turn;
    uint64_t botRng = match->botRng;
    EventBatch events;
    Status status;
    if (expired && candidate.phase == DRAFTING) {
        status = gameDraftTimeout(&candidate, candidate.draft.turn, &events);
    } else if (expired) {
        status = gameTurnTimeout(&candidate, candidate.turnNo, &events);
    } else {
        /* Bot chỉ được đưa GameView, tức là thấy đúng những gì người ngồi ghế đó thấy. */
        GameView view;
        Intent intent;
        status = viewBuild(&candidate, turn, &view);
        if (status == OK) {
            status = botChooseMove(&view, candidate.players[turn].botLevel, &botRng, &intent);
        }
        if (status == OK) status = gameApplyMove(&candidate, turn, &intent, &events);
    }
    if (status != OK) return;

    /* Hẹn sẵn bước kế tiếp cho trường hợp bot còn giữ lượt, ví dụ vừa rút được lá đánh được.
     * Nếu nước đi làm đổi lượt, startTurnTimer trong saveAndBroadcastMove sẽ đặt lại botAt. */
    uint64_t previousBotAt = match->botAt;
    match->botAt = nowMs + BOT_STEP_MS;
    if (saveAndBroadcastMove(matches, match, &candidate, &events, nowMs) == OK) {
        match->botRng = botRng;
    } else {
        /* Lưu lỗi thì giữ botRng và botAt cũ để thử lại ngay đúng nước đi như trước. */
        match->botAt = previousBotAt;
    }
}

void matchesCheckTimers(Matches *matches, uint64_t nowMs) {
    if (!matches) return;
    for (int index = 0; index < MAX_MATCHES; index++) {
        Match *match = &matches->slots[index];
        if (match->active) checkMatchTimers(matches, match, nowMs);
    }
}

/* ===== 7. Mất mạng, vào lại, rời trận ===== */

/* Ghi nhận ghế có mặt hay vắng mặt. Không còn người thật nào kết nối thì hủy trận. */
static void updateSeatConnection(Matches *matches, Match *match, Seat seat, bool connected,
                                 uint64_t nowMs) {
    match->connected[seat] = connected;
    match->game.revision++;
    /* Kết quả đã chốt thì để checkMatchTimers lưu nốt, không chốt lại. */
    if (match->finishing) return;

    bool anyoneConnected = false;
    for (Seat index = 0; index < SEAT_COUNT; index++) {
        if (match->connected[index]) anyoneConnected = true;
    }
    if (anyoneConnected) {
        broadcastGameState(matches, match, nowMs);
    } else {
        endMatch(matches, match, MATCH_ABORTED, nowMs);
    }
}

Status matchesSetConnected(Matches *matches, UserId userId, bool connected, uint64_t nowMs) {
    if (!matches) return BAD_REQUEST;
    Match *match = findMatchByUser(matches, userId);
    if (!match) return NOT_FOUND;
    Seat seat = (Seat)seatOf(match, userId);
    /* Xử lý việc đến hạn trước, để người vào lại nhận ngay trạng thái mới nhất. */
    if (connected && !match->finishing) checkMatchTimers(matches, match, nowMs);
    if (!match->active) return NOT_FOUND;
    if (connected == match->connected[seat]) {
        if (connected && !match->finishing) sendGameState(matches, match, seat, nowMs);
    } else {
        updateSeatConnection(matches, match, seat, connected, nowMs);
    }
    return OK;
}

/* Trả về ghế thắng khi mọi đối thủ đã bỏ trận, -1 nếu trận còn tiếp tục. Người mất mạng và bot xếp
 * từ phòng chờ không phải người bỏ trận, nên vẫn là đối thủ. */
static int findLastTeamStanding(const Match *match) {
    const PlayerResult *players = match->result.players;
    const int *team = match->game.team;
    for (int seat = 0; seat < SEAT_COUNT; seat++) {
        if (!players[seat].userId || players[seat].left) continue;
        bool alone = true;
        for (int other = 0; other < SEAT_COUNT; other++) {
            bool teammate = team[seat] >= 0 && team[other] == team[seat];
            if (other != seat && !teammate && !players[other].left) alone = false;
        }
        if (alone) return seat;
    }
    return -1;
}

/* Người chơi chủ động rời trận: bị xử thua ngay, khác với mất mạng vẫn được giữ ghế để vào lại.
 * Tài khoản được giải phóng để chơi trận khác. Bot đánh nốt để những người còn lại không dở ván,
 * trừ khi đối thủ đã rời hết thì bên ở lại thắng luôn. */
static Status leaveMatch(Matches *matches, Match *match, Seat seat, uint64_t nowMs) {
    MatchEvent event = {.seq = match->game.eventSeq + 1,
                        .revision = match->game.revision + 1,
                        .actor = seat,
                        .type = "MATCH_LEAVE",
                        .payload = "{}"};
    MatchResult result = match->result;
    ProfileDelta delta;
    matchBuildForfeit(&match->game, seat, &result);
    Status status = profileForfeit(matches->store, &result, seat, &delta);
    if (status == OK) status = storeMatchForfeit(matches->store, &result, seat, &event, &delta);
    if (status != OK) return status;

    logLine("MATCH", "UNO#%" PRIu64 " bỏ trận %s, xử thua", result.players[seat].userId,
            result.matchId);
    logEloAndBadges(&result.players[seat], &delta);
    logMatchEvents(result.matchId, &match->game, &event, 1);
    match->result = result;
    match->game.eventSeq = event.seq;
    match->game.revision = event.revision;
    match->game.players[seat].isBot = true;
    match->game.players[seat].botLevel = NORMAL;

    int winner = findLastTeamStanding(match);
    if (winner >= 0) {
        match->connected[seat] = false;
        match->game.phase = FINISHED;
        match->game.winnerSeat = winner;
        match->game.winnerTeam = match->game.team[winner];
        /* Phần thua của người rời đã lưu xong. Lưu kết quả lỗi thì checkMatchTimers tự làm lại. */
        endMatch(matches, match, MATCH_FINALIZED, nowMs);
        return OK;
    }
    if (seat == match->game.turn) match->botAt = nowMs + botTurnDelay(&match->game);
    updateSeatConnection(matches, match, seat, false, nowMs);
    return OK;
}

/* ===== 8. Lệnh của người chơi ===== */

Status matchesHandle(Matches *matches, UserId userId, const Envelope *request, uint64_t nowMs) {
    if (!matches || !request || !request->type || !request->payload) return BAD_REQUEST;
    Intent intent;
    if (!matchReadCommand(request, &intent)) return BAD_REQUEST;

    /* Ghế lấy từ tài khoản đã đăng nhập, không tin số ghế do client gửi. */
    Match *match = findMatchByUser(matches, userId);
    if (!match || strcmp(intent.matchId, match->result.matchId)) return NOT_FOUND;
    Seat seat = (Seat)seatOf(match, userId);
    if (!match->connected[seat]) return FORBIDDEN;
    /* Lượt đã hết giờ thì xử lý hết giờ trước, để lệnh gửi trễ không được chấp nhận. */
    checkMatchTimers(matches, match, nowMs);
    if (!match->active || match->finishing) return INVALID_ACTION;

    if (intent.kind == LEAVE) return leaveMatch(matches, match, seat, nowMs);
    if (intent.kind == CHAT) {
        json_object *payload = json_object_new_object();
        json_object_object_add(payload, "matchId", json_object_new_string(intent.matchId));
        json_object_object_add(payload, "seat", json_object_new_int(seat));
        json_object_object_add(payload, "chatId", json_object_new_int(intent.chatId));
        broadcastToMatch(matches, match, "GAME_CHAT", payload);
        json_object_put(payload);
        return OK;
    }

    /* Còn lại là nước đi: thử trên bản nháp, đúng luật thì mới lưu và công bố. */
    Game candidate = match->game;
    EventBatch events;
    Status status = gameApplyMove(&candidate, seat, &intent, &events);
    return status == OK ? saveAndBroadcastMove(matches, match, &candidate, &events, nowMs) : status;
}
