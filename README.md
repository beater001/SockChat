# SockChat — LAN Chat & File Sharing (Command-Line)

A lightweight, terminal-based messaging and file-sharing utility designed for local area networks (LAN/Wi-Fi). Built from scratch in **C++17** using native **POSIX / Winsock Socket APIs** without high-level networking frameworks, demonstrating low-level network programming across both **UDP** and **TCP** protocols.

## Key Features
* **Peer Discovery (UDP):** Automatically broadcasts presence (`online` / `away`) every 3 seconds, broadcasts `offline` once on clean shutdown, sends directed subnet broadcasts across active IPv4 adapters (so multi-homed Windows/Linux hosts work reliably), and expires inactive peers after 10 seconds.
* **Real-Time Messaging (TCP):** Reliable framed packet communication with unread message tracking and automatic replay when switching chat sessions.
* **File Transfer (TCP):** Dedicated asynchronous TCP stream per file transfer (32 KB chunks, exclusive `.part` staging file, and **CRC32** integrity verification) so chatting never blocks while sending large files.
* **Non-Breaking Console UI:** Raw terminal input + ANSI line redraw (`\r\033[K`) preserves partially typed UTF-8 text whenever incoming messages or LAN notifications arrive.

## Project Structure
```text
SockChat/
├── include/
│   ├── platform/    # Cross-platform Winsock / POSIX socket wrappers & NetGuard
│   ├── net/         # SockAddr, Socket, TcpSocket, UdpSocket
│   ├── protocol/    # ByteOP, Packet (8-byte header), TcpPacketIO, TcpAcceptor,
│   │                # discovery/, chat/, file/ (Crc32, FilePacket, FileTransferService)
│   └── ui/          # Thread-safe ConsoleUI
├── src/             # Implementation files & main CLI entry point (src/main.cpp)
├── tests/           # Automated unit & integration tests
├── examples/        # Standalone UDP discovery demo (`discovery_demo`)
├── docs/            # Wire-format & architecture specifications
├── CMakeLists.txt
├── LICENSE
└── .gitignore
```

## Build & Run Tests

### Prerequisites
* **C++17** compiler (`GCC >= 9`, `Clang >= 9`, or `MSVC 2019+`) — links `ws2_32` and `iphlpapi` automatically on Windows
* **CMake >= 3.16**

### Build Commands (Linux / macOS / Ninja / MinGW)
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --output-on-failure   # run inside build/ (or: ctest --test-dir build --output-on-failure on CMake >= 3.20)
```

### Build Commands (Windows MSVC multi-config)
```powershell
cmake -S . -B build
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

### CMake Options
| Option | Default | Description |
| :--- | :--- | :--- |
| `SOCKCHAT_BUILD_TESTS` | `ON` | Build and register automated tests under `tests/test_*.cpp` |
| `SOCKCHAT_BUILD_EXAMPLES` | `ON` | Build standalone examples (`discovery_demo`) |
| `SOCKCHAT_SANITIZER` | `NONE` | Sanitizer mode on non-MinGW GCC/Clang: `NONE`, `ASAN`, or `TSAN` |

## CLI Usage

```bash
# Linux / macOS
./build/sockchat --name Thinh

# Windows (MSVC)
.\build\Debug\sockchat.exe --name Thinh
```

### Command-Line Options
| Option | Default | Description |
| :--- | :--- | :--- |
| `--name <name>` | `Anonymous` | Display name advertised on the LAN (UTF-8, max 32 bytes) |
| `--port <tcpPort>` | Auto (`5000..5030`) | TCP port for incoming chat & file connections (`0` lets OS pick an ephemeral port) |
| `--udp-port <udpPort>` | `45454` | UDP port used for LAN peer discovery |
| `--broadcast <ip>` | `255.255.255.255` | IPv4 broadcast address (auto-broadcasts across all active IPv4 subnets when left at `255.255.255.255`) |
| `--downloads <dir>` | `downloads` | Folder where incoming files are saved |
| `--help`, `-h` | — | Print CLI usage and exit |

### Windows LAN Troubleshooting
* Allow inbound **UDP `45454`** (and your TCP port, default `5000..5030`) in **Windows Defender Firewall** — especially when the network profile is set to *Public*.
* When using the default `--broadcast 255.255.255.255`, SockChat enumerates active IPv4 adapters via `GetAdaptersAddresses` and sends directed subnet broadcasts on each adapter (Wi-Fi, Ethernet, etc.), avoiding issues caused by VPN/WSL/Hyper-V/VMware virtual adapters.

### Interactive Commands
| Command | Description |
| :--- | :--- |
| `/list` | List all currently discovered peers (`1..N`) with IP, TCP port, and status |
| `/chat <name\|number>` | Open or switch active chat to a peer by name or `/list` index |
| `<text>` | Send a text message (max `65535` bytes) to the current active chat partner |
| `/send <file>` | Send a file asynchronously to the current chat partner (supports quoted paths `"..."`) |
| `/leave` | Leave the current chat session cleanly |
| `/status <online\|away>` | Change and immediately broadcast your presence status |
| `/help` | Show available interactive commands |
| `/quit` | Broadcast `offline`, close all active sessions cleanly, and exit |

### Running Multiple Instances on One Machine
Open two terminals on the same machine — `sockchat` automatically picks distinct free TCP ports (`5000`, `5001`, ...) while sharing the UDP discovery port:
```bash
# Terminal 1
./build/sockchat --name Thinh

# Terminal 2
./build/sockchat --name Long
```
