/*
 * Góc nhìn của một người chơi: server giữ cả ván, mỗi người chỉ nhận phần mình được thấy.
 *
 *   sendGameState (match.c)
 *     -> viewBuild   chép ván thành GameView, giấu bài của đối thủ
 *     -> viewJson    đổi GameView thành JSON của tin GAME_STATE
 *     -> gửi qua TCP cho đúng người đó
 *
 * Bot cũng nhận GameView, nên bot không thể nhìn bài đối thủ.
 */
#include "view.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

Status viewBuild(const Game *game, Seat viewer, GameView *view) {
    if (!game || !view || viewer >= SEAT_COUNT) return BAD_REQUEST;
    *view = (GameView){.viewerSeat = viewer,
                       .turn = game->turn,
                       .mode = game->mode,
                       .phase = game->phase,
                       .direction = game->direction,
                       .drawCount = game->deck.count,
                       .winnerSeat = game->winnerSeat,
                       .winnerTeam = game->winnerTeam,
                       .turnNo = game->turnNo,
                       .revision = game->revision,
                       .currentColor = game->currentColor,
                       .topCard = game->discard.cards[game->discard.count - 1],
                       .canSayUno = gameCanSayUno(game, viewer)};
    /* 1. Chồng đã đánh, và các lá đang mở nếu ván còn ở vòng chọn bài. */
    view->discard.count = game->discard.count;
    memcpy(view->discard.cards, game->discard.cards, (size_t)game->discard.count * sizeof(Card));
    if (game->phase == DRAFTING) view->draft = game->draft;
    /* 2. Tới lượt người xem thì cho biết được rút, được bỏ lượt và những lá đánh được. */
    if (viewer == game->turn && game->phase == PLAYING) {
        view->canPass = game->drawnCardId[0] != 0;
        view->canDraw = !view->canPass;
        for (int k = 0; k < game->hands[viewer].count; k++)
            view->legal[k] = gameCanPlayCard(game, viewer, &game->hands[viewer].cards[k]);
    }
    /* 3. Bốn ghế: ai cũng thấy số lá, nhưng chỉ thấy lá của mình và của đồng đội. */
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        PlayerView *player = &view->players[seat];
        player->player = game->players[seat];
        player->team = game->team[seat];
        player->cardCount = game->hands[seat].count;
        player->handVisible =
            seat == viewer || (player->team >= 0 && player->team == game->team[viewer]);
        if (player->handVisible) {
            player->hand.count = player->cardCount;
            memcpy(player->hand.cards, game->hands[seat].cards,
                   (size_t)player->cardCount * sizeof(Card));
        }
    }
    return OK;
}

static const char *const COLOR_NAMES[] = {"", "red", "yellow", "green", "blue", "wild"};
static const char *const CARD_VALUE_NAMES[] = {
    "0", "1", "2",    "3",       "4",     "5",           "6",    "7",
    "8", "9", "skip", "reverse", "draw2", "discard_all", "wild", "wild4"};
static const char *const MODE_NAMES[] = {"classic", "2v2", "side", "draft"};
static const char *const PHASE_NAMES[] = {"PLAYING", "FINISHED", "DRAFT"};
static const char *const BOT_LEVEL_NAMES[] = {"easy", "normal", "hard"};

static json_object *cardJson(const Card *card) {
    json_object *json = json_object_new_object();
    json_object_object_add(json, "id", json_object_new_string(card->id));
    json_object_object_add(json, "color", json_object_new_string(COLOR_NAMES[card->color]));
    json_object_object_add(json, "value", json_object_new_string(CARD_VALUE_NAMES[card->value]));
    return json;
}

static json_object *playerJson(const PlayerView *player, Seat seat) {
    const PlayerSpec *info = &player->player;
    json_object *json = json_object_new_object();
    char userId[21]; /* Số 64 bit gửi dạng chuỗi vì JavaScript không giữ đủ chính xác. */
    snprintf(userId, sizeof userId, "%" PRIu64, info->userId);
    json_object_object_add(json, "seat", json_object_new_int(seat));
    json_object_object_add(json, "userId", json_object_new_string(userId));
    json_object_object_add(json, "name", json_object_new_string(info->name));
    json_object_object_add(json, "avatar", json_object_new_string(info->avatar));
    json_object_object_add(json, "team", json_object_new_int(player->team));
    json_object_object_add(json, "cardCount", json_object_new_int(player->cardCount));
    json_object_object_add(json, "connected", json_object_new_boolean(player->connected));
    json_object_object_add(json, "isBot", json_object_new_boolean(info->isBot));
    json_object_object_add(
        json, "botLevel",
        info->isBot ? json_object_new_string(BOT_LEVEL_NAMES[info->botLevel]) : NULL);
    /* Bài của đối thủ không có trong JSON, nên sửa client cũng không xem được. */
    if (player->handVisible) {
        json_object *hand = json_object_new_array();
        for (int i = 0; i < player->hand.count; i++) {
            json_object_array_add(hand, cardJson(&player->hand.cards[i]));
        }
        json_object_object_add(json, "hand", hand);
    }
    return json;
}

json_object *viewJson(const GameView *view) {
    /* 1. Thông tin chung của ván: lượt, chiều đánh, màu, lá trên cùng, thời gian. */
    bool teams = view->mode == TWO_V_TWO || view->mode == SIDE;
    json_object *json = json_object_new_object();
    json_object_object_add(json, "matchId", json_object_new_string(view->matchId));
    json_object_object_add(json, "revision", json_object_new_uint64(view->revision));
    json_object_object_add(json, "viewerSeat", json_object_new_int(view->viewerSeat));
    json_object_object_add(json, "mode", json_object_new_string(MODE_NAMES[view->mode]));
    json_object_object_add(json, "teams", json_object_new_boolean(teams));
    json_object_object_add(json, "turn", json_object_new_int(view->turn));
    json_object_object_add(json, "turnNo", json_object_new_uint64(view->turnNo));
    json_object_object_add(json, "direction", json_object_new_int(view->direction));
    json_object_object_add(json, "currentColor",
                           json_object_new_string(COLOR_NAMES[view->currentColor]));
    json_object_object_add(json, "topCard", cardJson(&view->topCard));
    json_object_object_add(json, "drawCount", json_object_new_int(view->drawCount));
    json_object_object_add(json, "phase", json_object_new_string(PHASE_NAMES[view->phase]));
    json_object_object_add(json, "deadline", json_object_new_uint64(view->deadline));
    json_object_object_add(json, "serverNowMs", json_object_new_uint64(view->serverNowMs));
    json_object_object_add(json, "durationMs", json_object_new_uint64(view->durationMs));

    /* 2. Những việc người xem được làm lúc này, để client bật nút và làm nổi lá đánh được. */
    json_object_object_add(json, "canDraw", json_object_new_boolean(view->canDraw));
    json_object_object_add(json, "canPass", json_object_new_boolean(view->canPass));
    json_object_object_add(json, "canSayUno", json_object_new_boolean(view->canSayUno));
    json_object *legalCardIds = json_object_new_array();
    const Pile *hand = &view->players[view->viewerSeat].hand;
    for (int i = 0; i < hand->count; i++) {
        if (view->legal[i]) {
            json_object_array_add(legalCardIds, json_object_new_string(hand->cards[i].id));
        }
    }
    json_object_object_add(json, "legalCardIds", legalCardIds);

    /* 3. Bốn người chơi. */
    json_object *players = json_object_new_array();
    for (Seat seat = 0; seat < SEAT_COUNT; seat++) {
        json_object_array_add(players, playerJson(&view->players[seat], seat));
    }
    json_object_object_add(json, "players", players);

    /* 4. Các lá đang mở ở chế độ Draft. Ô đã lấy để null để chỉ số client gửi lên vẫn khớp. */
    bool drafting = view->phase == DRAFTING;
    json_object *offers = json_object_new_array();
    for (int i = 0; drafting && i < DRAFT_OFFER_COUNT; i++) {
        const Offer *offer = &view->draft.offers[i];
        json_object_array_add(offers, offer->occupied ? cardJson(&offer->card) : NULL);
    }
    json_object_object_add(json, "offers", offers);
    json_object_object_add(json, "draftTurn",
                           drafting ? json_object_new_uint64(view->draft.turn) : NULL);

    /* 5. Người thắng, chỉ có khi ván đã kết thúc. */
    json_object *winner = NULL;
    if (view->phase == FINISHED) {
        winner = json_object_new_object();
        json_object_object_add(winner, "seat", json_object_new_int(view->winnerSeat));
        json_object_object_add(winner, "team", json_object_new_int(view->winnerTeam));
    }
    json_object_object_add(json, "winner", winner);
    return json;
}
