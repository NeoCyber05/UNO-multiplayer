#include "server/game/rating.h"

#include <assert.h>
#include <string.h>

static MatchResult makeResult(Mode mode, const int elos[4], const int teams[4]) {
    MatchResult result = {
        .mode = mode, .ranked = true, .status = MATCH_FINALIZED,
        .winnerSeat = -1, .winnerTeam = -1
    };
    for (int seat = 0; seat < 4; seat++) {
        result.players[seat].userId = (UserId)(seat + 1);
        result.players[seat].team = teams[seat];
        result.players[seat].eloBefore = elos[seat];
    }
    return result;
}

static void testDeltaAndRanks(void) {
    assert(ratingPoints(1500, 1500) == 10);
    assert(ratingPoints(1500, 1549) == 10 && ratingPoints(1500, 1550) == 11);
    /* Beating a weaker player pays less, beating a stronger one pays more. */
    assert(ratingPoints(1600, 1500) == 8 && ratingPoints(1500, 1600) == 12);
    assert(ratingPoints(2500, 1000) == 5 && ratingPoints(1000, 2500) == 15);
    assert(ratingRank(1199) == RANK_BRONZE && ratingRank(1200) == RANK_SILVER);
    assert(ratingRank(1399) == RANK_SILVER && ratingRank(1400) == RANK_GOLD);
    assert(ratingRank(1799) == RANK_GOLD && ratingRank(1800) == RANK_DIAMOND);
    assert(ratingRank(0) == RANK_BRONZE);
    assert(strcmp(ratingRankKey(RANK_BRONZE), "bronze") == 0);
    assert(strcmp(ratingRankKey(RANK_SILVER), "silver") == 0);
    assert(strcmp(ratingRankKey(RANK_GOLD), "gold") == 0);
    assert(strcmp(ratingRankKey(RANK_DIAMOND), "diamond") == 0);
}

static void testSolo(void) {
    const int elos[4] = {1500, 1500, 1500, 1500};
    const int teams[4] = {0, 1, 2, 3};
    const bool noBots[4] = {false, false, false, false};
    MatchResult result = makeResult(CLASSIC, elos, teams);
    result.winnerSeat = 2;
    ratingApply(&result, noBots);
    assert(result.players[0].eloAfter == 1490);
    assert(result.players[1].eloAfter == 1490);
    assert(result.players[2].eloAfter == 1530);
    assert(result.players[3].eloAfter == 1490);

    MatchResult draft = makeResult(DRAFT, elos, teams);
    draft.winnerSeat = 0;
    ratingApply(&draft, NULL);
    assert(draft.players[0].eloAfter == 1530 && draft.players[3].eloAfter == 1490);
}

static void testTeam(void) {
    const int elos[4] = {1600, 1500, 1400, 1500};
    const int teams[4] = {0, 1, 0, 1};
    const bool noBots[4] = {false, false, false, false};
    MatchResult result = makeResult(TWO_V_TWO, elos, teams);
    result.winnerTeam = 0;
    ratingApply(&result, noBots);
    assert(result.players[0].eloAfter == 1620);
    assert(result.players[2].eloAfter == 1420);
    assert(result.players[1].eloAfter == 1480);
    assert(result.players[3].eloAfter == 1480);

    MatchResult side = makeResult(SIDE, elos, teams);
    side.winnerTeam = 1;
    ratingApply(&side, noBots);
    assert(side.players[0].eloAfter == 1580 && side.players[1].eloAfter == 1520);
}

static void testClampBotsAndUnchanged(void) {
    /* Equal opposition makes the loss exactly -10, which would go below zero. */
    const int lowElos[4] = {5, 5, 5, 5};
    const int teams[4] = {0, 1, 2, 3};
    const bool noBots[4] = {false, false, false, false};
    MatchResult result = makeResult(CLASSIC, lowElos, teams);
    result.winnerSeat = 1;
    ratingApply(&result, noBots);
    assert(result.players[0].eloAfter == 0);
    assert(result.players[1].eloAfter == 35);

    const int elos[4] = {1500, 1500, 1500, 1500};
    const bool botSeat3[4] = {false, false, false, true};
    MatchResult withBot = makeResult(CLASSIC, elos, teams);
    withBot.winnerSeat = 1;
    ratingApply(&withBot, botSeat3);
    assert(withBot.players[3].eloAfter == 1500);

    MatchResult unranked = makeResult(CLASSIC, elos, teams);
    unranked.ranked = false;
    unranked.winnerSeat = 1;
    ratingApply(&unranked, noBots);
    for (int seat = 0; seat < 4; seat++) {
        assert(unranked.players[seat].eloAfter == unranked.players[seat].eloBefore);
    }

    MatchResult aborted = makeResult(TWO_V_TWO, elos, teams);
    aborted.status = MATCH_ABORTED;
    ratingApply(&aborted, noBots);
    for (int seat = 0; seat < 4; seat++) {
        assert(aborted.players[seat].eloAfter == aborted.players[seat].eloBefore);
    }
}

/* The winner takes exactly what the losers give, whatever the ratings. */
static void testSoloKeepsTotal(void) {
    const int elos[4] = {1200, 1300, 1400, 1500};
    const int teams[4] = {-1, -1, -1, -1};
    int gains[4];
    for (int winner = 0; winner < 4; winner++) {
        MatchResult result = makeResult(CLASSIC, elos, teams);
        result.winnerSeat = winner;
        ratingApply(&result, NULL);
        int total = 0;
        for (int seat = 0; seat < 4; seat++) {
            total += result.players[seat].eloAfter - elos[seat];
        }
        assert(total == 0);
        gains[winner] = result.players[winner].eloAfter - elos[winner];
    }
    assert(gains[0] > gains[1] && gains[1] > gains[2] && gains[2] > gains[3]);
    /* Losing to the weakest player costs the strongest one the most. */
    MatchResult upset = makeResult(CLASSIC, elos, teams);
    upset.winnerSeat = 0;
    ratingApply(&upset, NULL);
    assert(1500 - upset.players[3].eloAfter > 1300 - upset.players[1].eloAfter);
}

/* Leaving is settled on the spot, so the final result must not touch that seat again. */
static void testLeaverKeepsForfeit(void) {
    const int elos[4] = {1500, 1500, 1500, 1500};
    const int teams[4] = {0, 1, 0, 1};
    MatchResult won = makeResult(TWO_V_TWO, elos, teams);
    won.winnerTeam = 0;
    won.players[0].left = true;
    won.players[0].eloAfter = ratingForfeit(&won, 0);
    ratingApply(&won, NULL);
    assert(won.players[0].eloAfter == 1480 && won.players[2].eloAfter == 1520);

    MatchResult lost = makeResult(TWO_V_TWO, elos, teams);
    lost.winnerTeam = 1;
    lost.players[0].left = true;
    lost.players[0].eloAfter = ratingForfeit(&lost, 0);
    ratingApply(&lost, NULL);
    assert(lost.players[0].eloAfter == 1480);

    const int solo[4] = {1500, 1000, 1000, 1000};
    MatchResult classic = makeResult(CLASSIC, solo, teams);
    assert(ratingForfeit(&classic, 0) == 1500 - RATING_MAX_POINTS);
    assert(ratingForfeit(&classic, 1) == 1000 - (RATING_BASE_POINTS - 166 / RATING_GAP_PER_POINT));
    classic.players[1].eloBefore = 3;
    assert(ratingForfeit(&classic, 1) == 0);
    classic.ranked = false;
    assert(ratingForfeit(&classic, 0) == 1500);
}

int main(void) {
    testSoloKeepsTotal();
    testLeaverKeepsForfeit();
    testDeltaAndRanks();
    testSolo();
    testTeam();
    testClampBotsAndUnchanged();
    return 0;
}
