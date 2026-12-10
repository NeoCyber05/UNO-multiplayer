#include "bot.h"

#include <limits.h>
#include <string.h>

enum { WINNING_PLAY_SCORE = 1000 };

/* Chọn lại với xác suất 1/số nước đồng điểm để chúng có cơ hội như nhau. */
static bool prefer(int score, int *best, unsigned *ties, uint64_t *randomState) {
    if (score < *best) return false;
    if (score > *best) {
        *best = score;
        *ties = 1;
        return true;
    }
    return gameRandom(randomState) % ++*ties == 0;
}

/**
 * @brief Chấm điểm lá tấn công (rút bài, mất lượt) theo người ngồi kế tiếp.
 * @param[in] friendly    Người kế tiếp là đồng đội.
 * @param[in] threat      Người kế tiếp còn tối đa hai lá.
 * @param[in] ifFriendly  Điểm khi đánh vào đồng đội (thường âm).
 * @param[in] ifThreat    Điểm khi chặn đối thủ sắp thắng.
 * @param[in] otherwise   Điểm trong các trường hợp còn lại.
 * @return Điểm cộng thêm cho nước đi.
 */
static int attackScore(bool friendly, bool threat, int ifFriendly, int ifThreat, int otherwise) {
    if (friendly) return ifFriendly;
    if (threat) return ifThreat;
    return otherwise;
}

static int scorePlay(const GameView *view, const Card *card, BotLevel level, int sameColorCount) {
    if (level == EASY) return 0;
    const PlayerView *me = &view->players[view->viewerSeat];
    Seat nextSeat = (Seat)((SEAT_COUNT + view->turn + view->direction) % SEAT_COUNT);
    const PlayerView *target = &view->players[nextSeat];
    bool friendly = me->team >= 0 && me->team == target->team;
    bool threat = target->cardCount <= 2;
    int score = card->color == view->currentColor ? 2 : 0;
    switch (card->value) {
    case DISCARD_ALL:
        score += 3 * sameColorCount;
        break;
    case DRAW_TWO:
    case SKIP:
        score += attackScore(friendly, threat, -8, 12, 6);
        break;
    case REVERSE:
        score += 2;
        break;
    case WILD:
        score -= 4;
        break;
    case WILD_FOUR:
        score += attackScore(friendly, threat, -16, 14, -2);
        break;
    default:
        break;
    }
    if (level == HARD) {
        int shed = card->value == DISCARD_ALL ? sameColorCount : 1;
        if (shed == me->cardCount) return WINNING_PLAY_SCORE;
        score += 2 * shed;
        /* Ưu tiên cản người sắp hết bài và tránh cản đồng đội. */
        bool blocks = card->value == SKIP || card->value == DRAW_TWO || card->value == WILD_FOUR ||
                      card->value == REVERSE;
        if (blocks && friendly) score -= 40;
        if (blocks && !friendly && threat) score += 40;
    }
    return score;
}

static int pickDraftOffer(const GameView *view, uint64_t *randomState) {
    int best = INT_MIN;
    unsigned ties = 0;
    int selected = -1;
    for (int i = 0; i < DRAFT_OFFER_COUNT; i++) {
        if (view->draft.offers[i].occupied && prefer(0, &best, &ties, randomState))
            selected = i;
    }
    return selected;
}

/* Bot mức thường và khó ưu tiên màu còn nhiều lá để dễ đánh tiếp. */
static Color pickWildColor(const int colorCounts[], BotLevel level, uint64_t *randomState) {
    int best = INT_MIN;
    unsigned ties = 0;
    Color selected = NO_COLOR;
    for (Color color = RED; color <= BLUE; color++) {
        if (prefer(level == EASY ? 0 : colorCounts[color], &best, &ties, randomState))
            selected = color;
    }
    return selected;
}

static bool pickAction(const GameView *view, BotLevel level, uint64_t *randomState,
                       Intent *intent) {
    const Pile *hand = &view->players[view->viewerSeat].hand;
    int colorCounts[WILD_COLOR + 1] = {0};
    for (int i = 0; i < hand->count; i++) {
        colorCounts[hand->cards[i].color]++;
    }
    int best = INT_MIN;
    int selected = -1;
    unsigned ties = 0;
    for (int i = 0; i < hand->count; i++) {
        if (!view->legal[i]) continue;
        const Card *card = &hand->cards[i];
        int score = scorePlay(view, card, level, colorCounts[card->color]);
        if (prefer(score, &best, &ties, randomState)) selected = i;
    }
    if (selected >= 0) {
        const Card *card = &hand->cards[selected];
        intent->kind = PLAY;
        memcpy(intent->cardId, card->id, sizeof intent->cardId);
        if (card->color == WILD_COLOR)
            intent->color = pickWildColor(colorCounts, level, randomState);
    } else if (view->canPass) {
        intent->kind = PASS;
    } else if (view->canDraw) {
        intent->kind = DRAW;
    } else {
        return false;
    }
    return true;
}

Status botChoose(const GameView *view, BotLevel level, uint64_t *randomState, Intent *out) {
    if (!view || !randomState || !out || view->viewerSeat >= SEAT_COUNT || (unsigned)level > HARD)
        return BAD_REQUEST;
    Intent intent = {.turnNo = view->turnNo, .draftTurn = view->draft.turn};
    memcpy(intent.matchId, view->matchId, sizeof intent.matchId);
    /* Hô UNO ở một lệnh riêng trước khi đánh để tránh bị phạt. */
    if (view->canSayUno) {
        intent.kind = SAY_UNO;
    } else if (view->phase == FINISHED) {
        return INVALID_ACTION;
    } else if (view->viewerSeat != view->turn) {
        return NOT_YOUR_TURN;
    } else if (view->phase == DRAFTING) {
        intent.kind = DRAFT_PICK;
        intent.index = pickDraftOffer(view, randomState);
        if (intent.index < 0) return INVALID_ACTION;
    } else if (!pickAction(view, level, randomState, &intent)) {
        return INVALID_ACTION;
    }
    *out = intent;
    return OK;
}
