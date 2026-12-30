#ifndef UNO_VIEW_H
#define UNO_VIEW_H

#include "server/game/game.h"
#include <json-c/json.h>

typedef struct {
    PlayerSpec player;
    int team, cardCount;
    bool connected, handVisible;
    Pile hand;
} PlayerView;

typedef struct {
    Seat viewerSeat, turn;
    Mode mode;
    Phase phase;
    int direction, drawCount, winnerSeat, winnerTeam;
    uint32_t turnNo;
    uint64_t revision;
    Color currentColor;
    Card topCard;
    Pile discard; /* Các lá đã đánh vốn công khai. Chỉ bot dùng, không gửi cho client. */
    DraftState draft;
    PlayerView players[SEAT_COUNT];
    bool legal[CARD_COUNT]; /* Dùng cùng chỉ số với các lá trong tay người xem. */
    bool canDraw, canPass, canSayUno;
    /* Bộ điều phối bổ sung mã trận, mốc thời gian và trạng thái kết nối. */
    MatchId matchId;
    uint64_t deadline, serverNowMs, durationMs;
} GameView;

/**
 * @brief Tạo dữ liệu chỉ lộ tay bài của người xem và đồng đội.
 */
Status viewBuild(const Game *game, Seat viewer, GameView *view);

/**
 * @brief Tạo payload GAME_STATE.
 *
 * Bên gọi giải phóng JSON khi thành công. Không tạo được JSON trả BUSY.
 */
Status viewJson(const GameView *view, json_object **out);

#endif
