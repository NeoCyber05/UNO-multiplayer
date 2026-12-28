/*
 * Điểm khởi động của ứng dụng desktop.
 *
 * Luồng chạy: đọc tham số -> kiểm tra địa chỉ server -> tạo cửa sổ GTK chứa WebView -> kết nối
 * TCP -> tải giao diện React qua uno:// -> chạy vòng lặp GTK -> dọn dẹp khi đóng cửa sổ.
 *
 * Phân chia công việc:
 *   assets.c      đọc file giao diện cho WebView
 *   bridge.c      chuyển tin nhắn qua lại giữa JavaScript và C
 *   connection.c  giữ kết nối: PING, phát hiện mất mạng, nối lại
 *   tcp_client.c  các thao tác socket
 */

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

/* Tùy chọn dòng lệnh. Hai chuỗi trỏ thẳng vào argv hoặc hằng chuỗi nên không cần free. */
typedef struct {
    const char *host;
    uint16_t port;
    const char *assetsDir;
    int timeoutSec;
} DesktopOptions;

/*
 * Đọc --host, --port, --assets và --timeout. Tham số lạ hoặc thiếu giá trị bị bỏ qua và giữ
 * mặc định. Port không phải số thành 0 và sẽ bị connectionPrepare từ chối.
 */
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
    /* Tham số cuối bằng 0 nghĩa là không ghi đè biến đã có sẵn. */
    setenv("GALLIUM_DRIVER", "d3d12", 0);
    /* d3d12 vẽ sai góc bo và nét cong, nên GPU chỉ ghép và di chuyển các lớp hình đã vẽ sẵn. */
    setenv("WEBKIT_SKIA_ENABLE_CPU_RENDERING", "1", 0);
}

/*
 * gtk_main_quit() chỉ yêu cầu dừng vòng lặp, chưa thoát ngay. Vì vậy phải báo connection ngừng
 * dùng WebView trước, tránh callback đến muộn đụng vào WebView đã bị hủy.
 */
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

/* Trang kiểm thử gửi SPIKE_DONE khi chạy xong để chương trình tự đóng. */
static void onSpikeDone(void *context) {
    (void)context;
    requestQuit();
}

/*
 * Chốt an toàn cho kiểm thử tự động (--timeout): giao diện bị treo thì vẫn thoát, với mã lỗi 1
 * để script biết là thất bại.
 */
static gboolean onTimeout(gpointer data) {
    (void)data;
    fprintf(stderr, "desktop: safety timeout reached\n");
    gtk_main_quit();
    exit(1);
    return G_SOURCE_REMOVE;
}

/*
 * Tạo cửa sổ chỉ chứa một WebView, vì toàn bộ giao diện là trang web.
 * Cửa sổ sở hữu WebView: cửa sổ bị hủy thì con trỏ outView cũng hết hiệu lực.
 */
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

    /* Địa chỉ sai thì báo lỗi ngay ở terminal, không mở cửa sổ. */
    if (connectionPrepare(options.host, options.port) != OK) {
        fprintf(stderr, "desktop: invalid IPv4 address or port %s:%u\n", options.host, options.port);
        return 1;
    }

    /* Phải đặt biến môi trường trước gtk_init, vì thư viện đồ họa chỉ đọc chúng lúc khởi tạo. */
    preferWslGpu();
    gtk_init(&argc, &argv);

    WebKitWebView *webView;
    GtkWidget *window = createWindow(&webView);
    /* Bridge đăng ký uno:// và kênh nhận tin ở bước này, nên phải chạy trước khi tải trang. */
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
    /* Chạy ở đây, xử lý chuột, socket, timer... đến khi gọi gtk_main_quit(). */
    gtk_main();

    connectionShutdown();
    return 0;
}
