/*
 * Bot dễ: đánh lá có điểm cao nhất, không nhìn đối thủ.
 *
 * Điểm tính như luật UNO: lá đổi màu 50, lá chức năng 20, lá số bằng số ghi trên lá.
 * Vì vậy bot dễ hay phí lá đổi màu và không biết chặn người sắp hết bài.
 */
#include "bot_internal.h"

enum { WILD_POINTS = 50, ACTION_POINTS = 20 };

bool botEasyMove(const GameView *view, uint64_t *randomState, Intent *intent) {
    const Pile *hand = &view->players[view->viewerSeat].hand;
    int scores[CARD_COUNT];
    for (int i = 0; i < hand->count; i++) {
        const Card *card = &hand->cards[i];
        if (card->color == WILD_COLOR)
            scores[i] = WILD_POINTS;
        else if (card->value > NINE)
            scores[i] = ACTION_POINTS;
        else
            scores[i] = (int)card->value;
    }
    return botPlayBestCard(view, scores, randomState, intent);
}
