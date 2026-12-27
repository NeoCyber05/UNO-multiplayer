#ifndef UNO_BRIDGE_H
#define UNO_BRIDGE_H

#include "desktop/tcp_client.h"
#include "shared/contracts.h"
#include "shared/protocol.h"
#include <gtk/gtk.h>
#include <webkit2/webkit2.h>
#include <stddef.h>

typedef void (*BridgeDoneCallback)(void *context);
typedef void (*BridgeDisconnectCallback)(void *context);
typedef void (*BridgeReadyCallback)(void *context);

void bridgeSetAssetsDir(const char *assetsDir);
const char *bridgeGetAssetsDir(void);
void bridgeSetDoneCallback(BridgeDoneCallback callback, void *context);
void bridgeSetDisconnectCallback(BridgeDisconnectCallback callback, void *context);

/** @brief Đặt hàm được gọi khi giao diện gửi UI_READY, tức là đã lắng nghe sự kiện. */
void bridgeSetReadyCallback(BridgeReadyCallback callback, void *context);

Status bridgeInit(WebKitWebView *webView, Client **clientSlot);
Status bridgeDispatch(Client *client, const char *jsonText, size_t length, int32_t *outJsId);
void bridgeEmit(WebKitWebView *webView, const Envelope *envelope);
char *bridgeFormatEmitScript(const Envelope *envelope);
Status bridgeResolvePath(const char *assetsDir, const char *uri, char *outPath, size_t maxLength);
const char *bridgeMimeType(const char *path);
void bridgeRegisterUriScheme(WebKitWebContext *context, const char *assetsDir);

#endif
