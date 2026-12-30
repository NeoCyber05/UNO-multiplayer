#ifndef UNO_GAME_H
#define UNO_GAME_H

#include "shared/contracts.h"

enum {
    CARD_COUNT = 112,
    SEAT_COUNT = 4,
    DRAFT_OFFER_COUNT = SEAT_COUNT,
    CARD_ID_SIZE = 5 /* Mã lá "c1".."c112" và byte NUL. */
};
typedef enum { NO_COLOR, RED, YELLOW, GREEN, BLUE, WILD_COLOR } Color;
typedef enum {
    ZERO,
    ONE,
    TWO,
    THREE,
    FOUR,
    FIVE,
    SIX,
    SEVEN,
    EIGHT,
    NINE,
    SKIP,
    REVERSE,
    DRAW_TWO,
    DISCARD_ALL,
    WILD,
    WILD_FOUR
} Value;
typedef struct {
    char id[CARD_ID_SIZE];
    Color color;
    Value value;
} Card;
typedef struct {
    int count;
    Card cards[CARD_COUNT];
} Pile;
typedef enum { PLAY, DRAW, PASS, SAY_UNO, DRAFT_PICK, LEAVE, CHAT } IntentKind;
typedef struct {
    IntentKind kind;
    MatchId matchId; /* Bộ điều phối dùng mã này để xác định trận nhận lệnh. */
    uint32_t turnNo, draftTurn;
    char cardId[CARD_ID_SIZE];
    Color color;
    int index, chatId;
} Intent;
typedef enum { PLAYING, FINISHED, DRAFTING } Phase;
typedef struct {
    bool occupied;
    Card card;
} Offer;
typedef struct {
    uint32_t turn;
    Offer offers[DRAFT_OFFER_COUNT];
} DraftState;
typedef struct {
    Mode mode;
    Phase phase;
    PlayerSpec players[SEAT_COUNT];
    Pile deck, discard, hands[SEAT_COUNT];
    DraftState draft;
    Color currentColor;
    Seat turn;
    uint32_t turnNo;
    int direction, winnerSeat, winnerTeam, team[SEAT_COUNT];
    char drawnCardId[CARD_ID_SIZE]; /* Nếu có, đây là lá duy nhất được đánh sau khi rút. */
    bool unoDeclared[SEAT_COUNT];
    PlayerStats stats[SEAT_COUNT];
    uint64_t rng, revision, eventSeq;
} Game;

/**
 * @brief Chia bài theo seed để tái lập ván.
 *
 * Thông tin người chơi được sao chép.
 */
Status gameInit(Game *game, Mode mode, const PlayerSpec players[SEAT_COUNT], uint64_t seed);

/**
 * @brief Xếp đủ 112 lá của bộ bài theo thứ tự mã, chưa xáo.
 */
void gameBuildDeck(Pile *deck);

/**
 * @brief Xáo chồng rút bằng Fisher–Yates theo rng của ván, để cùng seed cho cùng thứ tự bài.
 */
void gameShuffleDeck(Game *game);

/**
 * @brief Áp dụng nước đi lên trạng thái dự kiến và trả các sự kiện để bộ điều phối lưu.
 */
Status gameApplyMove(Game *game, Seat actor, const Intent *intent, EventBatch *out);

/**
 * @brief Hết giờ đánh bài sẽ chuyển lượt, rút một lá nếu chưa rút.
 *
 * Lượt đã đổi trả STALE_TURN.
 */
Status gameTurnTimeout(Game *game, uint32_t expectedTurn, EventBatch *out);

/**
 * @brief Hết giờ chọn bài sẽ lấy ô còn lá có chỉ số nhỏ nhất.
 *
 * Lượt chọn đã đổi trả STALE_TURN.
 */
Status gameDraftTimeout(Game *game, uint32_t expectedPick, EventBatch *out);

/**
 * @brief Kiểm tra luật và giới hạn sau khi rút.
 *
 * Bên gọi xác nhận lá thuộc tay actor.
 */
bool gameCanPlayCard(const Game *game, Seat actor, const Card *card);

/**
 * @brief Chỉ được hô UNO khi chưa hô ở lượt này và có nước đi hợp lệ để còn một lá.
 */
bool gameCanSayUno(const Game *game, Seat seat);

/**
 * @brief Cập nhật state và trả số kế tiếp theo SplitMix64.
 *
 * Seed 0 cũng hợp lệ.
 */
uint64_t gameRandom(uint64_t *state);

#endif
