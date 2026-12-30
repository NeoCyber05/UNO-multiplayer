#include "server/game/match.h"
#include "server/game/game.h"
#include "server/game/profile.h"
#include "server/storage/store.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    json_object *views[5];
    int results, chats, finished;
} Capture;

static void ended(void *context, const char *roomId, const MatchResult *result) {
    Capture *messages = context;
    assert(!strcmp(roomId, "ABC123"));
    assert(result->status != MATCH_ACTIVE);
    messages->finished++;
}

static void capture(void *context, UserId userId, const char *type, json_object *payload) {
    Capture *messages = context;
    if (!strcmp(type, "MATCH_RESULT")) {
        assert(json_object_array_length(json_object_object_get(payload, "players")) == 4);
        messages->results++;
    }
    if (!strcmp(type, "GAME_CHAT")) {
        assert(json_object_get_int(json_object_object_get(payload, "chatId")) == 3);
        assert(json_object_get_int(json_object_object_get(payload, "seat")) == 1);
        messages->chats++;
    }
    if (strcmp(type, "GAME_STATE")) return;
    assert(userId > 0 && userId < 5);
    json_object_put(messages->views[userId]);
    messages->views[userId] = json_object_get(payload);
}

static json_object *field(json_object *value, const char *key) {
    return json_object_object_get(value, key);
}

static int number(json_object *value, const char *key) {
    assert(field(value, key));
    return json_object_get_int(field(value, key));
}

static Status sendPayload(Matches *matches, UserId userId, const char *type, const MatchId *matchId,
                          json_object *payload, uint64_t nowMs) {
    json_object_object_add(payload, "matchId", json_object_new_string(*matchId));
    Envelope request = {1, type, payload};
    Status status = matchesHandle(matches, userId, &request, nowMs);
    json_object_put(payload);
    return status;
}

static Status send(Matches *matches, UserId userId, const char *type, const MatchId *matchId,
                   int turnNo, uint64_t nowMs) {
    json_object *payload = json_object_new_object();
    json_object_object_add(payload, "turnNo", json_object_new_int(turnNo));
    return sendPayload(matches, userId, type, matchId, payload, nowMs);
}

static void checkDrawDeadline(Matches *matches, const RoomStart *room, Capture *messages) {
    // Find a repeatable seed where DRAW leaves a playable card in the same turn.
    bool found = false;
    for (uint64_t trial = 1; trial <= 100; trial++) {
        uint64_t trialState = trial;
        Game game;
        assert(gameInit(&game, CLASSIC, room->players, gameRandom(&trialState)) == OK);
        Card drawn = game.deck.cards[game.deck.count - 1];
        if (!gameCanPlayCard(&game, 0, &drawn)) continue;
        matchesSetSeed(matches, trial);
        found = true;
        break;
    }
    assert(found);
    MatchId matchId;
    const uint64_t startedAt = 700000;
    const uint64_t deadline = startedAt + 20000;
    assert(matchesStart(matches, room, startedAt, &matchId) == OK);
    assert(send(matches, 1, "DRAW", (const MatchId *)&matchId, 1, startedAt + 500) == OK);
    assert(json_object_get_boolean(field(messages->views[1], "canPass")));
    assert(number(messages->views[1], "deadline") == (int)deadline);
    assert(matchesSetConnected(matches, 2, false, startedAt + 600) == OK);
    matchesCheckTimers(matches, deadline - 1);
    assert(number(messages->views[1], "turnNo") == 1);
    matchesCheckTimers(matches, deadline);
    assert(number(messages->views[1], "turnNo") == 2);
    assert(number(json_object_array_get_idx(field(messages->views[1], "players"), 0),
                  "cardCount") == 8);
    for (UserId userId = 1; userId <= 4; userId++) {
        if (userId != 2) assert(matchesSetConnected(matches, userId, false, deadline + 1) == OK);
    }
}

static void checkDraftAndResult(Matches *matches, RoomStart room, Capture *messages) {
    room.mode = DRAFT;
    for (Seat seat = 0; seat < 4; seat++) {
        if (seat == 1) continue;
        room.players[seat].userId = 0;
        room.players[seat].isBot = true;
        room.players[seat].botLevel = HARD;
    }
    matchesSetSeed(matches, 42);
    MatchId matchId;
    uint64_t nowMs = 800000;
    assert(matchesStart(matches, &room, nowMs, &matchId) == OK);
    matchesCheckTimers(matches, nowMs + 999);
    assert(number(messages->views[2], "draftTurn") == 0);
    nowMs += 1000;
    matchesCheckTimers(matches, nowMs);
    assert(number(messages->views[2], "draftTurn") == 1);

    json_object *spoof = json_object_new_object();
    json_object_object_add(spoof, "actor", json_object_new_int(0));
    json_object_object_add(spoof, "chatId", json_object_new_int(3));
    assert(sendPayload(matches, 2, "CHAT", (const MatchId *)&matchId, spoof, nowMs) == BAD_REQUEST);
    json_object *chat = json_object_new_object();
    json_object_object_add(chat, "seat", json_object_new_int(0));
    json_object_object_add(chat, "chatId", json_object_new_int(3));
    assert(sendPayload(matches, 2, "CHAT", (const MatchId *)&matchId, chat, nowMs) == BAD_REQUEST);
    chat = json_object_new_object();
    json_object_object_add(chat, "chatId", json_object_new_int(3));
    assert(sendPayload(matches, 2, "CHAT", (const MatchId *)&matchId, chat, nowMs) == OK);
    assert(messages->chats == 1);

    int finishedBefore = messages->finished;
    for (int step = 0; step < 2000 && !messages->results; step++) {
        json_object *view = messages->views[2];
        if (number(view, "turn") == 1) {
            json_object *payload = json_object_new_object();
            const char *type = "DRAW";
            if (!strcmp(json_object_get_string(field(view, "phase")), "DRAFT")) {
                json_object *offers = field(view, "offers");
                int index = 0;
                while (index < 4 && !json_object_array_get_idx(offers, index))
                    index++;
                assert(index < 4);
                type = "DRAFT_PICK";
                json_object_object_add(payload, "index", json_object_new_int(index));
                json_object_object_add(payload, "draftTurn",
                                       json_object_new_int(number(view, "draftTurn")));
            } else {
                json_object_object_add(payload, "turnNo",
                                       json_object_new_int(number(view, "turnNo")));
                json_object *legal = field(view, "legalCardIds");
                if (json_object_get_boolean(field(view, "canSayUno")))
                    type = "SAY_UNO";
                else if (json_object_array_length(legal)) {
                    type = "PLAY";
                    json_object *cardId = json_object_array_get_idx(legal, 0);
                    json_object *players = field(view, "players");
                    json_object *hand = field(json_object_array_get_idx(players, 1), "hand");
                    json_object_object_add(payload, "cardId", json_object_get(cardId));
                    for (size_t index = 0; index < json_object_array_length(hand); index++) {
                        json_object *card = json_object_array_get_idx(hand, index);
                        if (json_object_equal(cardId, field(card, "id")) &&
                            !strcmp(json_object_get_string(field(card, "color")), "wild")) {
                            json_object_object_add(payload, "color",
                                                   json_object_get(field(view, "currentColor")));
                        }
                    }
                } else if (json_object_get_boolean(field(view, "canPass")))
                    type = "PASS";
            }
            assert(sendPayload(matches, 2, type, (const MatchId *)&matchId, payload, nowMs) == OK);
        }
        nowMs += 2500;
        matchesCheckTimers(matches, nowMs);
    }
    assert(messages->results == 1 && messages->finished == finishedBefore + 1);
    assert(!matchesContains(matches, 2));
}

enum {
    RANKED_START_ELO = 1000,
    RANKED_WIN_ELO = 1030,
    RANKED_LOSS_ELO = 990,
    RANKED_MAX_STEPS = 4000,
    LEAVER_SEAT = 3
};

static int queryInt(sqlite3 *db, const char *sql, int64_t key) {
    sqlite3_stmt *query = NULL;
    assert(sqlite3_prepare_v2(db, sql, -1, &query, NULL) == SQLITE_OK);
    if (sqlite3_bind_parameter_count(query)) {
        assert(sqlite3_bind_int64(query, 1, key) == SQLITE_OK);
    }
    assert(sqlite3_step(query) == SQLITE_ROW);
    int value = sqlite3_column_int(query, 0);
    sqlite3_finalize(query);
    return value;
}

static void playClassicTurn(Matches *matches, const Capture *messages, UserId userId,
                            const MatchId *matchId, uint64_t nowMs) {
    json_object *view = messages->views[userId];
    json_object *payload = json_object_new_object();
    const char *type = "DRAW";
    json_object_object_add(payload, "turnNo", json_object_new_int(number(view, "turnNo")));
    json_object *legal = field(view, "legalCardIds");
    if (json_object_get_boolean(field(view, "canSayUno")))
        type = "SAY_UNO";
    else if (json_object_array_length(legal)) {
        type = "PLAY";
        json_object *cardId = json_object_array_get_idx(legal, 0);
        json_object *players = field(view, "players");
        json_object *hand = field(json_object_array_get_idx(players, (int)userId - 1), "hand");
        json_object_object_add(payload, "cardId", json_object_get(cardId));
        for (size_t index = 0; index < json_object_array_length(hand); index++) {
            json_object *card = json_object_array_get_idx(hand, index);
            if (json_object_equal(cardId, field(card, "id")) &&
                !strcmp(json_object_get_string(field(card, "color")), "wild")) {
                json_object_object_add(payload, "color",
                                       json_object_get(field(view, "currentColor")));
            }
        }
    } else if (json_object_get_boolean(field(view, "canPass")))
        type = "PASS";
    assert(sendPayload(matches, userId, type, matchId, payload, nowMs) == OK);
}

static void testRankedRoomWithBotRejected(Matches *matches, sqlite3 *db, RoomStart room) {
    int matchesBefore = queryInt(db, "SELECT count(*) FROM matches", 0);
    room.ranked = true;
    room.players[LEAVER_SEAT].userId = 0;
    room.players[LEAVER_SEAT].isBot = true;
    room.players[LEAVER_SEAT].botLevel = EASY;
    MatchId matchId = {0};
    assert(matchesStart(matches, &room, 900000, &matchId) == BAD_REQUEST);
    assert(queryInt(db, "SELECT count(*) FROM matches", 0) == matchesBefore);
    assert(!matchesContains(matches, 1));
}

static void testRankedFinishAppliesElo(Matches *matches, Store *store, RoomStart room,
                                       Capture *messages) {
    sqlite3 *db = storeGetDb(store);
    ProfileStats before[PROFILE_SEAT_COUNT];
    for (Seat seat = 0; seat < PROFILE_SEAT_COUNT; seat++) {
        assert(storeProfileStats(store, room.players[seat].userId, &before[seat]) == OK);
    }
    room.mode = CLASSIC;
    room.ranked = true;
    matchesSetSeed(matches, 7);
    MatchId matchId;
    uint64_t nowMs = 1000000;
    assert(matchesStart(matches, &room, nowMs, &matchId) == OK);
    assert(queryInt(db, "SELECT ranked FROM matches ORDER BY rowid DESC LIMIT 1", 0) == 1);

    // Leaving loses on the spot while a bot plays the seat out for the other three.
    UserId leaver = room.players[LEAVER_SEAT].userId;
    int turnNo = number(messages->views[1], "turnNo");
    assert(send(matches, leaver, "MATCH_LEAVE", (const MatchId *)&matchId, turnNo, nowMs) == OK);

    assert(queryInt(db, "SELECT elo FROM accounts WHERE id = ?", (int64_t)leaver) == RANKED_LOSS_ELO);
    Profile profile;
    assert(storeProfileGet(store, leaver, &profile) == OK);
    assert(!strcmp(profile.history[0].matchId, matchId) && !profile.history[0].won);
    assert(profile.history[0].eloDelta == RANKED_LOSS_ELO - RANKED_START_ELO);
    assert(!matchesContains(matches, leaver));
    assert(send(matches, leaver, "MATCH_LEAVE", (const MatchId *)&matchId, turnNo, nowMs) ==
           NOT_FOUND);

    int resultsBefore = messages->results;
    int finishedBefore = messages->finished;
    for (int step = 0; step < RANKED_MAX_STEPS && messages->results == resultsBefore; step++) {
        Seat turn = (Seat)number(messages->views[1], "turn");
        if (turn != LEAVER_SEAT) {
            playClassicTurn(matches, messages, room.players[turn].userId, (const MatchId *)&matchId,
                            nowMs);
        }
        nowMs += 3000;
        matchesCheckTimers(matches, nowMs);
    }
    assert(messages->results > resultsBefore && messages->finished == finishedBefore + 1);

    int winnerSeat = queryInt(db, "SELECT winner_seat FROM matches WHERE ranked = 1", 0);
    assert(winnerSeat >= 0 && winnerSeat < 4);
    for (Seat seat = 0; seat < PROFILE_SEAT_COUNT; seat++) {
        UserId userId = room.players[seat].userId;
        bool won = seat == winnerSeat && seat != LEAVER_SEAT;
        int expected = won ? RANKED_WIN_ELO : RANKED_LOSS_ELO;
        assert(queryInt(db, "SELECT elo FROM accounts WHERE id = ?", (int64_t)userId) == expected);
        assert(queryInt(db,
                        "SELECT elo_before FROM match_players WHERE seat = ? AND "
                        "match_id = (SELECT match_id FROM matches WHERE ranked = 1)",
                        seat) == RANKED_START_ELO);
        ProfileStats after;
        assert(storeProfileStats(store, userId, &after) == OK);
        assert(after.matches == before[seat].matches + 1);
        assert(after.wins == before[seat].wins + won);
        int streak = before[seat].streak;
        assert(after.streak ==
               (won ? (streak < 0 ? 1 : streak + 1) : (streak > 0 ? -1 : streak - 1)));
        assert(after.peakElo ==
               (expected > before[seat].peakElo ? expected : before[seat].peakElo));
    }
}

/* Bot dễ, thường, khó chờ 3,5, 3 và 2,5 giây. Bước tiếp theo trong cùng lượt chỉ chờ 1 giây. */
static void testBotDelayByLevel(Matches *matches, RoomStart room, Capture *messages) {
    static const uint64_t DELAYS[] = {3500, 3000, 2500};
    room.mode = CLASSIC;
    room.ranked = false;
    for (Seat seat = 1; seat < 4; seat++) {
        room.players[seat].userId = 0;
        room.players[seat].isBot = true;
        room.players[seat].botLevel = (BotLevel)(seat - 1);
    }
    matchesSetSeed(matches, 7);
    MatchId matchId;
    uint64_t nowMs = 2000000;
    assert(matchesStart(matches, &room, nowMs, &matchId) == OK);

    int resultsBefore = messages->results;
    int lastBotTurn = 0;
    bool seen[3] = {false};
    bool sawFollowUp = false;
    for (int step = 0; step < 2000 && messages->results == resultsBefore; step++) {
        int turn = number(messages->views[1], "turn");
        int turnNo = number(messages->views[1], "turnNo");
        if (turn == 0) {
            bool canPass = json_object_get_boolean(field(messages->views[1], "canPass"));
            assert(send(matches, 1, canPass ? "PASS" : "DRAW", (const MatchId *)&matchId, turnNo,
                        nowMs) == OK);
            continue;
        }
        bool followUp = turnNo == lastBotTurn;
        uint64_t waitMs = followUp ? 1000 : DELAYS[turn - 1];
        int revision = number(messages->views[1], "revision");
        matchesCheckTimers(matches, nowMs + waitMs - 1);
        assert(number(messages->views[1], "revision") == revision);
        nowMs += waitMs;
        matchesCheckTimers(matches, nowMs);
        assert(number(messages->views[1], "revision") > revision);
        lastBotTurn = turnNo;
        seen[turn - 1] = true;
        sawFollowUp = sawFollowUp || followUp;
    }
    assert(messages->results == resultsBefore + 1);
    assert(seen[EASY] && seen[NORMAL] && seen[HARD] && sawFollowUp);
}

static void leaveSeat(Matches *matches, const RoomStart *room, Seat seat, const MatchId *matchId,
                      uint64_t nowMs) {
    UserId userId = room->players[seat].userId;
    assert(send(matches, userId, "MATCH_LEAVE", matchId, 1, nowMs) == OK);
    assert(!matchesContains(matches, userId));
}

/* Đối thủ rời hết thì người ở lại thắng ngay, kể cả khi đang mất mạng. */
static void testLastPlayerWins(Matches *matches, Store *store, RoomStart room, Capture *messages) {
    sqlite3 *db = storeGetDb(store);
    room.mode = CLASSIC;
    room.ranked = true;
    for (int online = 0; online < 2; online++) {
        assert(sqlite3_exec(db, "UPDATE accounts SET elo = 1000", NULL, NULL, NULL) == SQLITE_OK);
        MatchId matchId;
        uint64_t nowMs = 3000000;
        assert(matchesStart(matches, &room, nowMs, &matchId) == OK);
        int results = messages->results;
        int finished = messages->finished;
        leaveSeat(matches, &room, 1, (const MatchId *)&matchId, nowMs);
        leaveSeat(matches, &room, 2, (const MatchId *)&matchId, nowMs);
        assert(messages->finished == finished);
        UserId last = room.players[0].userId;
        if (!online) assert(matchesSetConnected(matches, last, false, nowMs) == OK);
        leaveSeat(matches, &room, 3, (const MatchId *)&matchId, nowMs);
        assert(messages->finished == finished + 1);
        assert(messages->results == results + online);
        assert(!matchesContains(matches, last));

        Profile profile;
        assert(storeProfileGet(store, last, &profile) == OK);
        assert(!strcmp(profile.history[0].matchId, matchId));
        assert(profile.history[0].won && profile.history[0].ranked);
        assert(profile.history[0].eloDelta == RANKED_WIN_ELO - RANKED_START_ELO);
        assert(profile.elo == RANKED_WIN_ELO);
    }
}

/* Trận đội xong khi cả hai đối thủ rời. Đồng đội rời trước đó vẫn thua. */
static void testLastTeamWins(Matches *matches, Store *store, RoomStart room, Capture *messages) {
    room.mode = TWO_V_TWO;
    room.ranked = false;
    MatchId matchId;
    uint64_t nowMs = 4000000;
    assert(matchesStart(matches, &room, nowMs, &matchId) == OK);
    int finished = messages->finished;
    leaveSeat(matches, &room, 2, (const MatchId *)&matchId, nowMs);
    leaveSeat(matches, &room, 1, (const MatchId *)&matchId, nowMs);
    assert(messages->finished == finished);
    leaveSeat(matches, &room, 3, (const MatchId *)&matchId, nowMs);
    assert(messages->finished == finished + 1);

    for (Seat seat = 0; seat < 4; seat++) {
        Profile profile;
        assert(storeProfileGet(store, room.players[seat].userId, &profile) == OK);
        assert(!strcmp(profile.history[0].matchId, matchId));
        assert(profile.history[0].won == (seat == 0) && !profile.history[0].ranked);
        assert(profile.history[0].eloDelta == 0);
    }
}

/* Bot xếp từ phòng chờ vẫn là đối thủ, nên trận tiếp tục khi người kia rời. */
static void testLobbyBotKeepsMatchGoing(Matches *matches, RoomStart room, Capture *messages) {
    room.mode = CLASSIC;
    room.ranked = false;
    for (Seat seat = 2; seat < 4; seat++) {
        room.players[seat].userId = 0;
        room.players[seat].isBot = true;
        room.players[seat].botLevel = NORMAL;
    }
    MatchId matchId;
    uint64_t nowMs = 5000000;
    assert(matchesStart(matches, &room, nowMs, &matchId) == OK);
    int results = messages->results;
    leaveSeat(matches, &room, 1, (const MatchId *)&matchId, nowMs);
    assert(matchesContains(matches, room.players[0].userId));
    leaveSeat(matches, &room, 0, (const MatchId *)&matchId, nowMs);
    assert(messages->results == results);
}

int main(void) {
    Store *store = NULL;
    assert(storeOpen(&store, ":memory:") == OK);
    Capture messages = {0};
    Matches *matches = matchesCreate(store, capture, ended, &messages);
    assert(matches);

    RoomStart room = {.mode = CLASSIC, .roomId = "ABC123"};
    for (Seat seat = 0; seat < 4; seat++) {
        AccountCreate account = {.name = "Player", .avatar = "boy", .hash = "test"};
        snprintf(account.email, sizeof account.email, "player%u@example.com", (unsigned)seat);
        assert(storeAccountCreate(store, &account, &room.players[seat].userId) == OK);
        strcpy(room.players[seat].name, account.name);
    }

    MatchId matchId = {0};
    assert(matchesStart(matches, &room, 1000, &matchId) == OK);
    assert(matchesStart(matches, &room, 1000, &matchId) == BUSY);
    assert(number(messages.views[1], "deadline") == 21000);
    json_object *players = field(messages.views[1], "players");
    assert(field(json_object_array_get_idx(players, 0), "hand"));
    assert(!field(json_object_array_get_idx(players, 1), "hand"));
    sqlite3 *db = storeGetDb(store);
    /* Lưu lỗi: nước đi bị từ chối, ván giữ nguyên, đồng hồ lượt vẫn chạy. */
    assert(sqlite3_exec(db, "PRAGMA query_only = ON", NULL, NULL, NULL) == SQLITE_OK);
    assert(send(matches, 1, "DRAW", (const MatchId *)&matchId, 1, 1200) == STORAGE_ERROR);
    assert(number(messages.views[1], "turnNo") == 1);
    assert(!field(messages.views[1], "paused"));
    assert(sqlite3_exec(db, "PRAGMA query_only = OFF", NULL, NULL, NULL) == SQLITE_OK);
    assert(matchesSetConnected(matches, 2, false, 1300) == OK);
    assert(!field(messages.views[1], "paused"));
    assert(number(messages.views[1], "deadline") == 21000);
    /* Hết giờ đúng lúc DB lỗi: lượt chưa qua; tick kế tiếp làm lại ngay khi DB ghi được. */
    assert(sqlite3_exec(db, "PRAGMA query_only = ON", NULL, NULL, NULL) == SQLITE_OK);
    matchesCheckTimers(matches, 21000);
    assert(number(messages.views[1], "turnNo") == 1);
    assert(sqlite3_exec(db, "PRAGMA query_only = OFF", NULL, NULL, NULL) == SQLITE_OK);
    matchesCheckTimers(matches, 21050);
    assert(number(messages.views[1], "turnNo") == 2);
    assert(number(messages.views[1], "deadline") == 41050);
    assert(matchesSetConnected(matches, 2, true, 21100) == OK);
    assert(number(messages.views[2], "turn") == 1);
    /* Gửi lại cùng nước đi sau khi DB ghi được thì thành công. */
    assert(sqlite3_exec(db, "PRAGMA query_only = ON", NULL, NULL, NULL) == SQLITE_OK);
    assert(send(matches, 2, "DRAW", (const MatchId *)&matchId, 2, 21200) == STORAGE_ERROR);
    assert(sqlite3_exec(db, "PRAGMA query_only = OFF", NULL, NULL, NULL) == SQLITE_OK);
    assert(send(matches, 2, "DRAW", (const MatchId *)&matchId, 2, 21300) == OK);
    assert(matchesSetConnected(matches, 1, true, 24100) == OK);
    assert(number(messages.views[1], "viewerSeat") == 0);
    assert(matchesSetConnected(matches, 1, false, 24101) == OK);
    assert(matchesSetConnected(matches, 1, true, 621101) == OK);
    assert(number(messages.views[1], "turnNo") > 2);
    int turnNo = number(messages.views[1], "turnNo");
    assert(send(matches, 1, "UNO_PENALTY", (const MatchId *)&matchId, turnNo, 621102) ==
           BAD_REQUEST);
    assert(send(matches, 1, "MATCH_LEAVE", (const MatchId *)&matchId, turnNo, 621102) == OK);
    assert(!matchesContains(matches, 1));
    assert(matchesSetConnected(matches, 1, true, 621103) == NOT_FOUND);
    for (UserId userId = 2; userId <= 4; userId++) {
        assert(matchesSetConnected(matches, userId, false, 621104) == OK);
    }
    assert(!matchesContains(matches, 1));
    sqlite3_stmt *query = NULL;
    assert(sqlite3_prepare_v2(db, "SELECT status FROM matches", -1, &query, NULL) == SQLITE_OK);
    assert(sqlite3_step(query) == SQLITE_ROW && sqlite3_column_int(query, 0) == MATCH_ABORTED);
    sqlite3_finalize(query);
    assert(sqlite3_prepare_v2(db, "SELECT count(*) FROM match_events WHERE type = 'MATCH_ABORTED'",
                              -1, &query, NULL) == SQLITE_OK);
    assert(sqlite3_step(query) == SQLITE_ROW && sqlite3_column_int(query, 0) == 1);
    sqlite3_finalize(query);
    assert(messages.finished == 1 && messages.results == 0);
    checkDrawDeadline(matches, &room, &messages);
    checkDraftAndResult(matches, room, &messages);
    assert(sqlite3_prepare_v2(db, "SELECT count(*) FROM matches WHERE status = ?", -1, &query,
                              NULL) == SQLITE_OK);
    assert(sqlite3_bind_int(query, 1, MATCH_FINALIZED) == SQLITE_OK);
    assert(sqlite3_step(query) == SQLITE_ROW && sqlite3_column_int(query, 0) == 1);
    sqlite3_finalize(query);
    testRankedRoomWithBotRejected(matches, db, room);
    testRankedFinishAppliesElo(matches, store, room, &messages);
    testBotDelayByLevel(matches, room, &messages);
    testLastPlayerWins(matches, store, room, &messages);
    testLastTeamWins(matches, store, room, &messages);
    testLobbyBotKeepsMatchGoing(matches, room, &messages);

    for (UserId userId = 1; userId <= 4; userId++)
        json_object_put(messages.views[userId]);
    matchesDestroy(matches);
    storeClose(store);
}
