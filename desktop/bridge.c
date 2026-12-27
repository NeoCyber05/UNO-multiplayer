#define _POSIX_C_SOURCE 200809L
#include "bridge.h"
#include <string.h>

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

static bool clientIsBroken(const Client *client) {
    return client->conn.fd < 0 || client->conn.closing;
}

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

    if (!client) {
        status = BUSY;
        goto done;
    }
    status = clientSend(client, &request);
    sentToClient = true;

done:
    json_object_put(root);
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

    struct json_object *payloadToEmit =
        (envelope->payload && json_object_is_type(envelope->payload, json_type_object))
            ? json_object_get(envelope->payload)
            : json_object_new_object();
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

#define DISCONNECTED_MESSAGE "Not connected to the server; the request was not sent"
#define REJECTED_MESSAGE "Request rejected before reaching the server"

typedef struct {
    WebKitWebView *webView;
    Client **clientSlot;
} BridgeState;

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

    if (status == OK || jsId <= 0) return;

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

    g_object_set_data_full(G_OBJECT(webView), "bridge_state", state, g_free);

    g_signal_connect(manager, "script-message-received::uno",
                     G_CALLBACK(onScriptMessageUno), state);
    webkit_user_content_manager_register_script_message_handler(manager, "uno");

    return OK;
}
