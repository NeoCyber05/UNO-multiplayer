#include "app_internal.h"
#include "server/auth/accounts.h"

static const char *statusMessage(Status status) {
    switch (status) {
    case BAD_REQUEST: return "Malformed or unsupported request";
    case UNAUTHENTICATED: return "Authentication required";
    case FORBIDDEN: return "Not allowed";
    case BUSY: return "Resource busy";
    case NOT_FOUND: return "Not found";
    case ROOM_FULL: return "Room is full";
    case INVALID_ACTION: return "Action not allowed now";
    case NOT_YOUR_TURN: return "Not your turn";
    case STALE_TURN: return "Turn already advanced";
    case STALE_REQUEST: return "Request id must increase";
    case RATE_LIMITED: return "Too many requests";
    case STORAGE_ERROR: return "Storage unavailable";
    case SERVER_FULL: return "Server is full";
    default: return "Request failed";
    }
}

AppConnSlot *appLiveSlot(App *app, ConnId conn) {
    if (!app || conn.slot >= APP_MAX_CONNS) return NULL;
    AppConnSlot *slot = &app->slots[conn.slot];
    if (!slot->active || slot->generation != conn.generation) return NULL;
    return slot;
}

/* Giữ phần gửi thiếu trong bộ đệm đến POLLOUT. Lỗi I/O đánh dấu kết nối
 * để vòng lặp dọn sau, tránh đóng ô giữa lúc đang xử lý yêu cầu. */
static Status sendEnvelope(AppConnSlot *slot, const Envelope *envelope) {
    Status queued = connQueue(&slot->conn, envelope);
    if (queued != OK) return queued;
    return connFlush(&slot->conn);
}

Status appPush(App *app, UserId user, const char *type, json_object *payload) {
    if (!app || !user || !type || !payload) return BAD_REQUEST;
    ConnId conn;
    if (sessionsFindConn(app, user, &conn) != OK) return NOT_FOUND;
    AppConnSlot *slot = appLiveSlot(app, conn);
    if (!slot) return NOT_FOUND;
    /* Giao thức dành id 0 cho thông báo chủ động để client phân biệt với phản hồi. */
    Envelope push = {1, 0, type, payload};
    return sendEnvelope(slot, &push);
}

static Status replyWithStatus(App *app, ConnId conn, int32_t id, Status status,
                              const char *message) {
    AppConnSlot *slot = appLiveSlot(app, conn);
    if (!slot) return NOT_FOUND;
    json_object *payload = json_object_new_object();
    if (!payload) return BUSY;
    if (status != OK) {
        json_object_object_add(payload, "code", json_object_new_string(statusCode(status)));
        json_object_object_add(payload, "message", json_object_new_string(message));
    }
    Envelope reply = {1, id, status == OK ? "OK" : "ERROR", payload};
    Status sent = sendEnvelope(slot, &reply);
    json_object_put(payload);
    return sent;
}

void appReplyStatus(App *app, ConnId conn, int32_t id, Status status) {
    /* Vòng lặp mạng thu hồi socket nếu hàm gửi đặt cờ closing. */
    (void)replyWithStatus(app, conn, id, status, statusMessage(status));
}

void appReplyError(App *app, ConnId conn, int32_t id, Status status, const char *message) {
    (void)replyWithStatus(app, conn, id, status, message);
}

Status appSendOk(App *app, ConnId conn, int32_t id, json_object *payload) {
    if (!payload) return replyWithStatus(app, conn, id, OK, NULL);
    AppConnSlot *slot = appLiveSlot(app, conn);
    if (!slot) return NOT_FOUND;
    Envelope reply = {1, id, "OK", payload};
    return sendEnvelope(slot, &reply);
}

void appReplyOk(App *app, ConnId conn, int32_t id, json_object *payload) {
    if (payload) (void)appSendOk(app, conn, id, payload);
}

void appSendRoomFrame(App *app, ConnId conn, const Envelope *envelope) {
    AppConnSlot *slot = appLiveSlot(app, conn);
    /* Lỗi gửi đã bật cờ closing, vòng poll sẽ đóng socket. */
    if (slot) (void)sendEnvelope(slot, envelope);
}
