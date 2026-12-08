#include "net_session.h"
#include <sodium.h>
#include <stdlib.h>
#include <string.h>

enum {
    BACKOFF_INITIAL_MS = 1000,
    BACKOFF_MAX_MS = 8000,
    NO_WIRE_ID = 0, /* id 0 dành cho push của server */
    /* Token của server dài 64 ký tự hex; để dư phòng khi định dạng dài hơn. */
    TOKEN_CAPACITY = 128
};

/* Chỉ phản hồi của các loại request này mới làm đổi trạng thái phía native. */
typedef enum {
    REQUEST_OTHER,
    REQUEST_LOGIN,
    REQUEST_LOGOUT,
    REQUEST_RESUME
} RequestKind;

typedef struct {
    bool used;
    bool internal; /* do native gửi: phản hồi không bao giờ chuyển cho JS */
    int32_t wireId;
    int32_t jsId;
    RequestKind kind;
} PendingRequest;

struct NetSession {
    NsState state;
    int32_t lastWireId;
    uint32_t backoffMs;
    /* Lưu ngay trong struct thay vì cấp trên heap, để cách duy nhất làm nó biến
     * mất là xóa trắng: không vùng nhớ đã free nào còn giữ bản sao bí mật. */
    bool hasToken;
    char token[TOKEN_CAPACITY];
    PendingRequest pending[NS_MAX_PENDING];
};

static RequestKind requestKind(const char *type) {
    if (strcmp(type, "LOGIN") == 0) {
        return REQUEST_LOGIN;
    }
    if (strcmp(type, "LOGOUT") == 0) {
        return REQUEST_LOGOUT;
    }
    if (strcmp(type, "RESUME") == 0) {
        return REQUEST_RESUME;
    }
    return REQUEST_OTHER;
}

static void clearPending(NetSession *session) {
    memset(session->pending, 0, sizeof(session->pending));
}

static void clearToken(NetSession *session) {
    /* Trình biên dịch có thể bỏ memset ngay trước free; sodium_memzero thì không. */
    sodium_memzero(session->token, sizeof(session->token));
    session->hasToken = false;
}

/* Chép token để nó sống lâu hơn envelope phản hồi chứa nó. */
static void storeToken(NetSession *session, const char *token) {
    size_t length = strlen(token);
    clearToken(session);
    if (length == 0 || length >= sizeof(session->token)) {
        /* Không có token thì phiên chỉ đơn giản là không RESUME được về sau. */
        return;
    }
    memcpy(session->token, token, length + 1);
    session->hasToken = true;
}

/* Ghi nhận một request; trả wire id của nó, hoặc NO_WIRE_ID khi hết chỗ. */
static int32_t registerRequest(NetSession *session, int32_t jsId, RequestKind kind, bool internal) {
    /* Server từ chối id không tăng, nên không thể quay vòng id về 1. */
    if (session->lastWireId == INT32_MAX) {
        return NO_WIRE_ID;
    }
    for (size_t index = 0; index < NS_MAX_PENDING; index++) {
        PendingRequest *slot = &session->pending[index];
        if (!slot->used) {
            session->lastWireId++;
            slot->used = true;
            slot->internal = internal;
            slot->wireId = session->lastWireId;
            slot->jsId = jsId;
            slot->kind = kind;
            return slot->wireId;
        }
    }
    return NO_WIRE_ID;
}

static PendingRequest *findPending(NetSession *session, int32_t wireId) {
    for (size_t index = 0; index < NS_MAX_PENDING; index++) {
        PendingRequest *slot = &session->pending[index];
        if (slot->used && slot->wireId == wireId) {
            return slot;
        }
    }
    return NULL;
}

static bool isOkResponse(const Envelope *envelope) {
    return envelope->type != NULL && strcmp(envelope->type, "OK") == 0;
}

static json_object *resumeConnState(const Envelope *envelope, bool resumed) {
    json_object *connState = json_object_new_object();
    if (connState == NULL) {
        return NULL;
    }
    json_object_object_add(connState, "status", json_object_new_string("connected"));
    if (!resumed) {
        json_object_object_add(connState, "sessionExpired", json_object_new_boolean(true));
        return connState;
    }
    json_object *me = NULL;
    if (envelope->payload != NULL && json_object_object_get_ex(envelope->payload, "me", &me)) {
        /* Tăng reference để `me` vẫn sống sau khi bên gọi giải phóng envelope. */
        json_object_object_add(connState, "me", json_object_get(me));
    }
    return connState;
}

static json_object *finishResume(NetSession *session, const Envelope *envelope) {
    bool resumed = isOkResponse(envelope);
    if (!resumed) {
        /* Server không còn nhận token này; JS phải đăng nhập lại. */
        clearToken(session);
    }
    session->state = NS_CONNECTED;
    /* Có trả lời RESUME (OK hay lỗi) chứng tỏ server thật sự đang phục vụ. */
    session->backoffMs = 0;
    return resumeConnState(envelope, resumed);
}

static void applyJsResponse(NetSession *session, RequestKind kind, const Envelope *envelope) {
    if (!isOkResponse(envelope)) {
        return;
    }
    if (kind == REQUEST_LOGIN) {
        json_object *token = NULL;
        if (envelope->payload != NULL && json_object_object_get_ex(envelope->payload, "token",
                                                                   &token)
            && json_object_is_type(token, json_type_string)) {
            storeToken(session, json_object_get_string(token));
        }
    } else if (kind == REQUEST_LOGOUT) {
        clearToken(session);
    }
}

NetSession *nsCreate(void) {
    NetSession *session = calloc(1, sizeof(*session));
    if (session == NULL) {
        return NULL;
    }
    session->state = NS_DISCONNECTED;
    return session;
}

void nsDestroy(NetSession *session) {
    if (session == NULL) {
        return;
    }
    clearToken(session);
    free(session);
}

void nsOnConnected(NetSession *session) {
    if (session == NULL) {
        return;
    }
    session->lastWireId = NO_WIRE_ID;
    clearPending(session);
    session->state = session->hasToken ? NS_RESUMING : NS_CONNECTED;
    /* Đang RESUME thì giữ backoff: server nhận kết nối rồi ngắt trước khi trả
     * lời không được bị thử lại mỗi giây. */
    if (session->state == NS_CONNECTED) {
        session->backoffMs = 0;
    }
}

void nsOnDisconnected(NetSession *session) {
    if (session == NULL) {
        return;
    }
    session->state = NS_DISCONNECTED;
    clearPending(session);
}

NsState nsState(const NetSession *session) {
    return session != NULL ? session->state : NS_DISCONNECTED;
}

Status nsOutgoing(NetSession *session, int32_t jsId, const char *type, int32_t *wireId) {
    /* id 0 đánh dấu push và request native, nên id của JS phải dương, nếu không
     * sẽ không phân biệt được phản hồi của nó. */
    if (session == NULL || type == NULL || wireId == NULL || jsId <= 0) {
        return BAD_REQUEST;
    }
    RequestKind kind = requestKind(type);
    if (kind == REQUEST_RESUME) {
        return BAD_REQUEST;
    }
    /* Trong lúc RESUME, request của JS sẽ chạy khi chưa xác thực; chặn lại. */
    if (session->state != NS_CONNECTED) {
        return BUSY;
    }
    int32_t allocated = registerRequest(session, jsId, kind, false);
    if (allocated == NO_WIRE_ID) {
        return BUSY;
    }
    *wireId = allocated;
    return OK;
}

int32_t nsInternal(NetSession *session, const char *type) {
    if (session == NULL || type == NULL) {
        return NO_WIRE_ID;
    }
    if (session->state != NS_RESUMING && session->state != NS_CONNECTED) {
        return NO_WIRE_ID;
    }
    return registerRequest(session, 0, requestKind(type), true);
}

NsVerdict nsIncoming(NetSession *session, const Envelope *envelope, int32_t *jsId,
                      json_object **outConnState) {
    if (jsId != NULL) {
        *jsId = 0;
    }
    if (outConnState != NULL) {
        *outConnState = NULL;
    }
    if (session == NULL || envelope == NULL) {
        return NS_DROP;
    }
    if (envelope->id == NO_WIRE_ID) {
        return NS_FORWARD;
    }
    PendingRequest *slot = findPending(session, envelope->id);
    if (slot == NULL) {
        /* Phản hồi trùng hoặc đến muộn từ một kết nối trước. */
        return NS_DROP;
    }
    PendingRequest request = *slot;
    slot->used = false;

    if (request.internal) {
        if (request.kind == REQUEST_RESUME) {
            json_object *connState = finishResume(session, envelope);
            if (outConnState != NULL) {
                *outConnState = connState;
            } else {
                json_object_put(connState);
            }
        }
        return NS_DROP;
    }
    applyJsResponse(session, request.kind, envelope);
    if (jsId != NULL) {
        *jsId = request.jsId;
    }
    return NS_FORWARD;
}

bool nsHasToken(const NetSession *session) {
    return session != NULL && session->hasToken;
}

const char *nsToken(const NetSession *session) {
    return nsHasToken(session) ? session->token : NULL;
}

uint32_t nsNextBackoffMs(NetSession *session) {
    if (session == NULL) {
        return 0;
    }
    if (session->backoffMs == 0) {
        session->backoffMs = BACKOFF_INITIAL_MS;
    } else if (session->backoffMs < BACKOFF_MAX_MS) {
        session->backoffMs *= 2;
        if (session->backoffMs > BACKOFF_MAX_MS) {
            session->backoffMs = BACKOFF_MAX_MS;
        }
    }
    return session->backoffMs;
}
