# Chạy demo UNO trên Ubuntu (LAN)

Một máy chạy `uno-server`, mỗi người chơi chạy `uno-desktop` (GTK3 + WebKitGTK 4.1) trỏ tới IP LAN của máy server. Desktop tự giữ kết nối (PING 5 giây/lần), tự nối lại khi mất mạng và tự `RESUME` để về đúng ghế.

## 1. Cài gói (Ubuntu 24.04 LTS, đã kiểm chứng trên 22.04 với WebKitGTK 4.1)

```bash
sudo apt update
sudo apt install -y build-essential pkg-config \
    libjson-c-dev libsqlite3-dev libsodium-dev \
    libgtk-3-dev libwebkit2gtk-4.1-dev \
    nodejs npm xvfb python3
```

`xvfb` chỉ cần cho `make desktop-smoke` trên máy không có màn hình.

## 2. Build

```bash
make server desktop          # tạo build/uno-server và build/uno-desktop
(cd client && npm ci && npm run build)   # tạo client/dist cho desktop
make test                    # unit test; xvfb-run -a make desktop-smoke để thử cửa sổ
```

## 3. Chạy server

```bash
mkdir -p runtime
build/uno-server --bind 0.0.0.0 --port 9090 --db runtime/uno.db
```

Server in `PORT 9090` khi sẵn sàng. Server đóng kết nối nào im lặng quá 15000 ms; desktop gửi PING mỗi 5000 ms nên không bị đóng khi người chơi chỉ đứng xem.

Lấy IP LAN của máy server: `hostname -I` (ví dụ `192.168.1.20`).

## 4. Mở firewall cổng 9090

```bash
sudo ufw allow 9090/tcp
sudo ufw status
```

## 5. Chạy desktop trên từng máy

```bash
build/uno-desktop --host <IP LAN> --port 9090 --assets ./client/dist
```

Ví dụ `build/uno-desktop --host 192.168.1.20 --port 9090 --assets ./client/dist`. `--host` chỉ nhận địa chỉ IPv4; nếu nhập sai, desktop báo `invalid IPv4 address or port` và thoát. Nếu server chưa bật, cửa sổ vẫn mở và desktop thử nối lại (1 s, 2 s, 4 s, 8 s, 8 s, ...). Trạng thái được in ra stderr, ví dụ:

```
desktop: connected to 192.168.1.20:9090
desktop: connection lost (closed by peer or read error)
desktop: reconnecting to 192.168.1.20:9090 in 1000 ms
desktop: session resumed
```

## 6. Ghi chú WSL2

Mặc định WSL2 dùng NAT nên máy khác trong LAN không thấy server chạy trong WSL. Bật mirrored networking trong `%UserProfile%\.wslconfig` trên Windows:

```ini
[wsl2]
networkingMode=mirrored
```

Sau đó chạy `wsl --shutdown` rồi mở lại WSL. Server trong WSL khi đó dùng chung IP LAN của Windows. Cần mở thêm cổng 9090 trên Windows Defender Firewall (và Hyper-V firewall nếu bật), ví dụ trong PowerShell quyền admin:

```powershell
New-NetFirewallRule -DisplayName "UNO 9090" -Direction Inbound -Protocol TCP -LocalPort 9090 -Action Allow
```

Desktop chạy trong WSL cần WSLg (Windows 11) để hiện cửa sổ.

## 7. Kịch bản kiểm reconnect

1. Bốn máy chạy desktop, đăng nhập, vào cùng một phòng và bắt đầu ván.
2. Máy B tắt Wi-Fi hoặc rút dây mạng khoảng 10 giây rồi bật lại.
   - Máy B: UI nhận `CONNECTION_STATE` `reconnecting`, sau đó `connected` (kèm `me`) rồi `GAME_STATE`; B về đúng ghế cũ.
   - Các máy khác: ghế B hiện `connected:false` rồi trở lại `true`.
   - Nếu mạng mất mà TCP chưa báo lỗi, desktop tự coi là mất kết nối sau 15 giây không nhận được gì (log `connection lost (heartbeat timeout)`).
3. Tắt server (Ctrl+C): mọi desktop hiện `reconnecting` và vẫn mở. Bật lại server: desktop nối lại, `RESUME` bị từ chối nên UI nhận `CONNECTION_STATE` `connected` với `sessionExpired:true` và quay về màn đăng nhập.
4. Đóng cửa sổ desktop khi đang `reconnecting`: chương trình thoát ngay, không treo. `connect` chạy non-blocking nên UI không bao giờ bị đứng; mỗi lần thử tới một IP không phản hồi bị hủy sau 3 giây rồi chờ 2 giây trước lần thử sau.


Trong lúc chưa nối lại (hoặc đang `RESUME`), mọi yêu cầu từ UI bị trả ngay `ERROR` với `code:"DISCONNECTED"`; desktop không xếp hàng hay gửi lại yêu cầu cũ.

## 8. Xem hoạt động của server và gói tin

### Log server

Thêm `--log` khi chạy server để in kết nối, bản tin đến và đi, ghép trận, ELO và huy hiệu:

```bash
build/uno-server --bind 0.0.0.0 --port 9090 --db runtime/uno.db --log
```

```
00:42:06 [RECV ] #3 QUEUE_JOIN id=3
00:42:06 [QUEUE] UNO#4 chờ classic, 1 người, ELO 1000
00:42:06 [QUEUE] ghép trận classic 2d2ff893...: UNO#1, UNO#2, UNO#3, UNO#4
00:42:14 [ELO  ] UNO#3 1000 -> 1030
00:42:14 [BADGE] UNO#3 mở khóa [ "first-win" ]
```

`#3` là số thứ tự kết nối, `UNO#4` là tài khoản. Log không in nội dung bản tin nên không lộ mật khẩu, token hay bài. PING không được in vì đến liên tục, xem bằng Wireshark. Muốn gọn hơn thì lọc: thêm `| grep -v SEND` vào cuối lệnh.

### Log trận đấu

Thêm `--match-log runtime/matches` để mỗi trận có một file `<mã trận>.txt`, ghi bài được chia, từng nước đi kèm giờ và kết quả:

```
21:05:12 --- Lượt 7: Bách
21:05:14 Bách đánh đổi màu +4, chọn màu đỏ
21:05:14 Sơn nhận 5 vàng
```

Xem trận mới nhất bằng `cat "$(ls -t runtime/matches/*.txt | head -1)"`. File có bài của mọi người chơi nên chỉ để trên máy chạy server. Code của cả hai loại log nằm trong `server/core/log.c`.

### Wireshark

Cài một lần. Khi được hỏi có cho người dùng thường bắt gói tin không, chọn **Yes**. Không chạy Wireshark bằng `sudo` vì khi đó plugin không được nạp.

```bash
sudo apt install -y wireshark
sudo dpkg-reconfigure wireshark-common
sudo usermod -aG wireshark $USER       # đăng xuất rồi đăng nhập lại (WSL: wsl --shutdown)
mkdir -p ~/.local/lib/wireshark/plugins
cp tools/wireshark/uno.lua ~/.local/lib/wireshark/plugins/
```

Mở `wireshark` trên máy server, chọn giao diện `any`. Nhập bộ lọc vào thanh phía trên:

| Bộ lọc | Để xem |
|---|---|
| `uno` | Mọi bản tin của game |
| `uno.type == "PLAY"` | Các lượt đánh bài |
| `uno.type == "GAME_STATE"` | Trạng thái server gửi riêng cho từng người, đối thủ chỉ có `cardCount` |
| `uno.type == "PING"` | Heartbeat, mỗi client 5 giây một lần |
| `tcp.port == 9090` | Cả bắt tay TCP, ACK và đóng kết nối |
