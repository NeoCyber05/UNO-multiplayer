/*
 * Bot: phần chung cho cả ba độ khó. Thuật toán của từng độ khó nằm ở file riêng:
 *
 *   bot_easy.c     Dễ          đánh lá có điểm cao nhất
 *   bot_normal.c   Trung bình  chấm điểm từng lá theo tình huống trên bàn
 *   bot_hard.c     Khó         chơi thử mỗi nước 100 ván rồi chọn nước thắng nhiều nhất
 *
 * Luồng chạy: tới lượt bot, checkMatchTimers (match.c) gọi botChooseMove, hàm này gọi thuật toán
 * đúng với độ khó, rồi nước đi được kiểm tra luật như nước đi của người chơi.
 */
#include "bot_internal.h"

#include <limits.h>
#include <string.h>

/* Điểm cao hơn thì chọn. Bằng điểm thì chọn ngẫu nhiên, mỗi lựa chọn có cơ hội như nhau. */
static bool isBetterChoice(int score, int *best, unsigned *ties, uint64_t *randomState) {
    if (score < *best) return false;
    if (score > *best) {
        *best = score;
        *ties = 1;
        return true;
    }
    return gameRandom(randomState) % ++*ties == 0;
}

bool botPlayBestCard(const GameView *view, const int scores[], uint64_t *randomState,
                     Intent *intent) {
    const Pile *hand = &view->players[view->viewerSeat].hand;

    /* 1. Tìm lá điểm cao nhất trong những lá được phép đánh. */
    int selected = -1;
    int best = INT_MIN;
    unsigned ties = 0;
    for (int i = 0; i < hand->count; i++) {
        if (view->legal[i] && isBetterChoice(scores[i], &best, &ties, randomState)) selected = i;
    }

    /* 2. Không có lá nào đánh được: vừa rút rồi thì bỏ lượt, chưa rút thì rút. */
    if (selected < 0) {
        intent->kind = view->canPass ? PASS : DRAW;
        return view->canPass || view->canDraw;
    }
    intent->kind = PLAY;
    memcpy(intent->cardId, hand->cards[selected].id, sizeof intent->cardId);
    if (hand->cards[selected].color != WILD_COLOR) return true;

    /* 3. Lá đổi màu: chọn màu còn nhiều lá nhất trên tay để dễ đánh tiếp. */
    int colorCounts[WILD_COLOR + 1] = {0};
    for (int i = 0; i < hand->count; i++) {
        colorCounts[hand->cards[i].color]++;
    }
    best = INT_MIN;
    ties = 0;
    for (Color color = RED; color <= BLUE; color++) {
        if (isBetterChoice(colorCounts[color], &best, &ties, randomState)) intent->color = color;
    }
    return true;
}

Status botChooseMove(const GameView *view, BotLevel level, uint64_t *randomState, Intent *out) {
    if (!view || !randomState || !out || view->viewerSeat >= SEAT_COUNT) return BAD_REQUEST;
    Intent intent = {.turnNo = view->turnNo, .draftTurn = view->draft.turn};
    memcpy(intent.matchId, view->matchId, sizeof intent.matchId);

    /* 1. Sắp còn một lá thì hô UNO trước. Lần gọi sau mới đánh. */
    if (view->canSayUno) {
        intent.kind = SAY_UNO;
        *out = intent;
        return OK;
    }
    if (view->phase == FINISHED) return INVALID_ACTION;
    if (view->viewerSeat != view->turn) return NOT_YOUR_TURN;

    /* 2. Vòng chọn bài Draft: lấy ngẫu nhiên một lá còn mở, độ khó nào cũng vậy. */
    if (view->phase == DRAFTING) {
        int best = INT_MIN;
        unsigned ties = 0;
        intent.kind = DRAFT_PICK;
        intent.index = -1;
        for (int i = 0; i < DRAFT_OFFER_COUNT; i++) {
            if (view->draft.offers[i].occupied && isBetterChoice(0, &best, &ties, randomState))
                intent.index = i;
        }
        if (intent.index < 0) return INVALID_ACTION;
        *out = intent;
        return OK;
    }

    /* 3. Đánh bài: mỗi độ khó một thuật toán. */
    bool found;
    switch (level) {
    case EASY:
        found = botEasyMove(view, randomState, &intent);
        break;
    case NORMAL:
        found = botNormalMove(view, randomState, &intent);
        break;
    case HARD:
        found = botHardMove(view, randomState, &intent);
        break;
    default:
        return BAD_REQUEST;
    }
    if (!found) return INVALID_ACTION;
    *out = intent;
    return OK;
}
