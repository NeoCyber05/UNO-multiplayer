#include "server/bot/bot.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>

static EventBatch events;
static const PlayerSpec PLAYERS[4] = {{0}};

static Intent choose(Game *game, BotLevel level, uint64_t *randomState) {
    GameView view;
    assert(viewBuild(game, game->turn, &view) == OK);
    uint64_t copy = *randomState;
    Intent intent, repeatedIntent;
    assert(botChooseMove(&view, level, randomState, &intent) == OK);
    assert(botChooseMove(&view, level, &copy, &repeatedIntent) == OK && *randomState == copy);
    assert(intent.kind == repeatedIntent.kind && intent.index == repeatedIntent.index &&
           intent.color == repeatedIntent.color && !strcmp(intent.cardId, repeatedIntent.cardId));
    return intent;
}

static void testTactics(void) {
    Game game;
    uint64_t randomState = 7;
    assert(gameInit(&game, SIDE, PLAYERS, 3) == OK);
    game.currentColor = RED;
    game.hands[0] =
        (Pile){.count = 3, .cards = {{"c1", RED, ONE}, {"c2", RED, DRAW_TWO}, {"c3", BLUE, TWO}}};
    game.hands[1].count = 1;
    Intent intent = choose(&game, NORMAL, &randomState);
    assert(intent.kind == PLAY && !strcmp(intent.cardId, "c1"));
    game.direction = -1;
    game.hands[3].count = 1;
    intent = choose(&game, NORMAL, &randomState);
    assert(intent.kind == PLAY && !strcmp(intent.cardId, "c2"));
    game.hands[0].cards[0] = (Card){"c1", RED, DISCARD_ALL};
    game.hands[0].cards[2].color = RED;
    intent = choose(&game, NORMAL, &randomState);
    assert(intent.kind == PLAY && !strcmp(intent.cardId, "c1"));

    game.currentColor = GREEN;
    game.discard.cards[0].value = THREE;
    assert(choose(&game, NORMAL, &randomState).kind == DRAW);
    GameView view;
    assert(viewBuild(&game, 0, &view) == OK);
    view.canDraw = false;
    view.canPass = true;
    assert(botChooseMove(&view, EASY, &randomState, &intent) == OK && intent.kind == PASS);
    assert(viewBuild(&game, 1, &view) == OK && botChooseMove(&view, HARD, &randomState, &intent) != OK);
}

/* Lấy đúng lá này khỏi chồng rút để ván vẫn đủ 112 lá khác nhau. */
static void takeCard(Game *game, Pile *target, Color color, Value value) {
    Pile *deck = &game->deck;
    for (int i = 0; i < deck->count; i++) {
        if (deck->cards[i].color != color || deck->cards[i].value != value) continue;
        target->cards[target->count++] = deck->cards[i];
        deck->cards[i] = deck->cards[--deck->count];
        return;
    }
    assert(!"card is not in the deck");
}

/* Bàn đang là Đỏ 7. Người chơi ghế 0 tự nhận bài qua takeCard. */
static void openTable(Game *game, Mode mode) {
    assert(gameInit(game, mode, PLAYERS, 3) == OK);
    gameBuildDeck(&game->deck);
    game->discard.count = 0;
    for (Seat seat = 0; seat < SEAT_COUNT; seat++)
        game->hands[seat].count = 0;
    takeCard(game, &game->discard, RED, SEVEN);
    game->currentColor = RED;
}

static void dealRest(Game *game, Seat seat, int count) {
    while (game->hands[seat].count < count)
        game->hands[seat].cards[game->hands[seat].count++] = game->deck.cards[--game->deck.count];
}

static Value chosenValue(const Game *game, const Intent *intent) {
    const Pile *hand = &game->hands[game->turn];
    for (int i = 0; i < hand->count; i++)
        if (!strcmp(hand->cards[i].id, intent->cardId)) return hand->cards[i].value;
    assert(!"chosen card is not in hand");
    return ZERO;
}

/* Mức dễ chỉ nhìn điểm của lá, mức thường để dành lá đổi màu và biết chặn. */
static void testEasyDropsHighestCard(void) {
    Game game;
    uint64_t randomState = 5;
    openTable(&game, CLASSIC);
    takeCard(&game, &game.hands[0], RED, TWO);
    takeCard(&game, &game.hands[0], RED, NINE);
    takeCard(&game, &game.hands[0], BLUE, ONE);
    for (Seat seat = 1; seat < SEAT_COUNT; seat++)
        dealRest(&game, seat, seat == 1 ? 1 : 7);
    Intent intent = choose(&game, EASY, &randomState);
    assert(intent.kind == PLAY && chosenValue(&game, &intent) == NINE);
    takeCard(&game, &game.hands[0], RED, SKIP);
    intent = choose(&game, EASY, &randomState);
    assert(intent.kind == PLAY && chosenValue(&game, &intent) == SKIP);
    takeCard(&game, &game.hands[0], WILD_COLOR, WILD);
    intent = choose(&game, EASY, &randomState);
    assert(intent.kind == PLAY && chosenValue(&game, &intent) == WILD && intent.color == RED);
    intent = choose(&game, NORMAL, &randomState);
    assert(intent.kind == PLAY && chosenValue(&game, &intent) == SKIP);
}

/* Đồng đội ngồi kế tiếp chỉ còn Xanh dương 9. Đổi sang xanh dương là đội thắng ngay. */
static void testHardLooksAhead(void) {
    Game game;
    uint64_t randomState = 11;
    openTable(&game, SIDE);
    takeCard(&game, &game.hands[0], RED, FIVE);
    takeCard(&game, &game.hands[0], GREEN, TWO);
    takeCard(&game, &game.hands[0], GREEN, THREE);
    takeCard(&game, &game.hands[0], WILD_COLOR, WILD);
    takeCard(&game, &game.hands[1], BLUE, NINE);
    dealRest(&game, 2, 5);
    dealRest(&game, 3, 5);
    Intent intent = choose(&game, NORMAL, &randomState);
    assert(intent.kind == PLAY && chosenValue(&game, &intent) == FIVE);
    uint64_t sameState = randomState;
    intent = choose(&game, HARD, &randomState);
    assert(intent.kind == PLAY && chosenValue(&game, &intent) == WILD && intent.color == BLUE);

    /* Tráo bài ẩn giữa đối thủ và chồng rút: bot không thấy nên phải đi y như cũ. */
    for (int i = 0; i < game.hands[2].count; i++) {
        Card hidden = game.hands[2].cards[i];
        game.hands[2].cards[i] = game.deck.cards[i];
        game.deck.cards[i] = hidden;
    }
    Intent repeated = choose(&game, HARD, &sameState);
    assert(!strcmp(repeated.cardId, intent.cardId) && repeated.color == intent.color);
    assert(sameState == randomState);
}

/* Mức khó chơi thử cả ván ở mỗi lượt nên chỉ chạy đủ mỗi chế độ một ván. */
static const uint64_t MATCHES_PER_LEVEL[] = {[EASY] = 100, [NORMAL] = 100, [HARD] = 4};

int main(void) {
    testTactics();
    testEasyDropsHighestCard();
    testHardLooksAhead();
    bool uno = false, wild = false, draft = false, draw = false;
    for (BotLevel level = EASY; level <= HARD; level++) {
        for (uint64_t seed = 0; seed < MATCHES_PER_LEVEL[level]; seed++) {
            Game game;
            uint64_t randomState = seed;
            assert(gameInit(&game, (Mode)(seed % 4), PLAYERS, seed) == OK);
            int steps = 0;
            while (game.phase != FINISHED && steps++ < 2000) {
                Intent intent = choose(&game, level, &randomState);
                assert(gameApplyMove(&game, game.turn, &intent, &events) == OK);
                uno |= intent.kind == SAY_UNO;
                draft |= intent.kind == DRAFT_PICK;
                wild |= intent.kind == PLAY && intent.color != NO_COLOR;
                draw |= intent.kind == DRAW;
            }
            assert(game.phase == FINISHED);
        }
    }
    assert(uno && wild && draft && draw);
    puts("Three bot levels completed 204 seeded matches");
}
