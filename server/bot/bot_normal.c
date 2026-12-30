/*
 * Bot trung bình: chấm điểm từng lá theo tình huống trên bàn rồi đánh lá điểm cao nhất.
 *
 *   - Đánh được hết bài thì chọn ngay.
 *   - Người kế tiếp là đối thủ sắp hết bài: ưu tiên lá chặn.
 *   - Người kế tiếp là đồng đội: tránh lá chặn.
 *   - Lá đổi màu bị trừ điểm để dành cho lúc cần.
 */
#include "bot_internal.h"

enum { WINNING_SCORE = 1000, FEW_CARDS = 2 };

/* Người ngồi kế tiếp là ai, dùng làm cột của bảng điểm lá chặn. */
enum { TEAMMATE, RIVAL_NEAR_WIN, RIVAL };

/* Điểm của các lá chặn người kế tiếp. */
static const int BLOCK_SCORES[][3] = {
    /*               đồng đội  đối thủ sắp thắng  đối thủ khác */
    [SKIP]      = {-48,      52,                6},
    [REVERSE]   = {-38,      42,                2},
    [DRAW_TWO]  = {-48,      52,                6},
    [WILD_FOUR] = {-56,      54,                -2},
};

static int scoreCard(const GameView *view, const Card *card) {
    const PlayerView *me = &view->players[view->viewerSeat];

    /* 1. Đánh lá này bỏ được mấy lá? Lá bỏ cùng màu bỏ luôn mọi lá cùng màu trên tay. */
    int removed = 1;
    if (card->value == DISCARD_ALL) {
        removed = 0;
        for (int i = 0; i < me->hand.count; i++) {
            if (me->hand.cards[i].color == card->color) removed++;
        }
    }
    if (removed == me->cardCount) return WINNING_SCORE;

    /* 2. Điểm chung: bỏ được nhiều lá hơn và giữ đúng màu đang đánh thì tốt hơn. */
    int score = 2 * removed;
    if (card->color == view->currentColor) score += 2;

    /* 3. Điểm riêng của lá chức năng. Lá chặn phải xem người kế tiếp là ai. */
    Seat nextSeat = (Seat)((SEAT_COUNT + view->turn + view->direction) % SEAT_COUNT);
    const PlayerView *next = &view->players[nextSeat];
    int target = RIVAL;
    if (me->team >= 0 && me->team == next->team)
        target = TEAMMATE;
    else if (next->cardCount <= FEW_CARDS)
        target = RIVAL_NEAR_WIN;

    switch (card->value) {
    case SKIP:
    case REVERSE:
    case DRAW_TWO:
    case WILD_FOUR:
        return score + BLOCK_SCORES[card->value][target];
    case DISCARD_ALL:
        return score + 3 * removed;
    case WILD:
        return score - 4;
    default: /* Lá số. */
        return score;
    }
}

bool botNormalMove(const GameView *view, uint64_t *randomState, Intent *intent) {
    const Pile *hand = &view->players[view->viewerSeat].hand;
    int scores[CARD_COUNT];
    for (int i = 0; i < hand->count; i++) {
        scores[i] = scoreCard(view, &hand->cards[i]);
    }
    return botPlayBestCard(view, scores, randomState, intent);
}
