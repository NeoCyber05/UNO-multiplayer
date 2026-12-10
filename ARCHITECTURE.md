# UNO Multiplayer — Kiến trúc hệ thống

Tài liệu này mô tả đúng mã nguồn hiện có trong `server/`, `shared/`, `desktop/` và `client/`.
Chi tiết từng bản tin nằm ở [docs/protocol.md](docs/protocol.md); cách chạy demo trên Ubuntu nằm ở
[docs/ubuntu-demo.md](docs/ubuntu-demo.md).

## 1. Tóm tắt

| Vấn đề | Lựa chọn trong mã |
|---|---|
| Ngôn ngữ, nền tảng | C11 trên Linux (Ubuntu 22.04/24.04), IPv4, `gcc -std=c11 -Wall -Wextra -Wpedantic -Werror` |
| Mô hình đồng thời | Một luồng, vòng lặp `poll()` trên socket non-blocking (`server/core/app_loop.c`). Mọi trạng thái game chỉ do luồng này sửa nên không cần mutex |
| Giao thức | `UNOP/1`: 4 byte độ dài big-endian + một object JSON UTF-8 (`shared/protocol.c`) |
| Server | Authoritative: client chỉ gửi ý định (PLAY, DRAW, …), server kiểm luật, tính kết quả rồi đẩy snapshot |
| Lưu trữ | SQLite (`uno.db`): tài khoản, bạn bè, hồ sơ, thành tích, trận và nhật ký `match_events` |
| Mật khẩu | `crypt()` SHA-512 (`$6$`) với salt ngẫu nhiên riêng cho từng tài khoản |
| Client | App desktop GTK+3 + WebKit2GTK 4.1 (`desktop/`) chạy giao diện React (`client/`) qua scheme `uno://app/`. Chỉ mã C mở socket TCP tới server |

## 2. Sơ đồ khối

```
 ┌──────────────── uno-desktop (một tiến trình) ────────────────┐
 │  WebKitWebView ── React (client/dist) nạp qua uno://app/     │
 │        │  window.webkit.messageHandlers.uno.postMessage(json)│
 │        ▼                     ▲ CustomEvent('uno:message')    │
 │  bridge.c ── net_session.c (đổi id JS <-> id TCP, giữ token) │
 │        │                                                     │
 │  connection.c (GLib main loop, PING 5 s, kết nối lại, RESUME)│
 │  tcp_client.c + shared/net.c (Conn, buffer vào/ra)           │
 └────────┬─────────────────────────────────────────────────────┘
          │ TCP, frame = [độ dài 4 byte][JSON]
          ▼
 ┌──────────────── uno-server (một luồng) ──────────────────────┐
 │  app_loop.c: poll(listenFd + tối đa 64 client, 50 ms)       │
 │     accept → Conn non-blocking → frameFeed → dispatch.c       │
 │     mỗi vòng: matchesTick, queueTick, kiểm heartbeat 15 s     │
 │  dispatch.c ─┬─ auth/   REGISTER, LOGIN, RESUME, LOGOUT       │
 │              ├─ lobby/  phòng, party, mời, hàng chờ, bạn bè   │
 │              └─ game/   trận, luật, bot, ELO, hồ sơ           │
 │  storage/store*.c ── SQLite uno.db                           │
 └──────────────────────────────────────────────────────────────┘
```

## 3. Server

### 3.1 Vòng lặp sự kiện (`server/core/app_loop.c`)

1. `appRun` mở socket lắng nghe (`SO_REUSEADDR`, `O_NONBLOCK`, `listen`), mở SQLite và bỏ qua
   `SIGPIPE`; `SIGINT`/`SIGTERM` chỉ đặt cờ dừng.
2. Mỗi vòng dựng mảng `pollfd`: `listenFd` với `POLLIN`, mỗi client với `POLLIN`, thêm `POLLOUT`
   chỉ khi buffer gửi còn dữ liệu. Timeout 50 ms để các bộ đếm giờ vẫn chạy khi mạng im lặng.
3. `POLLIN` trên `listenFd`: `accept` hết kết nối đang chờ. Hết 64 slot thì gửi một frame
   `SERVER_FULL` rồi đóng.
4. `POLLIN` trên client: `connRead` đọc vào buffer, `frameFeed` tách frame và gọi `appOnFrame`.
   `POLLOUT`: `connFlush` gửi tiếp phần còn lại. Lỗi hoặc EOF thì `appCloseSlot`.
5. Sau I/O: `matchesTick` (hết giờ lượt, bot đi), `queueTick` (ghép trận) và đóng kết nối im lặng
   quá 15 giây.

Mỗi slot có `generation`; `ConnId = {slot, generation}` nên một phiên cũ không thể gửi nhầm vào
socket mới dùng lại cùng slot.

### 3.2 Đóng khung bản tin (`shared/protocol.c`, `shared/net.c`)

- Frame: 4 byte độ dài (`htonl`/`ntohl`) rồi đúng số byte JSON đó, từ 1 đến 65 536.
- `FrameReader` giữ phần đã nhận nên xử lý được cả TCP cắt nhỏ (header bị chia đôi) lẫn nhiều frame
  dính trong một lần `read`.
- JSON được đọc ở chế độ chặt: phải là UTF-8 hợp lệ, sâu tối đa 16 tầng, không có byte thừa.
  Envelope bắt buộc `{v:1, id, type, payload}`; frame sai trả `BAD_REQUEST`.
- `Conn` có buffer gửi 256 KiB. Mọi phản hồi và push đi qua `connQueue` (chép frame vào buffer)
  rồi `connFlush` gửi thử ngay; phần socket chưa nhận hết được gửi tiếp khi `poll` báo `POLLOUT`.

### 3.3 Định tuyến và module

| Thư mục | Vai trò |
|---|---|
| `server/core/` | Vòng lặp `poll`, quản lý slot, `dispatch.c` (bảng lệnh → nhóm xử lý, chặn lệnh khi chưa đăng nhập), gửi OK/ERROR/push, theo dõi presence trước/sau mỗi lệnh |
| `server/auth/` | `accounts.c` (REGISTER/LOGIN/RESUME/LOGOUT, băm `crypt()`), `validate.c` (email, mật khẩu, tên, avatar), `sessions.c` (token 64 hex, giữ phiên khi rớt mạng để RESUME) |
| `server/lobby/` | Phòng 4 ghế có mã 6 ký tự (`rooms*.c`, `room_*.c`), party 2 người (`party.c`), lời mời (`invites.c`), hàng chờ ghép trận (`queue*.c`), bạn bè, hồ sơ, bảng xếp hạng (`social*.c`) |
| `server/game/` | Luật UNO thuần (`game.c`), 4 chế độ Classic / 2v2 / Side / Draft, bot 3 mức (`bot.c`), snapshot che bài theo ghế (`view.c`), điều phối trận và đồng hồ 20 s (`match.c`), ELO (`rating.c`), thống kê và huy hiệu (`profile.c`) |
| `server/storage/` | `store.c` (mở DB, tạo bảng), `store_match.c` (trận, `match_events`, chốt kết quả trong một transaction), `store_social.c` (bạn bè, hồ sơ, bảng xếp hạng) |

### 3.4 Một nước đi đi qua server

```
PLAY từ client → frameFeed → dispatch (đã đăng nhập?) → matchesHandle
  → matchReadIntent (đọc payload) → gameApply trên bản sao Game
  → storeEvents ghi match_events → thay Game thật bằng bản sao
  → GAME_STATE riêng cho từng ghế (viewBuild che bài người khác)
  → nếu ván kết thúc: profileCompute + storeFinalize → MATCH_RESULT
```

Nước đi chỉ được công bố sau khi ghi `match_events` thành công, nên bộ nhớ và nhật ký luôn khớp.
Nếu ghi lỗi, client nhận `STORAGE_ERROR` và ván giữ nguyên.

### 3.5 Đồng hồ, bot và mất kết nối

- Mỗi lượt có `deadline = now + 20 s`; hết giờ thì `gameTimeout` rút một lá (nếu chưa rút) rồi
  chuyển lượt. Quên hô UNO bị phạt rút 2 lá.
- Ghế bot đi sau 700 ms. Người chơi rời trận (`MATCH_LEAVE`) được bot mức NORMAL thay.
- Rớt mạng: ghế chuyển `connected:false` nhưng vẫn giữ; RESUME hoặc LOGIN lại nhận lại GAME_STATE.
  Trận bị hủy (`MATCH_ABORTED`) khi không còn người thật nào kết nối.

### 3.6 Cơ sở dữ liệu

Bảng: `accounts`, `friends`, `profile_stats`, `achievements`, `matches`, `match_players`,
`match_events`. `PRAGMA foreign_keys = ON`. Kết thúc trận ghi kết quả, ELO, thống kê và huy hiệu
trong một transaction.

## 4. Desktop client

| File | Vai trò |
|---|---|
| `desktop/main.c` | Đọc `--host --port --assets --timeout`, tạo cửa sổ GTK và WebView, chỉ cho điều hướng trong `uno://app/` |
| `desktop/assets.c` | Đăng ký scheme `uno`, phục vụ file trong `client/dist` (mặc định `index.html`) |
| `desktop/connection.c` | Phân giải địa chỉ trước khi chạy GTK, `connect()` không chặn có timeout 3 s, theo dõi socket bằng `g_io_add_watch`, PING mỗi 5 s, ngắt nếu im lặng 15 s, kết nối lại sau 2 s rồi gửi RESUME bằng token đã giữ. Báo JS bằng event cục bộ `CONNECTION_STATE` |
| `desktop/tcp_client.c` | Bọc `Conn` của `shared/net.c` cho phía client: đọc, ghép frame, gửi |
| `desktop/net_session.c` | Đổi id của JS sang id tăng dần trên TCP và ngược lại; lưu token từ phản hồi LOGIN; không cho JS tự gửi RESUME |
| `desktop/bridge.c` | Nhận JSON từ JS, kiểm envelope và danh sách lệnh JS được gửi, chuyển xuống TCP; đẩy phản hồi lên JS bằng `CustomEvent('uno:message')` sau khi xóa trường `token` |

Token chỉ nằm trong bộ nhớ của mã C; JavaScript không bao giờ thấy nó.

## 5. Client React (`client/`)

- Vite + React 18, build ra `client/dist` để app desktop nạp.
- `src/net/`: `bridge.js` (gửi/nhận qua WebKit message handler), `session.jsx` (trạng thái đăng nhập,
  kết nối lại), `view.js` (chuyển `GAME_STATE` thành dữ liệu hiển thị), `useRemoteGame.js`.
- `src/pages/`: Login, Lobby, CustomRoom, TeamRoom, Matchmaking, GameTable, MatchResult.
- `src/components/`: bàn chơi (`game/`), sảnh, bạn bè, bảng xếp hạng, hồ sơ (`lobby/`).
- Client chỉ hiển thị; mọi luật và kết quả do server quyết định.

## 6. Build và kiểm thử

```
make server            # build/uno-server  (--bind --port --db --heartbeat-ms)
make desktop           # build/uno-desktop (cần gtk+-3.0 và webkit2gtk-4.1)
make test              # test C trong tests/unit (NAME=match để chạy một file)
make integration       # test Python khởi chạy server thật, trong tests/integration
make desktop-smoke     # chạy server + desktop với asset giả
cd client && npm test  # Vitest cho React
```

## 7. Tính năng và phân công

Phân công theo thư mục, dựa trên lịch sử commit và review ngày 15/11.

| # | Tính năng | Mã chính | Phụ trách |
|---|---|---|---|
| 1 | Luật UNO | `server/game/game.c` | Bách |
| 2 | 4 chế độ (Classic, 2v2, Side, Draft) | `game.c`, `room_*.c` | Bách |
| 3 | Bot 3 mức | `server/game/bot.c` | Bách |
| 4 | Đồng hồ lượt 20 s, phạt quên hô UNO | `match.c`, `game.c` | Bách |
| 5 | Đồng bộ authoritative, che bài theo ghế | `match.c`, `view.c` | Bách |
| 6 | Phiên trận và kết nối lại | `sessions.c`, `match.c`, `desktop/connection.c` | Sơn, Bách |
| 7 | Nhật ký trận `match_events` | `store_match.c` | Sơn |
| 8 | Hồ sơ và huy hiệu | `profile.c`, `social_state.c` | Bách, Sơn |
| 9 | I/O socket bằng `poll()` | `app_loop.c`, `shared/net.c` | Sơn |
| 10 | Ghép trận | `server/lobby/queue*.c` | Sơn |
| 11 | ELO và bảng xếp hạng | `rating.c`, `store_social.c` | Bách, Sơn |
| 12 | Bạn bè | `social*.c`, `store_social.c` | Sơn |
| 13 | Đăng ký/đăng nhập, mật khẩu băm | `server/auth/` | Sơn |
| 14 | Danh sách online (presence) | `dispatch.c`, `social_state.c` | Sơn |
| 15 | Phòng, mã PIN, lời mời, party | `rooms*.c`, `invites.c`, `party.c` | Sơn |
| 16 | Giao diện bàn chơi | `client/src/pages/GameTable.jsx`, `components/game/` | Bách |
| 17 | Giao diện sảnh, phòng, hồ sơ | `client/src/pages/`, `components/lobby/` | Bách |
