#define _POSIX_C_SOURCE 200809L
#include "bridge.h"
#include "connection.h"
#include <gtk/gtk.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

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

/* Trên WSL, Mesa mặc định vẽ bằng CPU nên hoạt ảnh rất giật. Biến do người dùng đặt được giữ nguyên. */
static void preferWslGpu(void) {
    if (access("/dev/dxg", F_OK) != 0) return;
    setenv("GALLIUM_DRIVER", "d3d12", 0);
    /* d3d12 vẽ sai góc bo và nét cong, nên GPU chỉ ghép và di chuyển các lớp hình đã vẽ sẵn. */
    setenv("WEBKIT_SKIA_ENABLE_CPU_RENDERING", "1", 0);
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
    gtk_container_add(GTK_CONTAINER(window), viewWidget);
    *outView = webView;
    return window;
}

int main(int argc, char *argv[]) {
    DesktopOptions options = parseArgs(argc, argv);
    bridgeSetAssetsDir(options.assetsDir);
    bridgeSetDoneCallback(onSpikeDone, NULL);

    if (connectionPrepare(options.host, options.port) != OK) {
        fprintf(stderr, "desktop: invalid IPv4 address or port %s:%u\n", options.host, options.port);
        return 1;
    }

    preferWslGpu();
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
