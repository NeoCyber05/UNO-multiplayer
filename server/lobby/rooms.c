#define _POSIX_C_SOURCE 200809L
#include "rooms_internal.h"
#include "server/app.h"
#include "server/core/util.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

const char *roomModeName(Mode mode) {
    static const char *const names[] = {"classic", "2v2", "side", "draft"};
    return names[mode];
}

enum {
    ROOM_CODE_LENGTH = ROOM_CODE_SIZE - 1
};

/* Dành Q và 5 chữ số cho hàng chờ để kết thúc trận không xóa nhầm phòng. */
static bool isQueueRoomId(const char *code) {
    if (code[0] != QUEUE_ROOM_PREFIX) return false;
    for (int i = 1; i < ROOM_CODE_LENGTH; i++) {
        if (code[i] < '0' || code[i] > '9') return false;
    }
    return true;
}

void roomsGenerateCode(Rooms *rooms, char outCode[ROOM_CODE_SIZE]) {
    /* Sáu ký tự đủ ngắn để đọc mã. Sinh lại khi trùng phòng hoặc mã hàng chờ. */
    static const char codeAlphabet[] = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    const size_t alphabetSize = sizeof codeAlphabet - 1;
    char candidate[ROOM_CODE_SIZE];
    while (1) {
        uint8_t codeBytes[ROOM_CODE_LENGTH];
        appRandomBytes(codeBytes, sizeof(codeBytes));
        /* 256 không chia hết cho 36 nên vài ký tự ra nhỉnh hơn. Chấp nhận được với mã phòng. */
        for (int i = 0; i < ROOM_CODE_LENGTH; i++) {
            candidate[i] = codeAlphabet[codeBytes[i] % alphabetSize];
        }
        candidate[ROOM_CODE_LENGTH] = '\0';

        /* Phòng đang tạo chưa active nên không tự trùng với chính nó. */
        bool collision = isQueueRoomId(candidate) || roomsFindByCode(rooms, candidate) != NULL ||
                         partyFindByCode(rooms, candidate) != NULL;
        if (!collision) {
            memcpy(outCode, candidate, ROOM_CODE_SIZE);
            break;
        }
    }
}

Status roomsInit(Rooms **outRooms, App *app, OnMatchStart onStart) {
    if (!outRooms) return BAD_REQUEST;
    Rooms *rooms = calloc(1, sizeof(Rooms));
    if (!rooms) return STORAGE_ERROR;
    rooms->app = app;
    rooms->onStart = onStart;
    rooms->nextPartyId = 1;
    rooms->nextInviteId = 1;
    *outRooms = rooms;
    return OK;
}

void roomsDestroy(Rooms *rooms) {
    free(rooms);
}

Room *roomsFindByCode(Rooms *rooms, const char *code) {
    if (!rooms || !code) return NULL;
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (rooms->rooms[i].active && strcasecmp(rooms->rooms[i].code, code) == 0) {
            return &rooms->rooms[i];
        }
    }
    return NULL;
}

Room *roomsFindByUser(Rooms *rooms, UserId userId) {
    if (!rooms || userId == 0) return NULL;
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (rooms->rooms[i].active) {
            for (int seat = 0; seat < ROOM_MAX_SEATS; seat++) {
                if (rooms->rooms[i].seats[seat].occupied && !rooms->rooms[i].seats[seat].isBot &&
                    rooms->rooms[i].seats[seat].userId == userId) {
                    return &rooms->rooms[i];
                }
            }
        }
    }
    return NULL;
}

bool roomIsFull(const Room *room) {
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        if (!room->seats[i].occupied) return false;
    }
    return true;
}

/* Đặt người thật vào ghế trống. Tên hoặc avatar NULL dùng giá trị mặc định. */
static void fillHumanSeat(RoomSeat *seat, UserId userId, const char *name, const char *avatar,
                          const char *defaultName) {
    memset(seat, 0, sizeof *seat);
    seat->occupied = true;
    seat->userId = userId;
    snprintf(seat->name, sizeof seat->name, "%s", name ? name : defaultName);
    snprintf(seat->avatar, sizeof seat->avatar, "%s", avatar ? avatar : "fox");
}

Status roomsCreate(Rooms *rooms, UserId hostId, const char *name, const char *avatar, Mode mode,
                    char outCode[ROOM_CODE_SIZE]) {
    if (!rooms || hostId == 0) return BAD_REQUEST;

    if (roomsFindByUser(rooms, hostId) != NULL) return BUSY;

    int slot = -1;
    for (int i = 0; i < MAX_ROOMS; i++) {
        if (!rooms->rooms[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) return SERVER_FULL;

    Room *room = &rooms->rooms[slot];
    memset(room, 0, sizeof(*room));
    roomsGenerateCode(rooms, room->code);
    /* memset đã đặt ranked = false, hostSeat = 0 và status = ROOM_STATUS_WAITING. */
    room->active = true;
    room->mode = mode;
    room->revision = 1;
    fillHumanSeat(&room->seats[0], hostId, name, avatar, "Host");

    if (outCode) {
        strcpy(outCode, room->code);
    }
    return OK;
}

Status roomsJoin(Rooms *rooms, UserId userId, const char *name, const char *avatar,
                  const char *code, Seat *outSeat) {
    if (!rooms || userId == 0 || !code) return BAD_REQUEST;

    if (roomsFindByUser(rooms, userId) != NULL) return BUSY;

    Room *room = roomsFindByCode(rooms, code);
    if (!room) return NOT_FOUND;

    int emptySeats[ROOM_MAX_SEATS];
    int emptyCount = 0;
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        if (!room->seats[i].occupied) emptySeats[emptyCount++] = i;
    }
    /* Bỏ trận làm trống ghế trong phòng, nhưng trận đang chạy không nhận thêm người. */
    if (emptyCount == 0 || room->status != ROOM_STATUS_WAITING) return ROOM_FULL;
    uint8_t pick;
    appRandomBytes(&pick, sizeof pick);
    int emptySeat = emptySeats[pick % emptyCount];

    fillHumanSeat(&room->seats[emptySeat], userId, name, avatar, "Player");
    room->revision++;

    if (outSeat) *outSeat = (Seat)emptySeat;
    return OK;
}

void roomsLeave(Rooms *rooms, UserId userId) {
    Room *room = roomsFindByUser(rooms, userId);
    if (!room) return;

    int seatIndex = -1;
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        if (room->seats[i].occupied && !room->seats[i].isBot && room->seats[i].userId == userId) {
            seatIndex = i;
            break;
        }
    }
    if (seatIndex < 0) return;

    memset(&room->seats[seatIndex], 0, sizeof(room->seats[seatIndex]));
    room->revision++;

    int humanSeats[ROOM_MAX_SEATS];
    int humanCount = 0;
    for (int i = 0; i < ROOM_MAX_SEATS; i++) {
        if (room->seats[i].occupied && !room->seats[i].isBot) humanSeats[humanCount++] = i;
    }

    if (humanCount == 0) {
        /* Bot không giữ phòng khi người cuối cùng rời đi. */
        memset(room, 0, sizeof(*room));
        return;
    }

    /* Chủ phòng rời đi thì chọn ngẫu nhiên một người thật còn lại. */
    if (seatIndex == room->hostSeat) {
        uint8_t pick;
        appRandomBytes(&pick, sizeof pick);
        room->hostSeat = (Seat)humanSeats[pick % humanCount];
    }
}

Status roomsFindHosted(Rooms *rooms, UserId requesterId, Room **outRoom) {
    Room *room = roomsFindByUser(rooms, requesterId);
    if (!room) return NOT_FOUND;
    if (room->seats[room->hostSeat].userId != requesterId) return FORBIDDEN;
    *outRoom = room;
    return OK;
}

Status roomsSetBot(Rooms *rooms, UserId requesterId, int seat, BotLevel level) {
    if (seat < 0 || seat >= ROOM_MAX_SEATS) return BAD_REQUEST;
    Room *room = NULL;
    Status status = roomsFindHosted(rooms, requesterId, &room);
    if (status != OK) return status;

    /* Luôn giữ ghế của chủ phòng là ghế người thật. */
    if (seat == room->hostSeat) return INVALID_ACTION;

    if (room->seats[seat].occupied && !room->seats[seat].isBot) return INVALID_ACTION;

    room->seats[seat].occupied = true;
    room->seats[seat].isBot = true;
    room->seats[seat].userId = 0;
    room->seats[seat].botLevel = level;
    snprintf(room->seats[seat].name, sizeof(room->seats[seat].name), "Bot %u",
             (unsigned)(seat + 1));
    strcpy(room->seats[seat].avatar, "robot");
    room->revision++;

    return OK;
}

Status roomsKick(Rooms *rooms, UserId requesterId, int seat) {
    if (seat < 0 || seat >= ROOM_MAX_SEATS) return BAD_REQUEST;
    Room *room = NULL;
    Status status = roomsFindHosted(rooms, requesterId, &room);
    if (status != OK) return status;

    if (seat == room->hostSeat) return INVALID_ACTION;

    if (!room->seats[seat].occupied) return INVALID_ACTION;

    memset(&room->seats[seat], 0, sizeof(room->seats[seat]));
    room->revision++;

    return OK;
}

Status roomsSetMode(Rooms *rooms, UserId requesterId, Mode mode) {
    Room *room = NULL;
    Status status = roomsFindHosted(rooms, requesterId, &room);
    if (status != OK) return status;
    room->mode = mode;
    room->revision++;
    return OK;
}
