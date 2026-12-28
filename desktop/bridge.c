/*
 * Chuyển tin giữa JavaScript và server. Xem bridge.h để biết định dạng tin.
 *
 *   Gửi đi:   JS -> onScriptMessageUno -> bridgeDispatch -> clientSend -> server
 *   Nhận về:  server -> connection.c -> bridgeEmit -> sự kiện "uno:message" -> JS
 */

#define _POSIX_C_SOURCE 200809L
#include "bridge.h"
#include <string.h>

/* Mỗi callback đi kèm một context, là dữ liệu riêng được trả lại nguyên vẹn khi gọi. */
static BridgeDoneCallback gDoneCallback = NULL;
static void *gDoneContext = NULL;
static BridgeDisconnectCallback gDisconnectCallback = NULL;
static void *gDisconnectContext = NULL;
static BridgeReadyCallback gReadyCallback = NULL;
static void *gReadyContext = NULL;

void bridgeSetDoneCallback(BridgeDoneCallback callback, void *context) {
    gDoneCallback = callback;
    gDoneContext = context;
}

void bridgeSetDisconnectCallback(BridgeDisconnectCallback callback, void *context) {
    gDisconnectCallback = callback;
    gDisconnectContext = context;
}

void bridgeSetReadyCallback(BridgeReadyCallback callback, void *context) {
    gReadyCallback = callback;
    gReadyContext = context;
}

/* Phân biệt kết nối đã hỏng với lỗi chỉ của một yêu cầu, ví dụ tin quá dài. */
static bool clientIsBroken(const Client *client) {
    return client->conn.fd < 0 || client->conn.closing;
}

/*
 * Phân tích và kiểm tra tin từ JS: id nguyên dương, type khác rỗng, payload là object.
 * request chỉ mượn dữ liệu trong root, nên chỉ được giải phóng root sau khi dùng xong request.
 * root có thể đã được gán cả khi hàm trả lỗi, nơi gọi luôn phải giải phóng.
 */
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

    json_object *id = json_object_object_get(*root, "id");
    json_object *type = json_object_object_get(*root, "type");
    json_object *payload = json_object_object_get(*root, "payload");
    if (!json_object_is_type(id, json_type_int) || json_object_get_int(id) <= 0 ||
        !json_object_is_type(type, json_type_string) ||
        json_object_get_string_len(type) == 0 ||
        !json_object_is_type(payload, json_type_object)) {
        return BAD_REQUEST;
    }

    *request = (Envelope){json_object_get_int(id), json_object_get_string(type), payload};
    return OK;
}

Status bridgeDispatch(Client *client, const char *jsonText, size_t length, int32_t *outJsId) {
    if (outJsId) *outJsId = 0;
    json_object *root = NULL;
    Envelope request;
    bool sentToClient = false;
    Status status = parseBridgeRequest(jsonText, length, &root, &request);
    if (status != OK) goto done;

    if (outJsId) *outJsId = request.id;
    if (strcmp(request.type, "SPIKE_DONE") == 0) {
        if (gDoneCallback) {
            gDoneCallback(gDoneContext);
        } else if (gtk_main_level() > 0) {
            gtk_main_quit();
        }
        goto done;
    }

    /* Lệnh cục bộ, không gửi lên máy chủ và không có phản hồi. */
    if (strcmp(request.type, "UI_READY") == 0) {
        if (gReadyCallback) gReadyCallback(gReadyContext);
        goto done;
    }

    /* Đang mất kết nối: từ chối ngay, không giữ lại để gửi sau. */
    if (!client) {
        status = BUSY;
        goto done;
    }
    status = clientSend(client, &request);
    sentToClient = true;

/* Mọi nhánh đều về đây để root luôn được giải phóng đúng một lần. */
done:
    json_object_put(root);
    /* Gọi sau cùng vì callback này giải phóng client. */
    if (sentToClient && status != OK && clientIsBroken(client) && gDisconnectCallback) {
        gDisconnectCallback(gDisconnectContext);
    }
    return status;
}

char *bridgeFormatEmitScript(const Envelope *envelope) {
    if (!envelope) return NULL;

    struct json_object *root = json_object_new_object();
    if (!root) return NULL;

    json_object_object_add(root, "id", json_object_new_int(envelope->id));
    json_object_object_add(root, "type",
                           json_object_new_string(envelope->type ? envelope->type : ""));

    /* object_add lấy mất một tham chiếu, nên tăng thêm để nơi gọi vẫn giữ payload. */
    struct json_object *payloadToEmit =
        (envelope->payload && json_object_is_type(envelope->payload, json_type_object))
            ? json_object_get(envelope->payload)
            : json_object_new_object();
    json_object_object_add(root, "payload", payloadToEmit);

    const char *jsonText = json_object_to_json_string(root);
    /* JSON cũng là cú pháp JavaScript hợp lệ, nên chèn thẳng vào detail được. */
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

    /* Chạy bất đồng bộ và không cần kết quả. -1 nghĩa là chuỗi kết thúc bằng ký tự 0. */
    webkit_web_view_evaluate_javascript(webView, script, -1, NULL, NULL, NULL, NULL, NULL);
    g_free(script);
}

#define DISCONNECTED_MESSAGE "Not connected to the server; the request was not sent"
#define REJECTED_MESSAGE "Request rejected before reaching the server"

/* Dữ liệu đi kèm callback nhận tin. clientSlot trỏ tới biến giữ client, xem bridgeInit. */
typedef struct {
    WebKitWebView *webView;
    Client **clientSlot;
} BridgeState;

/* Trả ERROR mang đúng id của yêu cầu, để phía JS không phải chờ phản hồi không bao giờ tới. */
static void emitRequestError(WebKitWebView *webView, int32_t jsId, const char *code,
                               const char *message) {
    struct json_object *payload = json_object_new_object();
    if (!payload) return;
    json_object_object_add(payload, "code", json_object_new_string(code));
    json_object_object_add(payload, "message", json_object_new_string(message));
    Envelope error = {jsId, "ERROR", payload};
    bridgeEmit(webView, &error);
    json_object_put(payload);
}

/* WebKit gọi hàm này mỗi khi JS gọi messageHandlers.uno.postMessage(). */
static void onScriptMessageUno(WebKitUserContentManager *manager,
                               WebKitJavascriptResult *result,
                               gpointer userData) {
    (void)manager;
    BridgeState *state = (BridgeState *)userData;
    if (!state) return;
    JSCValue *value = webkit_javascript_result_get_js_value(result);
    if (!value) return;

    char *jsonText = jsc_value_to_string(value);
    if (!jsonText) return;

    int32_t jsId = 0;
    Client *client = *state->clientSlot;
    Status status = bridgeDispatch(client, jsonText, strlen(jsonText), &jsId);
    g_free(jsonText);

    /* Gửi thành công thì chờ server trả lời. Không có id thì không biết báo lỗi cho yêu cầu nào. */
    if (status == OK || jsId <= 0) return;

    /* Đọc lại clientSlot vì bridgeDispatch có thể vừa đóng client. NULL nghĩa là mất kết nối. */
    const char *code = *state->clientSlot == NULL ? "DISCONNECTED" : statusCode(status);
    const char *message = *state->clientSlot == NULL ? DISCONNECTED_MESSAGE : REJECTED_MESSAGE;
    emitRequestError(state->webView, jsId, code, message);
}

Status bridgeInit(WebKitWebView *webView, Client **clientSlot) {
    if (!webView || !clientSlot) return BAD_REQUEST;

    WebKitWebContext *context = webkit_web_view_get_context(webView);
    bridgeRegisterUriScheme(context, bridgeGetAssetsDir());

    WebKitUserContentManager *manager = webkit_web_view_get_user_content_manager(webView);
    BridgeState *state = g_new0(BridgeState, 1);
    state->webView = webView;
    state->clientSlot = clientSlot;

    /* Gắn state vào WebView để nó tự được giải phóng khi WebView bị hủy. */
    g_object_set_data_full(G_OBJECT(webView), "bridge_state", state, g_free);

    /* Nối tín hiệu trước khi đăng ký kênh "uno" để không lỡ tin nào. */
    g_signal_connect(manager, "script-message-received::uno",
                     G_CALLBACK(onScriptMessageUno), state);
    webkit_user_content_manager_register_script_message_handler(manager, "uno");

    return OK;
}
