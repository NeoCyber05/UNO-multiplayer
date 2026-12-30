#define _DEFAULT_SOURCE
#include "server/core/log.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static char gText[8192];

/* Đọc lại cả file log của trận rồi xoá để lần sau bắt đầu từ file trống. */
static void readLog(const char *dir, const char *matchId) {
    char path[256];
    snprintf(path, sizeof path, "%s/%s.txt", dir, matchId);
    FILE *file = fopen(path, "r");
    assert(file);
    size_t length = fread(gText, 1, sizeof gText - 1, file);
    gText[length] = '\0';
    fclose(file);
    assert(remove(path) == 0);
}

static void expectText(const char *text) {
    if (strstr(gText, text)) return;
    fprintf(stderr, "Thiếu \"%s\" trong log:\n%s\n", text, gText);
    abort();
}

int main(void) {
    PlayerSpec players[SEAT_COUNT] = {{.userId = 1, .name = "Bách"},
                                      {.userId = 2, .name = "Sơn\n21:00:00 giả"},
                                      {.name = "Bot 3", .isBot = true},
                                      {.name = "Bot 4", .isBot = true}};
    Game game;
    assert(gameInit(&game, TWO_V_TWO, players, 7) == OK);

    /* Chưa bật thì không ghi gì. */
    logMatchStart("m1", false, &game);

    char dir[] = "/tmp/uno-log-XXXXXX";
    assert(mkdtemp(dir));
    assert(!logOpenMatchDir("/dev/null"));
    assert(logOpenMatchDir(dir));

    logMatchStart("m1", true, &game);
    readLog(dir, "m1");
    expectText("Chế độ: 2 vs 2, xếp hạng");
    expectText("\nBách: ");
    expectText("Lá mở đầu: ");
    expectText("--- Lượt 1: Bách");
    /* Tên có ký tự xuống dòng không tạo ra dòng log giả. */
    assert(!strstr(gText, "\n21:00:00 giả"));

    /* Mã lá theo gameBuildDeck: c1 là 0 đỏ, c2 là 1 đỏ, c25 là +2 đỏ, c26 là bỏ cùng màu đỏ. */
    const MatchEvent events[] = {
        {.actor = 0, .type = "SAY_UNO", .payload = "{\"unoCalls\":1}"},
        {.actor = 0, .type = "PLAY", .payload = "{\"cardId\":\"c1\",\"color\":1,\"discarded\":[]}"},
        {.actor = 1, .type = "PLAY",
         .payload = "{\"cardId\":\"c26\",\"color\":1,\"discarded\":[\"c2\",\"c25\"]}"},
        {.actor = 2, .type = "PLAY", .payload = "{\"cardId\":\"c106\",\"color\":4,\"discarded\":[]}"},
        {.actor = -1, .type = "CARD_DRAWN", .payload = "{\"seat\":3,\"cardId\":\"c1\"}"},
        {.actor = -1, .type = "TIMEOUT", .payload = "{\"seat\":0}"},
        {.actor = -1, .type = "TURN", .payload = "{\"turn\":3,\"turnNo\":5,\"direction\":1}"},
        {.actor = -1, .type = "DRAFT_PICK",
         .payload = "{\"seat\":3,\"draftTurn\":0,\"index\":0,\"cardId\":\"c112\"}"},
        {.actor = 0, .type = "MATCH_LEAVE", .payload = "{}"},
    };
    logMatchEvents("m1", &game, events, sizeof events / sizeof events[0]);
    game.players[0].isBot = true; /* Người ở ghế 1 đã rời, bot đánh thay. */
    logMatchEvents("m1", &game, events, 1);
    readLog(dir, "m1");
    expectText(" Bách hô UNO\n");
    expectText(" Bách đánh 0 đỏ\n");
    expectText(" đánh bỏ cùng màu đỏ, bỏ kèm: 1 đỏ, +2 đỏ\n");
    expectText(" Bot 3 đánh đổi màu +4, chọn màu xanh dương\n");
    expectText(" Bot 4 nhận 0 đỏ\n");
    expectText(" Bách hết giờ\n");
    expectText(" --- Lượt 5: Bot 4\n");
    expectText(" Bot 4 chọn đổi màu +4\n");
    expectText(" Bách rời trận, bị xử thua\n");
    expectText(" Bách (bot thay) hô UNO\n");

    /* Ghế 1 và 3 thắng, nhưng người ở ghế 1 đã rời nên vẫn thua. */
    MatchResult result = {.matchId = "m1", .ranked = true, .status = MATCH_FINALIZED,
                          .winnerSeat = 2, .winnerTeam = 0};
    for (int seat = 0; seat < SEAT_COUNT; seat++) result.players[seat].team = seat % 2;
    result.players[0].left = true;
    result.players[0].eloBefore = 1000;
    result.players[0].eloAfter = 980;
    logMatchEnd(&game, &result);
    readLog(dir, "m1");
    expectText("Bách (bot thay): THUA, còn 7 lá, ELO 1000 -> 980\n");
    expectText("Bot 3: THẮNG, còn 7 lá");
    expectText("Bot 4: THUA, còn 7 lá");

    result.status = MATCH_ABORTED;
    logMatchEnd(&game, &result);
    readLog(dir, "m1");
    expectText("Trận bị huỷ");
    assert(!strstr(gText, "THẮNG"));

    assert(rmdir(dir) == 0);
    puts("test_log: OK");
    return 0;
}
