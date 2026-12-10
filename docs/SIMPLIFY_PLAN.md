# Kế hoạch rút gọn code C về đúng tầm môn IT4062

Đối chiếu: `docs/COURSE_KNOWLEDGE.md`. Số dòng đếm bằng `wc -l` tại commit `fcd38fb`.

## 0. Hiện trạng

| Phần | Dòng C (.c + .h) |
|---|---|
| server/ | 8 378 |
| shared/ | 633 |
| desktop/ | 1 912 |
| **Code chạy (tổng)** | **≈ 10 900** |
| tests/unit/*.c | 4 928 |

**Phần mạng thì ổn, không cần đổi**: `poll()` + socket non-blocking + `accept` loop + frame có length-prefix 4 byte
(`server/app.c` `appRun`, `shared/net.c`) đều nằm trong Lec04, Lec06 và Lec07. Phần "đi quá" là **hạ tầng kiểu production** xây
xung quanh: luồng băm mật khẩu riêng, rate limit, idempotency, migration DB, cache statement, và tự viết lại những thứ
thư viện đã có.

---

## 1. Mức 1: giữ nguyên tính năng, chỉ bỏ phần thừa (đề xuất làm luôn)

### 1.1 `server/storage/store.c`: 1 497 → khoảng 800 dòng (giảm khoảng 700)

Lý do file trông "dị": **30 câu SQL được prepare sẵn lúc mở DB rồi cất trong struct**, nên hàm nào cũng phải
`sqlite3_reset` + `sqlite3_clear_bindings` + `bind` + `step` + `reset` lại. Cộng thêm idempotency và migration.

| Sửa gì | Vị trí | Giảm |
|---|---|---|
| Bỏ 30 con trỏ `sqlite3_stmt*` trong `struct Store`, bỏ `prepareStatements()` và `finalizeStatements()`. Mỗi hàm tự `prepare → bind → step → finalize` tại chỗ. | L10-42, L139-351 | ~240 |
| Bỏ migration `PRAGMA user_version`, `addMatchEndTime`, xoá bảng legacy, `queryInt`. Chỉ giữ `CREATE TABLE IF NOT EXISTS`. Khi đổi schema thì xoá `uno.db` đi tạo lại. | L353-434 | ~95 |
| Bỏ PRAGMA WAL, `busy_timeout`, `SQLITE_OPEN_FULLMUTEX` (chỉ có 1 luồng chạm DB). Đổi sang `sqlite3_open(path, &db)`. | L443-466 | ~25 |
| Bỏ kiểm tra idempotency (gọi lại với cùng dữ liệu thì trả OK) trong `storeMatchStart`, `storeFinalize`, `storeAbort`. Server chỉ gọi mỗi hàm một lần cho một trận. | L519-556, L784-823, L966-968 | ~150 |
| Bỏ `storeExportMatch` (xuất trận ra JSON để debug, không có ai gọi) | L1220-1347 | ~130 |
| Gộp `storeAccountGet` và `storeAccountGetById` (trùng 100%) thành một helper `readAccount(stmt, out)` | L1400-1469 | ~35 |
| Bỏ bản sao schema: `server/storage/schema.sql` (84 dòng) trùng `EMBEDDED_SCHEMA_SQL` mà không ai đọc. Giữ một bản. | schema.sql | (84 dòng SQL) |

Ví dụ trước và sau (`storeAccountGetById`):

```c
/* TRƯỚC: statement cache trong struct, reset hai lần, strncpy từng cột */
sqlite3_reset(store->accountSelectByIdStmt);
sqlite3_clear_bindings(store->accountSelectByIdStmt);
sqlite3_bind_int64(store->accountSelectByIdStmt, 1, (sqlite3_int64)id);
int resultCode = sqlite3_step(store->accountSelectByIdStmt);
...  /* 30 dòng */

/* SAU: tuyến tính, đọc là hiểu */
sqlite3_stmt *stmt;
if (sqlite3_prepare_v2(store->db, "SELECT id,email,password_hash,name,avatar,elo "
                       "FROM accounts WHERE id = ?;", -1, &stmt, NULL) != SQLITE_OK)
    return STORAGE_ERROR;
sqlite3_bind_int64(stmt, 1, id);
Status status = readAccount(stmt, out);   /* step + copy cột + NOT_FOUND */
sqlite3_finalize(stmt);
return status;
```

`store.h`: 218 → khoảng 120 (bỏ doc của hàm đã xoá và các ghi chú về idempotency).

> Vẫn giữ SQLite: đây là thư viện có sẵn, đúng tinh thần "không tự dựng lại". Chỉ bỏ cách dùng kiểu production.

### 1.2 Auth: bỏ luồng băm mật khẩu, bỏ libsodium (giảm khoảng 650)

| Sửa gì | File | Giảm |
|---|---|---|
| **Xoá cả `auth_worker.c/.h`**: luồng pthread, ring buffer, `pthread_cond`, gửi kết quả qua `pipe` non-blocking, hash giả để chống đo thời gian. Có 2 FIXME đang mở (mất kết quả khi pipe đầy, mật khẩu còn trên stack): xoá file là hết luôn. | auth_worker.c/.h | 286 |
| Băm mật khẩu ngay trong `accountsHandle` bằng **`crypt()` của glibc** (`<crypt.h>`, `-lcrypt`, SHA-512 `"$6$salt$"`). Chỉ mất vài ms nên không cần thread. Bỏ `authDrain()`. | accounts.c | ~180 |
| Bỏ rate limit theo IP (bảng LRU, cửa sổ 1 phút) và cờ `--auth-limit` | accounts.c L382-439, main.c | ~75 |
| Token, room code, match id: thay `randombytes_buf`/`sodium_bin2hex` bằng một helper `randomHex()` đọc `/dev/urandom` bằng `open/read/close` (Lec01). Bỏ định dạng UUID v4 (`generateUuid` trong rooms.c, `generateId` trong match.c). Xoá `libsodium` khỏi Makefile. | accounts.c, rooms.c, match.c | ~40 |
| `accountsGetNowMs` cộng offset 100 ngày, trùng với `appNowMs`, `monotonicNowMs`: dùng một hàm `appNowMs` cho cả server | accounts.c, rooms.c | ~25 |
| `accounts.h` bớt các khai báo liên quan | accounts.h | ~40 |

### 1.3 `server/app.c` + `app.h` (giảm khoảng 200)

| Sửa gì | Giảm |
|---|---|
| Bỏ đọc pipe auth trong vòng `poll` (`pollFds[1]`, `authPipeRead/Write`, gọi `authDrain` 2 lần) | ~30 |
| Bỏ token bucket theo kết nối (`rateTokens`, `rateLastMs`, `appConnCheckRateLimit`) | ~35 |
| Bỏ kiểm tra `requestId` phải tăng dần (`lastRequestId`) | ~15 |
| Bỏ `PresenceWatch` (chụp trạng thái trước và sau mỗi lệnh để so sánh). Thay bằng: gọi `socialPresence()` khi login, logout, vào trận và hết trận. | ~75 |
| `app.h`: bỏ các field kể trên | ~30 |

### 1.4 Tự viết lại thứ thư viện đã có (giảm khoảng 230)

| Tự viết | Thay bằng | File | Giảm |
|---|---|---|---|
| `validBodyBytes` + `numberLength`: tự kiểm tra cú pháp JSON (số, UTF-8, NaN) **trước khi** gọi json-c | Chỉ `json_tokener_parse_ex` + kiểm tra field | shared/protocol.c L11-104 | ~95 |
| `getaddrinfo` + `AF_UNSPEC` + `sockaddr_storage` (khoá học dặn không dùng getaddrinfo/IPv6) | `inet_aton` (Lec03), không được thì `gethostbyname`, rồi `sockaddr_in` | desktop/tcp_client.c L96-131 | ~40 |
| `hexValue` + `urlDecode` tự viết | `g_uri_unescape_string()` của GLib (đã link sẵn qua GTK) | desktop/bridge.c L238-272 | ~35 |
| Bảng MIME `bridgeMimeType` | `g_content_type_guess()` | desktop/bridge.c | ~15 |
| Exponential backoff khi reconnect | Chờ cố định 2 giây | desktop/net_session.c | ~15 |
| `reportLoopProbe`/`onLoopProbe`/`onSpikeDone`: đo độ trễ event loop | Xoá | desktop/main.c | ~40 |

### Tổng mức 1

| | Trước | Sau | Giảm |
|---|---|---|---|
| Code chạy | ≈ 10 900 | ≈ 9 050 | **≈ 1 850 (≈ 17%)** |
| Unit test C | 4 928 | ≈ 3 800 | ≈ 1 100 (chủ yếu test idempotency/migration trong test_store.c 1 609 dòng, và rate limit trong test_accounts.c) |
| Thư viện ngoài | json-c, sqlite3, libsodium, GTK/WebKit | json-c, sqlite3, libcrypt (glibc), GTK/WebKit | bớt libsodium |

---

## 2. Mức 2: cắt bớt tính năng (cần anh quyết từng mục)

Những mục này đụng tới client React và đặc tả, nên không tự làm.

| Tính năng | Ở đâu | Giảm (C) | Ghi chú |
|---|---|---|---|
| Huy hiệu, achievements, streak, peak ELO (`profile_stats`, `achievements`) | profile.c (91), store.c ~150, social.c ~40 | ~280 | Hồ sơ chỉ còn số trận và số thắng, đếm bằng `COUNT` trên `match_players` |
| Log sự kiện trận `match_events` + `storeEvents` | store.c ~110, match.c ~30 | ~140 | Không ai đọc lại log này (export đã xoá ở mức 1) |
| Chế độ DRAFT | game.c ~70, match.c ~30, view.c ~20, queue/rooms ~20 | ~140 | Vẫn còn CLASSIC, 2v2, SIDE |
| Party + lời mời (invite) | rooms.c ~350, queue.c ~60 | ~400 | Vẫn vào phòng bằng mã 6 ký tự |
| `ConnId {slot, generation}` → `int slot` | app, accounts, rooms, net | ~40 | Hết auth bất đồng bộ thì không còn kết quả "trễ" bay về nhầm slot |

Cả mức 1 + mức 2: code chạy giảm **≈ 2 850 dòng (≈ 26%)**, `store.c` còn khoảng 550 dòng.

**Nên giữ** (có trong khoá học hoặc là lõi của game): `poll` + non-blocking (Lec06/07), heartbeat PING và timeout
(Lec07, mục timeout), reconnect bằng token, ELO/leaderboard, bạn bè, bot, matchmaking queue.

---

## 3. Việc kèm theo

- `ARCHITECTURE.md` vẫn mô tả epoll, WebSocket tự viết, signalfd, timer heap, giao thức nhị phân 12 byte. Code
  không còn dùng những thứ này. Cần viết lại cho khớp, nếu không lúc bảo vệ sẽ bị hỏi đúng chỗ lệch.
- Kiểu báo lỗi của khoá học là `perror()` sau mỗi syscall hỏng. Nhiều chỗ hiện đang bỏ qua lỗi và để lại FIXME
  (`setsockopt`, `fcntl`, `pipe` trong `appInit`, `connInit`). Trong lúc sửa thì thêm `perror` + return.
- Integration test Python (`tests/integration`, 2 578 dòng): bỏ `test_resilience` phần rate limit và idempotency.

## 4. Thứ tự làm (mỗi bước build + test xanh rồi mới sang bước sau)

1. `shared/protocol.c` (độc lập, nhỏ)
2. `store.c` (mục 1.1) + `test_store.c`
3. Auth (1.2) + app.c (1.3) + Makefile bỏ libsodium
4. Desktop (1.4)
5. Mức 2 theo từng mục anh chọn
6. Cập nhật ARCHITECTURE.md
