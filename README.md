<p align="center">
  <img src="docs/logo.svg" width="240" alt="Logo UNO Online">
</p>

<h1 align="center">UNO Online</h1>

<p align="center">Game bài UNO bốn người chơi qua mạng, viết bằng C (TCP socket) và React.</p>

## Giới thiệu

UNO Online là đồ án môn Lập trình mạng. Người chơi dùng ứng dụng desktop trên Ubuntu để kết nối tới một server chung qua giao thức tự thiết kế trên TCP. Server giữ toàn bộ luật chơi và trạng thái ván bài, client chỉ gửi yêu cầu và hiển thị kết quả.

- Bốn chế độ: Classic, 2 vs 2, Side to Side và Draft
- Phòng riêng bằng mã, bot ba độ khó, ghép trận tự động
- Bạn bè, tổ đội, điểm ELO, bảng xếp hạng và thành tựu
- Tự kết nối lại, trở về đúng ghế khi mất mạng

| Thành phần | Công nghệ |
|---|---|
| Server (`server/`) | C11, `poll()`, SQLite |
| Desktop (`desktop/`) | C11, GTK 3, WebKitGTK 4.1 |
| Giao diện (`client/`) | React, Vite |
| Giao thức (`shared/`) | TCP, 4 byte độ dài + JSON |

## Cài đặt

Cần Ubuntu 22.04 hoặc 24.04.

```bash
sudo apt update
sudo apt install -y build-essential pkg-config libjson-c-dev libsqlite3-dev \
    libgtk-3-dev libwebkit2gtk-4.1-dev nodejs npm python3

git clone https://github.com/NeoCyber05/UNO-multiplayer.git
cd UNO-multiplayer
make server desktop
(cd client && npm ci && npm run build)
```

## Triển khai

**1. Chạy server** trên một máy trong mạng LAN:

```bash
mkdir -p runtime
sudo ufw allow 9090/tcp      # nếu firewall đang bật
build/uno-server --bind 0.0.0.0 --port 9090 --db runtime/uno.db --log --match-log runtime/matches
```

Hoạt động của server được in ra terminal. Mỗi trận có một file log chữ trong `runtime/matches/`.

**2. Chạy client** trên máy của từng người chơi, thay `<IP>` bằng địa chỉ IPv4 của server (xem bằng `hostname -I`):

```bash
build/uno-desktop --host <IP> --port 9090 --assets ./client/dist
```


Dữ liệu truyền chưa được mã hoá, vì vậy chỉ nên chạy trong mạng LAN tin cậy. Cách chạy trên WSL2 có trong [hướng dẫn chi tiết](docs/ubuntu-demo.md).

## Kiểm thử

```bash
make test                      # unit test
make integration               # integration test qua TCP
(cd client && npm test)        # test giao diện
```

## Tài liệu

- [Chạy demo trên Ubuntu](docs/ubuntu-demo.md)
