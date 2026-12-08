# Sơn — Refactor phần mạng theo kiến thức slide môn Lập trình mạng

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Viết lại phần code của Sơn còn khó đọc (`shared/`, vòng `poll()` của server, tầng điều phối lệnh, client TCP và host desktop) cho giống cách slide Lec03–Lec07 và code mẫu của thầy trình bày, để sinh viên đọc và thuyết trình được, không đổi hành vi trên wire.

**Architecture:** `shared/protocol.c` chỉ còn framing theo slide (4 byte độ dài `htonl`/`ntohl`, nhận đủ độ dài rồi đủ thân); phần kiểm tra JSON/UTF-8 mà json-c bỏ sót tách sang `shared/json_check.c`. `server/app.c` chỉ còn phần mạng, chia hàm giống `poll_server.c` của thầy. Phần "giao thức ứng dụng" (slide Lec04: `enum` loại thông điệp + `switch`) chuyển sang `server/dispatch.c`, dùng một bảng lệnh chung trong `shared/protocol.c` mà bridge desktop cũng dùng làm whitelist. Client desktop chỉ còn IPv4 vì server chỉ nghe `AF_INET`.

**Tech Stack:** C11, POSIX socket/`poll()`/`fcntl()`, pthread, json-c 0.15 (Ubuntu 22.04), SQLite3, libsodium, GTK3/WebKitGTK 4.1 (chỉ `desktop/` và `test_bridge`), Python 3 unittest.

**Spec:** Yêu cầu trong chat ngày 08/12/2026 ("phần nào dùng được kiến thức trong slide thì đổi, ưu tiên dễ hiểu, hợp trình độ sinh viên"; "`shared/protocol.h` và `protocol.c` khá khó hiểu"); slide `F:\đại học\lập trình mạng\slide\Lec03`–`Lec07`; code mẫu `F:\đại học\lập trình mạng\code_tham_khao\Code tham khảo\TCP echo server multiplexing\{poll_server.c,nonblocking_server.c}`; quy ước [QUY_UOC_CONVENTION.md](../../../QUY_UOC_CONVENTION.md); hợp đồng framing ở [docs/protocol.md](../../protocol.md) và [spec 11/11](../specs/2026-11-11-ubuntu-tcp-design.md) dòng 29.

**Branch:** `refactor/son-slide-cleanup`, tạo từ `main` @ `65300b4`.

## Đối chiếu slide ↔ code (quyết định của plan)

| Slide | Kỹ thuật trong slide | Code hiện tại | Quyết định |
|---|---|---|---|
| Lec07 | `fcntl(F_GETFL)` rồi `F_SETFL \| O_NONBLOCK`, kiểm tra lỗi | 6 bản chép logic này (net.c, app.c ×3, tcp_client.c ×2), 3 chỗ bỏ qua lỗi (FIXME) | Task 1: một hàm `netSetNonBlocking`, mọi chỗ dùng nó và xử lý lỗi |
| Lec04 | Server TCP: `socket → bind → listen → accept` từng bước | `appInit` ~100 dòng trộn pipe, signal, socket | Task 1: `openListenSocket` đúng thứ tự slide, kiểm tra `setsockopt` |
| Lec05 | `signal`/`sigaction`, xử lý `EINTR` | Đã đúng, nằm giữa `appInit` | Task 1: tách `installSignalHandlers`, giữ logic |
| Lec03 | `htonl`/`ntohl` đổi thứ tự byte | `readLengthPrefix`/`writeLengthPrefix` tự dịch bit trong vòng `for` | Task 2: `memcpy` + `ntohl`/`htonl` |
| Lec04 | Length prefixing: nhận đủ n byte độ dài, rồi nhận đủ phần dữ liệu | `frameFeed` dùng con trỏ hai cấp (`fillReader(&data, &length)`) và `continue` khó theo | Task 2: `frameFeed` ba bước với một biến đếm `consumed` |
| Lec06 | Mảng `struct pollfd`, ô 0 là listen socket, `revents & POLLIN` → accept, rồi duyệt client | `appRun` một hàm ~140 dòng | Task 3: tách hàm theo cấu trúc `poll_server.c` (7a accept / 7b client) |
| Lec04 | "Implementing an Application Protocol": `enum msg_type` + `switch` | 3 mảng chuỗi + chuỗi `strcmp` trong `onFrame`; bridge chép lại danh sách 32 lệnh; `statusCode` dùng mảng + `_Static_assert` | Task 2: `statusCode` thành `switch`. Task 4 + 5: bảng `commandGroupOf` dùng chung, router là một `switch` |
| Lec03 | `struct sockaddr_in`, `htons`, `inet_pton`, `getaddrinfo` | Client dùng `AF_UNSPEC` + `sockaddr_storage` (IPv6) dù server chỉ nghe IPv4 | Task 6: client chỉ IPv4 |
| Lec07 | `connect` có timeout | `clientConnect` blocking + `poll` 3 s, ngoài test không ai gọi | Task 6: xóa; desktop đã có timeout 3 s qua GLib timer |
| Lec06 | Socket non-blocking `connect` xong thì "ready for writing" | tcp_client + desktop đã làm đúng (đọc `SO_ERROR`) | Task 6, 7: giữ, viết lại chú thích tiếng Việt |

**Phần kiểm tra JSON trong `protocol.c` (~130 dòng, không thuộc kiến thức mạng):** giữ hành vi, chỉ tách file. Đã đo trên json-c 0.15 với `JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8`: json-c vẫn **nhận** `"\u0000"` trong chuỗi, ký tự xuống dòng thô trong chuỗi, `NaN`, `Infinity`, `1.`, `-01`, UTF-8 overlong (`E0 80 80`), surrogate (`ED A0 80`) và mã vượt U+10FFFF (`F4 90 80 80`). Spec yêu cầu chặn NUL và UTF-8 hỏng, nên bỏ đoạn này là sai spec. Task 2 chuyển nó sang `shared/json_check.c` và gộp với bản kiểm tra UTF-8 đang chép riêng trong `server/auth/accounts.c`.

**Giữ nguyên, không đổi theo slide** (ghi lại để reviewer không đề xuất lại):
- `poll()` không đổi sang `select()`: slide Lec06 nói hai hàm tương đương, `poll()` không bị giới hạn `FD_SETSIZE` và không phải tính `maxfd + 1`.
- Không đổi sang mô hình một process/thread mỗi client (Lec05): trạng thái phòng, trận, phiên dùng chung cho mọi client, khi đó phải khóa mutex ở khắp nơi.
- `auth_worker.c` giữ một luồng pthread + mutex + condition variable + pipe (đã refactor ở `9a3ebbf`). Băm Argon2 tốn hàng chục ms nên phải ra khỏi luồng `poll()`.
- Không dùng signal-driven I/O (Lec07): slide ghi nhận với TCP thì SIGIO "very complex".
- Định dạng frame (4 byte độ dài big-endian + JSON, 1..65536 byte) giữ nguyên; Task 2 chỉ viết lại code đọc/ghi. `connFlush` lặp `send()` tới hết là mẫu "send() khi dữ liệu lớn hơn buffer" của Lec04, giữ nguyên.

**Ngoài phạm vi:** `server/storage/*`, `server/auth/*` (trừ phần UTF-8 của `accounts.c` ở Task 2), `server/lobby/{rooms,queue,lobby_common}.*` đã được dọn ở `8fecd10..65300b4`. `server/game/rating.c` và `server/main.c` đã gọn. `server/game/*` (của Bách) và `schema.sql` không sửa.

## Global Constraints

- Build `-std=c11 -Wall -Wextra -Wpedantic -Werror`. Server và test headless phải build khi không có GTK (`HAVE_GTK=`).
- Giữ nguyên: giao thức UNOP/1 (định dạng frame, giới hạn 1..65536 byte, độ sâu 16, các loại body bị từ chối), tên lệnh, JSON key, mã lỗi, nội dung SQL, cờ CLI (`--bind`, `--port`, `--db`, `--auth-limit`, `--heartbeat-ms`, `--host`, `--assets`, `--timeout`, `--loop-probe`), dòng stdout `PORT n`, mọi chuỗi log `desktop: ...` (docs/ubuntu-demo.md trích dẫn), trị số mọi hằng số.
- Thứ tự trong một vòng `poll()` giữ nguyên: `matchesTick` → `queueTick` → `poll()` → `authDrain` (nếu pipe có dữ liệu) → accept → từng client (POLLOUT trước POLLIN, rồi POLLERR/HUP/NVAL) → `authDrain` → đóng slot `closing` → `sweepIdleConnections`.
- Tên: hàm/biến `camelCase`, hằng `UPPER_SNAKE_CASE`, biến file-scope `gXxx`. Chú thích tiếng Việt; Doxygen (`@brief`, `@param[in/out]`, `@return`) cho mọi hàm trong header. Comment nói *vì sao*; khi một đoạn dùng đúng kỹ thuật trong slide, ghi một lần ngắn gọn dạng `(slide Lec06)`.
- Hàm mới hoặc hàm bị sửa không quá ~50 dòng.
- Commit message tiếng Việt, tiền tố `refactor(net):`, `refactor(server):`, `refactor(desktop):`, `test(...)`, `docs:`; không thêm dòng `Co-Authored-By` (giữ như các commit gần đây và plan 26/11).
- Không sửa `Makefile`: nó tự lấy `shared/*.c`, `server/*.c` và `tests/unit/test_*.c`.

## Môi trường kiểm chứng

Working tree Windows có `core.autocrlf=true` (từ gitconfig hệ thống của Git for Windows), nên `make` không chạy trực tiếp trên `/mnt/f`, và git trong WSL thấy mọi file là "đã sửa" nếu không bật `-c core.autocrlf=true`. Mọi lệnh chạy trong bản sao LF `~/uno-verify` của WSL Ubuntu-22.04 (đã có GTK/WebKit).

Đặt hàm sau vào `~/.bashrc` trong WSL. Nó đưa `~/uno-verify` về `HEAD` của nhánh cộng phần chưa commit:

```bash
unoSync() {
    local repo="/mnt/f/đại học/lập trình mạng/ltm_prj/UNO-multiplayer"
    [ -d ~/uno-verify ] || git clone -q "$repo" ~/uno-verify
    cd ~/uno-verify || return 1
    git fetch -q "$repo" refactor/son-slide-cleanup && git reset -q --hard FETCH_HEAD
    git -C "$repo" -c core.autocrlf=true diff HEAD --binary | git apply --allow-empty
}
```

`git diff HEAD` không thấy file chưa track: sau khi tạo file mới (`shared/json_check.*`, `server/dispatch.*`), chạy `git add -N <file>` trên Windows trước khi gọi `unoSync`.

Mọi bước "Run" có dạng `wsl -d Ubuntu-22.04 -- bash -lic 'unoSync && <lệnh>'`; plan chỉ ghi `<lệnh>`.

## Review Focus

1. **`appInit` lỗi giữa chừng** (IP bind sai, sau khi đã tạo pipe và luồng auth): không rò fd, không để luồng chạy; `appRun` trả 1. Test: nhánh `"not-an-ip"` của `testAppInitSetsUpSockets` + `make sanitize` (Task 1).
2. **Lệnh lạ hoặc lệnh server tự sinh** (`NOT_A_COMMAND`, `TIMEOUT`, `UNO_PENALTY`): nhận `ERROR` `BAD_REQUEST` và kết nối vẫn sống. Test: `test_unknown_type_keeps_connection` (Task 5) + `test_match.py` đang có.
3. **JS gửi `RESUME`** sau khi whitelist chuyển sang bảng chung: vẫn bị chặn; `SPIKE_DONE` vẫn qua. Test: `testJsResumeBlocked`, `testBridgeOpcodeWhitelist` (Task 4).
4. **Presence sau khi dời `PresenceWatch` sang social**: vào phòng → `online`, bắt đầu trận → `in_match` một lần, rớt mạng giữa trận → thẳng `offline`. Test: `test_presence_updates`, `test_abort_presence_goes_straight_offline` trong `test_social.py` (Task 5).
5. **Tên người chơi có UTF-8 sai kiểu khác** (surrogate, overlong, vượt U+10FFFF, DEL) sau khi `accounts.c` dùng `utf8CharLength` chung: vẫn bị từ chối; tên tiếng Việt vẫn qua. Test: 4 ca mới trong `testNameValidation` (Task 2).

## File Structure

| File | Trách nhiệm sau refactor |
|---|---|
| `shared/net.{h,c}` | Thêm `netSetNonBlocking`; sơ đồ buffer gửi trong comment của `Conn` |
| `shared/json_check.{h,c}` (mới) | `utf8CharLength` và `jsonBodyIsStrict`: chặn các mẫu byte json-c 0.15 bỏ sót |
| `shared/protocol.{h,c}` | Framing theo slide (`htonl`/`ntohl`, ba bước nhận frame), envelope, `statusCode` bằng `switch`; Task 4 thêm `CommandGroup` + `commandGroupOf` |
| `server/auth/accounts.c` | Kiểm tra tên dùng `utf8CharLength` thay bản UTF-8 riêng |
| `server/app.{h,c}` | Chỉ phần mạng: khởi tạo listen socket/pipe/signal, vòng `poll()`, slot kết nối, hạn mức, gửi phản hồi |
| `server/dispatch.{h,c}` (mới) | Tầng giao thức ứng dụng: `switch` theo nhóm lệnh, HELLO/PING, lệnh trận, callback trận ↔ phòng ↔ presence |
| `server/lobby/social.{h,c}` | Nhận thêm `PresenceWatch` (chụp presence trước/sau một lệnh) |
| `desktop/tcp_client.{h,c}` | Client IPv4 non-blocking, không còn hàm blocking |
| `desktop/main.c` | Gom 4 biến của lần connect đang chờ thành `ConnectAttempt`; chú thích tiếng Việt |
| `desktop/bridge.{h,c}`, `desktop/net_session.{h,c}` | Whitelist dùng bảng chung; chú thích tiếng Việt |
| `tests/unit/test_net.c`, `test_protocol.c`, `test_accounts.c`, `tests/integration/test_transport.py` | Test mới/sửa theo từng task |

---

### Task 0: Tạo nhánh và ghi baseline

**Files:** không sửa file nào trong repo.

- [ ] **Step 1: Tạo nhánh trên Windows.**

Run (PowerShell, trong repo): `git switch -c refactor/son-slide-cleanup main`
Expected: `Switched to a new branch 'refactor/son-slide-cleanup'`, `git log -1 --format=%h` in `65300b4`.

- [ ] **Step 2: Cài `unoSync` trong WSL (mục "Môi trường kiểm chứng") và đồng bộ.**

Run: `unoSync && git log -1 --format=%h && git status --short | wc -l`
Expected: `65300b4` và `0`.

- [ ] **Step 3: Ghi baseline.**

Run lần lượt: `make -B server desktop`, `make -B test`, `make integration 2>&1 | tail -3`, `make sanitize`, `make desktop-smoke`
Expected: mọi lệnh exit 0. Ghi số test integration (dòng `Ran N tests`) để so ở Task 9.

---

### Task 1: `netSetNonBlocking` dùng chung và `appInit` theo các bước của slide

**Files:**
- Modify: `shared/net.h`, `shared/net.c`
- Modify: `server/app.h` (doc của `appInit`), `server/app.c:474-576` (`appInit`), `server/app.c:681-713` (đầu `appRun`)
- Test: `tests/unit/test_net.c`

**Interfaces:**
- Produces: `bool netSetNonBlocking(int fd);` trong `shared/net.h`. Trả `true` khi cả `F_GETFL` và `F_SETFL` thành công; in `perror` và trả `false` khi lỗi (kể cả `fd < 0`). Task 6 dùng hàm này.

- [ ] **Step 1: Viết test.** Trong `tests/unit/test_net.c`: xóa helper `static int setNonBlocking`, thay 6 lời gọi `assert(setNonBlocking(x) == 0)` bằng `assert(netSetNonBlocking(x))`, thêm `#include <stdlib.h>` và hai test, gọi chúng trong `main` ngay sau `testTokenBucketRateLimiter()`:

```c
static void testNetSetNonBlocking(void) {
    int socketPair[2];
    assert(socketpair(AF_UNIX, SOCK_STREAM, 0, socketPair) == 0);
    assert((fcntl(socketPair[0], F_GETFL, 0) & O_NONBLOCK) == 0);
    assert(netSetNonBlocking(socketPair[0]));
    assert((fcntl(socketPair[0], F_GETFL, 0) & O_NONBLOCK) != 0);
    assert(!netSetNonBlocking(-1));
    close(socketPair[0]);
    close(socketPair[1]);
}

static bool isNonBlocking(int fd) {
    return fd >= 0 && (fcntl(fd, F_GETFL, 0) & O_NONBLOCK) != 0;
}

static void testAppInitSetsUpSockets(void) {
    App *app = calloc(1, sizeof(App));
    assert(app != NULL);
    assert(appInit(app, "127.0.0.1", 0, ":memory:", 5) == OK);
    assert(app->boundPort != 0);
    assert(isNonBlocking(app->listenFd));
    assert(isNonBlocking(app->authPipeRead));
    assert(isNonBlocking(app->authPipeWrite));
    assert(app->authWorker != NULL);
    appCleanup(app);
    assert(app->listenFd == -1 && app->authPipeRead == -1 && app->authWorker == NULL);

    /* IP sai được phát hiện sau khi pipe và luồng auth đã chạy: appCleanup phải dọn được. */
    assert(appInit(app, "not-an-ip", 0, ":memory:", 5) == BAD_REQUEST);
    appCleanup(app);
    assert(app->authPipeRead == -1 && app->authWorker == NULL);
    free(app);
}
```

- [ ] **Step 2: Chạy test, xác nhận lỗi biên dịch.**

Run: `make test NAME=net`
Expected: FAIL, `implicit declaration of function 'netSetNonBlocking'`.

- [ ] **Step 3: Thêm `netSetNonBlocking` vào `shared/net.{h,c}`.** Đổi `static bool setNonBlocking` hiện có thành hàm public này (giữ thân và comment), `connInit` gọi tên mới. Doxygen trong header ghi đây là cách của slide Lec07. Thêm sơ đồ buffer gửi vào comment của `Conn` (giống struct `Client` trong `nonblocking_server.c` của thầy):

```text
outBuf: [ đã gửi | chưa gửi |      trống      ]
        0      outPos     outLen     CONN_OUT_BUF_SIZE
```

- [ ] **Step 4: Chạy test.**

Run: `make test NAME=net`
Expected: PASS (`net: OK`). `testAppInitSetsUpSockets` đã qua trên code cũ: nó khóa hành vi trước khi Step 5 viết lại `appInit`.

- [ ] **Step 5: Tách `appInit` trong `server/app.c` thành ba hàm `static`, gọi theo đúng thứ tự cũ (sessions/rooms/queue → pipe → signal → listen socket):**
  - `static Status openAuthPipe(App *app)`: `pipe()` → ghi hai fd vào `app->authPipeRead/Write` ngay (để `appCleanup` đóng được) → `netSetNonBlocking` cả hai đầu → `authWorkerInit`. Bất kỳ bước nào lỗi trả `BUSY`.
  - `static void installSignalHandlers(void)`: `signal(SIGPIPE, SIG_IGN)` và `sigaction` cho `SIGINT`, `SIGTERM` như hiện tại.
  - `static Status openListenSocket(const char *bindIp, uint16_t port, int *outSocket, uint16_t *outBoundPort)`: `socket` → `setsockopt(SO_REUSEADDR)` → `netSetNonBlocking` → `inet_pton` → `bind` → `listen(LISTEN_BACKLOG)` → `getsockname`. `inet_pton` sai trả `BAD_REQUEST`; mọi lỗi khác trả `BUSY`; mọi nhánh lỗi đóng socket. Mỗi bước một comment `// Bước N.` như `poll_server.c`.
  - Xóa cả hai `FIXME` trong `app.c`. Sửa doc `appInit` trong `app.h`: `BUSY` còn khi pipe/luồng auth lỗi; khi lỗi, bên gọi phải gọi `appCleanup`.
  - Trong `appRun`, nhánh `appInit != OK` gọi `appCleanup(app)` trước `free(app)` (hiện tại chỉ `free`, rò rooms/queue/sessions).

- [ ] **Step 6: Chạy lại test và các test dùng `appInit`.**

Run: `make -B test NAME=net && make test NAME=accounts && make sanitize NAME=net`
Expected: cả ba exit 0.

- [ ] **Step 7: Commit.**

```bash
git add shared/net.h shared/net.c server/app.h server/app.c tests/unit/test_net.c
git commit -m "refactor(net): dùng chung netSetNonBlocking và tách appInit theo các bước socket/bind/listen"
```

---

### Task 2: `shared/protocol` dễ đọc — framing theo slide, tách phần kiểm tra JSON

**Files:**
- Create: `shared/json_check.h`, `shared/json_check.c`
- Modify: `shared/protocol.h`, `shared/protocol.c`, `shared/contracts.h:8-9` (comment của `Status`)
- Modify: `server/auth/accounts.c:39-57` (hằng `UTF8_*`), `server/auth/accounts.c:149-203` (`isUtf8Continuation`, `utf8LeadLength`, `utf8SequenceLength`, `accountsValidateName`)
- Test: `tests/unit/test_protocol.c`, `tests/unit/test_accounts.c`

**Interfaces:**
- Produces (trong `shared/json_check.h`):

```c
enum { JSON_MAX_DEPTH = 16 }; /* độ sâu lồng tối đa, tính cả object ngoài cùng */

size_t utf8CharLength(const uint8_t *text, size_t available);
bool jsonBodyIsStrict(const uint8_t *body, size_t length);
```

  `utf8CharLength` trả số byte (1..4) của ký tự UTF-8 bắt đầu tại `text`, hoặc 0 khi: byte nối (`10xxxxxx`) đứng đầu, byte dẫn `C0`/`C1`/`F5..FF`, overlong (`E0` + byte hai < `A0`, `F0` + byte hai < `90`), surrogate (`ED` + byte hai ≥ `A0`), vượt U+10FFFF (`F4` + byte hai > `8F`), byte nối sai, hoặc `available` không đủ. Mọi byte ASCII, kể cả ký tự điều khiển, trả 1.
  `jsonBodyIsStrict` trả `true` khi thân JSON không có: ký tự < `0x20` hoặc escape `\u0000` trong chuỗi, số sai ngữ pháp JSON (`1.`, `-01`, `1e+`), `NaN`/`Infinity`, byte NUL, lồng quá `JSON_MAX_DEPTH`, UTF-8 sai theo `utf8CharLength`. Đây là `validBodyBytes` cùng các hàm con hiện ở `shared/protocol.c:32-165`, chuyển nguyên logic; chỉ thay `validUtf8Lead` bằng `utf8CharLength` và nhảy qua trọn ký tự nhiều byte.
- `shared/protocol.h`: các hàm public giữ nguyên chữ ký. `FrameCallback` đặt tên tham số: `typedef Status (*FrameCallback)(const Envelope *envelope, void *context);`.

- [ ] **Step 1: Viết test.**
  - Viết lại `tests/unit/test_protocol.c` cho dễ đọc, **giữ mọi ca kiểm tra hiện có**: `#define HELLO` → `static const char HELLO_JSON[]`; bộ đếm callback dùng `typedef struct { int frames; } FrameCounter;` thay cho `++*(int *)context`; helper gửi một frame tự dựng tiền tố bằng `htonl`; phép kiểm `length == sizeof HELLO + 3 && pair[3] == length - 4` tách thành hai `assert` có tên rõ; vòng tạo JSON lồng sâu trong `testFrameLimits` thành helper `static void buildNestedJson(char *out, int depth, bool withLeaf)`; mảng `invalid[]` trong `testInvalidJson` chia nhóm có comment (sai trường envelope / NUL và ký tự điều khiển / số sai / UTF-8 sai) và thêm 3 ca: `"payload":{"n":Infinity}`, `"type":"\xed\xa0\x80"`, `"type":"\xf4\x90\x80\x80"`; `testStatusCode` kiểm cả 14 tên `Status` bằng một bảng `{OK, "OK"}, …, {SERVER_FULL, "SERVER_FULL"}` cộng ca `(Status)99` → `"BAD_REQUEST"`.
  - Thêm vào `test_protocol.c` (include thêm `"shared/json_check.h"` và `<arpa/inet.h>`, gọi hai test trong `main`):

```c
static void testLengthPrefixIsNetworkOrder(void) {
    Envelope hello = {1, 1, "HELLO", json_object_new_object()};
    uint8_t frame[256];
    size_t frameLength = 0;
    assert(frameEncode(&hello, frame, sizeof frame, &frameLength) == OK);
    json_object_put(hello.payload);
    uint32_t networkLength;
    memcpy(&networkLength, frame, sizeof networkLength);
    assert(ntohl(networkLength) == strlen(HELLO_JSON));
    assert(frame[0] == 0 && frame[1] == 0 && frame[2] == 0); /* byte cao đứng trước */
}

static void testUtf8CharLength(void) {
    assert(utf8CharLength((const uint8_t *)"A", 1) == 1);
    assert(utf8CharLength((const uint8_t *)"\n", 1) == 1);
    assert(utf8CharLength((const uint8_t *)"\xc3\xa9", 2) == 2);          /* é */
    assert(utf8CharLength((const uint8_t *)"\xe1\xbb\x87", 3) == 3);      /* ệ */
    assert(utf8CharLength((const uint8_t *)"\xf0\x9f\x83\x8f", 4) == 4);  /* U+1F0CF */
    assert(utf8CharLength((const uint8_t *)"\xc3\xa9", 1) == 0);          /* bị cắt cụt */
    assert(utf8CharLength((const uint8_t *)"\x80", 1) == 0);              /* byte nối đứng đầu */
    assert(utf8CharLength((const uint8_t *)"\xc3\x41", 2) == 0);          /* byte nối sai */
    assert(utf8CharLength((const uint8_t *)"\xc0\xaf", 2) == 0);          /* overlong 2 byte */
    assert(utf8CharLength((const uint8_t *)"\xe0\x80\x80", 3) == 0);      /* overlong 3 byte */
    assert(utf8CharLength((const uint8_t *)"\xed\xa0\x80", 3) == 0);      /* surrogate */
    assert(utf8CharLength((const uint8_t *)"\xf4\x90\x80\x80", 4) == 0);  /* > U+10FFFF */
    assert(utf8CharLength((const uint8_t *)"\xff", 1) == 0);
}
```

  - Trong `testNameValidation` của `tests/unit/test_accounts.c`, thêm 4 ca bị từ chối: tên chứa DEL (`"Al\x7f"`), overlong (`"A\xc0\xaf"`), surrogate (`"A\xed\xa0\x80"`), vượt U+10FFFF (`"A\xf4\x90\x80\x80"`).

- [ ] **Step 2: Chạy test, xác nhận lỗi.**

Run: `make test NAME=protocol; make test NAME=accounts`
Expected: `protocol` FAIL biên dịch vì `utf8CharLength` chưa khai báo; `accounts` PASS (4 ca mới đã đúng trên code cũ, chúng khóa hành vi trước Step 5).

- [ ] **Step 3: Tạo `shared/json_check.{h,c}`** theo Interfaces. Header ghi một đoạn ngắn: vì sao cần file này (json-c 0.15 strict vẫn nhận các mẫu ở mục "Phần kiểm tra JSON" đầu plan) và người đọc phần mạng có thể bỏ qua chi tiết bên trong. Mọi hằng `UTF8_*` chỉ còn ở `json_check.c`. Sau đó `git add -N shared/json_check.h shared/json_check.c`.

- [ ] **Step 4: Viết lại `shared/protocol.c` và chú thích `protocol.h`:**
  - Xóa phần đã chuyển sang `json_check.c` và các hằng `BITS_PER_BYTE`, `ENVELOPE_FIELD_COUNT`, `MAX_JSON_DEPTH`, `UTF8_*`, `FIRST_PRINTABLE_BYTE`; `parseStrictJson` dùng `json_tokener_new_ex(JSON_MAX_DEPTH + 1)` (giữ comment vì sao +1).
  - `readLengthPrefix`: `memcpy` 4 byte vào `uint32_t` rồi `ntohl`. `writeLengthPrefix`: `htonl` rồi `memcpy`. Include `<arpa/inet.h>`.
  - `fillReader` → `static size_t copyUpTo(FrameReader *reader, const uint8_t *data, size_t length, size_t target)`: chép `min(target - reader->used, length)` byte (0 khi `reader->used >= target`), trả số byte đã chép. `frameFeed` giữ kiểm tra đối số đầu hàm, thân vòng lặp như sau:

```c
size_t consumed = 0; /* số byte của data đã chép vào reader */
while (consumed < length) {
    // Bước 1: gom đủ 4 byte độ dài (TCP có thể cắt đôi cả phần này).
    consumed += copyUpTo(reader, data + consumed, length - consumed, LENGTH_PREFIX_SIZE);
    if (reader->used < LENGTH_PREFIX_SIZE) break;
    uint32_t bodyLength = readLengthPrefix(reader->buffer);
    if (bodyLength == 0 || bodyLength > FRAME_MAX_JSON) return BAD_REQUEST;

    // Bước 2: gom đủ bodyLength byte JSON.
    size_t frameLength = LENGTH_PREFIX_SIZE + bodyLength;
    consumed += copyUpTo(reader, data + consumed, length - consumed, frameLength);
    if (reader->used < frameLength) break;

    // Bước 3: đủ một frame: làm trống reader cho frame sau rồi giải mã.
    reader->used = 0;
    Status status = decodeBody(reader->buffer + LENGTH_PREFIX_SIZE, bodyLength, onFrame, context);
    if (status != OK) return status;
}
return OK;
```

  - `decode` → `decodeBody`, gọi `jsonBodyIsStrict` thay `validBodyBytes`; comment giải thích vì sao `frameEncode` gọi lại nó với `onFrame = NULL` (server không bao giờ gửi frame mà chính nó sẽ từ chối).
  - `buildEnvelopeJson`: tạo `root` (NULL → `frameEncode` trả `BUSY` như cũ) rồi 4 lời gọi `json_object_object_add` cho `"v"`, `"id"`, `"type"`, `"payload"` (payload qua `json_object_get`). Comment: khi hết bộ nhớ giữa chừng, trường thiếu thành `null` và bước giải mã lại trong `frameEncode` từ chối frame.
  - `statusCode`: `switch` 14 nhánh trả đúng tên enum, `default` trả `"BAD_REQUEST"`; xóa `STATUS_NAMES` và `_Static_assert`. Comment của `Status` trong `contracts.h` đổi thành "tên mỗi giá trị cũng là mã lỗi gửi trên wire (xem `statusCode`)", bỏ ý "không được đổi thứ tự".
  - `protocol.h`: comment đầu file vẽ frame và ghi nguồn slide:

```text
+------------------+----------------------------+
| N: 4 byte        | N byte JSON UTF-8          |
| big-endian       | {"v":1,"id":..,"type":..,  |
| (htonl / ntohl)  |  "payload":{..}}           |
+------------------+----------------------------+
1 <= N <= FRAME_MAX_JSON   (slide Lec04: length prefixing)
```

- [ ] **Step 5: Đổi `accountsValidateName` sang `utf8CharLength`.** Xóa `isUtf8Continuation`, `utf8LeadLength`, `utf8SequenceLength` và các hằng `UTF8_*` không còn dùng; vòng lặp đi theo chỉ số byte, mỗi ký tự: byte < `FIRST_PRINTABLE_ASCII` hoặc `== ASCII_DELETE` → `false`, `utf8CharLength(text + offset, byteLength - offset) == 0` → `false`.

- [ ] **Step 6: Chạy test.**

Run: `make -B test NAME=protocol && make test NAME=accounts && make test NAME=net && make sanitize NAME=protocol && make integration NAME=transport && make integration NAME=auth`
Expected: mọi lệnh exit 0.

- [ ] **Step 7: Kiểm tra không còn bản UTF-8 trùng.**

Run: `grep -n 'UTF8_\|BITS_PER_BYTE\|_Static_assert' shared/protocol.c server/auth/accounts.c`
Expected: không in dòng nào.

- [ ] **Step 8: Commit.**

```bash
git add shared/json_check.h shared/json_check.c shared/protocol.h shared/protocol.c shared/contracts.h server/auth/accounts.c tests/unit/test_protocol.c tests/unit/test_accounts.c
git commit -m "refactor(net): framing theo slide (htonl/ntohl, nhận frame 3 bước), tách kiểm tra JSON/UTF-8 sang json_check"
```

---

### Task 3: Tách vòng `poll()` của `appRun` theo cấu trúc `poll_server.c`

**Files:**
- Modify: `server/app.c` (`appRun`, `sweepIdleConnections`)

**Interfaces:**
- Consumes: `netSetNonBlocking` (Task 1) gián tiếp qua `connInit`.
- Produces: không đổi API public. Các hàm `static` mới: `buildPollSet`, `acceptNewClients`, `findFreeSlot`, `openSlot`, `serveClient`, `closeMarkedSlots`, `startServices`.

Đây là refactor thuần cấu trúc: test khóa hành vi là bộ integration hiện có (`test_transport`, `test_resilience`, `test_auth`).

- [ ] **Step 1: Chạy test khóa hành vi trên code cũ.**

Run: `make integration NAME=transport && make integration NAME=resilience`
Expected: PASS.

- [ ] **Step 2: Thêm hằng số chỉ số mảng `pollfd`** vào `enum` đầu file: `LISTEN_POLL_INDEX = 0`, `AUTH_PIPE_POLL_INDEX = 1`, `FIRST_CLIENT_POLL_INDEX = 2`. Thay mọi số `0`, `1`, `2` đang dùng làm chỉ số `pollFds` trong `appRun`.

- [ ] **Step 3: Tách các hàm sau, chuyển nguyên logic và comment hiện có:**
  - `static int buildPollSet(const App *app, struct pollfd pollFds[], int slotByPollIndex[])`: điền ô listen, ô pipe, rồi một ô cho mỗi slot đang mở (`POLLIN`, thêm `POLLOUT` chỉ khi `outLen > outPos`); trả số ô đã điền. Comment giải thích vì sao dựng lại mảng mỗi vòng thay vì giữ ô `fd = -1` như slide: `events` đổi theo việc còn byte chờ gửi.
  - `static int findFreeSlot(const App *app)`: trả chỉ số slot trống đầu tiên hoặc `-1`.
  - `static void openSlot(App *app, int slotIndex, int connectionSocket, const struct sockaddr_in *clientAddress)`: phần gán `active`, `generation++`, `inet_ntop`, hạn mức, `lastFrameMs`, `connInit` (lỗi thì `appCloseSlot`).
  - `static void acceptNewClients(App *app)`: vòng `accept()` tới `EAGAIN`/`EWOULDBLOCK` (lặp lại khi `EINTR`); hết slot thì `appRejectConnection`. Comment: listen socket non-blocking nên nhận hết hàng chờ trong một lượt, khác slide (một `accept` mỗi lượt).
  - `static void serveClient(App *app, int slotIndex, short revents)`: `return` ngay khi `revents == 0` hoặc slot không còn `active`; rồi POLLOUT → `connFlush`, POLLIN → `connRead(onFrame)`, POLLERR/POLLHUP/POLLNVAL → `appCloseSlot`, đúng thứ tự cũ.
  - `static void closeMarkedSlots(App *app)`: đóng slot `active && conn.closing`.
  - `static Status startServices(App *app, int heartbeatMs)`: đặt `heartbeatMs` (nếu > 0), `storeOpen` khi `app->store == NULL`, `matchesCreate`; giữ nguyên các thông báo `fprintf(stderr, ...)` hiện có; trả khác `OK` khi lỗi.

- [ ] **Step 4: Viết lại `appRun` chỉ còn khung điều khiển** (≤ 45 dòng): cấp `App` → `appInit` → `startServices` (lỗi nào cũng `appCleanup` + `free` + `return 1`) → in `PORT n` → vòng lặp theo thứ tự trong Global Constraints → `announceShutdown` → `appCleanup` → `free`. Nhánh `poll() < 0` mà không phải `EINTR` thêm `perror("poll")` trước `break`.

- [ ] **Step 5: Chạy toàn bộ test.**

Run: `make -B server && make -B test && make integration`
Expected: exit 0; số test integration bằng baseline.

- [ ] **Step 6: Commit.**

```bash
git add server/app.c
git commit -m "refactor(server): tách vòng poll thành buildPollSet, acceptNewClients, serveClient theo cấu trúc slide Lec06"
```

---

### Task 4: Bảng lệnh dùng chung `commandGroupOf` (slide Lec04: enum loại thông điệp)

**Files:**
- Modify: `shared/protocol.h`, `shared/protocol.c`
- Modify: `desktop/bridge.c:44-86` (`isWhitelistedType`)
- Test: `tests/unit/test_protocol.c`

**Interfaces:**
- Produces (trong `shared/protocol.h`):

```c
typedef enum {
    COMMAND_UNKNOWN = 0,
    COMMAND_HELLO,
    COMMAND_PING,
    COMMAND_ACCOUNT, /* REGISTER, LOGIN, RESUME, LOGOUT */
    COMMAND_ROOM,    /* ROOM_*, INVITE_*, PARTY_LEAVE */
    COMMAND_QUEUE,   /* QUEUE_JOIN, QUEUE_LEAVE */
    COMMAND_SOCIAL,  /* FRIEND_*, PROFILE_*, LEADERBOARD_GET, LOBBY_GET */
    COMMAND_MATCH    /* PLAY, DRAW, PASS, SAY_UNO, DRAFT_PICK, MATCH_LEAVE, CHAT */
} CommandGroup;

CommandGroup commandGroupOf(const char *type);
```

  `commandGroupOf` so khớp chính xác, phân biệt hoa thường; `NULL` hoặc tên không có trong bảng trả `COMMAND_UNKNOWN`. Task 5 (server) và bridge dùng hàm này.

- [ ] **Step 1: Viết test** trong `tests/unit/test_protocol.c`, gọi trong `main`:

```c
static void testCommandGroupOf(void) {
    assert(commandGroupOf("HELLO") == COMMAND_HELLO);
    assert(commandGroupOf("PING") == COMMAND_PING);
    assert(commandGroupOf("RESUME") == COMMAND_ACCOUNT);
    assert(commandGroupOf("PARTY_LEAVE") == COMMAND_ROOM);
    assert(commandGroupOf("INVITE_REPLY") == COMMAND_ROOM);
    assert(commandGroupOf("QUEUE_LEAVE") == COMMAND_QUEUE);
    assert(commandGroupOf("LOBBY_GET") == COMMAND_SOCIAL);
    assert(commandGroupOf("CHAT") == COMMAND_MATCH);
    /* TIMEOUT và UNO_PENALTY do server tự sinh, client không được gửi. */
    assert(commandGroupOf("TIMEOUT") == COMMAND_UNKNOWN);
    assert(commandGroupOf("UNO_PENALTY") == COMMAND_UNKNOWN);
    assert(commandGroupOf("play") == COMMAND_UNKNOWN);
    assert(commandGroupOf("") == COMMAND_UNKNOWN);
    assert(commandGroupOf(NULL) == COMMAND_UNKNOWN);
}
```

- [ ] **Step 2: Chạy test, xác nhận lỗi.**

Run: `make test NAME=protocol`
Expected: FAIL, lỗi biên dịch vì `commandGroupOf` và `COMMAND_HELLO` chưa được khai báo.

- [ ] **Step 3: Cài đặt `commandGroupOf` trong `shared/protocol.c`** bằng một mảng hằng `{ const char *name; CommandGroup group; }` duyệt tuần tự. Bảng có đúng 32 tên, chép từ `MATCH_COMMANDS`/`ROOM_COMMANDS`/`SOCIAL_COMMANDS` và chuỗi `strcmp` trong `onFrame` của `server/app.c`:
  - `COMMAND_HELLO`: `HELLO`; `COMMAND_PING`: `PING`
  - `COMMAND_ACCOUNT`: `REGISTER`, `LOGIN`, `RESUME`, `LOGOUT`
  - `COMMAND_ROOM`: `ROOM_CREATE`, `ROOM_JOIN`, `ROOM_LEAVE`, `ROOM_BOT`, `ROOM_KICK`, `ROOM_MODE`, `ROOM_START`, `INVITE_SEND`, `INVITE_REPLY`, `PARTY_LEAVE`
  - `COMMAND_QUEUE`: `QUEUE_JOIN`, `QUEUE_LEAVE`
  - `COMMAND_SOCIAL`: `FRIEND_LIST`, `FRIEND_REQUEST`, `FRIEND_REPLY`, `PROFILE_GET`, `PROFILE_UPDATE`, `LEADERBOARD_GET`, `LOBBY_GET`
  - `COMMAND_MATCH`: `PLAY`, `DRAW`, `PASS`, `SAY_UNO`, `DRAFT_PICK`, `MATCH_LEAVE`, `CHAT`

- [ ] **Step 4: Chạy test.**

Run: `make test NAME=protocol`
Expected: PASS.

- [ ] **Step 5: Đổi whitelist của bridge.** Thay mảng 33 phần tử trong `isWhitelistedType` (`desktop/bridge.c`) bằng: `SPIKE_DONE` → `true` (chỉ dùng cho `desktop-smoke`); `RESUME` → `false` (chỉ native giữ token); còn lại `commandGroupOf(type) != COMMAND_UNKNOWN`. Giữ kiểm tra `!type || !*type`.

- [ ] **Step 6: Chạy test bridge.**

Run: `make -B test NAME=bridge && make test NAME=net_session`
Expected: PASS, gồm `testJsResumeBlocked` và `testBridgeOpcodeWhitelist`.

- [ ] **Step 7: Commit.**

```bash
git add shared/protocol.h shared/protocol.c desktop/bridge.c tests/unit/test_protocol.c
git commit -m "refactor(net): bảng lệnh chung commandGroupOf, bridge dùng làm whitelist"
```

---

### Task 5: Tách tầng giao thức ứng dụng sang `server/dispatch.c`

**Files:**
- Create: `server/dispatch.h`, `server/dispatch.c`
- Modify: `server/app.h` (comment của `matchRecords`, `leavingUser`), `server/app.c`
- Modify: `server/lobby/social.h`, `server/lobby/social.c`
- Test: `tests/integration/test_transport.py`

**Interfaces:**
- Consumes: `commandGroupOf`, `CommandGroup` (Task 4); `appReplyOk`, `appReplyStatus`, `appPush`, `appNowMs`, `appUserLeave` (`server/app.h`); `startServices` (Task 3).
- Produces (trong `server/dispatch.h`):

```c
Status dispatchRequest(App *app, ConnId conn, const Envelope *envelope, uint64_t nowMs);
Status dispatchMatchStart(App *app, const RoomStart *roomStart, MatchId *outMatchId); /* kiểu OnMatchStart */
void dispatchMatchPush(void *context, UserId userId, const char *type, json_object *payload); /* MatchPush */
void dispatchMatchEnded(void *context, const char *roomId); /* MatchEnded */
```

  `dispatchRequest` được gọi sau khi `onFrame` (vẫn ở `app.c`) đã kiểm tra hạn mức, id tăng dần và cập nhật `lastFrameMs`. Trả `OK` để `connRead` đọc tiếp kể cả khi đã gửi `ERROR`; giá trị khác làm kết nối bị đánh dấu đóng (giống hợp đồng của `onFrame` hiện tại).
- Produces (trong `server/lobby/social.h`):

```c
enum { PRESENCE_WATCH_MAX = 1 + ROOM_MAX_SEATS + PARTY_MAX_MEMBERS + 1 };
typedef struct {
    UserId users[PRESENCE_WATCH_MAX];
    Presence before[PRESENCE_WATCH_MAX];
    size_t count;
} PresenceWatch;

void socialWatchBegin(App *app, PresenceWatch *watch, UserId actor);
void socialWatchAdd(App *app, PresenceWatch *watch, UserId user);
void socialWatchEnd(App *app, const PresenceWatch *watch);
```

  Thân là `watchBegin`/`watchAdd`/`watchEnd` hiện trong `server/app.c`, chuyển nguyên logic (kể cả việc bỏ qua `PRESENCE_IN_MATCH` trong `socialWatchEnd`). `socialWatchBegin` tự `memset` `watch`.

- [ ] **Step 1: Viết test khóa hành vi** trong `tests/integration/test_transport.py`, lớp `TestTransport`:

```python
    def test_unknown_type_keeps_connection(self):
        with ServerProcess() as server:
            with WireClient("127.0.0.1", server.port) as client:
                resp = client.request("NOT_A_COMMAND", {})
                self.assertEqual(resp["type"], "ERROR")
                self.assertEqual(resp["payload"]["code"], "BAD_REQUEST")
                self.assertEqual(client.request("PING", {})["type"], "OK")
```

- [ ] **Step 2: Chạy trên code cũ.**

Run: `make integration NAME=transport`
Expected: PASS (test khóa hành vi của nhánh `default` mà Step 4 viết lại).

- [ ] **Step 3: Chuyển `PresenceWatch` sang `social.{h,c}`** theo Interfaces. `appUserLeave` trong `app.c` dùng `socialWatchBegin`/`socialWatchEnd`, giữ điều kiện `if (app->running)`.

- [ ] **Step 4: Tạo `server/dispatch.{h,c}`** và chuyển khỏi `app.c`: `onMatchPush`, `recordInMatch`, `recordMatch`, `onMatchEnded`, `onMatchStart` (đổi tên theo Interfaces), `watchInviter`, `dispatchWatched`, phần định tuyến của `onFrame`. Xóa `MATCH_COMMANDS`, `ROOM_COMMANDS`, `SOCIAL_COMMANDS`, `inList`, `isMatchCommand`, `isRoomCommand`, `isSocialCommand`. Hàm `static` mới trong `dispatch.c`: `replyHello(App *, ConnId, int32_t requestId)` (dùng `appReplyOk`, payload `serverTimeMs` lấy từ `CLOCK_REALTIME` như cũ) và `handleMatchCommand(App *, ConnId, const Envelope *, uint64_t nowMs)` (logic nhánh lệnh trận cũ). `dispatchRequest` bắt đầu bằng `matchesTick(app->matches, nowMs)` rồi:

```c
switch (commandGroupOf(envelope->type)) {
case COMMAND_HELLO:   replyHello(app, conn, envelope->id); return OK;
case COMMAND_PING:    appReplyStatus(app, conn, envelope->id, OK); return OK; /* OK, payload {} */
case COMMAND_ACCOUNT: return accountsHandle(app, conn, envelope);
case COMMAND_ROOM:    return dispatchWatched(app, conn, envelope, true);
case COMMAND_QUEUE:   return dispatchWatched(app, conn, envelope, false);
case COMMAND_SOCIAL:  return socialHandle(app, conn, envelope);
case COMMAND_MATCH:   return handleMatchCommand(app, conn, envelope, nowMs);
case COMMAND_UNKNOWN:
default:              appReplyStatus(app, conn, envelope->id, BAD_REQUEST); return OK;
}
```

  HELLO/PING trước đây tự `connQueue` + `connFlush` và trả lỗi I/O cho `connRead`; dùng `appReplyOk`/`appReplyStatus` thì lỗi I/O được báo qua cờ `closing` và `closeMarkedSlots` đóng slot trong cùng vòng, nên kết quả trên wire không đổi. Comment đầu `dispatch.c` ghi đây là "message handler" của slide Lec04. Sau đó `git add -N server/dispatch.h server/dispatch.c`.

- [ ] **Step 5: Nối lại trong `app.c`.** `onFrame` gọi `return dispatchRequest(app, conn, envelope, nowMs);` sau phần kiểm tra id; `appInit` truyền `dispatchMatchStart` cho `roomsInit`; `startServices` truyền `dispatchMatchPush`, `dispatchMatchEnded` cho `matchesCreate`. `app.c` vẫn include `server/game/match.h` (`matchesTick`, `matchesConnected`, `matchesDestroy`).

- [ ] **Step 6: Chạy toàn bộ test.**

Run: `make -B server && make -B test && make integration`
Expected: exit 0; số test integration = baseline + 1.

- [ ] **Step 7: Kiểm tra không còn định tuyến bằng chuỗi `strcmp`.**

Run: `grep -n 'strcmp(envelope->type' server/app.c server/dispatch.c`
Expected: chỉ còn dòng `strcmp(envelope->type, "INVITE_REPLY")` trong `dispatchWatched`.

- [ ] **Step 8: Commit.**

```bash
git add server/dispatch.h server/dispatch.c server/app.h server/app.c server/lobby/social.h server/lobby/social.c tests/integration/test_transport.py
git commit -m "refactor(server): tách tầng giao thức ứng dụng sang dispatch.c, định tuyến bằng switch theo nhóm lệnh"
```

---

### Task 6: Client TCP chỉ IPv4, bỏ hàm connect blocking

**Files:**
- Modify: `desktop/tcp_client.h`, `desktop/tcp_client.c`
- Modify: `desktop/main.c` (chỉ chỗ dùng `ClientAddress`)
- Test: `tests/unit/test_net.c`

**Interfaces:**
- Consumes: `netSetNonBlocking` (Task 1).
- Produces (thay cho bản cũ trong `desktop/tcp_client.h`; xóa kiểu `ClientAddress` và hàm `clientConnect`):

```c
Status clientResolve(const char *host, uint16_t port, struct sockaddr_in *outAddress);
Status clientConnectStart(const struct sockaddr_in *serverAddress, int *outFd, bool *outInProgress);
```

  `clientResolve`: `BAD_REQUEST` khi đối số `NULL` hoặc `port == 0`; IP dạng số đọc bằng `inet_pton(AF_INET, ...)`, không chạm DNS; tên máy dùng `getaddrinfo` với `ai_family = AF_INET`, `ai_socktype = SOCK_STREAM` (blocking, chỉ gọi một lần lúc khởi động); không phân giải được → `NOT_FOUND`. Cổng lưu bằng `htons`. Các hàm còn lại (`clientConnectFinish`, `clientConnectAbort`, `clientSend`, `clientRead`, `clientFlush`, `clientSetPendingCallback`, `clientFd`, `clientClose`) giữ chữ ký.

- [ ] **Step 1: Sửa test trong `tests/unit/test_net.c`.** Xóa `testClientConnectFail` và lời gọi trong `main`. Trong `testClientConnectStartFinish` đổi `ClientAddress address;` thành `struct sockaddr_in address;`. Viết lại `testClientResolve`:

```c
static void testClientResolve(void) {
    struct sockaddr_in address;
    assert(clientResolve(NULL, 9090, &address) == BAD_REQUEST);
    assert(clientResolve("127.0.0.1", 0, &address) == BAD_REQUEST);
    assert(clientResolve("127.0.0.1", 9090, NULL) == BAD_REQUEST);

    assert(clientResolve("127.0.0.1", 9090, &address) == OK);
    assert(address.sin_family == AF_INET);
    assert(address.sin_port == htons(9090));
    assert(address.sin_addr.s_addr == htonl(INADDR_LOOPBACK));

    /* Tên máy đi qua getaddrinfo, chỉ lấy IPv4. */
    assert(clientResolve("localhost", 9090, &address) == OK);
    assert(address.sin_family == AF_INET);

    /* Server chỉ nghe IPv4 nên client không nhận IPv6. */
    assert(clientResolve("::1", 9090, &address) == NOT_FOUND);
    assert(clientResolve("this.host.does.not.exist.invalid.local", 9090, &address) == NOT_FOUND);
}
```

- [ ] **Step 2: Chạy test, xác nhận lỗi biên dịch.**

Run: `make test NAME=net`
Expected: FAIL, kiểu đối số `struct sockaddr_in *` không khớp `ClientAddress *`.

- [ ] **Step 3: Viết lại `desktop/tcp_client.{h,c}`** theo Interfaces: `socket(AF_INET, SOCK_STREAM, 0)`; `netSetNonBlocking` thay cho `fcntl` tự viết; xóa `CONNECT_TIMEOUT_MS`, `lookupFirstAddress`, `#include <poll.h>`, `#include <fcntl.h>`. Comment `clientConnectStart`/`clientConnectFinish` giải thích bằng tiếng Việt: `connect` non-blocking trả `EINPROGRESS`, socket "ghi được" khi bắt tay xong (slide Lec06), kết quả thật nằm trong `getsockopt(SO_ERROR)`. Toàn bộ Doxygen trong `tcp_client.h` viết tiếng Việt.

- [ ] **Step 4: Cập nhật `desktop/main.c`:** `static ClientAddress gAddress;` → `static struct sockaddr_in gServerAddress;` và hai chỗ dùng.

- [ ] **Step 5: Chạy test và build desktop.**

Run: `make -B test NAME=net && make -B desktop && make desktop-smoke`
Expected: `net: OK`, build và `desktop-smoke: OK`.

- [ ] **Step 6: Commit.**

```bash
git add desktop/tcp_client.h desktop/tcp_client.c desktop/main.c tests/unit/test_net.c
git commit -m "refactor(desktop): client TCP chỉ IPv4 theo sockaddr_in/inet_pton, bỏ connect blocking không dùng"
```

---

### Task 7: `desktop/main.c` dễ đọc

**Files:**
- Modify: `desktop/main.c`

**Interfaces:**
- Consumes: `clientResolve`, `clientConnectStart` (Task 6).
- Produces: không có API mới (file chỉ có `main`).

- [ ] **Step 1: Gom 4 biến của lần connect đang chờ** (`gConnectFd`, `gConnectChannel`, `gConnectWatchId`, `gConnectTimeoutId`) thành:

```c
/* Lần connect non-blocking đang chờ kết quả; fd = -1 khi không có. */
typedef struct {
    int fd;
    GIOChannel *channel;
    guint watchId;
    guint timeoutId;
} ConnectAttempt;
static ConnectAttempt gAttempt = {-1, NULL, NO_SOURCE, NO_SOURCE};
```

  Sửa mọi chỗ dùng. `detachConnectAttempt` đặt lại `gAttempt` về giá trị khởi tạo.

- [ ] **Step 2: Đổi tên `static` còn snake_case:** `on_decide_policy` → `onDecidePolicy`, `on_load_changed` → `onLoadChanged`, `on_window_destroy` → `onWindowDestroy`; biến cục bộ `web_view`, `user_data`, `nav_decision`, `view_widget` → `webView`, `userData`, `navigationDecision`, `viewWidget`. Hằng `"uno://app/"` và số `10` trong `onDecidePolicy` → `static const char APP_URI_PREFIX[] = "uno://app/";` với độ dài `sizeof APP_URI_PREFIX - 1`.

- [ ] **Step 3: Viết lại mọi comment sang tiếng Việt** và thêm một comment tiêu đề trước mỗi nhóm hàm hiện có (không di chuyển hàm): socket đã kết nối (`updateSocketWatch` … `onSocketIo`), connect non-blocking + timeout (`attachClient` … `onReconnectTimer`), heartbeat (`onHeartbeat`), WebView/GTK, tắt chương trình. Không đổi chuỗi log `desktop: ...`.

- [ ] **Step 4: Kiểm tra.**

Run: `make -B desktop && make desktop-smoke && grep -n 'gConnect\|on_decide_policy' desktop/main.c`
Expected: build OK, `desktop-smoke: OK`, `grep` không in gì.

- [ ] **Step 5: Commit.**

```bash
git add desktop/main.c
git commit -m "refactor(desktop): gom trạng thái connect thành ConnectAttempt, đổi tên và chú thích tiếng Việt"
```

---

### Task 8: Chú thích tiếng Việt cho `bridge` và `net_session`

**Files:**
- Modify: `desktop/bridge.h`, `desktop/bridge.c`, `desktop/net_session.h`, `desktop/net_session.c`

**Interfaces:** không đổi chữ ký nào. Chỉ comment và tên biến cục bộ một chữ cái (nếu có).

- [ ] **Step 1: Viết lại comment sang tiếng Việt** theo quy ước: Doxygen cho mọi hàm trong header (ai sở hữu JSON/chuỗi trả về, khi nào trả `DISCONNECTED`, token không bao giờ sang JS), comment trong thân nói *vì sao*. Giữ nguyên chuỗi `code`/`message` gửi sang JS.

- [ ] **Step 2: Kiểm tra không còn comment tiếng Anh trong `desktop/`.**

Run: `grep -nE '^\s*(/\*|\*|//).*\b(the|and|when|which|is)\b' desktop/*.c desktop/*.h`
Expected: không in dòng nào.

- [ ] **Step 3: Chạy test.**

Run: `make -B test NAME=bridge && make test NAME=net_session && make -B desktop`
Expected: PASS và build OK.

- [ ] **Step 4: Commit.**

```bash
git add desktop/bridge.h desktop/bridge.c desktop/net_session.h desktop/net_session.c
git commit -m "docs(desktop): chú thích tiếng Việt cho bridge và net_session"
```

---

### Task 9: Kiểm chứng toàn bộ và bàn giao

**Files:**
- Create: `docs/superpowers/handoff-son-slide-cleanup-2026-12-08.md`

- [ ] **Step 1: Chạy toàn bộ bộ kiểm chứng.**

Run lần lượt: `make -B server desktop`, `make -B test`, `make integration 2>&1 | tail -3`, `make BUILD=build/headless HAVE_GTK= server test`, `make sanitize`, `make desktop-smoke`
Expected: mọi lệnh exit 0; integration `Ran N+1 tests` (N là baseline Task 0), `OK`.

- [ ] **Step 2: Kiểm tra không còn FIXME và bản chép `fcntl`.**

Run: `grep -rn 'FIXME' server/app.c desktop/; grep -rn 'O_NONBLOCK' server desktop shared`
Expected: lệnh đầu không in gì; lệnh sau chỉ in dòng trong `shared/net.c`.

- [ ] **Step 3: Viết file bàn giao** gồm: bảng đối chiếu slide ↔ code (rút gọn từ đầu plan, ghi task và commit tương ứng), kết quả đo json-c 0.15 (lý do giữ `json_check.c`), danh sách hàm/file mới (`netSetNonBlocking`, `utf8CharLength`, `jsonBodyIsStrict`, `commandGroupOf`, `server/dispatch.c`, `socialWatch*`), thay đổi hành vi nhỏ (client từ chối IPv6; `appInit` lỗi giờ được dọn; `perror("poll")`; hết bộ nhớ khi dựng envelope trả `BAD_REQUEST` thay vì `BUSY`), bảng kết quả Step 1 so với baseline, và ghi chú chưa chạy trên Ubuntu 24.04 (json-c 0.17).

- [ ] **Step 4: Commit.**

```bash
git add docs/superpowers/handoff-son-slide-cleanup-2026-12-08.md
git commit -m "docs: bàn giao refactor phần mạng theo slide"
```
