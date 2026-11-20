# LAN Chat & File Sharing (Command-Line)

A lightweight, terminal-based messaging and file-sharing utility designed for local area networks (LAN/Wi-Fi). Built from scratch using native **C/C++ Socket APIs** without high-level networking frameworks, this project demonstrates low-level network programming using both **TCP** and **UDP** protocols.

## Key Features
* **Peer Discovery (UDP):** Automatically broadcast and discover active clients on the same local network or across multiple local instances[cite: 2].
* **Real-Time Messaging (TCP):** Reliable, low-latency text communication via command-line interface (CLI).
* **File Transfer (TCP):** Stream and share binary/text files reliably between peers with integrity verification.
* **Multi-Client Concurrency:** Handles simultaneous connections and I/O streams smoothly in the console.

## Tech Stack & Environment
* **Language:** C / C++ (Native POSIX/Winsock Socket API)
* **Protocols:** TCP (reliable messaging & file transfer) & UDP (network discovery/broadcasting)
* **Interface:** Command-Line Interface (Console)
* **Target Environment:** 2+ machines on the same LAN/Wi-Fi or multiple local instances
