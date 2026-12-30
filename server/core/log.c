#define _POSIX_C_SOURCE 200809L
#include "log.h"
#include <errno.h>
#include <json-c/json.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static bool gLogEnabled = false;
static const char *gMatchDir = NULL; /* NULL khi không ghi log trận. */

static void writeClock(FILE *file) {
    time_t now = time(NULL);
    struct tm local;
    char clock[16] = "";
    if (localtime_r(&now, &local)) strftime(clock, sizeof clock, "%H:%M:%S", &local);
    fprintf(file, "%s ", clock);
}

/* ===== 1. Log server: in ra terminal ===== */

void logEnable(void) {
    gLogEnabled = true;
}

void logLine(const char *tag, const char *format, ...) {
    if (!gLogEnabled) return;
    writeClock(stdout);
    printf("[%-5s] ", tag);
    va_list args;
    va_start(args, format);
    vprintf(format, args);
    va_end(args);
    putchar('\n');
    /* Hiện ngay từng dòng, kể cả khi đầu ra được chuyển vào file hoặc pipe. */
    fflush(stdout);
}

/* ===== 2. Log trận đấu: mỗi trận một file chữ ===== */

bool logOpenMatchDir(const char *dir) {
    if ((mkdir(dir, 0755) != 0 && errno != EEXIST) || access(dir, W_OK | X_OK) != 0) {
        perror(dir);
        return false;
    }
    gMatchDir = dir;
    return true;
}

/* Mở rồi đóng file ở mỗi nước đi để xem được ngay khi trận đang chạy.
 * Ghi lỗi thì báo ra stderr, trận vẫn tiếp tục vì nước đi đã có trong cơ sở dữ liệu. */
static FILE *openMatchFile(const char *matchId) {
    if (!gMatchDir) return NULL;
    char path[512];
    snprintf(path, sizeof path, "%s/%s.txt", gMatchDir, matchId);
    FILE *file = fopen(path, "a");
    if (!file) perror(path);
    return file;
}

static const char *const COLORS[] = {"", " đỏ", " vàng", " xanh lá", " xanh dương", ""};

static void writeCard(FILE *file, const Card *card) {
    static const char *const VALUES[] = {
        "0", "1", "2",        "3",         "4",  "5",           "6",       "7",
        "8", "9", "cấm lượt", "đảo chiều", "+2", "bỏ cùng màu", "đổi màu", "đổi màu +4"};
    fprintf(file, "%s%s", VALUES[card->value], COLORS[card->color]);
}

/* Sự kiện chỉ giữ mã "c1".."c112", là vị trí của lá trong bộ bài chưa xáo. */
static const Card *findCard(json_object *cardId) {
    static Pile deck;
    if (!deck.count) gameBuildDeck(&deck);
    return &deck.cards[atoi(json_object_get_string(cardId) + 1) - 1];
}

static void writeName(FILE *file, const Game *game, int seat) {
    const PlayerSpec *player = &game->players[seat];
    /* Tên do người chơi đặt, nên bỏ ký tự xuống dòng để không tạo ra dòng log giả. */
    for (const char *c = player->name; *c; c++) fputc((unsigned char)*c < ' ' ? ' ' : *c, file);
    /* Bot thật có userId bằng 0, còn userId nghĩa là bot thay người đã rời. */
    if (player->isBot && player->userId) fputs(" (bot thay)", file);
}

/* Đổi một sự kiện thành một dòng: tên người chơi, việc đã làm, lá bài nếu có. */
static void writeEvent(FILE *file, const Game *game, const MatchEvent *event) {
    static const struct { const char *type, *text; } ACTIONS[] = {
        {"PLAY", "đánh "},         {"DRAW", "chọn rút bài"},   {"CARD_DRAWN", "nhận "},
        {"PASS", "bỏ lượt"},       {"SAY_UNO", "hô UNO"},      {"UNO_PENALTY", "quên hô UNO, bị phạt"},
        {"TIMEOUT", "hết giờ"},    {"DRAFT_PICK", "chọn "},    {"MATCH_LEAVE", "rời trận, bị xử thua"},
        {"WINNER", "hết bài"}};
    json_object *payload = json_tokener_parse(event->payload);
    json_object *value;
    writeClock(file);
    if (!strcmp(event->type, "TURN")) {
        fprintf(file, "--- Lượt %d: ", json_object_get_int(json_object_object_get(payload, "turnNo")));
        writeName(file, game, json_object_get_int(json_object_object_get(payload, "turn")));
    } else {
        /* Sự kiện do server tạo có actor -1, khi đó ghế nằm trong payload. */
        int seat = event->actor;
        if (json_object_object_get_ex(payload, "seat", &value)) seat = json_object_get_int(value);
        writeName(file, game, seat);
        fputc(' ', file);
        for (size_t i = 0; i < sizeof ACTIONS / sizeof ACTIONS[0]; i++) {
            if (!strcmp(event->type, ACTIONS[i].type)) fputs(ACTIONS[i].text, file);
        }
    }
    if (json_object_object_get_ex(payload, "cardId", &value)) {
        const Card *card = findCard(value);
        writeCard(file, card);
        if (card->color == WILD_COLOR && json_object_object_get_ex(payload, "color", &value)) {
            fprintf(file, ", chọn màu%s", COLORS[json_object_get_int(value)]);
        }
    }
    if (json_object_object_get_ex(payload, "discarded", &value)) {
        for (size_t i = 0; i < json_object_array_length(value); i++) {
            fputs(i ? ", " : ", bỏ kèm: ", file);
            writeCard(file, findCard(json_object_array_get_idx(value, i)));
        }
    }
    fputc('\n', file);
    json_object_put(payload);
}

void logMatchStart(const char *matchId, bool ranked, const Game *game) {
    FILE *file = openMatchFile(matchId);
    if (!file) return;
    static const char *const MODES[] = {"Classic", "2 vs 2", "Side to Side", "Draft"};
    fprintf(file, "Trận %s\nChế độ: %s, %s\n\n", matchId, MODES[game->mode],
            ranked ? "xếp hạng" : "phòng riêng");
    for (int seat = 0; seat < SEAT_COUNT; seat++) {
        writeName(file, game, seat);
        for (int i = 0; i < game->hands[seat].count; i++) {
            fputs(i ? ", " : ": ", file);
            writeCard(file, &game->hands[seat].cards[i]);
        }
        fputc('\n', file);
    }
    fputs("Lá mở đầu: ", file);
    writeCard(file, &game->discard.cards[0]);
    fputs("\n\n", file);
    /* Lượt đầu không có sự kiện TURN riêng, trừ chế độ Draft phải chọn bài trước. */
    if (game->phase == PLAYING) {
        writeClock(file);
        fputs("--- Lượt 1: ", file);
        writeName(file, game, game->turn);
        fputc('\n', file);
    }
    fclose(file);
}

void logMatchEvents(const char *matchId, const Game *game, const MatchEvent events[],
                    size_t count) {
    FILE *file = openMatchFile(matchId);
    if (!file) return;
    for (size_t i = 0; i < count; i++) writeEvent(file, game, &events[i]);
    fclose(file);
}

void logMatchEnd(const Game *game, const MatchResult *result) {
    FILE *file = openMatchFile(result->matchId);
    if (!file) return;
    fputc('\n', file);
    if (result->status == MATCH_ABORTED) {
        fputs("Trận bị huỷ vì không còn người chơi nào kết nối\n", file);
        fclose(file);
        return;
    }
    for (int seat = 0; seat < SEAT_COUNT; seat++) {
        const PlayerResult *player = &result->players[seat];
        bool won = result->winnerTeam >= 0 ? player->team == result->winnerTeam
                                           : seat == result->winnerSeat;
        writeName(file, game, seat);
        /* Người đã rời luôn thua, kể cả khi đồng đội ở lại và thắng. */
        fprintf(file, ": %s, còn %d lá", won && !player->left ? "THẮNG" : "THUA",
                game->hands[seat].count);
        if (result->ranked) fprintf(file, ", ELO %d -> %d", player->eloBefore, player->eloAfter);
        fputc('\n', file);
    }
    fclose(file);
}
