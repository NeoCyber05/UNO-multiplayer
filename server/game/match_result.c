#include "match_internal.h"
#include "rating.h"

#include <inttypes.h>
#include <stdio.h>

enum { WILD_CARD_POINTS = 50, ACTION_CARD_POINTS = 20 };

static void fillPlayerResult(const Game *game, Seat seat, PlayerResult *player) {
    player->team = game->team[seat];
    /* Tổng điểm các lá còn trên tay. */
    const Pile *hand = &game->hands[seat];
    player->points = 0;
    for (int index = 0; index < hand->count; index++) {
        Value value = hand->cards[index].value;
        if (value <= NINE)
            player->points += value;
        else
            player->points += value >= WILD ? WILD_CARD_POINTS : ACTION_CARD_POINTS;
    }
    player->stats = game->stats[seat];
}

void matchBuildForfeit(const Game *game, Seat seat, MatchResult *result) {
    /* ELO trận đội cần biết ai cùng đội, mà trường team bình thường tới cuối trận mới có. */
    for (Seat other = 0; other < SEAT_COUNT; other++) {
        result->players[other].team = game->team[other];
    }
    fillPlayerResult(game, seat, &result->players[seat]);
    result->players[seat].left = true;
    result->players[seat].eloAfter = ratingForfeit(result, seat);
}

void matchBuildResult(const Game *game, MatchStatus status, uint64_t durationMs,
                      MatchResult *result) {
    result->status = status;
    result->durationMs = durationMs;
    result->winnerSeat = game->winnerSeat;
    result->winnerTeam = game->winnerTeam;
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        /* Người bỏ trận đã được chốt lúc rời, không tính các nước bot đánh thay. */
        if (!result->players[seat].left) fillPlayerResult(game, seat, &result->players[seat]);
    }
    if (status == MATCH_FINALIZED) {
        bool isBot[SEAT_COUNT];
        for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
            isBot[seat] = result->players[seat].userId == 0;
        }
        ratingApply(result, isBot);
    }
}

json_object *matchResultJson(const Game *game, const MatchResult *result) {
    static const char *const MODE_NAMES[] = {"classic", "2v2", "side", "draft"};
    json_object *payload = json_object_new_object();
    json_object *players = json_object_new_array();
    json_object_object_add(payload, "matchId", json_object_new_string(result->matchId));
    json_object_object_add(payload, "mode", json_object_new_string(MODE_NAMES[game->mode]));
    json_object_object_add(payload, "ranked", json_object_new_boolean(result->ranked));
    json_object_object_add(payload, "winnerSeat", json_object_new_int(result->winnerSeat));
    json_object_object_add(payload, "winnerTeam", json_object_new_int(result->winnerTeam));
    json_object_object_add(payload, "durationMs", json_object_new_uint64(result->durationMs));
    json_object_object_add(payload, "players", players);
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        const PlayerResult *playerResult = &result->players[seat];
        const PlayerSpec *player = &game->players[seat];
        json_object *row = json_object_new_object();
        json_object *stats = json_object_new_object();
        char userId[21];
        snprintf(userId, sizeof userId, "%" PRIu64, playerResult->userId);
        json_object_object_add(row, "seat", json_object_new_int(seat));
        json_object_object_add(row, "userId", json_object_new_string(userId));
        json_object_object_add(row, "name", json_object_new_string(player->name));
        json_object_object_add(row, "avatar", json_object_new_string(player->avatar));
        json_object_object_add(row, "isBot", json_object_new_boolean(player->isBot));
        json_object_object_add(row, "team", json_object_new_int(playerResult->team));
        json_object_object_add(row, "cardsLeft",
                               json_object_new_int(game->hands[seat].count));
        json_object_object_add(row, "points", json_object_new_int(playerResult->points));
        json_object_object_add(row, "eloBefore", json_object_new_int(playerResult->eloBefore));
        json_object_object_add(row, "eloAfter", json_object_new_int(playerResult->eloAfter));
        json_object_object_add(row, "stats", stats);
        json_object_object_add(stats, "played", json_object_new_uint64(playerResult->stats.played));
        json_object_object_add(stats, "attacks", json_object_new_uint64(playerResult->stats.attacks));
        json_object_object_add(stats, "unoCalls", json_object_new_uint64(playerResult->stats.unoCalls));
        json_object_array_add(players, row);
    }
    return payload;
}
