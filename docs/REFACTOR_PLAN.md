# Kế hoạch refactor mã C cho UNO Multiplayer

Mục tiêu là để sinh viên đọc được một luồng từ nơi nhận lệnh đến nơi cập nhật trạng thái và gửi phản hồi. Phạm vi refactor và đo dòng chỉ gồm mã sản phẩm `.c` và `.h` trong `server/`, `desktop/`, `shared/`. Dùng test hiện có để kiểm hồi quy. Số liệu bên dưới lấy từ working tree hiện tại, đã có một phần thay đổi của [SIMPLIFY_PLAN.md](SIMPLIFY_PLAN.md).

## 1. Baseline và tiêu chí

| Thư mục | Dòng `.c` | Dòng `.h` | Tổng |
|---|---:|---:|---:|
| `server/` | 5.558 | 1.272 | 6.830 |
| `desktop/` | 1.363 | 351 | 1.714 |
| `shared/` | 290 | 250 | 540 |
| **Tổng** | **7.211** | **1.873** | **9.084** |

Dòng vật lý tính theo ký tự xuống dòng như `wc -l`, gồm comment và dòng trống. CodeGraph ghi nhận 19 file `.c`, 352 hàm, 8 hàm từ 60 dòng và 24 hàm từ 40 dòng. Chiều dài hàm tính từ dòng chữ ký đến dấu `}` cuối.

| Ưu tiên | Điểm xuất phát |
|---|---|
| Xử lý phòng, nhóm và lời mời | `rooms.c` 1.254 dòng, `roomsHandle` 542 dòng và 10 lệnh |
| Vòng lặp socket và chuyển lệnh | `app.c` 807 dòng, `appRun` 163, `appInit` 88, `onFrame` 79 |
| Desktop | `main.c` 513 dòng, `bridge.c` 419, `bridgeDispatch` 101 |
| Các file tập trung nhiều việc | `store.c` 629 dòng, `match.c` 562, `accounts.c` 491, `social.c` 477, `queue.c` 461 |
| Hàm luật chơi và dựng dữ liệu | `gameApply` 63 dòng, `viewJson` 62, `botChoose` 59, `matchesStart` 58, `profileCompute` 57 |

- Nhắm khoảng **40 dòng cho hàm xử lý một việc** và **250–400 dòng cho file có một vai trò**. Xem lại hàm trên 60 dòng và file trên 450 dòng. Một bảng lệnh, một giao dịch có rollback hoặc một nhánh socket cần thấy toàn bộ thứ tự xử lý có thể dài hơn.
- Ưu tiên hàm `static`, một tên cho mỗi bước nghiệp vụ, và ít tham số. Dùng một header nội bộ khi hai file cùng mô-đun thực sự cần kiểu dữ liệu hoặc hàm dùng chung. Giữ điểm vào hiện tại ở public header để sinh viên dễ lần từ nơi gọi.
- Giữ format nhiều dòng cho kiểm tra lỗi và bảng lệnh.
- Giữ tên lệnh, dữ liệu gửi qua mạng, mã và nội dung lỗi, thứ tự phản hồi/push, luật chơi, hành vi reconnect và kết quả lưu trữ. Rút comment theo [quy ước của repo](../QUY_UOC_CONVENTION.md), giữ lý do và các điều kiện khó suy ra từ code.

## 2. Cấu trúc đề xuất

Cây này chỉ liệt kê các nơi dự kiến di chuyển hoặc tách. `server/core/` gom vòng đời server, vòng lặp mạng, chuyển lệnh và gửi phản hồi. Trong các thư mục đã chia theo nghiệp vụ, đặt file mới cạnh file hiện có để dễ tìm.

```text
server/
  main.c
  app.h             khai báo công khai của máy chủ
  core/
    app.c             khởi tạo, dọn tài nguyên và quản lý slot
    app_loop.c        poll, accept, đọc/ghi socket, timeout và shutdown
    dispatch.c        chuyển lệnh, HELLO/PING và luồng PresenceWatch
    reply.c           gửi envelope, trả OK/ERROR, push tới user
    json_util.c/.h    helper JSON mà các mô-đun server thật sự dùng chung
  auth/
    accounts.c/.h     REGISTER, LOGIN, RESUME, LOGOUT và hash mật khẩu
    sessions.c        gắn/tìm/khôi phục/ngắt phiên
    validate.c        email, mật khẩu, tên, avatar
  lobby/
    rooms.c/.h        phòng, ghế, host, mode và bot
    room_state.c      dựng và gửi snapshot phòng
    room_match.c      tạo trận từ phòng hoặc hàng chờ, xử lý khi trận kết thúc
    room_handlers.c   lệnh ROOM_*, cùng điểm vào roomsHandle
    party.c           vòng đời party và trạng thái gửi cho thành viên
    invites.c         tạo, tìm và xử lý INVITE_SEND / INVITE_REPLY
    queue.c/.h        FIFO, lấy ghế, chọn và lấy các entry đã ghép
    queue_runtime.c   nhận lệnh, retry ghép trận, push và đồng bộ hàng chờ
    social.c/.h       lệnh bạn bè, profile và leaderboard
    social_state.c    presence và snapshot gửi cho bạn bè, kèm JSON tương ứng
  game/
    match.c/.h        vòng đời trận, tick, deadline, pause và lưu cập nhật
    match_input.c     giải mã Envelope thành Intent
    match_result.c    kết quả và dữ liệu gửi khi kết thúc, nếu có thể tách độc lập
  storage/
    store.c/.h        mở/đóng SQLite, schema, account và helper nội bộ
    store_match.c     trận, event, finalize/abort và cập nhật kết quả
    store_social.c    bạn bè, leaderboard và profile
desktop/
  main.c             CLI, tạo cửa sổ và ghép các phần
  connection.c/.h    kết nối, heartbeat, reconnect, watch và shutdown mạng
  bridge.c/.h        thông điệp WebKit và chuyển request/response
  assets.c           URI uno://, đổi đường dẫn và MIME
shared/
  protocol.c/.h      frame TCP và kiểm tra envelope dùng được chung
```

Đặt tên file theo phần việc nếu cần tách tiếp. Với `rooms.c`, chỉ thêm `room_state.c` nếu phần dựng snapshot và broadcast có thể di chuyển nguyên nhóm. Với `match.c`, giữ đường gọi kết thúc và lưu trận trong cùng file nếu việc tách buộc phải công khai thêm nhiều chi tiết của `Match`. Dự kiến `desktop/connection.c` khoảng 350–390 dòng, `desktop/main.c` khoảng 150–180, `desktop/bridge.c` khoảng 275–300, `desktop/assets.c` khoảng 110–125. Đo lại sau khi tách.

Makefile hiện chỉ duyệt các thư mục server liệt kê trong `server_dirs`. Khi thêm `server/core`, bổ sung thư mục này và giữ `server/app.h` làm header công khai. `desktop/*.c` được tìm tự động, nhưng `test_bridge` link tất cả file desktop trừ `main.c`, vì vậy file tách ra phải link được độc lập với `main.c`. Nếu đặt thêm thư mục con, cập nhật cả danh sách nguồn, header và đường dẫn test target liên quan trong Makefile.

## 3. Hạng mục refactor

### 3.1. Phòng, party và invite

- Tách `roomsHandle` theo lệnh như cách `social.c` đã làm. Giữ bước xác thực chung. Tải tên/avatar khi lệnh cần chúng và giữ giá trị dự phòng `Player…` hiện tại. Tách `INVITE_SEND` theo bước kiểm tra người nhận, tạo lời mời và gửi phản hồi. Tách `INVITE_REPLY` theo nhánh phòng và party.
- Gom phần tạo envelope và gửi tại mô-đun reply. Các nhánh phòng vẫn chọn cặp `code/message` theo lệnh và kết quả, ví dụ `BUSY` có thể là người gọi đang ghép trận hoặc người được mời đã ở trong phòng. Đối chiếu cả các nhánh đang ánh xạ về `INVALID_ACTION`. Giữ payload `{}` ở những chỗ `sendOk` hiện nhận `NULL`, và giữ một chủ sở hữu rõ ràng cho mỗi đối tượng json-c.
- Cho `INVITE_SEND`, `INVITE_REPLY` và `watchInviter` dùng cùng cách tìm invite đang hoạt động. Quyền người nhận, hạn dùng và thời điểm đánh dấu invite đã xử lý thuộc về từng lệnh. `ROOM_JOIN` và chấp nhận invite vào phòng có thể chia sẻ phần tạo payload `{roomId, code, seat}` và phát snapshot. Invite đang giữ lại khi người dùng bận hoặc đang ghép trận và được vô hiệu ở các nhánh như đã hết hạn hoặc phòng đã đầy. Giữ thứ tự đổi trạng thái, trả `OK` và broadcast.
- Dùng lại đường push chung ở `partyLeave` và `INVITE_SEND` sau khi đối chiếu kiểm tra slot/generation và xử lý khi queue gửi lỗi. Snapshot khi giải tán party có `leaderId` bằng chuỗi `"0"`, danh sách rỗng và revision tăng. Gửi nó cho toàn bộ thành viên cũ trước khi xóa party.
- Có thể dùng bảng tra lệnh nhỏ như `social.c` nếu mỗi dòng chỉ chứa tên lệnh và hàm xử lý. Giữ mã lỗi cho lệnh lạ và kiểm tra danh sách route ngoài `roomsHandle` cùng lúc.

### 3.2. Vòng lặp server, chuyển lệnh và presence

- Tách `appRun` theo các bước dựng `pollfd`, nhận client, xử lý slot và dọn kết nối idle. Đặt phần cài signal cạnh vòng lặp để cờ dừng có một nơi sở hữu. Tách phần mở socket khỏi `appInit`. Gom nhánh dọn tài nguyên khi lỗi nếu thứ tự cleanup giống nhau. Giữ thứ tự tick, xử lý timeout và `POLLIN/POLLOUT`, trạng thái `closing`, generation, gửi từng phần và đường đóng server.
- Có thể gom gửi `HELLO`/`PING` vào helper trả `Status`, dùng đường gửi đã có. `appReplyOk` hiện trả `void` còn hai nhánh này trả kết quả queue/flush qua callback. `HELLO` lấy giờ thực cho client, deadline nội bộ dùng đồng hồ monotonic. Giữ cả hai hành vi.
- Khi gom bảng lệnh, giữ cách xử lý hiện tại của từng nhóm. Room/queue chạy qua bộ theo dõi presence, lệnh trận kiểm tra phiên và có thể phát `GAME_STATE` trước phản hồi, lệnh nội bộ như `TIMEOUT` trả `BAD_REQUEST`. Tránh xây thêm cơ chế dispatch tổng quát nếu vẫn phải giữ hai bảng dài chứa cùng tên lệnh ở các tầng.
- Giữ `PresenceWatch` trong refactor. `watchBegin` chụp cả trạng thái thành viên phòng và party, `watchInviter` bổ sung người mời, `watchEnd` so trước/sau và tránh push trùng khi vào trận. Phương án chỉ phát presence tại login/logout/vào/hết trận trong `SIMPLIFY_PLAN.md` cần quyết định tính năng riêng.

### 3.3. Helper JSON và auth

- Gom trước phần JSON thực sự giống nhau, gồm format `UserId` thành chuỗi thập phân và đọc field có kiểm tra kiểu ở các nơi cùng hợp đồng. Có thể dùng một bộ đọc số có min/max nếu có nhiều nơi dùng cùng quy tắc. Ghi rõ chuỗi trả về mượn từ payload. `readString` của lệnh trận còn kiểm tra rỗng, độ dài và NUL nhúng. `stringField` của social chỉ kiểm tra kiểu. `LOGIN` gọi trực tiếp `json_object_get_string`, nên kiểm tra tập giá trị đang được chấp nhận trước khi chuyển sang bộ đọc nghiêm ngặt.
- Tách phần nhận diện tên mode có quy tắc giống nhau nếu có thể. Phòng chấp nhận mặc định, số, tên không phân biệt hoa thường và alias `two_v_two`. Queue yêu cầu tên chuẩn dạng chuỗi. Invite party chỉ nhận rõ `2v2` hoặc `side`. Giữ những quy tắc đó ở nơi nhận lệnh. Giữ giới hạn và định dạng `UserId` của từng nơi, kể cả việc gửi ID dưới dạng chuỗi để giữ đủ độ chính xác.
- Giữ kiểm tra UTF-8 ở `accountsValidateName` vì hàm này ở public header, được gọi trực tiếp và còn phục vụ cả `PROFILE_UPDATE`. Có thể tách phần đọc một code point thành hàm `static` nếu dễ đọc hơn. Giữ giới hạn byte, Unicode code point và ký tự điều khiển. `replyPayload` hiện vừa gửi vừa giải phóng JSON, nên giữ hoặc dùng lại cùng quy ước sở hữu.
- Tách session khỏi handler auth. Giữ thứ tự detach phiên cũ trước khi đóng socket khi login trên thiết bị khác, cũng như luồng sync phòng, queue và trận sau login/resume.

### 3.4. Queue, social, match, game và SQLite

- **Queue** có phần FIFO/chọn ghế khoảng 200 dòng và phần còn lại nối với vòng lặp server. Đây là một phần tách khả thi mà bản cũ còn giữ nguyên 461 dòng. Nếu hai file cần truy cập `ModeQueue`, đặt mô tả kiểu trong header riêng của queue. Giữ thứ tự FIFO, thành viên party đi cùng nhau, revision của snapshot và retry sau lỗi tạo trận.
- **Social** giữ JSON bạn bè cạnh logic tính presence và gửi snapshot, vì `FRIEND_LIST` và `FRIEND_STATE` dùng cùng cấu trúc. Chỉ chuyển builder của profile/leaderboard sang file mới nếu còn một nhóm hoàn chỉnh sau khi tách và phần cần gọi chéo đủ nhỏ. Giữ quy tắc chỉ bạn đã chấp nhận mới nhận được presence.
- **Match/game** chuyển parser `readIntent` trước. Giữ `leaveMatch` và phần ghi event/thay đổi trạng thái sát nhau vì chúng dùng pause/retry khi store lỗi. Khi tách phần kết thúc, giữ chung các bước persist và công bố kết quả. Với `gameApply`, giữ `switch` thể hiện luật ở một chỗ và chỉ tách các case dài có tên rõ như `DRAFT_PICK` hoặc `PLAY`. Xử lý tương tự với chia bài trong `gameInit`, JSON trong `viewJson`, chọn nước đi trong `botChoose` và khởi tạo người chơi trong `matchesStart`. `profileCompute` có thể tách theo nhóm badge nếu mỗi nhóm có quy tắc riêng.
- **SQLite** giữ `Store` là kiểu opaque trong `store.h`. Chia SQL theo nhóm account, match và social. Nếu cần dùng chung `prepare`, transaction helper hoặc định nghĩa `Store`, đặt trong header riêng của storage. Giữ nguyên SQL, schema, thứ tự ghi, mã lỗi, rollback và vòng đời `sqlite3_stmt`. Giữ thao tác finalize trận và cập nhật profile trong cùng giao dịch.

### 3.5. Desktop và giao thức

- Tách vòng đời kết nối khỏi cửa sổ. `connection.c` sở hữu client, fd đang chờ, watch/timer và cleanup. Cửa sổ truyền WebView hoặc context cần thiết vào, giữ đúng vòng đời khi destroy. Giữ thứ tự phân giải tên, khởi tạo GTK, phát lại trạng thái khi WebView tải xong, và hủy callback trước khi đóng fd/client. Giữ cách rearm watch sau partial write.
- `bridgeDispatch` có thể gọn hơn bằng cách gom cleanup và tách xử lý whitelist/ID khỏi kiểm tra trường JSON. Chỉ chuyển phần kiểm tra giống nhau sang `shared/protocol.c`. Decoder TCP dùng strict JSON, kiểm tra UTF-8, toàn bộ input và giới hạn độ sâu. WebKit có quy tắc parse và trả lỗi hiện tại khác đường TCP. `outJsId` vẫn phải có giá trị dương ở các nhánh cần gửi lỗi ngay cho JS. Giữ hợp đồng mượn JSON payload trong callback.
- Chuyển đăng ký URI, đường dẫn asset và MIME thành một nhóm trong `assets.c`. Giữ kiểm tra đường dẫn và hành vi trả lỗi. Giữ whitelist lệnh dưới dạng dễ rà soát.

### 3.6. Header

Rút các đoạn `@brief/@param/@return` lặp lại chữ ký hàm. Baseline có **137 khối Doxygen, 959 dòng** trong header. Ưu tiên `rooms.h`, `store.h`, `app.h` và các header desktop. Giữ các chú thích về quyền sở hữu tài nguyên, giới hạn, thứ tự thao tác, bất biến và hành vi lỗi. Nội dung nhiều hơn hai dòng vẫn hợp lý khi giải thích hợp đồng khó thấy từ chữ ký.

## 4. Ước lượng dòng và cách đo

Số dương là số dòng giảm ròng. Số âm là số dòng thêm. Các khoảng đã tính phần phát sinh do `#include`, chữ ký hàm và tổ chức file. Helper JSON được tính một lần; mọi thay đổi về định dạng danh sách lệnh chỉ phục vụ đọc code.

| Hạng mục | Khoảng giảm ròng | Cơ sở |
|---|---:|---|
| Phòng, party, invite `.c` | 95–155 | Ước bỏ 145–205 dòng nhánh trả lỗi/OK, dò invite, push và phản hồi join lặp. Dự trù thêm khoảng 50 dòng cho các file và handler mới. |
| Core `.c` | 5–25 | Dùng lại gửi phản hồi, gom cleanup và giảm mã chọn nhóm lệnh. Tính phần phát sinh khi tách vòng lặp. |
| Helper JSON `.c` | 10–30 | Bỏ những helper nhỏ và đoạn format/parse trùng, trừ phần triển khai dùng chung. |
| Auth `.c` | −15–0 | Tách validate/session và giữ kiểm tra UTF-8 cùng quy ước sở hữu payload hiện tại. |
| Desktop và shared `.c` | −15–15 | Đường cleanup và kiểm tra giống nhau có thể bù phần lớn chi phí tách kết nối/assets. |
| Queue, social, match, game, storage `.c` | −80 đến −40 | Chủ yếu tách theo trách nhiệm. Tính thêm các include và hàm nối cần thiết. |
| **Tổng `.c`** | **0–185** | **7.211 → 7.026–7.211 dòng.** |
| **Tổng `.h`** | **300–420** | **1.873 → 1.453–1.573 dòng.** Rút phần lặp trong Doxygen, đã trừ dòng của các header mới. |
| **Tổng `.c` + `.h`** | **300–605** | **9.084 → 8.479–8.784 dòng, giảm khoảng 3,3–6,7%.** |

Đây là dự toán trên source trước khi sửa. Bản cũ dự tính giảm 415 dòng `.c` nhưng cộng theo các dòng chi tiết chỉ ra khoảng 329 trước khi điều chỉnh tập hành vi cần giữ. Ước lượng cập nhật giữ kiểm tra UTF-8, presence và chính sách parse hiện tại, đồng thời tính chi phí tách các phần còn dài. Sau từng bước, đo lại số dòng vật lý cho `.c` và `.h`, số hàm từ 60 dòng, hàm dài nhất và các file `.c` trên 450 dòng. Mục tiêu chính là các luồng xử lý tách được thành phần có tên và sinh viên có thể lần theo từ nơi gọi.

Cách lặp lại baseline trên Ubuntu, với test nằm ngoài ba thư mục được chọn.

```sh
for dir in server desktop shared; do
    for ext in c h; do
        printf '%s .%s ' "$dir" "$ext"
        find "$dir" -type f -name "*.$ext" -print0 | xargs -0 cat | wc -l
    done
done
```

## 5. Thứ tự triển khai và kiểm hồi quy

1. Chốt baseline của working tree hiện tại và chạy kiểm thử trước khi di chuyển. Dùng các thay đổi đang có làm mốc đối chiếu. Việc commit phụ thuộc vào quy trình của người đang làm trên nhánh.
2. Bắt đầu với `roomsHandle`. Tách handler và so hành vi ngay trong file cũ, sau đó gom reply và helper JSON đã đối chiếu. Tách phòng, party và invite lên các file riêng sau khi các handler có vai trò rõ ràng.
3. Chuyển app sang `server/core`. Tách vòng lặp và dispatch. Tách session/validate khỏi auth, sau đó chia queue, social, match, game và storage theo từng nhóm độc lập.
4. Tách desktop và rút bridge theo các điều kiện ở mục 3.5. Cuối cùng, rút comment header và cập nhật các đường dẫn hoặc mô tả bị tác động trong tài liệu đang dùng.
5. Trên Ubuntu, chạy `make server`, `make test` và `make integration` tại các mốc tương ứng. Với phòng/invite/queue, kiểm payload lỗi, thứ tự push, invite hết hạn, giải tán party và retry queue. Với auth/match, kiểm login hai thiết bị, resume, timeout và lưu kết quả. Có thể chạy `make sanitize` sau các lượt đổi quyền sở hữu JSON, bộ đệm hoặc cleanup.
6. Với desktop, chạy `make desktop`, `make test NAME=bridge` và `make desktop-smoke` với GTK/WebKit, dùng Xvfb khi không có DISPLAY. `make test` tự bỏ test bridge khi máy thiếu GTK/WebKit. Sau đó dùng mục reconnect trong [hướng dẫn demo Ubuntu](ubuntu-demo.md) để kiểm heartbeat, resume và đóng cửa sổ trong lúc chờ kết nối.

## 6. Kết quả triển khai

| Chỉ số | Baseline | Sau refactor |
|---|---:|---:|
| Dòng mã sản phẩm .c | 7.211 | 6.998 |
| Dòng mã sản phẩm .h | 1.873 | 1.249 |
| **Tổng dòng vật lý** | **9.084** | **8.247** |
| File .c dài nhất | 1.254 | 432 |
| Hàm dài nhất | 542 | 56 |
| Hàm từ 60 dòng | 8 | 0 |

Giảm **837 dòng (9,2%)**, gồm 213 dòng triển khai và 624 dòng header. Số file .c tăng từ 19 lên 38 vì các phần có trách nhiệm riêng được đặt cạnh nhau.

Các điểm vào để lần theo mã C

- [Vòng lặp server](../server/core/app_loop.c) chuyển frame tới [bộ điều phối](../server/core/dispatch.c). Header công khai vẫn ở [server/app.h](../server/app.h) để các nơi gọi giữ đường dẫn quen thuộc.
- [Lệnh phòng](../server/lobby/room_handlers.c) gọi phần [quản lý phòng](../server/lobby/rooms.c). [Lời mời](../server/lobby/invites.c), [party](../server/lobby/party.c) và [snapshot phòng](../server/lobby/room_state.c) có file riêng. [Vòng đời hàng chờ](../server/lobby/queue_runtime.c) gọi phần [chọn ghế FIFO](../server/lobby/queue.c).
- [Điều phối trận](../server/game/match.c) dùng [bộ đọc lệnh](../server/game/match_input.c), [phần dựng kết quả](../server/game/match_result.c) và [giao dịch SQLite của trận](../server/storage/store_match.c).
- [Điểm vào desktop](../desktop/main.c) nối [quản lý kết nối](../desktop/connection.c), [cầu WebKit](../desktop/bridge.c) và [tài nguyên uno://](../desktop/assets.c).

Trên Ubuntu 24.04 trong WSL, build server và desktop, 16 bộ unit test C, 54 integration test, ASan/UBSan và desktop smoke đều qua. Trong một ván có hai người thật, desktop kết nối lại qua RESUME và WebView nhận GAME_STATE với cùng mã trận và ghế sau khi ngắt socket localhost.
