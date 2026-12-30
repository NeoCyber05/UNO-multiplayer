#include "bot.h"

#include <limits.h>
#include <string.h>

enum {
    WINNING_PLAY_SCORE = 1000,
    WILD_POINTS = 50,
    ACTION_POINTS = 20,
    /* Mỗi màu có 14 loại lá, hai loại lá đổi màu nhân bốn màu, thêm rút bài hoặc bỏ lượt. */
    MAX_MOVES = 4 * 14 + 2 * 4 + 1,
    SIMULATED_WORLDS = 100,
    /* Hơn ít ván hơn mức này coi như do may rủi, bot giữ nước của mức thường. */
    MIN_EXTRA_WINS = 10,
    /* Chặn ván thử kéo dài vô hạn. Ván thật thường kết thúc trong khoảng 50 đến 80 bước. */
    MAX_SIMULATED_STEPS = 600
};

/* Một nước đi ở mức khó. Hai lá giống hệt nhau chỉ cần thử một lần. */
typedef struct {
    Intent intent;
    Color color;
    Value value;
} Move;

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

static int cardPoints(const Card *card) {
    if (card->color == WILD_COLOR) return WILD_POINTS;
    return card->value > NINE ? ACTION_POINTS : (int)card->value;
}

static int scorePlay(const GameView *view, const Card *card, BotLevel level, int sameColorCount) {
    if (level == EASY) return cardPoints(card);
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
    int shed = card->value == DISCARD_ALL ? sameColorCount : 1;
    if (shed == me->cardCount) return WINNING_PLAY_SCORE;
    score += 2 * shed;
    /* Ưu tiên cản người sắp hết bài và tránh cản đồng đội. */
    bool blocks = card->value == SKIP || card->value == DRAW_TWO || card->value == WILD_FOUR ||
                  card->value == REVERSE;
    if (blocks && friendly) score -= 40;
    if (blocks && !friendly && threat) score += 40;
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

/* Ưu tiên màu còn nhiều lá để dễ đánh tiếp. */
static Color pickWildColor(const int colorCounts[], uint64_t *randomState) {
    int best = INT_MIN;
    unsigned ties = 0;
    Color selected = NO_COLOR;
    for (Color color = RED; color <= BLUE; color++) {
        if (prefer(colorCounts[color], &best, &ties, randomState))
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
            intent->color = pickWildColor(colorCounts, randomState);
    } else if (view->canPass) {
        intent->kind = PASS;
    } else if (view->canDraw) {
        intent->kind = DRAW;
    } else {
        return false;
    }
    return true;
}

/* ===== Mức khó: Monte Carlo ===== */

static void addMove(Move moves[], int *count, Move move) {
    for (int i = 0; i < *count; i++) {
        const Move *known = &moves[i];
        if (known->intent.kind == move.intent.kind && known->intent.color == move.intent.color &&
            known->color == move.color && known->value == move.value)
            return;
    }
    moves[(*count)++] = move;
}

/* Nước của mức thường luôn đứng đầu để làm mốc so sánh. */
static int listMoves(const GameView *view, const Intent *normal, Move moves[]) {
    const Pile *hand = &view->players[view->viewerSeat].hand;
    int count = 0;
    Move first = {.intent = *normal};
    for (int i = 0; normal->kind == PLAY && i < hand->count; i++) {
        if (strcmp(hand->cards[i].id, normal->cardId)) continue;
        first.color = hand->cards[i].color;
        first.value = hand->cards[i].value;
    }
    addMove(moves, &count, first);
    for (int i = 0; i < hand->count; i++) {
        if (!view->legal[i]) continue;
        const Card *card = &hand->cards[i];
        Move move = {.intent = *normal, .color = card->color, .value = card->value};
        move.intent.kind = PLAY;
        move.intent.color = NO_COLOR;
        memcpy(move.intent.cardId, card->id, sizeof move.intent.cardId);
        if (card->color != WILD_COLOR) {
            addMove(moves, &count, move);
            continue;
        }
        for (Color color = RED; color <= BLUE; color++) {
            move.intent.color = color;
            addMove(moves, &count, move);
        }
    }
    Move wait = {.intent = *normal};
    wait.intent.kind = view->canPass ? PASS : DRAW;
    wait.intent.color = NO_COLOR;
    addMove(moves, &count, wait);
    return count;
}

static bool pileHas(const Pile *pile, const char *cardId) {
    for (int i = 0; i < pile->count; i++) {
        if (!strcmp(pile->cards[i].id, cardId)) return true;
    }
    return false;
}

static bool cardSeen(const GameView *view, const char *cardId) {
    if (pileHas(&view->discard, cardId)) return true;
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        if (view->players[seat].handVisible && pileHas(&view->players[seat].hand, cardId))
            return true;
    }
    return false;
}

/**
 * @brief Dựng lại ván từ những gì ghế bot thấy, các lá chưa thấy nằm hết trong chồng rút.
 * @return false nếu số lá chưa thấy không đủ chia cho các tay bài ẩn.
 */
static bool rebuildGame(const GameView *view, Game *game) {
    Seat me = view->viewerSeat;
    *game = (Game){.mode = view->mode,
                   .phase = PLAYING,
                   .turn = view->turn,
                   .turnNo = view->turnNo,
                   .direction = view->direction,
                   .currentColor = view->currentColor,
                   .winnerSeat = -1,
                   .winnerTeam = -1};
    game->discard = view->discard;
    int hiddenCount = 0;
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        const PlayerView *player = &view->players[seat];
        game->team[seat] = player->team;
        if (player->handVisible)
            game->hands[seat] = player->hand;
        else
            hiddenCount += player->cardCount;
    }
    /* botChoose đã hô UNO trước khi tới đây nếu cần hô. */
    game->unoDeclared[me] = true;
    for (int i = 0; view->canPass && i < game->hands[me].count; i++) {
        if (view->legal[i])
            memcpy(game->drawnCardId, game->hands[me].cards[i].id, sizeof game->drawnCardId);
    }
    Pile full;
    gameBuildDeck(&full);
    for (int i = 0; i < full.count; i++) {
        if (!cardSeen(view, full.cards[i].id))
            game->deck.cards[game->deck.count++] = full.cards[i];
    }
    return hiddenCount <= game->deck.count;
}

/* Chia ngẫu nhiên các lá chưa thấy cho những tay bài ẩn, phần còn lại là chồng rút. */
static void dealHiddenCards(const GameView *view, uint64_t seed, Game *world) {
    world->rng = seed;
    gameShuffleDeck(world);
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        const PlayerView *player = &view->players[seat];
        if (player->handVisible) continue;
        world->deck.count -= player->cardCount;
        world->hands[seat].count = player->cardCount;
        memcpy(world->hands[seat].cards, &world->deck.cards[world->deck.count],
               (size_t)player->cardCount * sizeof(Card));
    }
}

/* Đi nước đầu rồi cho cả bốn ghế đánh theo mức thường tới hết ván. */
static bool winsAfter(Game *game, Seat me, const Intent *first, uint64_t randomState) {
    EventBatch events;
    if (gameApply(game, me, first, &events) != OK) return false;
    for (int step = 0; game->phase != FINISHED && step < MAX_SIMULATED_STEPS; step++) {
        GameView view;
        Intent intent;
        if (viewBuild(game, game->turn, &view) != OK ||
            botChoose(&view, NORMAL, &randomState, &intent) != OK ||
            gameApply(game, game->turn, &intent, &events) != OK)
            return false;
    }
    return game->winnerSeat == me ||
           (game->winnerTeam >= 0 && game->winnerTeam == game->team[me]);
}

/**
 * @brief Thay nước của mức thường nếu chơi thử cho thấy có nước thắng nhiều hơn hẳn.
 * @param[in]     view        Trạng thái ván nhìn từ ghế bot.
 * @param[in,out] randomState Trạng thái ngẫu nhiên của bot.
 * @param[in,out] intent      Nước của mức thường, được thay bằng nước tốt hơn nếu có.
 */
static void improveBySimulation(const GameView *view, uint64_t *randomState, Intent *intent) {
    Move moves[MAX_MOVES];
    int moveCount = listMoves(view, intent, moves);
    Game known;
    if (moveCount == 1 || !rebuildGame(view, &known)) return;

    int wins[MAX_MOVES] = {0};
    for (int i = 0; i < SIMULATED_WORLDS; i++) {
        uint64_t seed = gameRandom(randomState);
        Game world = known;
        dealHiddenCards(view, seed, &world);
        /* Mọi nước thử trên cùng thế bài và cùng seed để chênh lệch là do nước đi. */
        for (int k = 0; k < moveCount; k++) {
            Game trial = world;
            wins[k] += winsAfter(&trial, view->viewerSeat, &moves[k].intent, seed);
        }
    }
    int best = 0;
    for (int k = 1; k < moveCount; k++) {
        if (wins[k] >= wins[0] + MIN_EXTRA_WINS && wins[k] > wins[best]) best = k;
    }
    *intent = moves[best].intent;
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
    } else if (level == HARD) {
        improveBySimulation(view, randomState, &intent);
    }
    *out = intent;
    return OK;
}
