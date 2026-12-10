# SockChat — LAN Chat & File Sharing (Command-Line)

A lightweight, terminal-based messaging and file-sharing utility designed for local area networks (LAN/Wi-Fi). Built from scratch in **C++17** using native **POSIX / Winsock Socket APIs** without high-level networking frameworks, demonstrating low-level network programming across both **UDP** and **TCP** protocols.

## Key Features
* **Peer Discovery (UDP):** Automatically broadcasts presence (`online` / `away` / `offline`) every 3 seconds and cleans up inactive peers after 10 seconds.
* **Real-Time Messaging (TCP):** Reliable framed packet communication with unread message tracking and automatic replay when switching chat sessions.
* **File Transfer (TCP):** Dedicated asynchronous TCP stream per file transfer (32 KB chunks, `.part` staging file, and **CRC32** integrity verification) so chatting never blocks while sending large files.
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
├── examples/        # Standalone UDP discovery demo
└── docs/            # Wire-format & architecture specifications
```

## Build & Run Tests

### Prerequisites
* **C++17** compiler (`GCC >= 8`, `Clang >= 8`, or `MSVC 2019+`)
* **CMake >= 3.16**

### Build Commands (Linux / macOS / Windows)
```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## CLI Usage

```bash
# Linux / macOS
./build/sockchat --name Alice

# Windows
.\build\sockchat.exe --name Alice
```

### Command-Line Options
| Option | Default | Description |
| :--- | :--- | :--- |
| `--name <name>` | `Anonymous` | Display name advertised on the LAN (UTF-8, max 32 bytes) |
| `--port <tcpPort>` | Auto (`5000..5030`) | TCP port for incoming chat & file connections |
| `--udp-port <udpPort>` | `45454` | UDP port used for LAN peer discovery |
| `--broadcast <ip>` | `255.255.255.255` | IPv4 broadcast address (use subnet broadcast e.g. `192.168.1.255` if virtual adapters intercept `255.255.255.255`) |
| `--downloads <dir>` | `downloads` | Folder where incoming files are saved |
| `--help`, `-h` | — | Print CLI usage and exit |

### Interactive Commands
| Command | Description |
| :--- | :--- |
| `/list` | List all currently discovered peers (`1..N`) with IP, TCP port, and status |
| `/chat <name\|number>` | Open or switch active chat to a peer by name or `/list` index |
| `<text>` | Send a text message to the current active chat partner |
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
