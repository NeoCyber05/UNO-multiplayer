#define _POSIX_C_SOURCE 200809L
#include "bridge.h"
#include <string.h>

static BridgeDoneCallback gDoneCallback = NULL;
static void *gDoneContext = NULL;
static BridgeDisconnectCallback gDisconnectCallback = NULL;
static void *gDisconnectContext = NULL;

void bridgeSetDoneCallback(BridgeDoneCallback callback, void *context) {
    gDoneCallback = callback;
    gDoneContext = context;
}

void bridgeSetDisconnectCallback(BridgeDisconnectCallback callback, void *context) {
    gDisconnectCallback = callback;
    gDisconnectContext = context;
}

/* Lỗi mã hóa frame khác với lỗi làm kết nối không dùng được. */
static bool clientIsBroken(const Client *client) {
    return client->conn.fd < 0 || client->conn.closing;
}

static bool isWhitelistedType(const char *type) {
    if (!type || !*type) return false;
    /* Chỉ mã C giữ token nên danh sách lệnh của JS không có RESUME. */
    static const char *const whitelist[] = {
        "HELLO",
        "PING",
        "LOGOUT",
        "REGISTER",
        "LOGIN",
        "PROFILE_GET",
        "PROFILE_UPDATE",
        "LOBBY_GET",
        "FRIEND_REQUEST",
        "FRIEND_REPLY",
        "FRIEND_LIST",
        "LEADERBOARD_GET",
        "ROOM_CREATE",
        "ROOM_JOIN",
        "ROOM_LEAVE",
        "ROOM_BOT",
        "ROOM_KICK",
        "ROOM_MODE",
        "ROOM_START",
        "INVITE_SEND",
        "INVITE_REPLY",
        "PARTY_LEAVE",
        "QUEUE_JOIN",
        "QUEUE_LEAVE",
        "PLAY",
        "DRAW",
        "PASS",
        "SAY_UNO",
        "DRAFT_PICK",
        "MATCH_LEAVE",
        "CHAT",
        "SPIKE_DONE",
        NULL
    };
    for (int i = 0; whitelist[i] != NULL; i++) {
        if (strcmp(type, whitelist[i]) == 0) return true;
    }
    return false;
}

/* Giữ cách đọc JSON của WebKit. root sở hữu các trường và payload. */
static Status parseBridgeRequest(const char *text, size_t length, json_object **root,
                                 Envelope *request) {
    if (!text || length == 0) return BAD_REQUEST;
    struct json_tokener *tokener = json_tokener_new();
    if (!tokener) return BUSY;

    *root = json_tokener_parse_ex(tokener, text, (int)length);
    enum json_tokener_error parseError = json_tokener_get_error(tokener);
    json_tokener_free(tokener);
    if (parseError != json_tokener_success || !json_object_is_type(*root, json_type_object)) {
        return BAD_REQUEST;
    }

    json_object *version = json_object_object_get(*root, "v");
    json_object *id = json_object_object_get(*root, "id");
    json_object *type = json_object_object_get(*root, "type");
    json_object *payload = json_object_object_get(*root, "payload");
    if (!json_object_is_type(version, json_type_int) || json_object_get_int(version) != 1 ||
        !json_object_is_type(id, json_type_int) || !json_object_is_type(type, json_type_string) ||
        !json_object_is_type(payload, json_type_object)) {
        return BAD_REQUEST;
    }

    *request = (Envelope){1, json_object_get_int(id), json_object_get_string(type), payload};
    return OK;
}

Status bridgeDispatch(NetSession *session, Client *client, const char *jsonText, size_t length,
                      int32_t *outJsId) {
    if (outJsId) *outJsId = 0;
    json_object *root = NULL;
    Envelope request;
    bool sentToClient = false;
    Status status = parseBridgeRequest(jsonText, length, &root, &request);
    if (status != OK) goto done;

    /* Vẫn trả ID để JS ghép được lỗi khi loại một lệnh ngoài danh sách. */
    if (outJsId) *outJsId = request.id;
    if (!isWhitelistedType(request.type)) {
        status = BAD_REQUEST;
        goto done;
    }
    if (strcmp(request.type, "SPIKE_DONE") == 0) {
        if (gDoneCallback) {
            gDoneCallback(gDoneContext);
        } else if (gtk_main_level() > 0) {
            gtk_main_quit();
        }
        goto done;
    }

    /* ID trên TCP phải tăng trong mỗi kết nối. nsIncoming đổi về ID của JS. */
    status = nsOutgoing(session, request.id, request.type, &request.id);
    if (status == OK && client) {
        status = clientSend(client, &request);
        sentToClient = true;
    }

done:
    json_object_put(root);
    /* Callback ngắt kết nối có thể giải phóng client. */
    if (sentToClient && status != OK && clientIsBroken(client) && gDisconnectCallback) {
        gDisconnectCallback(gDisconnectContext);
    }
    return status;
}

char *bridgeFormatEmitScript(const Envelope *envelope) {
    if (!envelope) return NULL;

    struct json_object *root = json_object_new_object();
    if (!root) return NULL;

    json_object_object_add(root, "v", json_object_new_int(envelope->v));
    json_object_object_add(root, "id", json_object_new_int(envelope->id));
    json_object_object_add(root, "type",
                           json_object_new_string(envelope->type ? envelope->type : ""));

    struct json_object *payloadToEmit = NULL;
    if (envelope->payload && json_object_is_type(envelope->payload, json_type_object)) {
        if (json_object_object_get(envelope->payload, "token")) {
            payloadToEmit = json_object_new_object();
            json_object_object_foreach(envelope->payload, key, value) {
                if (strcmp(key, "token") != 0) {
                    json_object_get(value);
                    json_object_object_add(payloadToEmit, key, value);
                }
            }
        } else {
            json_object_get(envelope->payload);
            payloadToEmit = envelope->payload;
        }
    } else {
        payloadToEmit = json_object_new_object();
    }
    json_object_object_add(root, "payload", payloadToEmit);

    const char *jsonText = json_object_to_json_string(root);
    gchar *script = g_strdup_printf(
        "window.dispatchEvent(new CustomEvent('uno:message', {detail: %s}));",
        jsonText ? jsonText : "{}");
    json_object_put(root);
    return script;
}

void bridgeEmit(WebKitWebView *webView, const Envelope *envelope) {
    if (!webView || !envelope) return;

    gchar *script = bridgeFormatEmitScript(envelope);
    if (!script) return;

    webkit_web_view_evaluate_javascript(webView, script, -1, NULL, NULL, NULL, NULL, NULL);
    g_free(script);
}

/* Nội dung ERROR do bridge trả trực tiếp cho JS. */
#define DISCONNECTED_MESSAGE "Not connected to the server; the request was not sent"
#define REJECTED_MESSAGE "Request rejected before reaching the server"

typedef struct {
    WebKitWebView *webView;
    NetSession *session;
    Client **clientSlot; /* Mượn biến kết nối. Giá trị là NULL khi ngắt. */
} BridgeState;

/* Báo lỗi ngay để JS không phải đợi timeout. */
static void emitRequestError(WebKitWebView *webView, int32_t jsId, const char *code,
                               const char *message)
{
    struct json_object *payload = json_object_new_object();
    if (!payload) return;
    json_object_object_add(payload, "code", json_object_new_string(code));
    json_object_object_add(payload, "message", json_object_new_string(message));
    Envelope error = {1, jsId, "ERROR", payload};
    bridgeEmit(webView, &error);
    json_object_put(payload);
}

static void onScriptMessageUno(WebKitUserContentManager *manager,
                                   WebKitJavascriptResult *result,
                                   gpointer userData)
{
    (void)manager;
    BridgeState *state = (BridgeState *)userData;
    if (!state) return;
    JSCValue *value = webkit_javascript_result_get_js_value(result);
    if (!value) return;

    char *jsonText = jsc_value_to_string(value);
    if (!jsonText) return;

    int32_t jsId = 0;
    Client *client = *state->clientSlot;
    Status status = bridgeDispatch(state->session, client, jsonText, strlen(jsonText), &jsId);
    g_free(jsonText);

    /* JS cần ID dương để ghép lỗi với yêu cầu đang chờ. */
    if (status == OK || jsId <= 0) return;

    /* Bỏ yêu cầu khi chưa kết nối hoặc đang RESUME, để không phát lại sau đó. */
    const char *code = statusCode(status);
    const char *message = REJECTED_MESSAGE;
    if (nsState(state->session) != NS_CONNECTED) {
        code = "DISCONNECTED";
        message = DISCONNECTED_MESSAGE;
    }
    emitRequestError(state->webView, jsId, code, message);
}

Status bridgeInit(WebKitWebView *webView, NetSession *session, Client **clientSlot) {
    if (!webView || !session || !clientSlot) return BAD_REQUEST;

    WebKitWebContext *context = webkit_web_view_get_context(webView);
    bridgeRegisterUriScheme(context, bridgeGetAssetsDir());

    WebKitUserContentManager *manager = webkit_web_view_get_user_content_manager(webView);
    BridgeState *state = g_new0(BridgeState, 1);
    state->webView = webView;
    state->session = session;
    state->clientSlot = clientSlot;

    g_object_set_data_full(G_OBJECT(webView), "bridge_state", state, g_free);

    g_signal_connect(manager, "script-message-received::uno",
                     G_CALLBACK(onScriptMessageUno), state);
    webkit_user_content_manager_register_script_message_handler(manager, "uno");

    return OK;
}
