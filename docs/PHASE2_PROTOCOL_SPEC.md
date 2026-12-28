# SockChat — Đặc tả Thiết kế & Cập nhật Khung Giai đoạn 2 (Protocol & UDP Discovery)

> **Cập nhật:** 30/11/2026  
> **Phạm vi:** Chuẩn hóa giao thức nhị phân (`ByteOP`, `Packet`, `DiscoveryPacket`) và định hướng triển khai `UDP Discovery` (chuẩn bị sẵn nền cho `TCP Chat` & `File Transfer` ở Giai đoạn 3).  
> **Deadline tổng Giai đoạn 2:** **Tối Thứ 5 — 03/12/2026**

---

## 1. Tầm nhìn Kiến trúc (Giai đoạn 2 → Giai đoạn 3)

Để cả nhóm có thể **code song song không chờ nhau** và **không phải đập đi viết lại** khi mở rộng sang TCP Chat & File Transfer, tầng giao thức được thiết kế theo **3 lớp độc lập**:

```mermaid
flowchart TD
    A["Tầng 3: Service / Ứng dụng<br/>DiscoveryService (UDP) | ChatSession & FileTransfer (TCP)"]
    B["Tầng 2: Protocol Framing<br/>Packet (Header 8B) + DiscoveryPacket / ChatPacket / FilePacket"]
    C["Tầng 1: Binary Serialization<br/>ByteWrite / ByteRead (Big-Endian, Bounds Check)"]
    D["Tầng 0: Network Wrapper (Đã xong ở GĐ 1)<br/>UdpSocket / TcpSocket / SockAddr / NetPlatform"]

    A --> B
    B --> C
    A --> D
```

### Tại sao lại thiết kế như vậy?
1. **Tách biệt tầng `protocol` khỏi hệ điều hành (OS-independent API):** `ByteRead`/`ByteWrite` chuẩn hóa Big-Endian (dùng `htons`/`htonl`/`ntohs`/`ntohl` cho 16/32-bit và ghép 2×32-bit cho 64-bit) → dễ viết unit test, chạy giống hệt nhau trên Windows và Linux.
2. **Một khung `Packet` dùng chung cho cả UDP lẫn TCP:**
   - **Với UDP (GĐ 2):** Nhận trọn 1 datagram → `decodeHeader` → kiểm tra `remaining() == payloadLength` → `decodePayload`.
   - **Với TCP (GĐ 3):** Vì TCP là byte-stream (dễ dính/tách gói), chỉ cần `recvPacket()` đọc 8 byte header → `decodeHeader` để biết `payloadLength` → đọc đúng `payloadLength` byte → `decodePayload`.
3. **Contract-first (Chốt Header trước):** Khi 3 file header đã chốt, Long, Trọng và Thịnh làm song song trên 3 nhánh riêng; Thịnh có thể viết khung `DiscoveryService` ngay bằng mock/stub rồi ghép vào sau.

---

## 2. Tóm tắt các thay đổi so với khung tạm ban đầu

| File | Thay đổi chính | Lý do |
| :--- | :--- | :--- |
| `include/protocol/ByteOP.hpp` | Thêm `#pragma once`, thêm `public:`, sửa typo `read8yte` → `readBytes`, bỏ `const` ở tham số out của `ByteRead`, đổi kiểu trả về `ByteRead` từ `void` → `bool`. | Khung cũ không biên dịch được, không ghi được dữ liệu đầu ra và không báo lỗi khi gói tin bị cắt cụt. |
| `include/protocol/ByteOP.hpp` | Đổi `ByteRead` sang non-owning pointer (`data_`, `size_`, `offset_`), thêm constructor, `remaining()`, `skip()`, `offset()`, `writeU64`/`readU64`, `readString`/`writeString` (uint16 length-prefixed), và getter `buffer()`/`data()`/`size()` ở `ByteWrite`. | Tránh copy thừa khi nhận buffer từ `UdpSocket::recvFrom`, theo dõi vị trí đọc, kiểm tra biên an toàn (kèm rollback `offset_` khi đọc lỗi) và hỗ trợ kích thước 64-bit cho truyền file. |
| `include/protocol/Packet.hpp` | Định nghĩa rõ `PROTOCOL_MAGIC`, `PROTOCOL_VERSION`, `PACKET_HEADER_SIZE`, `MAX_PACKET_PAYLOAD_SIZE`, `enum class PacketType`, `struct PacketHeader`, `Packet::serialize()` và `Packet::serializeTo()`. | Chặn gói rác/giả mạo gây tràn RAM (`MAX_PACKET_PAYLOAD_SIZE`), tự động tính `PayloadLength` tránh lệch byte, và chừa sẵn mã `PacketType` cho TCP Chat/File. |
| `include/protocol/discovery/DiscoveryPacket.hpp` | Kế thừa `Packet`, dùng `writeString`/`readString` (tối đa `DISCOVERY_NAME_SIZE = 32` byte), nâng `PeerId` từ `uint16_t` (2B) → `uint32_t` (4B), thêm `enum class PeerStatus` (`Offline`, `Online`, `Away`) và `DEFAULT_DISCOVERY_PORT`. | Giảm rủi ro trùng `PeerId` khi chạy nhiều máy/instance; hỗ trợ trạng thái `Away` và gửi gói `Offline` khi thoát app để xóa peer tức thì. |
| `src/net/UdpSocket.cpp` *(đã hoàn thành)* | Trong `bindAddr()`: đổi mã lỗi khi `!isValid()` thành `NET_ERR_BADF` và thêm kiểm tra `!addr.isValid()`. | Đồng bộ quy ước báo lỗi với các hàm khác trong `Socket`/`TcpSocket`/`UdpSocket`. |
| `CMakeLists.txt` *(đã hoàn thành)* | Dùng `file(GLOB ... CONFIGURE_DEPENDS)` dưới cờ `SOCKCHAT_BUILD_TESTS` và `tests/` đã được track trong repo. | Tránh lỗi configure CMake khi bật/tắt test. |

---

## 3. Đặc tả Định dạng Nhị phân (Wire Format)

### Quy ước chung
- **Buffer trong RAM:** Mọi hàm đọc/ghi thao tác trên bộ nhớ (`std::vector<std::uint8_t>` / `const std::uint8_t*`), **không phải file trên ổ cứng**.
- **Byte Order:** Tất cả trường số nguyên nhiều byte (`PayloadLength`, `TcpPort`, `PeerId`, `uint16`/`uint32`/`uint64`) bắt buộc dùng **Big-Endian (Network Byte Order)**.
- **Cổng UDP Discovery mặc định:** `45454`.

### A. Packet Header chung — cố định `8 bytes`

| Offset | Kích thước | Trường | Kiểu | Giá trị / Ghi chú |
| :---: | :---: | :--- | :--- | :--- |
| `0` | 2 B | `Magic` | `uint8[2]` | `'S'` (`0x53`), `'C'` (`0x43`) — nhận diện gói SockChat |
| `2` | 1 B | `Version` | `uint8` | `0x01` |
| `3` | 1 B | `Type` | `uint8` | `PacketType` (`0x01` = Discovery; `0x10+` = TCP Chat/File) |
| `4` | 4 B | `PayloadLength` | `uint32` (BE) | Số byte của phần Payload theo sau (`<= MAX_PACKET_PAYLOAD_SIZE`) |

### B. Discovery Payload — biến thiên `9–41 bytes` (Tổng gói UDP = `17–49 bytes`)

| Offset | Kích thước | Trường | Kiểu | Ghi chú |
| :---: | :---: | :--- | :--- | :--- |
| `0` | `2 + N` B (`N <= 32`) | `Name` | `uint16` (BE) + `char[N]` | Độ dài 2B (`uint16_t`) theo sau bởi tối đa 32 byte UTF-8 tên hiển thị (không padding `\0`) |
| `2 + N` | 2 B | `TcpPort` | `uint16` (BE) | Cổng TCP mà peer đang mở để nhận kết nối chat/file |
| `4 + N` | 1 B | `Status` | `uint8` | `PeerStatus` (`0x00` = Offline, `0x01` = Online, `0x02` = Away) |
| `5 + N` | 4 B | `PeerId` | `uint32` (BE) | ID ngẫu nhiên sinh khi khởi chạy app (`std::random_device` + `mt19937`) để lọc gói tự gửi và phân biệt nhiều instance |

---

## 4. Interface / Struct Hoàn thiện

### 4.1. `include/protocol/ByteOP.hpp` *(Phụ trách: Long)*

```cpp
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class ByteRead {
public:
  ByteRead(const void *data, std::size_t size) noexcept;
  explicit ByteRead(const std::vector<std::uint8_t> &buf) noexcept;

  bool readU8(std::uint8_t &out);
  bool readU16(std::uint16_t &out);
  bool readU32(std::uint32_t &out);
  bool readU64(std::uint64_t &out);
  bool readBytes(void *out, std::size_t len);
  bool readString(std::string &out,
                  std::size_t maxLen = 65535u); // uint16_t length-prefixed

  bool skip(std::size_t len);
  std::size_t offset() const noexcept;
  std::size_t remaining() const noexcept;

private:
  const std::uint8_t *data_ = nullptr;
  std::size_t size_ = 0;
  std::size_t offset_ = 0;
};

class ByteWrite {
public:
  void writeU8(std::uint8_t value);
  void writeU16(std::uint16_t value);
  void writeU32(std::uint32_t value);
  void writeU64(std::uint64_t value);
  void writeBytes(const void *data, std::size_t len);
  void writeString(const std::string &str); // uint16_t length-prefixed (clamped to 65535)

  void reserve(std::size_t capacity);
  void clear() noexcept;
  const std::vector<std::uint8_t> &buffer() const noexcept;
  const std::uint8_t *data() const noexcept;
  std::size_t size() const noexcept;

private:
  std::vector<std::uint8_t> data_;
};
```

> **Lưu ý khi cài đặt (`src/protocol/ByteOP.cpp`):**
> - Mọi hàm `read*` phải kiểm tra `if (remaining() < needed) return false;` trước khi đọc (tránh tràn bộ đệm); `readString` và `readU64` rollback `offset_` về vị trí cũ nếu đọc dở dang thất bại.
> - `writeU16`/`writeU32` dùng `htons`/`htonl`; `writeU64`/`readU64` tách 32-bit cao/thấp qua `writeU32`/`readU32` bằng dịch bit (`>> 32`, `<< 32`) để độc lập hoàn toàn giữa Winsock và POSIX.
> - `writeString` ghi độ dài `uint16_t` (cắt tối đa 65535 byte) rồi dữ liệu chuỗi; `readString(out, maxLen)` từ chối nếu độ dài vượt quá `maxLen` hoặc `remaining()`.

---

### 4.2. `include/protocol/Packet.hpp` *(Phụ trách: Trọng)*

```cpp
#pragma once
#include "protocol/ByteOP.hpp"
#include <cstddef>
#include <cstdint>
#include <vector>

inline constexpr std::uint8_t PROTOCOL_MAGIC_0 = 'S';
inline constexpr std::uint8_t PROTOCOL_MAGIC_1 = 'C';
inline constexpr std::uint8_t PROTOCOL_VERSION = 0x01;
inline constexpr std::size_t PACKET_HEADER_SIZE = 8;
inline constexpr std::uint32_t MAX_PACKET_PAYLOAD_SIZE = 1024 * 1024; // 1 MB

enum class PacketType : std::uint8_t {
  Discovery = 0x01,
  ChatMessage = 0x10,
  ChatHello = 0x11,
  ChatHelloAck = 0x12,
  ChatBye = 0x13,
  FileMeta = 0x20,
  FileChunk = 0x21,
  FileAck = 0x22,
  FileEnd = 0x23,
  FileCancel = 0x24,
};

struct PacketHeader {
  std::uint8_t version = PROTOCOL_VERSION;
  PacketType type = PacketType::Discovery;
  std::uint32_t payloadLength = 0;
};

class Packet {
public:
  virtual ~Packet() = default;

  virtual PacketType getType() const noexcept = 0;
  virtual void encodePayload(ByteWrite &out) const = 0;
  virtual bool decodePayload(ByteRead &in) = 0;

  bool serializeTo(std::vector<std::uint8_t> &outBuf) const;
  std::vector<std::uint8_t> serialize() const;

  static void encodeHeader(ByteWrite &out, PacketType type,
                           std::uint32_t payloadLength);
  static bool decodeHeader(ByteRead &in, PacketHeader &outHeader);
  static bool isValidPacketType(std::uint8_t raw) noexcept;
};
```

> **Lưu ý khi cài đặt (`src/protocol/Packet.cpp`):**
> - `serializeTo()`: gọi `encodePayload(payloadBuf)` → nếu `payloadBuf.size() > MAX_PACKET_PAYLOAD_SIZE` trả `false` → gọi `encodeHeader` → ghép payload → trả `true`. `serialize()` trả về vector rỗng nếu `serializeTo()` thất bại (mọi nơi gọi cần kiểm tra rỗng).
> - `decodeHeader()`: kiểm tra đủ 8 byte, `magic0 == 'S' && magic1 == 'C'`, `version == PROTOCOL_VERSION`, `isValidPacketType(type)`, `payloadLength <= MAX_PACKET_PAYLOAD_SIZE`.

---

### 4.3. `include/protocol/discovery/DiscoveryPacket.hpp` *(Phụ trách: Trọng)*

```cpp
#pragma once
#include "protocol/Packet.hpp"
#include <cstddef>
#include <cstdint>
#include <string>

inline constexpr std::size_t DISCOVERY_NAME_SIZE = 32;
inline constexpr std::size_t DISCOVERY_PAYLOAD_MIN_SIZE = 9;
inline constexpr std::size_t DISCOVERY_PAYLOAD_MAX_SIZE =
    2 + DISCOVERY_NAME_SIZE + 2 + 1 + 4; // 41 bytes
inline constexpr std::size_t DISCOVERY_PACKET_MAX_SIZE =
    PACKET_HEADER_SIZE + DISCOVERY_PAYLOAD_MAX_SIZE; // 49 bytes
inline constexpr std::uint16_t DEFAULT_DISCOVERY_PORT = 45454;

enum class PeerStatus : std::uint8_t {
  Offline = 0x00,
  Online = 0x01,
  Away = 0x02,
};

// Wire format Payload (9-41B):
// Name(2B len + <=32B) | TcpPort(2B, BE) | Status(1B) | PeerId(4B, BE)
class DiscoveryPacket : public Packet {
public:
  std::string name;
  std::uint16_t tcpPort = 0;
  PeerStatus status = PeerStatus::Online;
  std::uint32_t peerId = 0;

  PacketType getType() const noexcept override { return PacketType::Discovery; }
  void encodePayload(ByteWrite &out) const override;
  bool decodePayload(ByteRead &in) override;
};
```

> **Lưu ý khi cài đặt (`src/protocol/discovery/DiscoveryPacket.cpp`):**
> - Ghi và đọc **đúng thứ tự**: `name (2B len + <=32B)` → `tcpPort (2B)` → `status (1B)` → `peerId (4B)`.
> - Trong `decodePayload`: validate `name` không dài quá `DISCOVERY_NAME_SIZE`, `status` là `Offline`, `Online`, hoặc `Away`; nếu bất kỳ lệnh `read*` nào trả `false` thì trả `false` ngay.

---

### 4.4. Định hướng `DiscoveryService` *(Phụ trách: Thịnh)*

- **Thông tin lưu cho mỗi peer (`PeerInfo`):** `peerId`, `name`, `ip` (lấy từ `SockAddr` của `UdpSocket::recvFrom`), `tcpPort`, `status`, `lastSeen` (`std::chrono::steady_clock::time_point`).
- **Cơ chế vận hành:**
  - Dùng `UdpSocket` riêng cho **Listen** (`createListener(port)` + `setRecvTimeoutMs(500)`) và **Send** (`openSocket(AF_INET)` + `setBroadcast(true)`).
  - Cho phép cấu hình địa chỉ broadcast (mặc định `255.255.255.255`, có thể đổi sang directed broadcast như `192.168.1.255` nếu Windows có nhiều card mạng ảo).
  - Gửi gói `Online` định kỳ mỗi **3 giây**; khi `stop()` gửi 1 gói `Offline` để các máy khác xóa ngay.
  - Quét xóa các peer quá **10 giây** không nhận tín hiệu (dùng `steady_clock` + `condition_variable::wait_for` để dừng luồng tức thì khi tắt app).
  - Bảo vệ bảng peer (`std::unordered_map<uint32_t, PeerInfo>`) bằng `std::mutex`, bỏ qua mọi gói có `pkt.peerId == localPeerId_`.

---

## 5. Phân công & Mốc bàn giao (Gối đầu tránh nghẽn)

| Thành viên | Nhánh gợi ý | Nhiệm vụ cụ thể | Mốc hoàn thành |
| :--- | :--- | :--- | :---: |
| **Long** | `feat/byte-op` | Cài đặt `src/protocol/ByteOP.cpp` + viết test nhỏ kiểm tra đọc/ghi U8/U16/U32/U64/FixedString/String & case tràn biên. | **Tối T3 (01/12)** |
| **Trọng** | `feat/packet` | Cài đặt `src/protocol/Packet.cpp` & `src/protocol/discovery/DiscoveryPacket.cpp` + test round-trip `serialize()` → `decodeHeader()` → `decodePayload()`. | **Tối T4 (02/12)** |
| **Thịnh** | `feat/discovery` | Cài đặt `DiscoveryService` (code song song từ T3), ghép với `ByteOP` + `Packet`, test phát hiện peer giữa nhiều instance / nhiều máy trên LAN. | **Tối T5 (03/12)** |

> **Quy tắc Git nhóm:** Mỗi người tách nhánh mới từ `main` sau khi bộ header chuẩn này được push lên, không code trực tiếp lên `main` và nhớ `git pull origin main` trước khi tạo nhánh để tránh lặp lại xung đột/trùng code như Giai đoạn 1.
