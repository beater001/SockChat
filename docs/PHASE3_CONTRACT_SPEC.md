# SockChat — Đặc tả Hợp đồng Giai đoạn 3 & 4 (TCP Chat, File Transfer & Console UI)

> **Cập nhật:** 09/12/2026  
> **Mục đích:** Chốt bộ interface (`.hpp`) và khung biên dịch (`.cpp` stub) trên `main` để 3 thành viên (**Trọng**, **Long**, **Thịnh**) tách nhánh code song song không xung đột. Toàn bộ tầng nền (`sockchat_net`, `ByteOP`, `Packet`, `TcpPacketIO`, `DiscoveryService`) đã hoàn thiện và chạy test sẵn trên `main`.

---

## 1. Phân công Nhánh & Sở hữu File (Zero Merge Conflict)

| Thành viên | Nhánh Git | Chỉ sửa các file sau | Hợp đồng cần đọc |
| :--- | :--- | :--- | :--- |
| **Trọng** | `feat/chat-service` | `src/protocol/chat/ChatPacket.cpp`<br/>`src/protocol/TcpAcceptor.cpp`<br/>`src/protocol/chat/ChatService.cpp`<br/>`tests/test_chat_protocol.cpp`<br/>`tests/test_chat_service.cpp` | `include/protocol/chat/ChatPacket.hpp`<br/>`include/protocol/TcpAcceptor.hpp`<br/>`include/protocol/chat/ChatService.hpp`<br/>`include/protocol/TcpPacketIO.hpp` |
| **Long** | `feat/file-transfer` | `src/protocol/file/FilePacket.cpp`<br/>`src/protocol/file/FileTransferService.cpp`<br/>`tests/test_file_transfer.cpp` | `include/protocol/file/Crc32.hpp`<br/>`include/protocol/file/FilePacket.hpp`<br/>`include/protocol/file/FileTransferService.hpp`<br/>`include/protocol/TcpPacketIO.hpp` |
| **Thịnh** | `feat/cli-console-ui` | `src/ui/ConsoleUI.cpp`<br/>`src/main.cpp`<br/>`README.md` | `include/ui/ConsoleUI.hpp`<br/>`include/protocol/discovery/DiscoveryService.hpp`<br/>`include/protocol/chat/ChatService.hpp`<br/>`include/protocol/file/FileTransferService.hpp`<br/>`include/protocol/TcpAcceptor.hpp` |

> **Quy tắc:** Không sửa file `.hpp` hợp đồng hay tầng nền `src/net/`, `src/protocol/ByteOP.cpp`, `src/protocol/Packet.cpp`, `src/protocol/TcpPacketIO.cpp`, `src/protocol/discovery/` trên nhánh tính năng (nếu bắt buộc phải sửa contract, báo cả nhóm trên `main`).

---

## 2. Đặc tả Wire Format (Header chung `8 bytes`: `'S','C' | 0x01 | Type | PayloadLen BE`)

### A. Gói tin TCP Chat (`include/protocol/chat/ChatPacket.hpp`)

| `PacketType` | Tên lớp | Payload Fields (Big-Endian) | Quy tắc Decode |
| :---: | :--- | :--- | :--- |
| `0x11` | `ChatHelloPacket` | `PeerId(4B)` \| `TcpPort(2B)` \| `Name(2B len + <=32B)` | Fail nếu `peerId == 0`, `name.size() > 32`, hoặc `remaining() != 0` |
| `0x12` | `ChatHelloAckPacket` | `PeerId(4B)` \| `TcpPort(2B)` \| `Name(2B len + <=32B)` | Giống `ChatHelloPacket` |
| `0x10` | `ChatMessagePacket` | `Text(2B len + <=65535B UTF-8)` | Fail nếu thiếu byte hoặc `remaining() != 0` |
| `0x13` | `ChatByePacket` | *(Rỗng — 0 byte)* | Trả `true` khi `remaining() == 0` |

### B. Gói tin TCP File Transfer (`include/protocol/file/FilePacket.hpp`)

| `PacketType` | Tên lớp | Payload Fields (Big-Endian) | Quy tắc Decode |
| :---: | :--- | :--- | :--- |
| `0x20` | `FileMetaPacket` | `TransferId(8B)` \| `FileSize(8B)` \| `SenderPeerId(4B)` \| `SenderName(<=32B)` \| `FileName(<=512B)` | Fail nếu `transferId == 0`, `fileName.empty()`, hoặc `remaining() != 0` |
| `0x21` | `FileChunkPacket` | `TransferId(8B)` \| `Offset(8B)` \| `DataLen(4B)` \| `RawBytes(DataLen)` | `DataLen <= MAX_FILE_CHUNK_SIZE (64 KB)` và `remaining() == 0` |
| `0x23` | `FileEndPacket` | `TransferId(8B)` \| `TotalBytes(8B)` \| `Crc32(4B)` | `remaining() == 0` |
| `0x24` | `FileCancelPacket` | `TransferId(8B)` | `remaining() == 0` |
| `0x22` | `FileAckPacket` | `TransferId(8B)` \| `Status(1B)` \| `Message(<=256B)` | `Status <= Cancelled (0x04)` và `remaining() == 0` |

---

## 3. Tóm tắt Hoạt động & Giá trị Trả về Từng Hàm

### A. Trọng (`TcpAcceptor` + `ChatService`)
- `TcpPacketIO` đã có sẵn: dùng **`sendPacket(sock, pkt)`** và **`recvPacket(sock, hdr, payload, running, timeoutMs)`** (không dùng `setRecvTimeoutMs`).
- `TcpAcceptor::start(listener, callbacks)` → `bool`: trả `false` nếu socket không hợp lệ hoặc đang chạy; chạy `acceptLoop()` dùng `listener_.waitReadable(200)` → `acceptClient()` → tạo 1 thread **`TCP receiver (one per connection)`** chạy `dispatchConnection()`.
- `TcpAcceptor::dispatchConnection(sock, remoteIp)`: gọi `recvPacket(..., 5000)` đọc gói đầu; `ChatHello` → gọi `onChatConnection`; `FileMeta` → gọi `onFileConnection`; gói khác → đóng socket.
- `ChatService::openChat(peer)` → `ChatOpenResult`:
  - Kiểm tra `peer` hợp lệ (`peerId != 0`, `!ip.empty()`, `tcpPort != 0`).
  - Nếu đã có `activeSock` hợp lệ → tái sử dụng (`reusedConnection = true`). Ngược lại gọi `TcpSocket::connectTo(addr, handshakeTimeoutMs)` → gửi `ChatHello` → chờ `ChatHelloAck` → tạo receiver thread riêng.
  - Đặt `currentPartnerId_ = peer.peerId`, trích xuất đúng `unreadCount` dòng cuối trong `history` vào `unreadMessages`, đặt `unreadCount = 0`.
- `ChatService::handleAcceptedChatConnection(sock, remoteIp, hello)`: gửi `ChatHelloAck`; cập nhật `ChatSession`; lặp `recvPacket` xử lý `ChatMessage` (lưu `history`, tăng `unreadCount` nếu khác `currentPartnerId_`) và `ChatBye`. Khi thoát chỉ xóa `activeSock` nếu `session->activeSock == sock`.
- `ChatService::sendMessage(text, outError)` → `bool`: khóa `sendMutex` ngoài `sessionsMutex_`, gửi `ChatMessagePacket`; lỗi thì đóng socket, reset `currentPartnerId_`, ghi `outError`, trả `false`.
- `ChatService::leaveCurrentChat(outPartnerName)` → `bool`: gửi `ChatBye`, `shutdownSocket()` + `closeSocket()`, reset `currentPartnerId_`.
- `ChatService::handlePeerOffline(peerId)`: đóng `activeSock` (nếu có); nếu đang chat với `peerId` thì xóa `currentPartnerId_` và gọi `onPartnerEvent(..., true)`.

### B. Long (`FileTransferService`)
- `FileTransferService::sendFileAsync(target, rawPath, outError)` → `bool`:
  - Validate `target.ip`, `target.tcpPort != 0`, file tồn tại & là regular file & mở đọc được (cho phép file 0 byte). Sai thì ghi `outError` và trả `false`.
  - Tạo thread **`File sender (one per transfer)`**, đăng ký socket vào `activeSocks_`, kết nối TCP riêng (`connectTimeoutMs`), gửi `FileMeta` → `onSendStarted` → lặp đọc chunk `config_.chunkSize` (32 KB) gửi `FileChunk` + cập nhật `Crc32` + gọi `onSendProgress` ở `25%`, `50%`, `75%` → gửi `FileEnd` → chờ `FileAck` (`ackTimeoutMs`) → `onSendCompleted` hoặc `onSendFailed`. Nếu lỗi đọc file hoặc `beginShutdown()` → gửi `FileCancel`.
- `FileTransferService::handleAcceptedFileConnection(sock, remoteIp, meta)`:
  - Lọc tên qua `sanitizeFileName()`, tạo thư mục `downloadsDir`, tìm tên không trùng (`name (1).ext`), mở `<finalPath>.part`.
  - Lặp `recvPacket`: nhận `FileChunk` kiểm tra `transferId`, `offset == receivedBytes`, `receivedBytes + len <= fileSize`, ghi `.part` + cập nhật `Crc32`. Nhận `FileEnd`: kiểm tra `receivedBytes == meta.fileSize == end.totalBytes` và `crc == end.crc32` → đóng stream → `fs::rename(.part, final)` → gửi `FileAck(Ok)` → `onFileReceived`.
  - Mọi lỗi (rớt mạng, timeout, sai size/CRC, `FileCancel`, `running_ == false`) → đóng file, **xóa ngay `.part`**, gửi `FileAck` lỗi, gọi `onReceiveFailed`.

### C. Thịnh (`ConsoleUI` + `src/main.cpp`)
- `ConsoleUI::printLine(line)` & `printSubmittedLine(formattedLine)`: khóa `uiMutex_`, nếu TTY in `"\r\033[K" + line + "\n> " + inputBuffer_`; nếu non-TTY in `line + "\n"`.
- `ConsoleUI::readLine(outLine, running)` → `bool`:
  - Non-TTY: `std::getline` (kiểm tra `running`).
  - Linux TTY: `termios` (`~(ICANON | ECHO)`) + `poll(STDIN_FILENO, 50ms)`, UTF-8 Backspace, nuốt arrow ESC sequences, `Ctrl+D`, kiểm tra `running`.
  - Windows TTY: `SetConsoleOutputCP(CP_UTF8)` + `ENABLE_VIRTUAL_TERMINAL_PROCESSING`, `_kbhit()` + `_getwch()` (chuyển UTF-16 sang UTF-8).
- `src/main.cpp`: parse `--name`, `--port` (auto `5000..5030`), `--udp-port` (`45454`), `--broadcast` (`255.255.255.255`), `--downloads` (`downloads`); bắt `SIGINT`/`SetConsoleCtrlHandler`; xử lý đủ 8 lệnh `/list`, `/chat <name|number>`, `<text>`, `/send <file>` (hỗ trợ `"..."`), `/leave`, `/status <online|away>`, `/help`, `/quit`; tắt đúng thứ tự `DiscoveryService::stop()` → `ChatService::beginShutdown()` → `FileTransferService::beginShutdown()` → `TcpAcceptor::stop()` → `ChatService::stop()` → `FileTransferService::stop()`.

---

## 4. Lệnh Biên dịch & Kiểm thử

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```
