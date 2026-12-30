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
    UserId user; /* Tài khoản đã xác thực bởi appHandleCommand. */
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
 * @brief Thêm người gửi lệnh vào party rồi phát PARTY_STATE.
 * @param[in]     request Lệnh đang xử lý.
 * @param[in,out] party   Party cần vào.
 * @return false nếu không vào được, khi đó đã gửi ERROR.
 */
bool partyAddMember(const RoomRequest *request, Party *party);

/**
 * @brief Xử lý ROOM_JOIN khi mã thuộc về một party.
 * @param[in]     request Lệnh đang xử lý.
 * @param[in,out] party   Party tìm được theo mã.
 */
void partyJoinByCode(const RoomRequest *request, Party *party);

/**
 * @brief Đọc mode của party. Party chỉ ghép ở hai mode đánh đội.
 * @param[in]  payload Payload có trường mode.
 * @param[out] mode    TWO_V_TWO hoặc SIDE.
 * @return false nếu thiếu hoặc sai mode.
 */
bool partyParseMode(json_object *payload, Mode *mode);

/**
 * @brief Kiểm tra người này có đang ngồi cùng người thật khác trong phòng hoặc party không.
 * @param[in] rooms Bộ quản lý phòng.
 * @param[in] user  Tài khoản cần kiểm tra.
 */
bool roomsWithOthers(Rooms *rooms, UserId user);

/**
 * @brief Rời phòng hoặc party đang ngồi một mình để vào chỗ khác.
 * @param[in] request Lệnh đang xử lý.
 * @return false nếu đang ngồi cùng người khác, khi đó đã gửi ERROR.
 */
bool roomLeaveIfAlone(const RoomRequest *request);

/**
 * @brief Báo cho người vừa bị mời ra, để client phân biệt với việc tự rời.
 * @param[in] app  Máy chủ.
 * @param[in] user Người bị mời ra.
 */
void roomPushKicked(App *app, UserId user);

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
 * @brief Đưa người gửi lệnh vào phòng, phát ROOM_STATE rồi trả OK có mã phòng và số ghế.
 * @param[in] request Lệnh ROOM_JOIN hoặc INVITE_REPLY.
 * @param[in] code    Mã phòng cần vào.
 * @return OK, hoặc mã lỗi đã gửi cho client.
 */
Status roomJoinByCode(const RoomRequest *request, const char *code);

/**
 * @brief Kiểm tra cả bốn ghế của phòng đã có người hoặc bot.
 * @param[in] room Phòng cần kiểm tra.
 */
bool roomIsFull(const Room *room);

/**
 * @brief Từ chối lệnh nếu người dùng đang trong trận hoặc hàng chờ.
 * @param[in] request Lệnh đang xử lý.
 * @return true nếu đã gửi ERROR BUSY và nơi gọi phải dừng.
 */
bool roomRejectIfBusy(const RoomRequest *request);

/**
 * @brief Đọc tên và avatar để hiển thị trong phòng.
 * @param[in] app  Máy chủ.
 * @param[in] user Tài khoản.
 * @return Tài khoản đọc được, hoặc tên "Player<id>" và avatar "fox" nếu đọc lỗi.
 */
Account roomLoadIdentity(App *app, UserId user);

/**
 * @brief Đọc UserId dạng chuỗi thập phân hoặc số nguyên JSON.
 * @param[in] value Giá trị trong payload.
 * @return UserId, hoặc 0 nếu sai kiểu.
 */
UserId roomReadUserId(json_object *value);

/**
 * @brief Xử lý SEAT_SWAP: đổi ngay với ghế trống hoặc bot, hoặc hỏi người đang ngồi ghế đó.
 * @param[in] request Lệnh đang xử lý.
 */
void handleSeatSwap(const RoomRequest *request);

/**
 * @brief Xử lý SEAT_SWAP_REPLY: đồng ý hoặc từ chối đổi chỗ, rồi báo cho người xin.
 * @param[in] request Lệnh đang xử lý.
 */
void handleSeatSwapReply(const RoomRequest *request);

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
 * @brief Xử lý PARTY_CREATE: vào party đang có cùng mode, hoặc tạo party một người.
 * @param[in] request Lệnh đang xử lý.
 */
void handlePartyCreate(const RoomRequest *request);

/**
 * @brief Xử lý PARTY_KICK: trưởng nhóm mời đồng đội ra.
 * @param[in] request Lệnh đang xử lý.
 */
void handlePartyKick(const RoomRequest *request);

/**
 * @brief Xử lý PARTY_LEAVE: rút party khỏi hàng chờ rồi rời party.
 * @param[in] request Lệnh đang xử lý.
 */
void handlePartyLeave(const RoomRequest *request);

#endif
