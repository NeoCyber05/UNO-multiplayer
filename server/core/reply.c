/*
 * Gửi tin từ server về client.
 *
 *   appReplyOk / appReplyStatus / appReplyError   trả lời một yêu cầu, mang id của yêu cầu đó
 *   appPushToUser                                 thông báo chủ động cho một tài khoản, id 0
 *   appSendToConn                                 gửi một envelope đã dựng sẵn
 *
 * Tất cả đều đi qua sendEnvelope: xếp vào bộ đệm rồi gửi ngay phần gửi được.
 */

#include "server/app.h"
#include "server/auth/accounts.h"
#include "server/core/log.h"
#include "server/core/util.h"
#include <string.h>

/* Câu báo lỗi mặc định khi nơi gọi không có câu riêng. */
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
    case EMAIL_TAKEN: return "Email is already registered";
    default: return "Request failed";
    }
}

/* Giữ phần gửi thiếu trong bộ đệm đến POLLOUT. Lỗi I/O đánh dấu kết nối
 * để vòng lặp dọn sau, tránh đóng ô giữa lúc đang xử lý yêu cầu. */
static Status sendEnvelope(AppConnSlot *slot, const Envelope *envelope) {
    Status queued = connQueue(&slot->conn, envelope);
    if (queued != OK) return queued;
    if (strcmp(envelope->type, "ERROR") == 0) {
        const char *code = jsonStringField(envelope->payload, "code");
        logLine("SEND", "#%u ERROR id=%d %s", slot->conn.slot, (int)envelope->id, code ? code : "");
    } else if (envelope->id != 0 || strcmp(envelope->type, "OK") != 0) {
        /* Desktop gửi PING với id 0 nên OK mang id 0 cũng không in. */
        logLine("SEND", "#%u %s id=%d", slot->conn.slot, envelope->type, (int)envelope->id);
    }
    return connFlush(&slot->conn);
}

Status appPushToUser(App *app, UserId user, const char *type, json_object *payload) {
    if (!app || !user || !type || !payload) return BAD_REQUEST;
    ConnId conn;
    if (sessionsFindConn(app, user, &conn) != OK) return NOT_FOUND;
    AppConnSlot *slot = appFindLiveSlot(app, conn);
    if (!slot) return NOT_FOUND;
    /* Giao thức dành id 0 cho thông báo chủ động để client phân biệt với phản hồi. */
    Envelope push = {0, type, payload};
    return sendEnvelope(slot, &push);
}

void appSendToConn(App *app, ConnId conn, const Envelope *envelope) {
    AppConnSlot *slot = appFindLiveSlot(app, conn);
    /* Lỗi gửi đã bật cờ closing, vòng poll sẽ đóng socket. */
    if (slot) (void)sendEnvelope(slot, envelope);
}

void appReplyOk(App *app, ConnId conn, int32_t id, json_object *payload) {
    if (!payload) return;
    Envelope reply = {id, "OK", payload};
    appSendToConn(app, conn, &reply);
}

void appReplyError(App *app, ConnId conn, int32_t id, Status status, const char *message) {
    json_object *payload = json_object_new_object();
    if (!payload) return;
    json_object_object_add(payload, "code", json_object_new_string(statusCode(status)));
    json_object_object_add(payload, "message", json_object_new_string(message));
    Envelope reply = {id, "ERROR", payload};
    appSendToConn(app, conn, &reply);
    json_object_put(payload);
}

void appReplyStatus(App *app, ConnId conn, int32_t id, Status status) {
    if (status != OK) {
        appReplyError(app, conn, id, status, statusMessage(status));
        return;
    }
    json_object *payload = json_object_new_object();
    appReplyOk(app, conn, id, payload);
    json_object_put(payload);
}
