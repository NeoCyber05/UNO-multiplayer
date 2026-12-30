/*
 * Bot khó: thuật toán Monte Carlo, tức là chơi thử nhiều ván ngẫu nhiên rồi chọn theo kết quả.
 *
 *   botHardMove
 *     1. Liệt kê các nước đi được.
 *     2. Lặp 100 lần:
 *          guessGame       đoán bài đối thủ: chia ngẫu nhiên các lá bot chưa thấy
 *          winsTrialGame   đánh thử từng nước tới hết ván, thắng thì nước đó được một điểm
 *     3. Chọn nước nhiều điểm nhất.
 *
 * Bot không biết bài thật của đối thủ. Đoán 100 lần thì nước nào thắng nhiều là nước tốt
 * với phần lớn khả năng.
 */
#include "bot_internal.h"

#include <assert.h>
#include <stdlib.h>
#include <string.h>

enum {
    TRIAL_COUNT = 100,
    /* Hơn ít ván hơn mức này coi như do may rủi, bot giữ nước của mức trung bình. */
    MIN_EXTRA_WINS = 10,
    /* Chặn ván thử kéo dài vô hạn. Ván thật thường kết thúc trong khoảng 50 đến 80 bước. */
    MAX_TRIAL_STEPS = 600,
    /* Mỗi lá một nước, 8 lá đổi màu có thêm 3 màu nữa, cộng nước mốc và nước không đánh. */
    MAX_MOVES = CARD_COUNT + 8 * 3 + 2
};

/**
 * @brief Dựng một ván có thể đang diễn ra: phần bot thấy giữ nguyên, phần chưa thấy thì đoán.
 * @param[in]  seed Mỗi seed cho một cách chia bài khác nhau.
 * @param[out] game Ván để chơi thử.
 */
static void guessGame(const GameView *view, uint64_t seed, Game *game) {
    Seat me = view->viewerSeat;
    *game = (Game){.mode = view->mode,
                   .phase = PLAYING,
                   .turn = view->turn,
                   .turnNo = view->turnNo,
                   .direction = view->direction,
                   .currentColor = view->currentColor,
                   .winnerSeat = -1,
                   .winnerTeam = -1,
                   .discard = view->discard,
                   .rng = seed};
    game->unoDeclared[me] = true; /* Nếu cần hô UNO thì botChooseMove đã hô trước rồi. */

    /* 1. Đánh dấu các lá đã thấy: chồng đã đánh, bài của bot và của đồng đội. Mã lá "c7" là số 7. */
    bool seen[CARD_COUNT + 1] = {false};
    for (int i = 0; i < view->discard.count; i++) {
        seen[atoi(view->discard.cards[i].id + 1)] = true;
    }
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        const PlayerView *player = &view->players[seat];
        game->team[seat] = player->team;
        game->hands[seat] = player->hand; /* Bài của đối thủ ở đây là tay bài rỗng. */
        for (int i = 0; i < player->hand.count; i++) {
            seen[atoi(player->hand.cards[i].id + 1)] = true;
        }
    }
    /* Vừa rút xong thì chỉ được đánh đúng lá vừa rút, cũng là lá hợp lệ duy nhất. */
    for (int i = 0; view->canPass && i < game->hands[me].count; i++) {
        if (view->legal[i])
            memcpy(game->drawnCardId, game->hands[me].cards[i].id, sizeof game->drawnCardId);
    }

    /* 2. Gom các lá chưa thấy thành chồng rút rồi xáo. */
    Pile full;
    gameBuildDeck(&full);
    for (int i = 0; i < full.count; i++) {
        if (!seen[atoi(full.cards[i].id + 1)])
            game->deck.cards[game->deck.count++] = full.cards[i];
    }
    gameShuffleDeck(game);

    /* 3. Chia cho mỗi đối thủ đúng số lá họ đang cầm. */
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        const PlayerView *player = &view->players[seat];
        if (player->handVisible) continue;
        assert(game->deck.count >= player->cardCount);
        for (int i = 0; i < player->cardCount; i++) {
            game->hands[seat].cards[i] = game->deck.cards[--game->deck.count];
        }
        game->hands[seat].count = player->cardCount;
    }
}

/* Đi thử nước đầu, rồi cả bốn ghế đánh theo mức trung bình tới hết ván.
 * Trả true nếu bot hoặc đội của bot thắng. */
static bool winsTrialGame(Game game, Seat me, const Intent *first, uint64_t randomState) {
    EventBatch events;
    if (gameApplyMove(&game, me, first, &events) != OK) return false;
    for (int step = 0; game.phase != FINISHED && step < MAX_TRIAL_STEPS; step++) {
        GameView view;
        Intent intent;
        if (viewBuild(&game, game.turn, &view) != OK ||
            botChooseMove(&view, NORMAL, &randomState, &intent) != OK ||
            gameApplyMove(&game, game.turn, &intent, &events) != OK)
            return false;
    }
    return game.winnerSeat == me || (game.winnerTeam >= 0 && game.winnerTeam == game.team[me]);
}

bool botHardMove(const GameView *view, uint64_t *randomState, Intent *intent) {
    const Pile *hand = &view->players[view->viewerSeat].hand;
    Intent moves[MAX_MOVES];
    int moveCount = 0;

    /* 1. Liệt kê các nước cần thử. Nước đầu tiên là nước của mức trung bình, dùng làm mốc. */
    Intent move = *intent;
    if (!botNormalMove(view, randomState, intent)) return false;
    if (intent->kind != PLAY) return true; /* Không có lá nào đánh được thì khỏi thử. */
    moves[moveCount++] = *intent;
    move.kind = view->canPass ? PASS : DRAW; /* Không đánh cũng là một nước. */
    moves[moveCount++] = move;
    move.kind = PLAY;
    for (int i = 0; i < hand->count; i++) {
        if (!view->legal[i]) continue;
        memcpy(move.cardId, hand->cards[i].id, sizeof move.cardId);
        /* Lá đổi màu là bốn nước, mỗi màu một nước. Lá thường không cần chọn màu. */
        bool wild = hand->cards[i].color == WILD_COLOR;
        for (Color color = wild ? RED : NO_COLOR; color <= (wild ? BLUE : NO_COLOR); color++) {
            move.color = color;
            moves[moveCount++] = move;
        }
    }

    /* 2. Mỗi lần đoán bài, thử mọi nước trên cùng ván đó để so sánh công bằng. */
    int wins[MAX_MOVES] = {0};
    for (int trial = 0; trial < TRIAL_COUNT; trial++) {
        uint64_t seed = gameRandom(randomState);
        Game guessed;
        guessGame(view, seed, &guessed);
        for (int k = 0; k < moveCount; k++) {
            if (winsTrialGame(guessed, view->viewerSeat, &moves[k], seed)) wins[k]++;
        }
    }

    /* 3. Chọn nước thắng nhiều nhất, nhưng phải hơn hẳn nước của mức trung bình mới đổi. */
    int best = 0;
    for (int k = 1; k < moveCount; k++) {
        if (wins[k] >= wins[0] + MIN_EXTRA_WINS && wins[k] > wins[best]) best = k;
    }
    *intent = moves[best];
    return true;
}
