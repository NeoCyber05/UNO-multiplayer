#ifndef UNO_ROOMS_H
#define UNO_ROOMS_H

#include "shared/contracts.h"
#include "shared/protocol.h"
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum {
    MAX_ROOMS = 16,
    ROOM_MAX_SEATS = 4,
    MAX_INVITES = 64,
    MAX_PARTIES = 32,
    PARTY_MAX_MEMBERS = 2,
    INVITE_TIMEOUT_MS = 30000,
    INVITE_DECLINE_COOLDOWN_MS = 60000,
    SWAP_TIMEOUT_MS = 30000,
    SWAP_DECLINE_COOLDOWN_MS = 60000,
    /* Mã hàng chờ dùng Q và năm chữ số nên số thứ tự quay vòng. */
    QUEUE_ROOM_SERIAL_LIMIT = 100000,
    /* Mã lời mời 32 ký tự hex và byte NUL, dư chỗ như MatchId. */
    INVITE_ID_SIZE = 37
};

typedef enum {
    ROOM_STATUS_WAITING,
    ROOM_STATUS_IN_MATCH
} RoomStatus;

typedef struct {
    char roomId[ROOM_CODE_SIZE];
    Mode mode;
    bool ranked;
    PlayerSpec players[4];
} RoomStart;

typedef Status (*OnMatchStart)(App *app, const RoomStart *roomStart, MatchId *outMatchId);

/* Yêu cầu đổi chỗ gần nhất, nằm trong ghế người gửi nên tự mất khi người đó rời phòng. */
typedef struct {
    UserId targetId; /* 0 nếu chưa gửi yêu cầu nào. */
    bool declined;
    uint64_t atMs; /* Lúc gửi, hoặc lúc bị từ chối. */
} SwapRequest;

typedef struct {
    bool occupied;
    bool isBot;
    UserId userId;
    char name[NAME_SIZE];
    char avatar[AVATAR_SIZE];
    BotLevel botLevel;
    SwapRequest swap;
} RoomSeat;

typedef struct {
    bool active;
    char code[ROOM_CODE_SIZE];
    Mode mode;
    bool ranked;
    Seat hostSeat;
    RoomSeat seats[ROOM_MAX_SEATS];
    uint64_t revision;
    RoomStatus status;
} Room;

typedef struct {
    bool active;
    char inviteId[INVITE_ID_SIZE];
    UserId senderId;
    UserId recipientId;
    bool isParty; /* true: mời vào party, false: mời vào phòng. */
    char roomCode[ROOM_CODE_SIZE]; /* Mã phòng hoặc mã party của người mời. */
    Mode mode; /* Mode hàng chờ, chỉ dùng cho lời mời vào party. */
    uint64_t createdAtMs;
    uint64_t declinedAtMs; /* 0 nếu chưa bị từ chối. */
} Invite;

typedef struct {
    bool active;
    uint32_t partyId;
    UserId leaderId;
    UserId members[PARTY_MAX_MEMBERS];
    size_t memberCount;
    Mode mode;
    char code[ROOM_CODE_SIZE]; /* Không trùng mã phòng, nên một ô nhập dùng cho cả hai. */
    uint64_t revision;
} Party;

struct Rooms {
    App *app;
    OnMatchStart onStart;
    Room rooms[MAX_ROOMS];
    Invite invites[MAX_INVITES];
    Party parties[MAX_PARTIES];
    uint32_t nextPartyId;
    uint32_t nextInviteId;
    uint32_t nextQueueRoom; /* Số thứ tự trong mã trận hàng chờ kế tiếp. */
};

/**
 * @brief Cấp phát bộ quản lý phòng.
 *
 * Callback khởi tạo trận có thể để NULL.
 */
Status roomsInit(Rooms **outRooms, App *app, OnMatchStart onStart);

/**
 * @brief Giải phóng bộ quản lý phòng.
 *
 * Chấp nhận NULL.
 */
void roomsDestroy(Rooms *rooms);

/**
 * @brief Sinh mã sáu ký tự, tránh mã của phòng và party đang dùng và vùng mã hàng chờ.
 */
void roomsGenerateCode(Rooms *rooms, char outCode[ROOM_CODE_SIZE]);

/**
 * @brief Tìm phòng theo mã, bỏ qua khác biệt chữ hoa và chữ thường.
 */
Room *roomsFindByCode(Rooms *rooms, const char *code);

/**
 * @brief Tìm phòng có ghế người thật của userId.
 *
 * Trả NULL nếu không ở phòng nào.
 */
Room *roomsFindByUser(Rooms *rooms, UserId userId);

/**
 * @brief Tạo phòng chờ, đặt người tạo vào ghế chủ phòng và ghi mã ra outCode.
 */
Status roomsCreate(Rooms *rooms, UserId hostId, const char *name, const char *avatar, Mode mode,
                    char outCode[ROOM_CODE_SIZE]);

/**
 * @brief Thêm người vào ghế trống của phòng chờ và ghi chỉ số ghế nếu được yêu cầu.
 */
Status roomsJoin(Rooms *rooms, UserId userId, const char *name, const char *avatar,
                  const char *code, Seat *outSeat);

/**
 * @brief Rời ghế.
 *
 * Phòng đóng khi hết người thật. Chủ phòng rời thì một người còn lại được chọn ngẫu nhiên.
 */
void roomsLeave(Rooms *rooms, UserId userId);

/**
 * @brief Chủ phòng chờ có thể thêm hoặc đổi bot ở ghế hợp lệ.
 */
Status roomsSetBot(Rooms *rooms, UserId requesterId, int seat, BotLevel level);

/**
 * @brief Chủ phòng chờ có thể mời ghế khác ra khỏi phòng.
 */
Status roomsKick(Rooms *rooms, UserId requesterId, int seat);

/**
 * @brief Đổi mode của phòng chờ khi người yêu cầu là chủ phòng.
 */
Status roomsSetMode(Rooms *rooms, UserId requesterId, Mode mode);

/**
 * @brief Chuyển sang ghế khác trong phòng chờ.
 *
 * Ghế trống hoặc ghế bot được đổi ngay và outTarget bằng 0. Ghế có người thì lưu yêu cầu và
 * outTarget là người cần hỏi. Trả RATE_LIMITED nếu còn yêu cầu đang chờ hoặc vừa bị người đó từ
 * chối.
 */
Status roomsRequestSwap(Rooms *rooms, UserId requesterId, int seat, uint64_t nowMs,
                        UserId *outTarget);

/**
 * @brief Đồng ý hoặc từ chối yêu cầu đổi chỗ của requesterId.
 *
 * Trả NOT_FOUND nếu yêu cầu đã hết hạn hoặc không gửi cho userId.
 */
Status roomsAnswerSwap(Rooms *rooms, UserId userId, UserId requesterId, bool accept,
                       uint64_t nowMs);

/**
 * @brief Yêu cầu bộ điều phối mở trận đủ ghế.
 *
 * Phòng chỉ đổi trạng thái khi thành công.
 */
Status roomsStart(App *app, const char *roomId);

/**
 * @brief Cấp chỗ cho lời mời mới, có thể dùng lại chỗ đã hết hạn.
 *
 * Chỗ vừa bị từ chối được giữ đến hết thời gian chờ để roomsInviteBlocked còn tra được.
 * Trả NULL khi hết chỗ.
 */
Invite *roomsInviteCreate(Rooms *rooms, UserId senderId, UserId recipientId, bool isParty,
                          Mode mode, const char *roomCode);

/**
 * @brief Kiểm tra người gửi có đang bị chặn mời lại người nhận này không.
 *
 * Chặn khi lời mời trước còn chờ trả lời, hoặc vừa bị từ chối chưa đủ
 * INVITE_DECLINE_COOLDOWN_MS.
 */
bool roomsInviteBlocked(const Rooms *rooms, UserId senderId, UserId recipientId, uint64_t nowMs);

/**
 * @brief Hủy lời mời, rời party và ghế ở phòng chờ.
 *
 * Trận đang chạy giữ ghế.
 */
void roomsDisconnect(App *app, UserId userId);

/**
 * @brief Mở trận xếp hạng cho bốn người thật từ hàng chờ.
 */
Status roomsMakeMatch(App *app, Mode mode, const UserId users[4], MatchId *outMatchId);

/**
 * @brief Xử lý lệnh ROOM_*, SEAT_SWAP*, INVITE_* và PARTY_* của tài khoản đã xác thực.
 *
 * Luôn trả OK. Lỗi của lệnh được gửi cho client qua ERROR.
 */
Status roomsHandle(App *app, ConnId connId, UserId user, const Envelope *envelope);

/**
 * @brief Gửi ROOM_STATE cho mọi người thật trong phòng.
 *
 * Đối số NULL trả BAD_REQUEST.
 */
Status roomsBroadcastState(App *app, const Room *room);

/**
 * @brief Giải phóng ghế của phòng đang chạy nếu mã phòng vẫn còn khớp.
 */
void roomsMatchEnded(App *app, const char *roomId);

/**
 * @brief Gửi lại snapshot phòng và party cho người vừa nối lại phiên.
 */
void roomsSyncUser(App *app, UserId userId);

/**
 * @brief Đổi tên và avatar trong phòng chờ rồi gửi lại ROOM_STATE.
 */
void roomsUpdateIdentity(App *app, UserId userId, const char *name, const char *avatar);

/**
 * @brief Tìm party chứa userId.
 *
 * Trả NULL nếu không thuộc party nào.
 */
Party *partyFindByUser(Rooms *rooms, UserId userId);

/**
 * @brief Rời party và nhận PARTY_STATE rỗng.
 *
 * Người còn lại giữ party cùng mã và trở thành trưởng nhóm. Party đóng khi hết người.
 */
void partyLeave(Rooms *rooms, UserId userId);

/**
 * @brief Tìm party theo mã, bỏ qua khác biệt chữ hoa và chữ thường.
 */
Party *partyFindByCode(Rooms *rooms, const char *code);

/**
 * @brief Tạo party một người và sinh mã cho người khác vào.
 *
 * Trả NULL nếu hết chỗ.
 */
Party *partyCreate(Rooms *rooms, UserId leaderId, Mode mode);

/**
 * @brief Tìm lời mời đang hoạt động.
 *
 * Con trỏ mượn từ bộ quản lý phòng.
 */
Invite *roomsFindInvite(Rooms *rooms, const char *inviteId);

#endif
