# Bàn giao: refactor phần mạng của Sơn theo kiến thức slide (08/12/2026)

- **Branch:** `refactor/son-slide-cleanup`, tạo từ `main` @ `65300b4`.
- **Plan:** [docs/superpowers/plans/2026-12-08-son-slide-refactor.md](plans/2026-12-08-son-slide-refactor.md)
- **Mục tiêu:** code của Sơn (`shared/`, vòng `poll()` của server, tầng điều phối lệnh, client TCP, host desktop) đọc giống slide Lec03–Lec07 và code mẫu `poll_server.c` của thầy, phù hợp trình độ sinh viên. **Không đổi giao thức trên wire**: frame, tên lệnh, JSON key, mã lỗi, SQL, cờ CLI, dòng `PORT n`, chuỗi log `desktop: ...` đều giữ nguyên.

## Đối chiếu slide ↔ code

| Slide | Kỹ thuật trong slide | Bây giờ nằm ở đâu | Task / commit |
|---|---|---|---|
| Lec07 | `fcntl(F_GETFL)` rồi `F_SETFL \| O_NONBLOCK`, kiểm tra lỗi | Một hàm `netSetNonBlocking` (`shared/net.c`); server, pipe xác thực và client đều gọi nó. Hết 3 FIXME bỏ qua lỗi | 1 · `e7ccf73` |
| Lec04 | Server TCP: `socket → bind → listen` từng bước | `openListenSocket` trong `server/app.c`, comment `// Bước 1..6` | 1 · `e7ccf73` |
| Lec05 | `sigaction`, bỏ qua `SIGPIPE`, xử lý `EINTR` | `installSignalHandlers`; `EINTR` ở `poll()` và `accept()` | 1, 3 |
| Lec03 | `htonl` / `ntohl` | `readLengthPrefix` / `writeLengthPrefix` dùng `memcpy` + `ntohl`/`htonl` | 2 · `86c9501` |
| Lec04 | Length prefixing: nhận đủ 4 byte độ dài rồi nhận đủ thân | `frameFeed` ba bước với một biến `consumed` (`shared/protocol.c`); sơ đồ frame ở đầu `protocol.h` | 2 · `86c9501` |
| Lec06 | Mảng `pollfd`, ô 0 là listen socket, `POLLIN` → `accept`, rồi duyệt client | `buildPollSet`, `acceptNewClients`, `serveClient`, `closeMarkedSlots`; `appRun` chỉ còn khung vòng lặp với `// Bước 1..6` | 3 · `91aeb41` |
| Lec04 | Giao thức ứng dụng: `enum` loại thông điệp + `switch` | `CommandGroup` + `commandGroupOf` (`shared/protocol.c`); `dispatchRequest` là một `switch` (`server/dispatch.c`); `statusCode` là `switch` | 2, 4, 5 · `9472b99`, `25be8c4` |
| Lec03 | `sockaddr_in`, `htons`, `inet_pton`, `getaddrinfo` | `clientResolve` chỉ IPv4 (`desktop/tcp_client.c`) | 6 · `06973cf` |
| Lec06/07 | `connect` non-blocking: xong khi socket "ghi được", đọc `SO_ERROR`; connect có timeout | `clientConnectStart`/`clientConnectFinish`; desktop gom trạng thái vào `ConnectAttempt` với timeout 3 s | 6, 7 · `06973cf`, `b875e13` |

Giữ nguyên, không đổi theo slide (đã cân nhắc trong plan): `poll()` không đổi sang `select()`; không dùng một process/thread mỗi client; `auth_worker` vẫn là một pthread + pipe; không dùng signal-driven I/O.

## Vì sao vẫn giữ bộ kiểm tra JSON riêng (`shared/json_check.c`)

Đã đo trên json-c 0.15 (Ubuntu 22.04) với `JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8`: json-c vẫn **nhận** `"\u0000"` trong chuỗi, ký tự xuống dòng thô trong chuỗi, `NaN`, `Infinity`, `1.`, `-01`, UTF-8 overlong (`E0 80 80`), surrogate (`ED A0 80`) và mã vượt U+10FFFF (`F4 90 80 80`). Giao thức phải từ chối các mẫu này, nên phần quét byte được giữ nhưng tách khỏi `protocol.c` để người đọc phần mạng bỏ qua được. Riêng phần kiểm tra UTF-8 không tự viết nữa mà dùng `iconv` của thư viện C (POSIX): đổi được trọn sang UTF-32 thì hợp lệ, số ký tự bằng số byte ra chia 4. Đã đo `iconv` của glibc từ chối đủ các ca json-c để lọt (overlong, surrogate, vượt U+10FFFF, byte dẫn `F5`). Bản kiểm tra chép riêng trong `server/auth/accounts.c` cũng dùng chung hàm này.

## Hàm và file mới

| Tên | Ở đâu | Dùng làm gì |
|---|---|---|
| `bool netSetNonBlocking(int fd)` | `shared/net.{h,c}` | Bật `O_NONBLOCK` theo cách của slide Lec07 |
| `bool utf8Validate(const uint8_t *, size_t, size_t *)` | `shared/json_check.{h,c}` (mới) | Kiểm tra UTF-8 bằng `iconv`, kèm số ký tự |
| `bool jsonBodyIsStrict(const uint8_t *, size_t)` | `shared/json_check.{h,c}` | Chặn các mẫu json-c bỏ sót (trước là `validBodyBytes`) |
| `CommandGroup commandGroupOf(const char *)` | `shared/protocol.{h,c}` | Bảng 32 lệnh client dùng chung cho server và bridge desktop |
| `dispatchRequest`, `dispatchMatchStart`, `dispatchMatchPush`, `dispatchMatchEnded` | `server/dispatch.{h,c}` (mới) | Tầng giao thức ứng dụng; `app.c` chỉ còn socket và vòng poll |
| `AppConnSlot *appLiveSlot(App *, ConnId)` | `server/app.{h,c}` | Tra slot còn đúng socket (cùng generation); trước có 3 bản chép ở `app.c`, `accounts.c`, `rooms.c` |
| `void appReplyError(App *, ConnId, int32_t, Status, const char *)` | `server/app.{h,c}` | Trả ERROR {code, message}; `accounts.c` và `rooms.c` dùng chung thay cho helper riêng |
| `PresenceWatch`, `socialWatchBegin/Add/End` | `server/lobby/social.{h,c}` | Chuyển từ `app.c`, logic giữ nguyên |
| `openAuthPipe`, `installSignalHandlers`, `openListenSocket`, `startServices`, `buildPollSet`, `findFreeSlot`, `openSlot`, `acceptNewClients`, `serveClient`, `closeMarkedSlots` | `server/app.c` (`static`) | Các bước của `appInit`/`appRun` |

Đã xóa: kiểu `ClientAddress`, hàm `clientConnect` (connect blocking, ngoài test không ai gọi), các mảng `MATCH_COMMANDS`/`ROOM_COMMANDS`/`SOCIAL_COMMANDS`, `STATUS_NAMES` + `_Static_assert`, các hằng `UTF8_*` (cả ở `accounts.c` lẫn bảng byte dẫn tự viết, thay bằng `iconv`).

## Thay đổi hành vi nhỏ (cố ý)

- Client desktop từ chối địa chỉ IPv6 (`--host ::1` → `desktop: cannot resolve`), vì server chỉ nghe `AF_INET`.
- `appInit` lỗi giữa chừng giờ được dọn: `appRun` gọi `appCleanup` (trước chỉ `free`, rò rooms/queue/sessions, pipe và luồng xác thực).
- `setsockopt`, `fcntl`, `pipe`, `authWorkerInit`, `getsockname` lỗi giờ làm server từ chối khởi động (`BUSY`) thay vì chạy tiếp với socket blocking.
- `poll()` lỗi (không phải `EINTR`) in `perror("poll")` trước khi thoát vòng lặp.
- Hết bộ nhớ khi dựng envelope: trường thiếu thành `null` và bước giải mã lại trong `frameEncode` trả `BAD_REQUEST` thay vì `BUSY`.
- `utf8Validate` (iconv) chặt hơn bản cũ của `accounts.c`: byte dẫn `F5..F7` và byte nối đứng lẻ bị từ chối ngay (trước để json-c bắt hoặc lọt qua kiểm tra tên).
- Thêm test integration `test_unknown_type_keeps_connection`: lệnh lạ nhận `ERROR BAD_REQUEST` và kết nối vẫn dùng được.

## Sửa theo nhận xét convention của giảng viên (09/12/2026)

Nhận xét: hàm quá dài, lặp code, đặt tên trộn kiểu, số ma thuật, không kiểm tra giá trị trả về. Đã sửa phần thuộc nhánh này:

- **Lặp code:** bỏ `liveSlot` chép ở `accounts.c`/`rooms.c`, `replyToSlot`, `sendAccountError`, `sendToConn`; mọi phản hồi đi qua `appReplyOk`/`appReplyStatus`/`appReplyError` của `app.c`. Mã lỗi truyền bằng enum `Status` thay cho chuỗi (`BUSY` thay vì `"BUSY"`), gõ sai là lỗi biên dịch.
- **Hàm dài:** `bridgeDispatch` (101 dòng) tách thành `parseJsonObject`, `readJsRequest`, `finishSpike`, `forwardToServer`; `main` của desktop (80 dòng) tách `parseCommandLine`, `createMainWindow`.
- **Số ma thuật:** `PROTOCOL_VERSION` thay cho số `1` viết cứng; `BRIDGE_PATH_SIZE`, `PERCENT_HEX_DIGITS`, `HEX_BASE`, `APP_URI_BASE`/`APP_URI_SCHEME`/`APP_URI_ROOT`/`APP_START_URI`, `ICONV_CHUNK_SIZE`. `strncmp(cursor, "uno://app/", 10)` đổi thành `skipPrefix(&cursor, APP_URI_BASE)`; giải mã `%XX` dùng `isxdigit` + `strtol` thay cho bảng hex tự viết.
- **Giá trị trả về:** `sigaction` (cả SIGPIPE, trước dùng `signal`) lỗi thì server từ chối khởi động; `clock_gettime` lỗi trong HELLO trả `BUSY`; `fflush(stdout)` sau dòng `PORT` được kiểm tra.
- **Test mới:** `testAppReplyError` (`tests/unit/test_net.c`): ERROR tới đúng socket, socket cũ (khác generation) không nhận gì, `appReplyStatus` dùng thông báo mặc định.

Còn lại, không thuộc nhánh (báo nhóm): hàm dài trong `server/game/` (`gameApply`, `viewJson`, `botChoose`, `profileCompute`...), số ma thuật trong `bot.c`/`game.c`/`match.c`/`rating.c`/`view.c`/`rooms.c` (`bytes[0..15]`), khoảng 50 chỗ `json_object_new_object()` không kiểm tra NULL, hàm test `conn_state_status` (snake_case). Trong nhánh còn `openListenSocket` (61 dòng, giữ đúng trình tự socket→bind→listen của slide) và `appRun` (53 dòng, xem ruling Task 3); `statusMessage` (`app.c`) và `statusCode` (`protocol.c`) vẫn là hai `switch` song song.

## Kết quả kiểm chứng (WSL Ubuntu 22.04, json-c 0.15)

| Lệnh | Baseline (`65300b4`) | Sau refactor (`da74173`) |
|---|---|---|
| `make -B server desktop` | OK | OK |
| `make -B test` | OK | OK |
| `make integration` | `Ran 56 tests` OK | `Ran 57 tests` OK (+1 `test_unknown_type_keeps_connection`) |
| `make BUILD=build/headless HAVE_GTK= server test` | không chạy | OK |
| `make sanitize` (ASan + UBSan) | OK | OK |
| `make desktop-smoke` | `desktop-smoke: OK` | `desktop-smoke: OK` |

Kiểm tra thêm: `grep -rn FIXME server/app.c desktop/` không in gì; `O_NONBLOCK` chỉ còn trong `shared/net.c` (code) và comment của `shared/net.h`; không còn comment tiếng Anh trong `desktop/`.

Chưa chạy trên Ubuntu 24.04 (json-c 0.17). Các ca từ chối trong `test_protocol.c` nên được chạy lại ở đó trước khi demo.
