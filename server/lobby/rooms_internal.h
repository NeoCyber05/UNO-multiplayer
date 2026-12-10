#ifndef UNO_ROOMS_INTERNAL_H
#define UNO_ROOMS_INTERNAL_H

#include "rooms.h"
#include "server/storage/store.h"

enum { QUEUE_ROOM_PREFIX = 'Q' };

/* Gom các đối số chung của một lệnh sảnh để handler có chữ ký ngắn. */
typedef struct {
    App *app;
    ConnId conn;
    const Envelope *envelope;
    UserId user; /* Tài khoản đã xác thực bởi appOnFrame. */
} RoomRequest;

/**
 * @brief Đổi Mode thành tên dùng trong giao thức.
 * @param[in] mode CLASSIC, TWO_V_TWO, SIDE hoặc DRAFT.
 * @return Chuỗi tĩnh "classic", "2v2", "side" hoặc "draft".
 */
const char *roomModeName(Mode mode);

/**
 * @brief Tìm phòng mà requesterId đang làm chủ.
 * @param[in]  rooms       Bộ quản lý phòng.
 * @param[in]  requesterId Tài khoản ra lệnh.
 * @param[out] outRoom     Phòng tìm được, chỉ ghi khi trả OK.
 * @return OK, NOT_FOUND nếu không ở phòng nào, FORBIDDEN nếu không phải chủ phòng.
 */
Status roomsFindHosted(Rooms *rooms, UserId requesterId, Room **outRoom);

/**
 * @brief Gửi ROOM_STATE cho các thành viên và cho người vừa bị mời ra.
 * @param[in] app     Máy chủ.
 * @param[in] room    Phòng sau khi thay đổi.
 * @param[in] removed Tài khoản vừa rời ghế, 0 nếu không có.
 */
void roomsBroadcastWithRemoved(App *app, const Room *room, UserId removed);

/**
 * @brief Gửi lại PARTY_STATE cho socket mới của thành viên party.
 * @param[in] app  Máy chủ.
 * @param[in] user Tài khoản vừa LOGIN hoặc RESUME.
 */
void partySyncUser(App *app, UserId user);

/**
 * @brief Thêm người nhận vào party của người mời, hoặc tạo party mới cho hai người.
 *
 * Party chỉ được tạo lúc chấp nhận để lời mời đang chờ chưa chiếm chỗ trong mảng party.
 *
 * @param[in,out] rooms  Bộ quản lý phòng.
 * @param[in]     invite Lời mời party đã kiểm tra.
 * @param[in]     user   Người chấp nhận lời mời.
 * @return Party sau khi thêm, hoặc NULL nếu hết chỗ.
 */
Party *partyAcceptInvite(Rooms *rooms, const Invite *invite, UserId user);

/**
 * @brief Gửi PARTY_STATE cho mọi thành viên.
 * @param[in] app   Máy chủ.
 * @param[in] party Party cần phát, có thể là NULL.
 */
void partyBroadcastState(App *app, const Party *party);

/**
 * @brief Gửi ERROR cho lệnh sảnh.
 * @param[in] request Lệnh đang xử lý.
 * @param[in] status  Mã lỗi.
 * @param[in] message Thông báo cho người dùng.
 */
void roomReplyError(const RoomRequest *request, Status status, const char *message);

/**
 * @brief Gửi OK cho lệnh sảnh.
 * @param[in] request Lệnh đang xử lý.
 * @param[in] payload Hàm nhận quyền sở hữu. NULL tạo phản hồi {}.
 */
void roomReplyOk(const RoomRequest *request, json_object *payload);

/**
 * @brief Trả OK có mã phòng và số ghế rồi gửi ROOM_STATE cho cả phòng.
 * @param[in] request Lệnh ROOM_JOIN hoặc INVITE_REPLY.
 * @param[in] code    Mã phòng vừa vào.
 * @param[in] seat    Ghế được cấp.
 */
void roomReplyJoined(const RoomRequest *request, const char *code, Seat seat);

/**
 * @brief Đổi lỗi của roomsJoin thành ERROR có thông báo phù hợp.
 * @param[in] request     Lệnh đang xử lý.
 * @param[in] status      Mã lỗi từ roomsJoin.
 * @param[in] busyMessage Thông báo dùng cho BUSY.
 */
void roomReplyJoinError(const RoomRequest *request, Status status, const char *busyMessage);

/**
 * @brief Từ chối lệnh nếu người dùng đang trong trận hoặc hàng chờ.
 * @param[in] request Lệnh đang xử lý.
 * @return true nếu đã gửi ERROR BUSY và nơi gọi phải dừng.
 */
bool roomRejectUnavailable(const RoomRequest *request);

/**
 * @brief Đọc tên và avatar để hiển thị trong phòng.
 * @param[in] app  Máy chủ.
 * @param[in] user Tài khoản.
 * @return Tài khoản đọc được, hoặc tên "Player<id>" và avatar "fox" nếu đọc lỗi.
 */
Account roomLoadIdentity(App *app, UserId user);

/**
 * @brief Xử lý INVITE_SEND: kiểm tra người nhận rồi đẩy INVITE cho họ.
 * @param[in] request Lệnh đang xử lý.
 */
void handleInviteSend(const RoomRequest *request);

/**
 * @brief Xử lý INVITE_REPLY: từ chối, hoặc vào phòng hay party của người mời.
 * @param[in] request Lệnh đang xử lý.
 */
void handleInviteReply(const RoomRequest *request);

/**
 * @brief Xử lý PARTY_LEAVE: rút party khỏi hàng chờ rồi giải tán.
 * @param[in] request Lệnh đang xử lý.
 */
void handlePartyLeave(const RoomRequest *request);

#endif
