# Network Programming (IT4062, HUST) — Course keyword list

Language: **C**, Linux (Ubuntu 22.04, gcc -Wall, `-pthread` for threads). IPv4 only. Blocking sockets by default.
Rule for project code: use ONLY items below. Nothing outside (no epoll, AIO, thread pool, getaddrinfo/IPv6, TLS, libevent, wrapper frameworks) unless task asks.
Style: `perror()` on each failed call, `memset`/`bzero` sockaddr_in, `htons` port, `BUFF_SIZE` buffer + `'\0'`, loop `send`/`recv` (TCP is a byte stream), text protocol (newline / length-prefix), clean code (naming, comments, small functions) = 30% grade.

## Lec01 — C (only what socket code needs)
- `argc/argv` (port, IP), `void*`, `malloc/calloc/realloc/free`, `struct` (`.` / `->`), `memset`, `memcpy`, `strlen`
- POSIX I/O: `open read write close` (`<unistd.h> <fcntl.h> <sys/types.h> <sys/uio.h>`), `fgets` (not `gets`)

## Lec02 — Network theory (keywords)
- TCP/IP 5 layers; encapsulation: message → segment → datagram → frame
- App architectures: client-server, P2P; process, socket, port
- App-layer protocol: message types, syntax, semantics, rules
- UDP (connectionless, demux by dest IP+port) vs TCP (connection-oriented, demux by 4-tuple)
- TCP: 3-way handshake (SYN, SYNACK, ACK), seq/ACK numbers, retransmission, flow control (rwnd), segment structure
- Network layer: routing vs forwarding; IP addressing, CIDR, private addresses (RFC1918), NAT (translation table), NAT traversal
- Python `settimeout` appears in slides only as pseudo-code; use C

## Lec03 — Socket API intro
- Functions: `socket bind listen accept connect send recv sendto recvfrom close getpeername`
- Byte order: `htons htonl ntohs ntohl`
- Address conv: `inet_aton inet_ntoa inet_addr inet_pton inet_ntop`
- Name/service lookup: `gethostbyname gethostbyaddr gethostname getservbyname getservbyport getprotobyname getprotobynumber`
- Structs: `sockaddr sockaddr_in in_addr hostent servent`
- Constants: `AF_INET AF_UNSPEC SOCK_STREAM SOCK_DGRAM SOCK_RAW INADDR_ANY INADDR_NONE`
- Mentioned only: `getaddrinfo`, Winsock (`WSAStartup WSACleanup WSAGetLastError closesocket`) — skip on Linux

## Lec04 — Elementary sockets (iterative TCP / UDP echo)
- TCP server: `socket → bind → listen → accept → recv/send → close`; client: `socket → connect → send/recv → close`
- UDP: `socket → bind → recvfrom/sendto → close`
- Also: `shutdown` (`SHUT_RD SHUT_WR SHUT_RDWR`), `setsockopt getsockopt` (`SOL_SOCKET SO_REUSEADDR SO_BROADCAST SO_KEEPALIVE SO_LINGER`), `read write` on socket
- `recv/send` flags: `MSG_PEEK MSG_WAITALL MSG_OOB MSG_DONTWAIT MSG_DONTROUTE MSG_NOSIGNAL`
- Helpers: `perror bzero memset memcpy strlen printf fgets malloc`
- App protocol: command + param text line, message-type `enum`/`#define` + `switch`, length-prefix framing, simple FSM
- Errno: `EINTR EAGAIN EWOULDBLOCK ECONNRESET ECONNREFUSED ECONNABORTED ETIMEDOUT EHOSTUNREACH ENETUNREACH EMSGSIZE EBADF`

## Lec05 — Concurrent server
- Multi-process: `fork wait waitpid(-1,&stat,WNOHANG) exit`, child `close(listenfd)`, parent `close(connfd)`
- Zombie: `signal(SIGCHLD, sig_chld)` + waitpid WNOHANG loop
- Multi-thread: `pthread_create pthread_detach pthread_self pthread_join`, `pthread_mutex_init/lock/unlock`
- Loop shape: `while(1){ connfd = accept(); fork or pthread_create }`
- Mentioned only (do NOT implement): select/poll, nonblocking, SIGIO, keepalive

## Lec06 — I/O multiplexing
- `select(maxfd+1, &rset, &wset, &eset, struct timeval*)` + `FD_ZERO FD_SET FD_CLR FD_ISSET FD_SETSIZE`
- `poll(struct pollfd[], nfds, timeout)` + `POLLIN POLLOUT POLLPRI POLLERR POLLHUP POLLNVAL POLLRDNORM POLLWRNORM POLLRDBAND POLLWRBAND`
- Pattern: `int client[FD_SETSIZE]` (`-1` = free), `maxfd`, listen fd + client fds in one set; `receiveData / sendData / processData` helpers
- Return: ready count, 0 = timeout, -1 = error (`EINTR`)

## Lec07 — Advanced I/O
- Nonblocking: `fcntl(fd, F_GETFL/F_SETFL, flags|O_NONBLOCK)`, `ioctl(fd, FIONBIO, &on)`; check `EWOULDBLOCK/EAGAIN/EINPROGRESS`
- Signal-driven I/O (UDP): `signal(SIGIO, h)`, `fcntl(F_SETOWN, getpid())`, `O_ASYNC|O_NONBLOCK`, `pause`, `sigprocmask sigsuspend sigemptyset sigaddset`; handler only sets flag / recvfrom
- Timeout: `alarm` + `SIGALRM` (connect_timeo), `select` timeout, `SO_RCVTIMEO/SO_SNDTIMEO` (named only)
- Scatter/gather: `readv writev sendmsg recvmsg`, `struct iovec`, `struct msghdr`
- Misc: `getpid`, `F_GETOWN`, `FD_CLOEXEC`
- Named only (do NOT implement): epoll, POSIX AIO, `SIGRTMIN`
