#include "rating.h"

enum {
    RATING_SEAT_COUNT = 4,
    RATING_ELO_FLOOR = 0
};

int ratingPoints(int winnerElo, int loserElo) {
    int points = RATING_BASE_POINTS + (loserElo - winnerElo) / RATING_GAP_PER_POINT;
    if (points < RATING_MIN_POINTS) return RATING_MIN_POINTS;
    return points > RATING_MAX_POINTS ? RATING_MAX_POINTS : points;
}

Rank ratingRank(int elo) {
    if (elo >= RATING_DIAMOND_MIN) {
        return RANK_DIAMOND;
    }
    if (elo >= RATING_GOLD_MIN) {
        return RANK_GOLD;
    }
    if (elo >= RATING_SILVER_MIN) {
        return RANK_SILVER;
    }
    return RANK_BRONZE;
}

const char *ratingRankKey(Rank rank) {
    switch (rank) {
    case RANK_SILVER:
        return "silver";
    case RANK_GOLD:
        return "gold";
    case RANK_DIAMOND:
        return "diamond";
    case RANK_BRONZE:
    default:
        return "bronze";
    }
}

/* Hai chế độ đánh đội tính ELO theo điểm trung bình của đội. */
static bool isTeamMode(Mode mode) {
    return mode == TWO_V_TWO || mode == SIDE;
}

/* ELO trung bình trước trận của đội thắng (winners = true) hoặc của những người thua. */
static int teamAverageElo(const MatchResult *result, bool winners) {
    int total = 0;
    int count = 0;
    for (int seat = 0; seat < RATING_SEAT_COUNT; seat++) {
        if ((result->players[seat].team == result->winnerTeam) != winners) continue;
        total += result->players[seat].eloBefore;
        count++;
    }
    return count ? total / count : 0;
}

/* Dùng điểm trung bình của đội để hai đồng đội luôn thay đổi như nhau. */
static int teamEloChange(const MatchResult *result, int seat) {
    int points = ratingPoints(teamAverageElo(result, true), teamAverageElo(result, false));
    int total = points * RATING_TEAM_OPPONENTS;
    return result->players[seat].team == result->winnerTeam ? total : -total;
}

static int soloEloChange(const MatchResult *result, int seat) {
    if (result->winnerSeat < 0) return 0;
    int winnerElo = result->players[result->winnerSeat].eloBefore;
    if (seat != result->winnerSeat) {
        return -ratingPoints(winnerElo, result->players[seat].eloBefore);
    }
    int total = 0;
    for (int other = 0; other < RATING_SEAT_COUNT; other++) {
        if (other != seat) total += ratingPoints(winnerElo, result->players[other].eloBefore);
    }
    return total;
}

/* Không để ELO xuống dưới mức sàn. */
static int clampElo(int elo) {
    return elo < RATING_ELO_FLOOR ? RATING_ELO_FLOOR : elo;
}

int ratingForfeit(const MatchResult *result, int seat) {
    const PlayerResult *leaver = &result->players[seat];
    if (!result->ranked) return leaver->eloBefore;
    bool teamMode = isTeamMode(result->mode);
    int ownTotal = 0, ownCount = 0, rivalTotal = 0, rivalCount = 0;
    for (int other = 0; other < RATING_SEAT_COUNT; other++) {
        const PlayerResult *player = &result->players[other];
        if (other == seat || (teamMode && player->team == leaver->team)) {
            ownTotal += player->eloBefore;
            ownCount++;
        } else {
            rivalTotal += player->eloBefore;
            rivalCount++;
        }
    }
    int points = ratingPoints(rivalCount ? rivalTotal / rivalCount : 0, ownTotal / ownCount);
    if (teamMode) points *= RATING_TEAM_OPPONENTS;
    return clampElo(leaver->eloBefore - points);
}

void ratingApply(MatchResult *result, const bool isBot[4]) {
    if (result == NULL) {
        return;
    }
    bool changes = result->ranked && result->status == MATCH_FINALIZED;
    /* Dùng eloBefore để thứ tự cập nhật các ghế không ảnh hưởng kết quả. */
    for (int seat = 0; seat < RATING_SEAT_COUNT; seat++) {
        PlayerResult *player = &result->players[seat];
        if (player->left) continue;
        bool isBotSeat = isBot != NULL && isBot[seat];
        if (!changes || isBotSeat) {
            player->eloAfter = player->eloBefore;
            continue;
        }
        int delta = isTeamMode(result->mode) ? teamEloChange(result, seat)
                                             : soloEloChange(result, seat);
        player->eloAfter = clampElo(player->eloBefore + delta);
    }
}
