#define _POSIX_C_SOURCE 200809L
#include "bridge.h"
#include "connection.h"
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum {
    DEFAULT_PORT = 9090,
    WINDOW_WIDTH = 1024,
    WINDOW_HEIGHT = 768
};

typedef struct {
    const char *host;
    uint16_t port;
    const char *assetsDir;
    int timeoutSec;
} DesktopOptions;

static DesktopOptions parseArgs(int argc, char *argv[]) {
    DesktopOptions options = {"127.0.0.1", DEFAULT_PORT, "./client/dist", 0};
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
            options.host = argv[++i];
        } else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) {
            options.port = (uint16_t)atoi(argv[++i]);
        } else if (strcmp(argv[i], "--assets") == 0 && i + 1 < argc) {
            options.assetsDir = argv[++i];
        } else if (strcmp(argv[i], "--timeout") == 0 && i + 1 < argc) {
            options.timeoutSec = atoi(argv[++i]);
        }
    }
    return options;
}

static gboolean onDecidePolicy(WebKitWebView *webView, WebKitPolicyDecision *decision,
                               WebKitPolicyDecisionType type, gpointer data) {
    (void)webView;
    (void)data;
    if (type != WEBKIT_POLICY_DECISION_TYPE_NAVIGATION_ACTION &&
        type != WEBKIT_POLICY_DECISION_TYPE_NEW_WINDOW_ACTION) {
        return FALSE;
    }

    WebKitNavigationPolicyDecision *navigation = WEBKIT_NAVIGATION_POLICY_DECISION(decision);
    WebKitNavigationAction *action = webkit_navigation_policy_decision_get_navigation_action(navigation);
    WebKitURIRequest *request = webkit_navigation_action_get_request(action);
    const char *uri = request ? webkit_uri_request_get_uri(request) : NULL;
    /* Chỉ cho WebView mở trang của ứng dụng cục bộ. */
    if (!uri || (strncmp(uri, "uno://app/", 10) != 0 && strcmp(uri, "uno://app") != 0)) {
        webkit_policy_decision_ignore(decision);
        return TRUE;
    }
    return FALSE;
}

static void onLoadChanged(WebKitWebView *webView, WebKitLoadEvent event, gpointer data) {
    (void)webView;
    (void)data;
    if (event == WEBKIT_LOAD_FINISHED) connectionReplayStatus();
}

static void requestQuit(void) {
    connectionBeginShutdown();
    gtk_main_quit();
}

static void onWindowDestroy(GtkWidget *widget, gpointer data) {
    (void)widget;
    (void)data;
    fprintf(stderr, "desktop: window closed\n");
    requestQuit();
}

static void onSpikeDone(void *context) {
    (void)context;
    requestQuit();
}

static gboolean onTimeout(gpointer data) {
    (void)data;
    fprintf(stderr, "desktop: safety timeout reached\n");
    gtk_main_quit();
    exit(1);
    return G_SOURCE_REMOVE;
}

static GtkWidget *createWindow(WebKitWebView **outView) {
    GtkWidget *window = gtk_window_new(GTK_WINDOW_TOPLEVEL);
    gtk_window_set_default_size(GTK_WINDOW(window), WINDOW_WIDTH, WINDOW_HEIGHT);
    gtk_window_set_title(GTK_WINDOW(window), "UNO Multiplayer");
    g_signal_connect(window, "destroy", G_CALLBACK(onWindowDestroy), NULL);

    GtkWidget *viewWidget = webkit_web_view_new();
    WebKitWebView *webView = WEBKIT_WEB_VIEW(viewWidget);
    g_signal_connect(webView, "decide-policy", G_CALLBACK(onDecidePolicy), NULL);
    g_signal_connect(webView, "load-changed", G_CALLBACK(onLoadChanged), NULL);
    gtk_container_add(GTK_CONTAINER(window), viewWidget);
    *outView = webView;
    return window;
}

int main(int argc, char *argv[]) {
    DesktopOptions options = parseArgs(argc, argv);
    bridgeSetAssetsDir(options.assetsDir);
    bridgeSetDoneCallback(onSpikeDone, NULL);

    if (connectionPrepare(options.host, options.port) != OK) {
        fprintf(stderr, "desktop: cannot resolve %s:%u\n", options.host, options.port);
        return 1;
    }

    gtk_init(&argc, &argv);

    WebKitWebView *webView;
    GtkWidget *window = createWindow(&webView);
    Status status = connectionStart(webView);
    if (status != OK) {
        fprintf(stderr, "desktop: %s\n",
                status == BUSY ? "out of memory" : "failed to initialize bridge");
        return 1;
    }

    if (options.timeoutSec > 0) {
        g_timeout_add_seconds(options.timeoutSec, onTimeout, NULL);
    }

    webkit_web_view_load_uri(webView, "uno://app/index.html");
    gtk_widget_show_all(window);
    gtk_main();

    connectionShutdown();
    return 0;
}
