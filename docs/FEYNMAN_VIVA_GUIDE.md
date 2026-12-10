# Cẩm nang Vấn đáp SockChat (Phương pháp Feynman)

Tài liệu này giải thích **toàn bộ cơ chế hoạt động và quy tắc giao tiếp** của hệ thống **SockChat** theo cách trực quan nhất để cả 3 thành viên (**Thịnh, Trọng, Long**) nhìn vào là nắm được luồng chạy và tự tin trả lời/sửa code trực tiếp trước giảng viên vào ngày **20/12**.

---

## 1. Hiểu toàn bộ hệ thống trong 60 giây (Ẩn dụ "Dãy trọ không có quản lý")

Hãy tưởng tượng mạng LAN/Wi-Fi lớp học là **một dãy hành lang ký túc xá**. Hệ thống của nhóm **không có máy chủ trung tâm (Peer-to-Peer / P2P)** — nghĩa là mỗi máy khi bật `sockchat` vừa đóng vai **Client** (đi gọi người khác), vừa đóng vai **Server** (mở cửa đón người khác gọi tới):

1. **Loa phóng thanh hành lang (`UDP Broadcast` — cổng `45454` — `DiscoveryService`)**:
   - Cứ **3 giây/lần**, mỗi phòng cầm loa hét vang khắp hành lang: *"Tôi là Thịnh, mã số 407009, phòng TCP số 5000, đang Online!"*.
   - Ai nghe thấy thì ghi vào **Sổ điểm danh (`peers_`)**. Nếu quá **10 giây** không nghe ai lên tiếng (rớt mạng/sập nguồn) hoặc người đó hét *"Tôi Offline đây!"* trước khi tắt máy, cả dãy tự gạch tên người đó khỏi sổ.
   - **Tại sao dùng UDP?** Vì UDP phát 1 gói là cả mạng LAN cùng nghe thấy ngay mà không cần kết nối từng máy; lỡ rớt 1 gói cũng không sao vì 3 giây sau đã có gói mới.
2. **Phong bì thư tiêu chuẩn 8 byte (`Packet Header` + `ByteOP`)**:
   - Mọi gói tin (dù đi qua UDP hay TCP) đều phải bỏ vào một phong bì có phần đầu cố định **8 byte**: `['S','C' | Version 1 | Loại thư | Độ dài ruột thư (4 byte)]`.
   - **Tại sao bắt buộc có 8 byte này?** Vì **TCP giống như ống nước chảy liên tục** (không có vách ngăn giữa các lần gửi — gọi là *byte-stream*). Đọc đúng 8 byte đầu giúp bên nhận biết chính xác cần hứng bao nhiêu byte tiếp theo để cắt đúng 1 gói tin, không bao giờ bị dính gói hay thiếu byte.
3. **Lễ tân trực cửa phòng TCP (`TcpAcceptor` — 1 cổng duy nhất, ví dụ `5000`)**:
   - Mỗi máy chỉ mở **1 cổng TCP duy nhất** cho cả Chat lẫn Gửi File. Khi có khách gõ cửa cổng `5000`, anh lễ tân `TcpAcceptor` mở cửa và yêu cầu khách đưa **phong bì đầu tiên trong vòng 5 giây**:
     - Nếu phong bì ghi `ChatHello (0x11)` → chuyển máy cho bộ phận **`ChatService`**.
     - Nếu phong bì ghi `FileMeta (0x20)` → chuyển máy cho bộ phận **`FileTransferService`**.
     - Gói lạ hoặc im lặng quá 5 giây → cúp máy ngay để chống treo tài nguyên.
4. **Đường dây điện thoại nói chuyện (`ChatService` — giữ kết nối TCP lâu dài)**:
   - Hai bên trao đổi danh thiếp `ChatHello` ↔ `ChatHelloAck`, rồi cứ thế gửi `ChatMessage` qua lại trên đường dây đó. Nếu có người thứ 3 nhắn tới khi bạn đang bận nói chuyện với người khác, tin nhắn được cất vào hộp thư chưa đọc (`unreadCount`) và phát lại khi bạn chuyển `/chat` sang họ.
5. **Xe tải chở hàng chạy làn riêng (`FileTransferService` — mở kết nối TCP mới cho mỗi file)**:
   - Mỗi lần gõ `/send`, app mở **một kết nối TCP riêng và một luồng riêng** chỉ để chở file đó (cắt nhỏ từng khúc **32 KB**). Nhờ chạy làn riêng nên dù bạn gửi file nặng vài trăm MB, khung chat chữ vẫn nhắn tin mượt tức thì, không bị nghẽn (*Head-of-Line Blocking*). Bên nhận lưu tạm vào file `.part`, kiểm tra khớp đủ số byte và mã vân tay **CRC32** rồi mới đổi thành tên file thật (lỗi giữa chừng là xóa sạch `.part` ngay).
6. **Bảng phấn thông minh (`ConsoleUI`)**:
   - Lưu từng phím bạn đang gõ vào bộ đệm `inputBuffer_`. Hễ có tin nhắn mới nhảy vào, nó xóa tạm dòng đang gõ (`\r\033[K`), in tin nhắn mới lên trên, rồi vẽ lại nguyên vẹn dòng bạn đang gõ dở ở bên dưới.

---

## 2. Sơ đồ 1: Kiến trúc 4 tầng & Phân công sở hữu trong nhóm

```mermaid
flowchart TD
    subgraph L4["Tầng 4: Giao diện CLI và Điều phối - Phụ trách: Thịnh"]
        MAIN["main.cpp - Đọc cờ CLI, nối Callback, xử lý 8 lệnh, tắt 6 bước"]
        UI["ConsoleUI - Đọc phím Raw Mode UTF-8 và vẽ lại dòng ANSI"]
    end

    subgraph L3["Tầng 3: Dịch vụ đa luồng - Thịnh, Trọng, Long"]
        DISC["DiscoveryService - UDP Broadcast 3s và Quét timeout 10s - Thịnh"]
        ACC["TcpAcceptor - Lễ tân đón khách TCP và phân loại gói đầu - Trọng"]
        CHAT["ChatService - Quản lý phiên chat, lịch sử và tin chưa đọc - Trọng"]
        FILE["FileTransferService - Truyền file luồng riêng, .part và CRC32 - Long"]
    end

    subgraph L2["Tầng 2: Đóng khung gói tin Protocol Framing - Trọng và Long"]
        PKT["Packet - Header chung 8 byte: Magic SC, Version 1, Type, PayloadLen"]
        TCPIO["TcpPacketIO - Gửi trọn gói sendPacket và Cắt gói TCP recvPacket"]
        DPKT["DiscoveryPacket - 0x01"]
        CPKT["ChatPacket - 0x10..0x13"]
        FPKT["FilePacket và Crc32 - 0x20..0x24"]
    end

    subgraph L1["Tầng 1: Tuần tự hóa nhị phân - Phụ trách: Long"]
        BYTE["ByteWrite và ByteRead - Chuẩn Big-Endian, chống tràn biên và rollback"]
    end

    subgraph L0["Tầng 0: Socket đa nền tảng - Nền tảng Giai đoạn 1"]
        NET["UdpSocket, TcpSocket, SockAddr, NetPlatform, NetGuard - Winsock và POSIX"]
    end

    MAIN --> UI
    MAIN --> DISC
    MAIN --> ACC
    MAIN --> CHAT
    MAIN --> FILE

    ACC -->|"Gói đầu là ChatHello 0x11"| CHAT
    ACC -->|"Gói đầu là FileMeta 0x20"| FILE
    DISC -->|"onPeerOffline"| CHAT

    DISC --> DPKT
    ACC --> TCPIO
    CHAT --> TCPIO
    CHAT --> CPKT
    FILE --> TCPIO
    FILE --> FPKT

    TCPIO --> PKT
    DPKT --> PKT
    CPKT --> PKT
    FPKT --> PKT
    PKT --> BYTE

    DISC --> NET
    ACC --> NET
    CHAT --> NET
    FILE --> NET
    TCPIO --> NET
```

> [!TIP]
> **Câu hỏi vấn đáp kinh điển:** *"Tại sao nhóm lại tách tầng `ByteOP`/`Packet` riêng không gọi thẳng hàm socket ở trong đó?"*
> **Trả lời:** Để tầng giao thức **độc lập hoàn toàn với hệ điều hành**. `ByteWrite`/`ByteRead` chỉ thao tác trên mảng byte trong RAM theo chuẩn Big-Endian nên chạy giống hệt nhau trên cả Windows lẫn Linux, dùng chung được cho cả UDP lẫn TCP, và có thể viết Unit Test kiểm tra gói tin giả mạo mà không cần mở mạng thật.

---

## 3. Sơ đồ 2: Quy tắc Giao tiếp Nhị phân (Wire Format) & Cách Lễ tân `TcpAcceptor` phân luồng

Mọi dữ liệu truyền trên dây mạng đều tuân theo **Big-Endian (Network Byte Order)** và bắt đầu bằng **8 byte Header**:

```mermaid
flowchart LR
    subgraph HDR["Header cố định 8 Byte cho MỌI gói tin"]
        H1["Byte 0..1: Magic S C - 0x53 0x43"]
        H2["Byte 2: Version - 0x01"]
        H3["Byte 3: PacketType"]
        H4["Byte 4..7: PayloadLength - uint32 Big-Endian, tối đa 1 MB"]
        H1 --> H2 --> H3 --> H4
    end

    H4 --> ROUTE{"Kiểm tra kênh và PacketType"}

    ROUTE -->|"UDP cổng 45454: Type 0x01"| UDP_P["DiscoveryPacket: Name + TcpPort + Status + PeerId"]
    ROUTE -->|"TCP gói mở đầu: Type 0x11"| TCP_C[" TcpAcceptor chuyển socket sang ChatService"]
    ROUTE -->|"TCP gói mở đầu: Type 0x20"| TCP_F["TcpAcceptor chuyển socket sang FileTransferService"]

    TCP_C --> CHAT_FLOW["Trên kết nối Chat: ChatHelloAck 0x12, ChatMessage 0x10, ChatBye 0x13"]
    TCP_F --> FILE_FLOW["Trên kết nối File: FileChunk 0x21, FileEnd 0x23, FileCancel 0x24, FileAck 0x22"]
```

### Bảng tóm tắt toàn bộ 10 mã `PacketType` của hệ thống

| Mã Hex | Tên gói tin | Giao thức | Cấu trúc phần Payload (Ruột thư) | Ý nghĩa quy tắc giao tiếp |
| :---: | :--- | :---: | :--- | :--- |
| `0x01` | `Discovery` | **UDP** | `Name(2B+chuỗi<=32B)` \| `TcpPort(2B)` \| `Status(1B)` \| `PeerId(4B)` | Phát loa điểm danh mỗi 3s (`Online`/`Away`) hoặc báo `Offline` khi thoát. |
| `0x11` | `ChatHello` | **TCP** | `PeerId(4B)` \| `TcpPort(2B)` \| `Name(2B+chuỗi<=32B)` | Gói đầu tiên khi mở chat để xưng danh với `TcpAcceptor`. |
| `0x12` | `ChatHelloAck` | **TCP** | `PeerId(4B)` \| `TcpPort(2B)` \| `Name(2B+chuỗi<=32B)` | Bên nhận đồng ý mở phiên chat và gửi lại danh thiếp của mình. |
| `0x10` | `ChatMessage` | **TCP** | `Text(2B độ dài + chuỗi UTF-8 <= 65535B)` | Tin nhắn văn bản tiếng Việt UTF-8 gửi qua lại. |
| `0x13` | `ChatBye` | **TCP** | *(Rỗng — 0 byte)* | Báo rời phòng lịch sự khi gõ `/leave` hoặc tắt app. |
| `0x20` | `FileMeta` | **TCP** | `TransferId(8B)` \| `FileSize(8B)` \| `SenderId(4B)` \| `SenderName` \| `FileName` | Gói đầu tiên trên kết nối gửi file để báo tên file và kích thước. |
| `0x21` | `FileChunk` | **TCP** | `TransferId(8B)` \| `Offset(8B)` \| `DataLen(4B)` \| `RawBytes` | Một mảnh dữ liệu file (mặc định **32 KB**, tối đa **64 KB**). |
| `0x23` | `FileEnd` | **TCP** | `TransferId(8B)` \| `TotalBytes(8B)` \| `Crc32(4B)` | Báo đã gửi hết dữ liệu kèm tổng số byte và mã kiểm tra **CRC-32**. |
| `0x24` | `FileCancel` | **TCP** | `TransferId(8B)` | Bên gửi báo hủy giữa chừng (lỗi đọc đĩa hoặc tắt app) để bên nhận xóa `.part`. |
| `0x22` | `FileAck` | **TCP** | `TransferId(8B)` \| `Status(1B)` \| `Message(<=256B)` | Bên nhận chốt kết quả (`Ok`, `IoError`, `SizeMismatch`, `CrcMismatch`, `Cancelled`). |

---

## 4. Sơ đồ 3: Luồng hoạt động của UDP Discovery (Tự động tìm nhau trên LAN)

```mermaid
sequenceDiagram
    participant A as Máy Thịnh (PeerId=101, TCP=5000)
    participant LAN as Mạng LAN UDP Broadcast (Cổng 45454)
    participant B as Máy Long (PeerId=202, TCP=5001)

    Note over A: Khởi chạy 2 luồng nền: listenLoop và maintenanceLoop
    A->>LAN: Broadcast Discovery (Name=Thinh, Port=5000, Status=Online, Id=101)
    LAN->>A: Nhận lại gói của chính mình -> Thấy Id==101 nên BỎ QUA
    LAN->>B: Nhận gói từ IP của Thịnh -> Lưu vào Sổ điểm danh, báo [+] Thinh is online

    loop Định kỳ mỗi 3 giây (maintenanceLoop)
        B->>LAN: Broadcast Discovery (Name=Long, Port=5001, Status=Online, Id=202)
        LAN->>A: Cập nhật lastSeen của Long = thời điểm hiện tại
    end

    Note over B: Gõ lệnh /status away
    B->>LAN: Phát ngay Discovery (Status=Away, Id=202)
    LAN->>A: Thấy đổi trạng thái -> Báo [~] Long changed status to away

    alt Trường hợp 1: Long thoát lịch sự bằng /quit hoặc Ctrl+C
        B->>LAN: Phát ngay 1 gói Discovery (Status=Offline, Id=202)
        LAN->>A: Xóa Long ngay lập tức, đóng socket chat với Long và báo [-] Long went offline
    else Trường hợp 2: Máy Long đứt mạng hoặc sập nguồn
        Note over A: Quá 10 giây không thấy gói mới từ Id=202
        A->>A: cleanupExpiredPeers tự xóa Long và báo [-] Long went offline
    end
```

---

## 5. Sơ đồ 4: Luồng TCP Chat, Tái sử dụng kết nối & Phát lại tin chưa đọc (Unread Replay)

```mermaid
sequenceDiagram
    participant T as Máy Thịnh
    participant L_ACC as Máy Long - TcpAcceptor (Cổng 5001)
    participant L_CHAT as Máy Long - ChatService
    participant L_UI as Máy Long - ConsoleUI

    Note over T: Thịnh gõ: /chat Long
    T->>L_ACC: 1. Mở kết nối TCP tới cổng 5001 + Gửi ChatHello (Id=101, Name=Thinh)
    L_ACC->>L_CHAT: 2. Đọc gói đầu thấy 0x11 -> Chuyển giao socket cho ChatService
    L_CHAT-->>T: 3. Lưu activeSock và trả lời ChatHelloAck (Id=202, Name=Long)
    Note over T: Bắt tay xong! Tạo 1 luồng runConnectionLoop chờ nhận tin từ Long

    Note over T: Thịnh gõ: Alo Long ơi!
    T->>L_CHAT: 4. Gửi ChatMessage ("Alo Long ơi!")
    Note over L_CHAT: Long hiện CHƯA chọn chat với Thịnh (currentPartnerId != 101)
    L_CHAT->>L_CHAT: Lưu vào history, tăng unreadCount = 1
    L_CHAT->>L_UI: Báo [*] New message from Thinh (1 unread) (không làm vỡ chữ Long đang gõ)

    Note over L_UI: Long gõ: /chat Thinh
    L_UI->>L_CHAT: openChat(Thinh)
    Note over L_CHAT: Thấy đã có sẵn activeSock hợp lệ -> TÁI SỬ DỤNG luôn (không mở TCP mới!)
    L_CHAT-->>L_UI: Trả về reusedConnection=true + Trích xuất 1 dòng chưa đọc + Reset unreadCount=0
    L_UI->>L_UI: In [*] Switched active chat to Thinh + In lại: [Thinh] Alo Long ơi!

    Note over T: Thịnh gõ: /leave
    T->>L_CHAT: 5. Gửi ChatBye (0x13) rồi đóng socket
    L_CHAT->>L_UI: Reset currentPartnerId=0 và báo [*] Thinh left the chat.
```

---

## 6. Sơ đồ 5: Luồng Truyền File bất đồng bộ (CRC-32 & `.part`) và Tắt hệ thống 6 bước

```mermaid
sequenceDiagram
    participant S as Máy Gửi - FileTransferService (Luồng gửi riêng)
    participant R_ACC as Máy Nhận - TcpAcceptor
    participant R_FILE as Máy Nhận - FileTransferService

    Note over S: Người dùng gõ /send "bao_cao.pdf" (100 KB)
    S->>R_ACC: 1. Mở kết nối TCP MỚI (độc lập hoàn toàn với socket Chat!)
    S->>R_ACC: 2. Gửi FileMeta (TransferId=1, Size=102400, FileName="bao_cao.pdf")
    R_ACC->>R_FILE: 3. Đọc gói đầu thấy 0x20 -> Giao socket cho FileTransferService
    Note over R_FILE: Lọc ký tự độc hại (../), chống trùng tên -> Mở file tạm "downloads/bao_cao.pdf.part"

    loop Đọc từng khúc 32 KB và cộng dồn mã CRC-32
        S->>R_FILE: 4. Gửi FileChunk (Offset, Data <= 32 KB)
        Note over S: Báo tiến độ ở các mốc 25%, 50%, 75%
        Note over R_FILE: Kiểm tra đúng Offset tuần tự -> Ghi vào .part + Cộng dồn CRC-32
    end

    S->>R_FILE: 5. Gửi FileEnd (TotalBytes=102400, Crc32=0xABCD1234)

    alt Khớp đủ số Byte VÀ khớp mã CRC-32
        Note over R_FILE: Đóng file .part -> Đổi tên thành "bao_cao.pdf"
        R_FILE-->>S: 6a. Gửi FileAck (Status = Ok)
        Note over S,R_FILE: Cả 2 bên in thông báo thành công [+]
    else Rớt mạng, sai kích thước, sai CRC-32 hoặc nhận FileCancel
        Note over R_FILE: Đóng và XÓA NGAY file .part (không để lại file rác)
        R_FILE-->>S: 6b. Gửi FileAck (Status = Lỗi tương ứng)
    end
```

### Quy tắc Tắt Hệ thống 6 bước không bao giờ treo luồng (trong `main.cpp`)

```mermaid
flowchart LR
    S1["1. discovery.stop\nPhát gói UDP Offline và dừng 2 luồng UDP"]
    S2["2. chatService.beginShutdown\nGửi ChatBye và ngắt mọi socket chat để đánh thức luồng đọc"]
    S3["3. fileService.beginShutdown\nNgắt mọi socket truyền file đang chạy dở"]
    S4["4. tcpAcceptor.stop\nĐóng cổng lắng nghe và join các luồng nhận kết nối đến"]
    S5["5. chatService.stop\nJoin các luồng nhận tin nhắn chiều gọi đi"]
    S6["6. fileService.stop\nJoin các luồng gửi file chiều gọi đi"]

    S1 --> S2 --> S3 --> S4 --> S5 --> S6
```

> [!IMPORTANT]
> **Tại sao bước 2 & 3 (`beginShutdown`) BẮT BUỘC phải chạy trước bước 4 (`tcpAcceptor.stop`)?**
> Vì các kết nối do đối phương gọi đến đang chạy trên luồng con của `TcpAcceptor`, nhưng bên trong lại đang nằm chờ đọc tin nhắn ở vòng lặp của `ChatService` / `FileTransferService`. Gọi `beginShutdown()` trước sẽ hạ cờ `running_ = false` và đóng socket, làm các luồng đó tỉnh dậy thoát ra ngay lập tức; nhờ vậy khi `tcpAcceptor.stop()` gọi `thread.join()` sẽ không bị đứng chờ vô tận (deadlock)!

---

## 7. Bảng "Phản xạ 5 giây" khi Giảng viên yêu cầu sửa tính năng trực tiếp lúc vấn đáp

| Yêu cầu thay đổi thường gặp của Giảng viên | Sửa ở file nào? | Chỗ cần sửa cụ thể |
| :--- | :--- | :--- |
| **1. Đổi chu kỳ phát UDP (3s → 5s) hoặc thời gian xóa peer mất tín hiệu (10s → 15s)** | [DiscoveryService.hpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/include/protocol/discovery/DiscoveryService.hpp) | Sửa `announceIntervalSec = 3` và `peerTimeoutSec = 10` trong `struct DiscoveryConfig`. |
| **2. Đổi cổng UDP mặc định (`45454`) hoặc giới hạn độ dài tên (`32` byte)** | [DiscoveryPacket.hpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/include/protocol/discovery/DiscoveryPacket.hpp) | Sửa `DEFAULT_DISCOVERY_PORT = 45454` hoặc `DISCOVERY_NAME_SIZE = 32`. |
| **3. Đổi dải cổng TCP tự động dò (`5000..5030` → `6000..6050`)** | [main.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/main.cpp) | Sửa 2 hằng số `AUTO_TCP_PORT_MIN` và `AUTO_TCP_PORT_MAX` ngay đầu file. |
| **4. Đổi kích thước mỗi mảnh cắt khi gửi file (`32 KB` → `16 KB`)** | [FilePacket.hpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/include/protocol/file/FilePacket.hpp) | Sửa `DEFAULT_FILE_CHUNK_SIZE = 32u * 1024u` (lưu ý không vượt quá `MAX_FILE_CHUNK_SIZE`). |
| **5. Đổi mốc báo phần trăm gửi file (`25%, 50%, 75%` → mỗi `10%`)** | [FileTransferService.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/protocol/file/FileTransferService.cpp) | Trong `runSendProtocol()`, đổi `int nextMilestone = 25;` thành `10` và `nextMilestone += 25;` thành `+= 10;`. |
| **6. Thêm một lệnh CLI mới (ví dụ `/whoami` hoặc `/clear` hoặc `/history`)** | [main.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/main.cpp) | Thêm nhánh `else if (cmd == "/whoami")` trong vòng lặp `while (ui.readLine(...))` ở cuối `main()` và cập nhật `buildHelpText()`. |
| **7. Thêm trạng thái mới (ví dụ `/status busy`)** | [DiscoveryPacket.hpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/include/protocol/discovery/DiscoveryPacket.hpp), [DiscoveryPacket.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/protocol/discovery/DiscoveryPacket.cpp), [DiscoveryService.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/protocol/discovery/DiscoveryService.cpp), [main.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/main.cpp) | 1) Thêm `Busy = 0x03` vào `enum class PeerStatus` + `peerStatusToString()`. 2) Cho phép `Busy` trong `DiscoveryPacket::decodePayload()` và `DiscoveryService::setStatus()`. 3) Thêm nhánh `mode == "busy"` trong `handleStatusCommand()` ở `main.cpp`. |
| **8. Thêm trường mới vào tin nhắn Chat (ví dụ `timestamp` 8 byte)** | [ChatPacket.hpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/include/protocol/chat/ChatPacket.hpp), [ChatPacket.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/protocol/chat/ChatPacket.cpp), [ChatService.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/protocol/chat/ChatService.cpp) | 1) Thêm `uint64_t timestamp = 0;` vào `ChatMessagePacket`. 2) Ghi `out.writeU64(timestamp)` trong `encodePayload` và đọc `in.readU64(tmpTs)` trong `decodePayload` (đúng thứ tự!). 3) Gán giờ hiện tại khi gửi ở `ChatService::sendMessage()` và định dạng giờ khi nhận ở `runConnectionLoop()`. |
| **9. Chặn gửi file vượt quá dung lượng tối đa (ví dụ cấm file `> 50 MB`)** | [FileTransferService.cpp](file:///D:/Code/Project/Network_Setup/Socket/Sockchat/SockChat/src/protocol/file/FileTransferService.cpp) | Kiểm tra `fileSize > 50ULL * 1024 * 1024` ở đầu `sendFileAsync()` (chiều gửi) và kiểm tra `meta.fileSize > ...` ở đầu `runReceiveProtocol()` (chiều nhận). |
